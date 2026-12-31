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

#include "gmeinput.h"

#include "gmedefs.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>

#include <algorithm>
#include <cmath>
#include <limits>

Q_LOGGING_CATEGORY(GME, "fy.gme")

using namespace Qt::StringLiterals;

constexpr auto Bps = 16;

namespace {
struct GmeInfoDeleter
{
    void operator()(gme_info_t* info) const
    {
        if(info) {
            gme_free_info(info);
        }
    }
};
using GmeInfoPtr = std::unique_ptr<gme_info_t, GmeInfoDeleter>;

int configuredSampleRate(const Fooyin::FySettings& settings)
{
    using namespace Fooyin::Gme;

    const int rate = settings.value(SampleRate, DefaultSampleRate).toInt();
    return std::ranges::find(SampleRates, rate) != SampleRates.end() ? rate : DefaultSampleRate;
}

Fooyin::Gme::MusicEmuPtr openEmulator(const QByteArray& data, const Fooyin::FySettings& settings, int rate)
{
    using namespace Fooyin::Gme;

    const bool ignorePlaylist = data.startsWith("NSFE") && settings.value(IgnoreNsfePlaylists, false).toBool();
    if(ignorePlaylist && rate == gme_info_only) {
        rate = configuredSampleRate(settings);
    }

    Music_Emu* emu{nullptr};
    if(const auto* err = gme_open_data(data.constData(), data.size(), &emu, rate)) {
        qCWarning(GME) << err;
        return {};
    }
    if(ignorePlaylist) {
        gme_clear_playlist(emu);
    }
    return MusicEmuPtr{emu};
}

QString findM3u(const QString& filepath)
{
    const QFileInfo info{filepath};
    const QDir dir{info.absolutePath()};

    const auto files = dir.entryInfoList({info.completeBaseName() + u".m3u"_s}, QDir::Files);
    if(files.isEmpty()) {
        return {};
    }

    return files.front().absoluteFilePath();
}

bool shouldFadeTrack(const gme_info_t* info)
{
    using namespace Fooyin::Gme;

    const Fooyin::FySettings settings;
    const bool fadeNonLoopingTracks = settings.value(FadeNonLoopingTracks, DefaultFadeNonLoopingTracks).toBool();
    return info->loop_length > 0 || fadeNonLoopingTracks;
}

uint64_t getFadeLength(const gme_info_t* info)
{
    using namespace Fooyin::Gme;

#if defined(GME_VERSION) && GME_VERSION >= 0x000604
    if(info->fade_length >= 0) {
        return static_cast<uint64_t>(info->fade_length);
    }

    const Fooyin::FySettings settings;
    return static_cast<uint64_t>(std::max(settings.value(FadeLength, DefaultFadeLength).toInt(), 0));
#else
    Q_UNUSED(info)
    return 8000;
#endif
}

uint64_t getDuration(const gme_info_t* info, Fooyin::AudioDecoder::DecoderOptions options = {})
{
    using Fooyin::AudioDecoder;
    using namespace Fooyin::Gme;

    const Fooyin::FySettings settings;
    const double defaultLengthMinutes = settings.value(DefaultLength, DefaultLengthMinutes).toDouble();
    const uint64_t defaultLengthMs    = static_cast<uint64_t>(std::max(0.0, defaultLengthMinutes) * 60.0 * 1000.0);

    int loopCount = std::max(1, settings.value(LoopCount, DefaultLoopCount).toInt());

    if(options & AudioDecoder::NoLooping) {
        loopCount = 1;
    }

    uint64_t duration{defaultLengthMs};

    if(info->length > 0) {
        duration = static_cast<uint64_t>(info->length);
    }
    else if(info->loop_length > 0) {
        loopCount = std::max(loopCount, 1);

        const auto introLength = static_cast<uint64_t>(std::max(info->intro_length, 0));
        const auto loopLength  = static_cast<uint64_t>(info->loop_length);
        duration               = introLength + (loopLength * static_cast<uint64_t>(loopCount));
    }

    const auto fadeLength = getFadeLength(info);
    if(shouldFadeTrack(info) && fadeLength > 0) {
        duration += fadeLength;
    }

    return duration;
}

QStringList supportedExtensions()
{
    static const QStringList extensions
        = {u"ay"_s, u"gbs"_s, u"hes"_s, u"kss"_s, u"nsf"_s, u"nsfe"_s, u"sap"_s, u"spc"_s, u"vgm"_s, u"vgz"_s};
    return extensions;
}

void loadM3uIfAvailable(Music_Emu* emu, const Fooyin::AudioSource& source, const Fooyin::Track& track)
{
    if(!emu) {
        return;
    }

    if(track.isInArchive()) {
        if(!source.archiveReader) {
            return;
        }

        const QFileInfo fileInfo{track.pathInArchive()};
        const QString m3uPath = fileInfo.dir().relativeFilePath(fileInfo.completeBaseName() + u".m3u"_s);
        auto m3uEntry         = source.archiveReader->entry(m3uPath);
        if(!m3uEntry.device) {
            return;
        }

        const auto m3uData = m3uEntry.device->readAll();
        if(m3uData.isEmpty()) {
            return;
        }

        if(const auto* err = gme_load_m3u_data(emu, m3uData.constData(), m3uData.size())) {
            qCInfo(GME) << err;
        }
        return;
    }

    const QString m3u = findM3u(track.filepath());
    if(m3u.isEmpty()) {
        return;
    }

    if(const auto* err = gme_load_m3u(emu, m3u.toUtf8().constData())) {
        qCInfo(GME) << err;
    }
}
} // namespace

