/*
 * Fooyin
 * Copyright © 2026, Luke Taylor <luket@pm.me>
 *
 * Fooyin is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Fooyin is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Fooyin.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "cdburnimage.h"

#include "cddatypes.h"

#include <core/constants.h>
#include <core/engine/audioconverter.h>
#include <core/engine/audioloader.h>
#include <core/engine/conversion/conversionprocessing.h>
#include <core/engine/dsp/dspregistry.h>
#include <core/engine/dsp/resamplerdsp.h>
#include <core/engine/output/postprocessor/replaygainprocessor.h>
#include <utils/scopeguard.h>

#include <QFile>
#include <QtEndian>

#include <algorithm>
#include <bit>
#include <cmath>
#include <optional>

using namespace Qt::StringLiterals;

namespace Fooyin::Cdda {
namespace {
constexpr int SampleRate = FramesPerSector * SectorsPerSecond;
constexpr int FrameBytes = BytesPerSector / FramesPerSector;
constexpr int MaxSectors = 100 * 60 * SectorsPerSecond;

class ImageWriter
{
public:
    ImageWriter(QFile* file, const CdImageOptions* options)
        : m_file{file}
        , m_options{options}
        , m_downmix{DspRegistry{}.create(u"fooyin.dsp.downmixtostereo"_s)}
    {
        m_resampler.setTargetSampleRate(SampleRate);
    }

    std::expected<QStringList, QString> decode(AudioLoader& loader, const Track& track, std::stop_token token);
    QString finish();

    [[nodiscard]] int nextSector() const;

private:
    QString append(AudioBuffer input, ReplayGainProcessor* gain);
    QString appendProcessed(ProcessingBufferList& chunks);
    QString setRate(int rate);
    QString writeChunks(const ProcessingBufferList& chunks);
    QString writePcm(AudioBuffer buffer);
    QString drain();

    QFile* m_file;
    const CdImageOptions* m_options;
    std::unique_ptr<DspNode> m_downmix;
    ResamplerDsp m_resampler;
    int m_rate{0};
    qint64 m_startFrame{0};
    qint64 m_inputFrames{0};
};

std::expected<QStringList, QString> ImageWriter::decode(AudioLoader& loader, const Track& track, std::stop_token token)
{
    if(track.isStream()) {
        return std::unexpected{CdBurnImage::tr("Live streams cannot be written to an audio CD.")};
    }

    auto loaded = loader.loadDecoderForTrack(track, AudioDecoder::NoLooping | AudioDecoder::ForConversion,
                                             AudioDecoder::NoHints, token);
    if(!loaded.decoder || !loaded.format || !loaded.format->isValid()) {
        return std::unexpected{CdBurnImage::tr("Could not open the audio track.")};
    }

    loaded.decoder->start();

    const auto stop = scopeGuard([&] { loaded.decoder->stop(); });
    const std::stop_callback abort{token, [&] { loaded.decoder->requestAbort(); }};
    const auto properties = track.extraProperties();
    const auto* cueStart  = properties.find(QString::fromLatin1(Constants::CueIndex01Sector));
    const auto* cueEnd    = properties.find(QString::fromLatin1(Constants::CueEndSector));
    const auto rate       = static_cast<uint64_t>(loaded.format->sampleRate());

    uint64_t skip{0};
    std::optional<uint64_t> remaining;
    if(cueStart) {
        // ms seeks can't represent every CUE index
        // Decode from the start to preserve exact joins
        skip = cueStart->toUInt() * rate / SectorsPerSecond;
        if(cueEnd) {
            const auto end = cueEnd->toUInt() * rate / SectorsPerSecond;
            if(end <= skip) {
                return std::unexpected{CdBurnImage::tr("Invalid CUE track boundaries.")};
            }
            remaining = end - skip;
        }
    }
    else if(track.isBoundedSegment() && track.duration()) {
        remaining = loaded.format->framesForDuration(track.duration());
    }

    if(!cueStart && track.offset() > 0) {
        if(!loaded.decoder->isSeekable()) {
            return std::unexpected{CdBurnImage::tr("Could not seek to the start of the track.")};
        }
        loaded.decoder->seek(track.offset());
    }

    AudioFormat format{*loaded.format};
    format.setSampleFormat(SampleFormat::F64);

    ConversionProcessing processing;
    processing.replayGainMode = m_options->replayGain;

    const auto gain = ConversionRunner::createReplayGainProcessor(processing, track, format);

    if(m_options->dsp) {
        if(m_options->dsp->inputFormat().isValid()) {
            (*m_options->dsp).reset();
        }

        m_options->dsp->prepare(format);
        if(!m_options->dsp->outputFormat().isValid()) {
            return std::unexpected{CdBurnImage::tr("The DSP chain produced an invalid audio format.")};
        }
    }

    bool decoded{false};
    while(!token.stop_requested() && (!remaining || *remaining > 0)) {
        auto read = loaded.decoder->readAudio(128UL * 1024);
        if(read.status == AudioDecoder::ReadStatus::NeedMoreInput) {
            continue;
        }
        if(read.status == AudioDecoder::ReadStatus::EndOfStream) {
            if(skip || (remaining && *remaining > (cueStart ? 0 : (rate + 999) / 1000))) {
                return std::unexpected{CdBurnImage::tr("The audio ended before the track was complete.")};
            }
            break;
        }

        auto& buffer{read.buffer};
        if(read.status == AudioDecoder::ReadStatus::Error || !buffer.isValid() || buffer.frameCount() <= 0) {
            return std::unexpected{read.error.isEmpty() ? CdBurnImage::tr("Could not decode the audio track.")
                                                        : read.error};
        }

        if(skip) {
            const auto frames = static_cast<int>(std::min<uint64_t>(skip, buffer.frameCount()));
            skip -= frames;
            if(frames == buffer.frameCount()) {
                continue;
            }
            buffer.erase(buffer.format().bytesForFrames(frames));
        }
        if(remaining) {
            const auto frames = static_cast<int>(std::min<uint64_t>(*remaining, buffer.frameCount()));
            buffer.resize(buffer.format().bytesForFrames(frames));
            *remaining -= frames;
        }

        if(auto error = append(std::move(buffer), gain.get()); !error.isEmpty()) {
            return std::unexpected{error};
        }

        decoded = true;
    }

    if(!decoded) {
        return std::unexpected{CdBurnImage::tr("The track contains no audio.")};
    }

    if(m_options->dsp && !token.stop_requested()) {
        ProcessingBufferList tail;
        m_options->dsp->flush(tail, DspNode::FlushMode::EndOfTrack);
        if(const auto error = appendProcessed(tail); !error.isEmpty()) {
            return std::unexpected{error};
        }
    }

    return loaded.decoder->takeWarnings();
}

QString ImageWriter::finish()
{
    if(auto error = drain(); !error.isEmpty()) {
        return error;
    }

    const auto padding = (BytesPerSector - (m_file->pos() % BytesPerSector)) % BytesPerSector;
    if(padding && m_file->write(QByteArray{padding, '\0'}) != padding) {
        return m_file->errorString();
    }

    return {};
}

int ImageWriter::nextSector() const
{
    // A resampler may still hold samples at a track boundary
    // Use the input timeline for the marker
    const auto frames = m_rate ? m_startFrame + std::llround(static_cast<double>(m_inputFrames) * SampleRate / m_rate)
                               : m_file->pos() / FrameBytes;
    return static_cast<int>((frames + (FramesPerSector / 2)) / FramesPerSector);
}

QString ImageWriter::append(AudioBuffer input, ReplayGainProcessor* gain)
{
    static const AudioFormat cdFormat{SampleFormat::S16, SampleRate, 2};

    auto format{input.format()};
    if(format == cdFormat && !m_options->dsp && (!gain || !gain->isActive())) {
        if(auto error = setRate(SampleRate); !error.isEmpty()) {
            return error;
        }
        m_inputFrames += input.frameCount();
        return writePcm(std::move(input));
    }

    format.setSampleFormat(SampleFormat::F64);

    auto buffer = ConversionRunner::makeProcessingBuffer(input, gain, format);
    if(!buffer.isValid()) {
        return CdBurnImage::tr("Could not convert the audio samples.");
    }

    ProcessingBufferList chunks;
    chunks.addChunk(std::move(buffer));
    if(m_options->dsp) {
        if(m_options->dsp->inputFormat() != format) {
            return CdBurnImage::tr("The audio format changed during DSP processing.");
        }
        m_options->dsp->process(chunks);
    }
    return appendProcessed(chunks);
}

QString ImageWriter::appendProcessed(ProcessingBufferList& chunks)
{
    if(chunks.count() == 0) {
        return {};
    }

    const auto format = chunks.item(0)->format();
    if(!format.isValid()) {
        return CdBurnImage::tr("The DSP chain produced an invalid audio format.");
    }

    if(auto error = setRate(format.sampleRate()); !error.isEmpty()) {
        return error;
    }

    for(size_t i{0}; i < chunks.count(); ++i) {
        if(chunks.item(i)->format() != format) {
            return CdBurnImage::tr("The audio format changed during DSP processing.");
        }
        m_inputFrames += chunks.item(i)->frameCount();
    }

    if(format.channelCount() != 2) {
        if(!m_downmix) {
            return CdBurnImage::tr("The stereo downmixer is unavailable.");
        }
        m_downmix->prepare(format);
        m_downmix->process(chunks);
    }

    if(m_rate != SampleRate) {
        m_resampler.process(chunks);
    }

    return writeChunks(chunks);
}

QString ImageWriter::setRate(int rate)
{
    if(rate == m_rate) {
        return {};
    }

    if(auto error = drain(); !error.isEmpty()) {
        return error;
    }

    m_rate        = rate;
    m_startFrame  = m_file->pos() / FrameBytes;
    m_inputFrames = 0;

    if(rate != SampleRate) {
        m_resampler.prepare(AudioFormat{SampleFormat::F64, rate, 2});
    }

    return {};
}

QString ImageWriter::writeChunks(const ProcessingBufferList& chunks)
{
    static const AudioFormat cdFormat{SampleFormat::S16, SampleRate, 2};

    for(size_t i{0}; i < chunks.count(); ++i) {
        const auto* chunk = chunks.item(i);
        if(!chunk || chunk->format().channelCount() != 2 || chunk->format().sampleRate() != SampleRate) {
            return CdBurnImage::tr("Could not convert the track to CD audio.");
        }
        if(auto error = writePcm(Audio::convert(chunk->toAudioBuffer(), cdFormat, true)); !error.isEmpty()) {
            return error;
        }
    }
    return {};
}

QString ImageWriter::writePcm(AudioBuffer buffer)
{
    if(!buffer.isValid()) {
        return CdBurnImage::tr("Could not convert the track to CD audio.");
    }
    if(m_file->pos() + buffer.byteCount() > MaxSectors * BytesPerSector) {
        return CdBurnImage::tr("The selection is too long for an audio CD.");
    }
    if constexpr(std::endian::native == std::endian::big) {
        qToLittleEndian<qint16>(buffer.data(), buffer.sampleCount(), buffer.data());
    }
    if(m_file->write(reinterpret_cast<const char*>(buffer.data()), buffer.byteCount()) != buffer.byteCount()) {
        return m_file->errorString();
    }
    return {};
}

QString ImageWriter::drain()
{
    if(m_rate && m_rate != SampleRate) {
        ProcessingBufferList tail;
        m_resampler.flush(tail, DspNode::FlushMode::EndOfTrack);
        if(auto error = writeChunks(tail); !error.isEmpty()) {
            return error;
        }

        const auto expected = std::llround(static_cast<double>(m_inputFrames) * SampleRate / m_rate);
        if(std::abs((m_file->pos() / FrameBytes) - m_startFrame - expected) > 1) {
            return CdBurnImage::tr("Resampling produced an unexpected number of samples.");
        }
    }

    m_rate = 0;
    return {};
}
} // namespace

int CdBurnImage::totalSectors() const
{
    return audioSectors + (pauseSectors * std::max(0, static_cast<int>(trackStarts.size()) - 1));
}

CdBurnResult prepareCdImage(AudioLoader& loader, const TrackList& tracks, const CdImageOptions& options,
                            std::stop_token token, const std::function<void(int)>& progress)
{
    if(tracks.empty() || tracks.size() > MaximumTracks) {
        return std::unexpected{CdBurnImage::tr("Select between 1 and %1 tracks for an audio CD.").arg(MaximumTracks)};
    }

    auto image = std::make_shared<CdBurnImage>();
    if(!image->directory.isValid()) {
        return std::unexpected{image->directory.errorString()};
    }

    image->pauseSectors = options.pauseSectors;
    image->path         = image->directory.filePath(u"audio.pcm"_s);

    QFile file{image->path};
    if(!file.open(QIODevice::WriteOnly)) {
        return std::unexpected{file.errorString()};
    }

    ImageWriter writer{&file, &options};
    for(const Track& track : tracks) {
        if(token.stop_requested()) {
            return std::unexpected{CdBurnImage::tr("Preparation cancelled.")};
        }

        image->trackStarts.push_back(writer.nextSector());
        auto warnings = writer.decode(loader, track, token);
        if(token.stop_requested()) {
            return std::unexpected{CdBurnImage::tr("Preparation cancelled.")};
        }
        if(warnings && (options.pauseSectors || image->trackStarts.size() == tracks.size())) {
            if(const auto error = writer.finish(); !error.isEmpty()) {
                warnings = std::unexpected{error};
            }
        }
        if(!warnings) {
            return std::unexpected{CdBurnImage::tr("‘%1’ — %2").arg(track.effectiveTitle(), warnings.error())};
        }
        if(writer.nextSector() - image->trackStarts.back() < 4 * SectorsPerSecond) {
            return std::unexpected{CdBurnImage::tr("‘%1’ is too short. Each CD track must last at least four seconds.")
                                       .arg(track.effectiveTitle())};
        }

        if(!warnings->isEmpty()) {
            warnings->removeDuplicates();
            image->warnings.append(
                CdBurnImage::tr("Track %1 — ‘%2’").arg(image->trackStarts.size()).arg(track.effectiveTitle()) + u'\n'
                + warnings->join(u'\n'));
        }
        progress(static_cast<int>(image->trackStarts.size()));
    }

    if(!file.flush()) {
        return std::unexpected{file.errorString()};
    }

    image->audioSectors = static_cast<int>(file.pos() / BytesPerSector);
    if(image->totalSectors() > MaxSectors) {
        return std::unexpected{CdBurnImage::tr("The selection is too long for an audio CD.")};
    }
    return image;
}
} // namespace Fooyin::Cdda
