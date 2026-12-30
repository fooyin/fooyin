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

#pragma once

#include "fycore_export.h"

#include "core/engine/pipeline/audiostream.h"

#include <core/engine/audioformat.h>
#include <core/engine/audioinput.h>
#include <core/engine/audioloader.h>
#include <core/track.h>

#include <deque>
#include <memory>
#include <optional>
#include <vector>

namespace Fooyin {
/*!
 * Manages a single decoder that feeds one active stream.
 *
 * A DecoderContext owns decoder/file/source lifetime and the currently active
 * AudioStream write target. During seek/transition overlap the previously
 * active stream may be detached ("orphaned") so it can drain while decode
 * continues into a new stream.
 */
class FYCORE_EXPORT DecoderContext
{
public:
    enum class EndPolicy : uint8_t
    {
        DecoderEofOnly = 0,
        WindowOrDecoderEof,
    };

    DecoderContext();
    ~DecoderContext() = default;

    DecoderContext(DecoderContext&&)                 = default;
    DecoderContext& operator=(DecoderContext&&)      = default;
    DecoderContext(const DecoderContext&)            = delete;
    DecoderContext& operator=(const DecoderContext&) = delete;

    [[nodiscard]] bool isValid() const;
    [[nodiscard]] bool isDecoding() const;
    [[nodiscard]] bool isSeekable() const;
    [[nodiscard]] bool allowsConcurrentDecoding() const;
    [[nodiscard]] int playbackPrebufferMs() const;
    [[nodiscard]] AudioDecoder::RepeatHandling repeatHandling() const;
    [[nodiscard]] AudioStreamPtr activeStream() const;
    [[nodiscard]] StreamId activeStreamId() const;
    [[nodiscard]] const Track& track() const;
    [[nodiscard]] const AudioFormat& format() const;
    [[nodiscard]] uint64_t currentPosition() const;
    [[nodiscard]] uint64_t startPosition() const;
    [[nodiscard]] bool lastDecodeNeededMoreInput() const;
    [[nodiscard]] AudioDecoder::PlaybackHints playbackHints() const;
    void setPlaybackHints(AudioDecoder::PlaybackHints hints);

    //! Initialise decoder/source for @p track (does not attach a stream).
    bool init(LoadedDecoder decoder, const Track& track);

    bool adoptPreparedDecoder(LoadedDecoder decoder, const Track& track);
    void setPreparedDecodePosition(uint64_t positionMs);

    //! Create a stream compatible with current decoder format.
    AudioStreamPtr createStream(size_t bufferSamples, Engine::FadeCurve fadeCurve = Engine::FadeCurve::Linear);
    //! Set stream that receives decoded samples.
    void setActiveStream(AudioStreamPtr stream);
    //! Detach current stream (for orphaning during crossfade)
    //! Returns the detached stream so caller can manage its lifecycle
    AudioStreamPtr detachStream();

    void start();
    void stop();
    //! Seek decoder position (caller is responsible for stream reset/position sync).
    bool seek(uint64_t positionMs);
    //! Prefill the active stream to @p reserveMs and close the source file for a metadata write.
    bool suspendForWrite(uint64_t reserveMs);
    //! Reopen the source file and resume decoding at the next undelivered PCM frame.
    bool resumeAfterWrite();
    //! Retarget decoder context to a contiguous logical segment on the same source.
    //! Re-arms decode and clears end-of-input on the active stream.
    [[nodiscard]] bool switchContiguousTrack(const Track& track);
    //! Set how decode end is determined; optional bounded window end can be supplied.
    void setEndPolicy(EndPolicy policy, std::optional<uint64_t> windowEndMs = {});
    [[nodiscard]] EndPolicy endPolicy() const;
    /*!
     * Decode up to @p maxFrames into the active stream ring buffer.
     * @return Number of frames decoded; 0 on end/error/no writable space.
     */
    int decodeChunk(size_t maxFrames = 4096);

    //! Align active stream read position with decoder current position.
    void syncStreamPosition();

    /*!
     * Decode into active stream until @p targetSamples buffered (or stream end).
     * @param maxChunks <=0 means no chunk-budget limit.
     */
    int prefillActiveStream(size_t targetSamples, int maxChunks = 0, size_t maxFramesPerChunk = 4096);
    /*!
     * Decode into active stream until @p targetMs buffered (or stream end).
     * @param maxChunks <=0 means no chunk-budget limit.
     */
    int prefillActiveStreamMs(uint64_t targetMs, int maxChunks = 0, size_t maxFramesPerChunk = 4096);

    [[nodiscard]] bool trackHasChanged() const;
    [[nodiscard]] Track changedTrack() const;
    //! Apply decoder-reported track metadata to context state.
    //! Returns true when context track data changed.
    [[nodiscard]] bool refreshTrackMetadata();

    //! Get current bitrate
    [[nodiscard]] int bitrate() const;

    [[nodiscard]] LoadedDecoder takeLoadedDecoder();

    //! Release decoder/file/stream and clear all tracked state.
    void reset();

private:
    std::unique_ptr<AudioDecoder> m_decoder;
    LoadedSource m_input;
    QString m_decoderName;

    AudioStreamPtr m_activeStream;

    Track m_track;
    AudioFormat m_format;

    uint64_t m_currentPos;
    uint64_t m_startPos;
    std::optional<uint64_t> m_windowEndPos;
    EndPolicy m_endPolicy;
    AudioDecoder::PlaybackHints m_playbackHints;

    std::deque<AudioDecoder::TimedTrackChange> m_pendingTimedTrackChanges;
    std::optional<uint64_t> m_timedMetadataSourceAnchorMs;
    uint64_t m_timedMetadataStreamAnchorMs{0};

    bool m_writeSuspended;
    bool m_isDecoding;
    bool m_lastDecodeNeededMoreInput;
    std::vector<double> m_decodeScratch;
};
} // namespace Fooyin