namespace Fooyin::Gme {
void MusicEmuDeleter::operator()(Music_Emu* emu) const
{
    if(emu) {
        gme_delete(emu);
    }
}

GmeEffects GmeEffects::fromSettings(const FySettings& settings)
{
    return {
        .bass           = static_cast<int8_t>(std::clamp(settings.value(Bass, 0).toInt(), -100, 100)),
        .treble         = static_cast<int8_t>(std::clamp(settings.value(Treble, 0).toInt(), -50, 5)),
        .stereoDepth    = static_cast<int8_t>(std::clamp(settings.value(StereoDepth, 0).toInt(), 0, 100)),
        .enabled        = settings.value(EffectsEnabled, false).toBool(),
        .disableSpcEcho = settings.value(DisableSpcEcho, false).toBool(),
    };
}

GmeDecoder::GmeDecoder(std::shared_ptr<GmeChannelNotifier> notifier)
    : m_notifier{std::move(notifier)}
    , m_defaultEq{}
    , m_muted{0}
    , m_repeatTrack{false}
    , m_allowInfiniteRepeat{true}
    , m_isDecoding{false}
    , m_shouldFade{false}
    , m_subsong{0}
    , m_duration{0}
    , m_fadeLength{0}
{
    m_format.setSampleFormat(SampleFormat::S16);
    m_format.setChannelCount(2);
}

GmeDecoder::~GmeDecoder()
{
    GmeDecoder::stop();
}

QStringList GmeDecoder::extensions() const
{
    return supportedExtensions();
}

bool GmeDecoder::isSeekable() const
{
    return true;
}

AudioDecoder::RepeatHandling GmeDecoder::repeatHandling() const
{
    return RepeatHandling::DecoderLoop;
}

bool GmeDecoder::trackHasChanged() const
{
    return m_changedTrack.isValid();
}

Track GmeDecoder::changedTrack() const
{
    return m_changedTrack;
}

std::optional<AudioFormat> GmeDecoder::init(const AudioSource& source, const Track& track, DecoderOptions options)
{
    m_allowInfiniteRepeat = !(options & (NoLooping | NoInfiniteLooping));
    m_repeatTrack         = m_allowInfiniteRepeat && isRepeatingTrack();
    m_shouldFade          = false;
    m_duration            = 0;
    m_fadeLength          = 0;

    const QByteArray data = source.device->readAll();
    if(data.isEmpty()) {
        return {};
    }

    const FySettings settings;
    m_format.setSampleRate(configuredSampleRate(settings));

    m_emu = openEmulator(data, settings, m_format.sampleRate());
    if(!m_emu) {
        return {};
    }

    loadM3uIfAvailable(m_emu.get(), source, track);
    m_subsong = track.subsong();

    gme_info_t* gmeInfo{nullptr};
    if(!gme_track_info(m_emu.get(), &gmeInfo, m_subsong) && gmeInfo) {
        const GmeInfoPtr info{gmeInfo};

        const auto duration = getDuration(gmeInfo, options);

        if(options & UpdateTracks) {
            if(track.duration() != duration) {
                m_changedTrack = track;
                m_changedTrack.setDuration(duration);
            }
        }

        m_fadeLength = static_cast<int>(std::min<uint64_t>(getFadeLength(info.get()), std::numeric_limits<int>::max()));
        m_shouldFade = shouldFadeTrack(info.get()) && m_fadeLength > 0;
        m_duration   = static_cast<int>(std::min<uint64_t>(duration, std::numeric_limits<int>::max()));
    }

    const bool playback = (options & UpdateTracks) && !(options & ForConversion);
    gme_enable_accuracy(m_emu.get(), settings.value(AccurateEmulation, true).toBool());
    gme_equalizer(m_emu.get(), &m_defaultEq);
    m_effects = {};
    applyEffects(playback ? m_notifier->effects.load(std::memory_order_relaxed) : GmeEffects::fromSettings(settings));

    if((options & ForConversion) && !(options & VerifyIntegrity)) {
        const auto channels = m_notifier->activeChannels.load().lock();
        if(channels && channels->matches(track)) {
            applyMuting(channels->muted.load(std::memory_order_relaxed));
        }
    }

    if(const auto* err = gme_start_track(m_emu.get(), m_subsong)) {
        qCWarning(GME) << err;
        return {};
    }

    if(playback) {
        m_channels      = std::make_shared<GmeChannels>(track);
        const int count = std::min(gme_voice_count(m_emu.get()), std::numeric_limits<unsigned>::digits);
        for(int i{0}; i < count; ++i) {
            m_channels->names.push_back(QString::fromUtf8(gme_voice_name(m_emu.get(), i)));
        }
        Q_EMIT m_notifier->channelsChanged(m_channels);
    }

    applyRepeatPolicy();

    return m_format;
}

void GmeDecoder::playbackHintsChanged(PlaybackHints /*hints*/)
{
    m_repeatTrack = m_allowInfiniteRepeat && isRepeatingTrack();
    applyRepeatPolicy();
}

void GmeDecoder::applyRepeatPolicy()
{
    if(!m_emu) {
        return;
    }

    if(m_repeatTrack) {
        gme_set_fade(m_emu.get(), -1);
    }
    else if(m_shouldFade) {
#if defined(GME_VERSION) && GME_VERSION >= 0x000604
        const int fadeStart = std::max(m_duration - m_fadeLength, 0);
        gme_set_fade_msecs(m_emu.get(), fadeStart, m_fadeLength);
#else
        gme_set_fade(m_emu.get(), std::max(m_duration - m_fadeLength, 0));
#endif
    }
}

void GmeDecoder::applyMuting(unsigned muted)
{
    if(muted != m_muted) {
        gme_ignore_silence(m_emu.get(), muted != 0);
        gme_mute_voices(m_emu.get(), static_cast<int>(muted));
        m_muted = muted;
    }
}

void GmeDecoder::applyEffects(GmeEffects effects)
{
    if(effects == m_effects) {
        return;
    }

#if defined(GME_VERSION) && GME_VERSION >= 0x000604
    if(effects.disableSpcEcho != m_effects.disableSpcEcho && gme_type(m_emu.get()) == gme_spc_type) {
        gme_disable_echo(m_emu.get(), effects.disableSpcEcho);
    }
#endif

    if(effects.enabled != m_effects.enabled
       || (effects.enabled && (effects.bass != m_effects.bass || effects.treble != m_effects.treble))) {
        auto eq{m_defaultEq};
        if(effects.enabled) {
            eq.bass   = 90.0 * std::pow(effects.bass < 0 ? 16000.0 / 90.0 : 90.0, -effects.bass / 100.0);
            eq.treble = effects.treble;
        }
        gme_set_equalizer(m_emu.get(), &eq);
    }

    const int depth = effects.enabled ? effects.stereoDepth : 0;
    if(depth != (m_effects.enabled ? m_effects.stereoDepth : 0)) {
        gme_set_stereo_depth(m_emu.get(), depth / 100.0);
    }
    m_effects = effects;
}

void GmeDecoder::start()
{
    m_isDecoding = true;
}

void GmeDecoder::stop()
{
    if(m_channels) {
        m_channels.reset();
        Q_EMIT m_notifier->channelsChanged({});
    }
    m_muted = 0;
    m_emu.reset();
    m_isDecoding = false;
}

void GmeDecoder::seek(uint64_t pos)
{
    if(const auto* err = gme_seek(m_emu.get(), static_cast<int>(pos))) {
        qCDebug(GME) << err;
    }
}

AudioBuffer GmeDecoder::readBuffer(size_t bytes)
{
    if(!m_isDecoding) {
        return {};
    }

    if(m_channels) {
        applyMuting(m_channels->muted.load(std::memory_order_relaxed));
        applyEffects(m_notifier->effects.load(std::memory_order_relaxed));
    }

    if(gme_track_ended(m_emu.get())) {
        return {};
    }

    const int channels = m_format.channelCount();
    if(channels <= 0) {
        return {};
    }

    const int bytesPerFrame = m_format.bytesPerFrame();
    if(bytesPerFrame <= 0) {
        return {};
    }

    int requestedFrames  = std::max<int>(1, static_cast<int>(bytes / static_cast<size_t>(bytesPerFrame)));
    const auto startTime = static_cast<uint64_t>(gme_tell(m_emu.get()));

    if(!m_repeatTrack && !m_shouldFade && m_duration > 0) {
        const auto sampleRate     = static_cast<uint64_t>(m_format.sampleRate());
        const auto startFrame     = (startTime * sampleRate) / 1000;
        const auto durationFrames = (static_cast<uint64_t>(m_duration) * sampleRate) / 1000;

        if(startFrame >= durationFrames) {
            return {};
        }

        const auto maxFramesByDuration = durationFrames - startFrame;
        requestedFrames
            = static_cast<int>(std::min<uint64_t>(static_cast<uint64_t>(requestedFrames), maxFramesByDuration));
    }

    AudioBuffer buffer{m_format, startTime};
    buffer.resize(m_format.bytesForFrames(requestedFrames));

    const int requestedSamples = requestedFrames * channels;
    const auto* err            = gme_play(m_emu.get(), requestedSamples, reinterpret_cast<int16_t*>(buffer.data()));
    if(err) {
        qCDebug(GME) << err;
        return {};
    }

    return buffer;
}

GmeReader::GmeReader()
    : m_subsongCount{1}
{ }

QStringList GmeReader::extensions() const
{
    return supportedExtensions();
}

bool GmeReader::canReadCover() const
{
    return false;
}

bool GmeReader::canWriteMetaData() const
{
    return false;
}

int GmeReader::subsongCount() const
{
    return m_subsongCount;
}

bool GmeReader::init(const AudioSource& source)
{
    m_trackData = source.device->peek(source.device->size());
    if(m_trackData.isEmpty()) {
        return {};
    }

    const FySettings settings;
    m_emu = openEmulator(m_trackData, settings, gme_info_only);
    if(!m_emu) {
        return false;
    }

    m_subsongCount = gme_track_count(m_emu.get());

    return true;
}

bool GmeReader::readTrack(const AudioSource& source, Track& track)
{
    loadM3uIfAvailable(m_emu.get(), source, track);

    gme_info_t* gmeInfo{nullptr};
    if(const auto* err = gme_track_info(m_emu.get(), &gmeInfo, track.subsong())) {
        qCWarning(GME) << err;
        return false;
    }
    GmeInfoPtr info{gmeInfo};

    track.setDuration(getDuration(info.get()));
    track.setSampleRate(configuredSampleRate(FySettings{}));
    track.setBitDepth(Bps);
    track.setEncoding(u"Synthesized"_s);

    if(*info->song) {
        track.setTitle(QString::fromUtf8(info->song));
    }
    if(*info->author) {
        track.setArtists({QString::fromUtf8(info->author)});
    }
    if(*info->system) {
        track.setAlbumArtists({QString::fromUtf8(info->system)});
    }
    if(*info->game) {
        track.setAlbum({QString::fromUtf8(info->game)});
    }
    if(*info->system) {
        track.addExtraTag(u"SYSTEM"_s, {QString::fromUtf8(info->system)});
    }
    if(*info->copyright) {
        track.addExtraTag(u"COPYRIGHT"_s, {QString::fromUtf8(info->copyright)});
    }
    if(*info->comment) {
        track.addExtraTag(u"COMMENT"_s, {QString::fromUtf8(info->comment)});
    }

    return true;
}
} // namespace Fooyin::Gme
