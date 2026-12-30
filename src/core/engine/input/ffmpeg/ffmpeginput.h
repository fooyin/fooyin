/*
 * Fooyin
 * Copyright © 2023, Luke Taylor <luket@pm.me>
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

#include "fycore_export.h"

#include <core/engine/audioinput.h>

#include "ffmpegframe.h"

struct AVFormatContext;

namespace Fooyin {
class AudioFormat;
class AudioBuffer;
class FFmpegInputPrivate;
class FFmpegReaderPrivate;

class FYCORE_EXPORT FFmpegDecoder : public AudioDecoder,
                                    public ReopenableDecoder
{
public:
    FFmpegDecoder();
    ~FFmpegDecoder() override;

    [[nodiscard]] QStringList extensions() const override;
    [[nodiscard]] bool supportsRemoteSources() const override;
    [[nodiscard]] int bitrate() const override;
    [[nodiscard]] bool trackHasChanged() const override;
    [[nodiscard]] Track changedTrack() const override;
    [[nodiscard]] std::optional<TimedTrackChange> takeTimedTrackChange() override;

    //! Apply properties of the selected decoded stream to an existing track.
    void applyStreamProperties(Track& track) const;

    std::optional<AudioFormat> init(const AudioSource& source, const Track& track, DecoderOptions options) override;
    void start() override;
    void stop() override;

    [[nodiscard]] bool isSeekable() const override;
    void seek(uint64_t pos) override;

    [[nodiscard]] bool canReopen() const override;
    bool reopen(const AudioSource& source) override;

    Frame readFrame();
    ReadResult readAudio(size_t bytes) override;
    AudioBuffer readBuffer(size_t bytes) override;

    [[nodiscard]] std::optional<bool> isPlanar() const;

private:
    std::unique_ptr<FFmpegInputPrivate> p;
};

class FYCORE_EXPORT FFmpegReader : public AudioReader,
                                   public CancellableReader
{
public:
    FFmpegReader();
    ~FFmpegReader() override;

    void setReadCancellationToken(std::stop_token token) override;

    [[nodiscard]] QStringList extensions() const override;
    [[nodiscard]] bool supportsRemoteSources() const override;
    [[nodiscard]] bool canReadCover() const override;
    [[nodiscard]] bool canWriteMetaData() const override;

    [[nodiscard]] int subsongCount() const override;
    [[nodiscard]] bool init(const AudioSource& source) override;
    [[nodiscard]] bool readTrack(const AudioSource& source, Track& track) override;
    [[nodiscard]] QByteArray readCover(const AudioSource& source, const Track& track, Track::Cover cover) override;
    [[nodiscard]] bool writeTrack(const AudioSource& source, const Track& track, WriteOptions options) override;

private:
    std::unique_ptr<FFmpegReaderPrivate> p;
};
} // namespace Fooyin
