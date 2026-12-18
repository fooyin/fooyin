/*
 * Fooyin
 * Copyright © 2024, Luke Taylor <luket@pm.me>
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

#include "waveformgenerator.h"

#include "wavebarcache.h"
#include "wavebardatabase.h"
#include "waveformaccumulator.h"

#include <core/engine/audioconverter.h>
#include <core/engine/audioloader.h>
#include <utils/fymath.h>
#include <utils/fypaths.h>

#include <QDebug>
#include <QFile>

#include <cfenv>
#include <limits>
#include <utility>

Q_LOGGING_CATEGORY(WAVEBAR, "fy.wavebar")

namespace {
float convertSampleToFloat(const int16_t inSample)
{
    return static_cast<float>(inSample) / static_cast<float>(std::numeric_limits<int16_t>::max());
}

int16_t convertSampleToInt16(const float inSample)
{
    const int prevRoundingMode = std::fegetround();
    std::fesetround(FE_TONEAREST);

    static constexpr auto minS16 = static_cast<int>(std::numeric_limits<int16_t>::min());
    static constexpr auto maxS16 = static_cast<int>(std::numeric_limits<int16_t>::max());

    int intSample = Fooyin::Math::fltToInt(inSample * 0x8000);
    intSample     = std::clamp(intSample, minS16, maxS16);

    std::fesetround(prevRoundingMode);

    return static_cast<int16_t>(intSample);
}

template <typename OutputType, typename InputType>
Fooyin::WaveBar::WaveformData<OutputType> convertCache(const Fooyin::WaveBar::WaveformData<InputType>& cacheData)
{
    Fooyin::WaveBar::WaveformData<OutputType> data;
    const size_t channels = cacheData.channelData.size();
    data.channelData.resize(channels);

    for(size_t channel{0}; channel < channels; ++channel) {
        auto& inChannelData  = cacheData.channelData[channel];
        auto& outChannelData = data.channelData[channel];

        outChannelData.max.reserve(inChannelData.max.size());
        outChannelData.min.reserve(inChannelData.min.size());
        outChannelData.rms.reserve(inChannelData.rms.size());

        for(const auto& sample : inChannelData.max) {
            if constexpr(std::is_same_v<InputType, int16_t>) {
                outChannelData.max.emplace_back(convertSampleToFloat(sample));
            }
            else {
                outChannelData.max.emplace_back(convertSampleToInt16(sample));
            }
        }
        for(const auto& sample : inChannelData.min) {
            if constexpr(std::is_same_v<InputType, int16_t>) {
                outChannelData.min.emplace_back(convertSampleToFloat(sample));
            }
            else {
                outChannelData.min.emplace_back(convertSampleToInt16(sample));
            }
        }
        for(const auto& sample : inChannelData.rms) {
            if constexpr(std::is_same_v<InputType, int16_t>) {
                outChannelData.rms.emplace_back(convertSampleToFloat(sample));
            }
            else {
                outChannelData.rms.emplace_back(convertSampleToInt16(sample));
            }
        }
    }

    return data;
}
} // namespace

namespace Fooyin::WaveBar {
WaveformGenerator::WaveformGenerator(std::shared_ptr<AudioLoader> audioLoader, std::shared_ptr<WaveBarCache> cache,
                                     QObject* parent)
    : Worker{parent}
    , m_audioLoader{std::move(audioLoader)}
    , m_cache{std::move(cache)}
{
    m_requiredFormat.setSampleFormat(SampleFormat::F32);
}

void WaveformGenerator::generate(const Track& track, int samplesPerChannel, bool render, Mode mode,
                                 uint64_t cacheGeneration, std::stop_token token)
{
    if(!startWork(token)) {
        return;
    }

    const bool remote     = track.isRemoteFile();
    const bool deferSetup = mode == Mode::CacheOnly || remote;

    LoadedDecoder loaded;
    const QString trackKey
        = deferSetup ? WaveBarDatabase::cacheKey(track) : setup(loaded, track, samplesPerChannel, token);
    if(trackKey.isEmpty()) {
        setState(Idle);
        Q_EMIT waveformGenerated(track, {}, token);
        return;
    }

    if(mode != Mode::Regenerate && m_cache->existsInCache(trackKey, cacheGeneration).result()) {
        if(!render) {
            setState(Idle);
            Q_EMIT waveformGenerated(track, {}, token);
            return;
        }

        WaveformData<int16_t> data;
        const auto cachedData = m_cache->loadCachedData(trackKey, cacheGeneration).result();
        if(!cachedData.isEmpty() && WaveBarDatabase::deserialiseData(cachedData, data)) {
            const auto floatData = convertCache<float>(data);
            if(deferSetup) {
                m_data                   = {};
                m_data.duration          = track.duration();
                m_data.channels          = static_cast<int>(floatData.channelData.size());
                m_data.samplesPerChannel = floatData.sampleCount();
                m_data.format.setSampleFormat(SampleFormat::F32);
                m_data.format.setChannelCount(m_data.channels);
                m_data.format.setSampleRate(track.sampleRate());
            }
            m_data.channelData = floatData.channelData;
            m_data.complete    = true;

            setState(Idle);
            Q_EMIT waveformGenerated(track, m_data, token);
            return;
        }

        qCWarning(WAVEBAR) << "Unable to read waveform cache for track:" << track.filepath();
        if(!m_cache->removeFromCache(trackKey, cacheGeneration).result()) {
            qCWarning(WAVEBAR) << "Unable to remove invalid waveform cache entry for track:" << track.filepath();
        }
    }

    if(mode == Mode::CacheOnly || (deferSetup && setup(loaded, track, samplesPerChannel, token).isEmpty())) {
        setState(Idle);
        Q_EMIT waveformGenerated(track, {}, token);
        return;
    }
    const std::stop_callback abort{token, [&loaded]() { loaded.decoder->requestAbort(); }};
    Q_EMIT generatingWaveform();

    const int bpf = m_format.bytesPerFrame();
    if(bpf <= 0) {
        qCWarning(WAVEBAR) << "Invalid format while generating waveform for track:" << track.filepath();
        setState(Idle);
        Q_EMIT waveformGenerated(track, {}, token);
        return;
    }

    const int safeSamplesPerChannel = std::clamp(samplesPerChannel, 1, WaveformAccumulator::MaxTargetSampleCount);
    const uint64_t endBytes         = m_format.bytesForDuration(track.duration());
    const uint64_t totalFrames      = endBytes / static_cast<uint64_t>(bpf);
    if(totalFrames == 0) {
        qCWarning(WAVEBAR) << "Unable to determine frame count while generating waveform for track:"
                           << track.filepath();
        setState(Idle);
        Q_EMIT waveformGenerated(track, {}, token);
        return;
    }

    WaveformAccumulator accumulator{&m_data, totalFrames, safeSamplesPerChannel};
    if(!accumulator.isValid()) {
        qCWarning(WAVEBAR) << "Unable to initialise waveform accumulator for track:" << track.filepath();
        setState(Idle);
        Q_EMIT waveformGenerated(track, {}, token);
        return;
    }

    const uint64_t durationSecs      = m_data.duration / 1000;
    const uint64_t updatesByDuration = std::max<uint64_t>(1, durationSecs / 5);
    const int numOfUpdates           = static_cast<int>(
        std::min<uint64_t>(updatesByDuration, static_cast<uint64_t>(std::numeric_limits<int>::max())));
    const int updateThreshold = std::max(1, safeSamplesPerChannel / numOfUpdates);

    const auto bpfU64 = static_cast<uint64_t>(bpf);

    uint64_t bufferSize
        = endBytes > 0 ? std::max<uint64_t>(bpfU64, endBytes / static_cast<uint64_t>(safeSamplesPerChannel)) : bpfU64;
    bufferSize -= bufferSize % bpfU64;
    bufferSize = std::max<uint64_t>(bufferSize, bpfU64);

    // Keep decoder reads bounded so large-duration/high-rate files do not request
    // oversized chunks in one call.
    static constexpr uint64_t MaxReadBytes = 4ULL * 1024ULL * 1024ULL;
    if(bufferSize > MaxReadBytes) {
        bufferSize = MaxReadBytes - (MaxReadBytes % bpfU64);
        bufferSize = std::max<uint64_t>(bufferSize, bpfU64);
    }

    int nextUpdateSample{updateThreshold};
    uint64_t processedBytes{0};
    bool generationFailed{false};

    loaded.decoder->start();
    if(track.offset() > 0 || !remote) {
        loaded.decoder->seek(track.offset());
    }

    while(!accumulator.complete()) {
        if(!mayRun()) {
            loaded.decoder->stop();
            return;
        }

        if(endBytes > 0 && processedBytes >= endBytes) {
            m_data.complete = true;
            break;
        }

        uint64_t bytesToReadU64 = bufferSize;
        if(endBytes > 0) {
            bytesToReadU64 = std::min<uint64_t>(bufferSize, endBytes - processedBytes);
        }

        const size_t bytesToRead = std::min<uint64_t>(bytesToReadU64, std::numeric_limits<size_t>::max());

        auto read = loaded.decoder->readAudio(bytesToRead);
        if(read.status == AudioDecoder::ReadStatus::NeedMoreInput && remote) {
            if(loaded.input.device) {
                loaded.input.device->waitForReadyRead(50);
            }
            continue;
        }
        if(read.status == AudioDecoder::ReadStatus::Error || token.stop_requested()) {
            generationFailed = true;
            break;
        }

        auto buffer = std::move(read.buffer);
        if(!buffer.isValid()) {
            break;
        }

        if(buffer.byteCount() == 0) {
            break;
        }

        const auto decodedBytes = static_cast<uint64_t>(buffer.byteCount());
        if(decodedBytes > std::numeric_limits<uint64_t>::max() - processedBytes) {
            processedBytes = std::numeric_limits<uint64_t>::max();
        }
        else {
            processedBytes += decodedBytes;
        }

        buffer            = Audio::convert(buffer, m_requiredFormat);
        const auto result = accumulator.process(buffer, token);
        if(result == WaveformAccumulator::ProcessResult::Cancelled) {
            loaded.decoder->stop();
            return;
        }

        if(result == WaveformAccumulator::ProcessResult::Invalid) {
            qCWarning(WAVEBAR) << "Aborting waveform generation after invalid or excessive sample data for track:"
                               << track.filepath();
            generationFailed = true;
            break;
        }

        if(render && result != WaveformAccumulator::ProcessResult::Complete
           && m_data.sampleCount() >= nextUpdateSample) {
            nextUpdateSample = m_data.sampleCount() + updateThreshold;
            Q_EMIT waveformGenerated(track, m_data, token);
        }
    }

    loaded.decoder->stop();

    if(generationFailed || token.stop_requested() || !accumulator.finish()
       || m_data.sampleCount() > accumulator.targetSampleCount()) {
        m_data = {};
        if(!closing()) {
            setState(Idle);
        }
        Q_EMIT waveformGenerated(track, {}, token);
        return;
    }

    m_data.complete = true;

    if(m_data.sampleCount() > 0) {
        auto cachedData = WaveBarDatabase::serialiseData(convertCache<int16_t>(m_data));
        if(!m_cache->storeInCache(trackKey, std::move(cachedData), cacheGeneration).result()) {
            qCWarning(WAVEBAR) << "Unable to store waveform for track:" << m_track.filepath();
        }
    }

    if(!closing()) {
        setState(Idle);
    }

    Q_EMIT waveformGenerated(track, m_data, token);
}

QString WaveformGenerator::setup(LoadedDecoder& loaded, const Track& track, int samplesPerChannel,
                                 std::stop_token token)
{
    m_data = {};

    if(!track.isValid() || track.isStream()) {
        return {};
    }

    if(track.duration() == 0) {
        qCWarning(WAVEBAR) << "Unable to generate waveform for track with unknown duration:" << track.filepath();
        return {};
    }

    if(!track.isRemoteFile() && !track.isInArchive() && !QFile::exists(track.filepath())) {
        return {};
    }

    loaded = m_audioLoader->loadDecoderForTrack(track, AudioDecoder::NoSeeking | AudioDecoder::NoInfiniteLooping,
                                                AudioDecoder::NoHints, token);
    if(!loaded.decoder || !loaded.format || (track.isRemoteFile() && !loaded.decoder->allowsConcurrentDecoding())) {
        qCWarning(WAVEBAR) << "No decoder available for" << track.filepath();
        return {};
    }

    m_format = loaded.format.value();

    m_track = track;
    m_requiredFormat.setChannelCount(m_format.channelCount());
    m_requiredFormat.setSampleRate(m_format.sampleRate());

    m_data.format   = m_requiredFormat;
    m_data.duration = track.duration();
    m_data.channels = m_format.channelCount();
    m_data.channelData.resize(m_data.channels);
    m_data.samplesPerChannel = std::clamp(samplesPerChannel, 1, WaveformAccumulator::MaxTargetSampleCount);

    return WaveBarDatabase::cacheKey(m_track, m_data.channels);
}
} // namespace Fooyin::WaveBar
