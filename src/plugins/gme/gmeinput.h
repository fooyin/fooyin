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

#pragma once

#include <core/coresettings.h>
#include <core/engine/audioinput.h>
#include <utils/compatutils.h>

#include <gme/gme.h>

#ifdef byte
#undef byte
#endif
#ifdef check
#undef check
#endif

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace Fooyin::Gme {
struct MusicEmuDeleter
{
    void operator()(Music_Emu* emu) const;
};

using MusicEmuPtr = std::unique_ptr<Music_Emu, MusicEmuDeleter>;

struct GmeEffects
{
    int8_t bass{0};
    int8_t treble{0};
    int8_t stereoDepth{0};
    bool enabled : 1 {false};
    bool disableSpcEcho : 1 {false};

    bool operator==(const GmeEffects&) const = default;

    static GmeEffects fromSettings(const FySettings& settings);
};

struct GmeChannels
{
    Track track;
    std::vector<QString> names;
    std::atomic<unsigned> muted{0};

    [[nodiscard]] bool matches(const Track& other) const
    {
        return track.uniqueFilepath() == other.uniqueFilepath() && track.subsong() == other.subsong();
    }
};

class GmeChannelNotifier : public QObject
{
    Q_OBJECT

public:
    AtomicWeakPtr<GmeChannels> activeChannels;
    std::atomic<GmeEffects> effects{GmeEffects::fromSettings(FySettings{})};

Q_SIGNALS:
    void channelsChanged(std::weak_ptr<Fooyin::Gme::GmeChannels> channels);
};

class GmeDecoder : public AudioDecoder
{
public:
    explicit GmeDecoder(std::shared_ptr<GmeChannelNotifier> notifier);
    ~GmeDecoder() override;

    [[nodiscard]] QStringList extensions() const override;
    [[nodiscard]] bool isSeekable() const override;
    [[nodiscard]] RepeatHandling repeatHandling() const override;
    [[nodiscard]] bool trackHasChanged() const override;
    [[nodiscard]] Track changedTrack() const override;

    std::optional<AudioFormat> init(const AudioSource& source, const Track& track, DecoderOptions options) override;
    void start() override;
    void stop() override;

    void seek(uint64_t pos) override;

    AudioBuffer readBuffer(size_t bytes) override;

protected:
    void playbackHintsChanged(PlaybackHints hints) override;

private:
    void applyRepeatPolicy();
    void applyMuting(unsigned muted);
    void applyEffects(GmeEffects effects);

    std::shared_ptr<GmeChannelNotifier> m_notifier;
    std::shared_ptr<GmeChannels> m_channels;
    GmeEffects m_effects;
    gme_equalizer_t m_defaultEq;
    unsigned m_muted;
    bool m_repeatTrack;
    bool m_allowInfiniteRepeat;
    bool m_isDecoding;
    bool m_shouldFade;
    AudioFormat m_format;
    MusicEmuPtr m_emu;
    int m_subsong;
    int m_duration;
    int m_fadeLength;
    Track m_changedTrack;
};

class GmeReader : public AudioReader
{
public:
    GmeReader();

    [[nodiscard]] QStringList extensions() const override;
    [[nodiscard]] bool canReadCover() const override;
    [[nodiscard]] bool canWriteMetaData() const override;
    [[nodiscard]] int subsongCount() const override;

    bool init(const AudioSource& source) override;
    bool readTrack(const AudioSource& source, Track& track) override;

private:
    MusicEmuPtr m_emu;
    QByteArray m_trackData;
    int m_subsongCount;
};
} // namespace Fooyin::Gme
