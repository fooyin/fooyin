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

#include "nexttrackpreparer.h"

#include "core/engine/enginehelpers.h"
#include "decodercontext.h"

#include <core/engine/audioloader.h>
#include <core/library/libraryutils.h>

#include <QLoggingCategory>

#include <limits>

Q_DECLARE_LOGGING_CATEGORY(ENGINE)

constexpr uint64_t PreparedStreamPrefillMs = 300;
constexpr uint64_t MaxPreparedStreamMs     = 30000;

namespace Fooyin {
namespace {
size_t bufferSamplesFromMs(uint64_t ms, int sampleRate, int channels)
{
    if(ms <= 0 || sampleRate <= 0 || channels <= 0) {
        return 0;
    }

    auto satMul = [](uint64_t a, uint64_t b) -> uint64_t {
        if(a == 0 || b == 0) {
            return 0;
        }
        if(a > (std::numeric_limits<uint64_t>::max() / b)) {
            return std::numeric_limits<uint64_t>::max();
        }
        return a * b;
    };

    const uint64_t msRate  = satMul(ms, static_cast<uint64_t>(sampleRate));
    const uint64_t rounded = (msRate > (std::numeric_limits<uint64_t>::max() - 999U))
                               ? std::numeric_limits<uint64_t>::max()
                               : (msRate + 999U);

    const uint64_t frames = rounded / 1000U;

    return satMul(frames, static_cast<uint64_t>(channels));
}

class ActiveDecoderRegistration
{
public:
    ActiveDecoderRegistration(const std::function<void(AudioDecoder*)>& callback, AudioDecoder* decoder)
        : m_callback{callback}
    {
        if(m_callback) {
            m_callback(decoder);
        }
    }

    ~ActiveDecoderRegistration()
    {
        if(m_callback) {
            m_callback(nullptr);
        }
    }

    ActiveDecoderRegistration(const ActiveDecoderRegistration&)            = delete;
    ActiveDecoderRegistration& operator=(const ActiveDecoderRegistration&) = delete;

private:
    const std::function<void(AudioDecoder*)>& m_callback;
};
} // namespace

NextTrackPreparationState NextTrackPreparer::prepare(const Track& track, const Context& context)
{
    NextTrackPreparationState state;
    state.item.track = track;

    const auto cancelled = [&context] {
        return context.cancellationToken.stop_requested();
    };

    if(!track.isValid() || !context.audioLoader || !context.currentAllowsConcurrentDecoding || cancelled()) {
        return {};
    }

    DecoderContext decoderContext;
    decoderContext.setPlaybackHints(context.playbackHints);

    if(cancelled()) {
        return {};
    }

    auto decoder = context.audioLoader->loadDecoderForTrack(track, AudioDecoder::UpdateTracks, context.playbackHints,
                                                            context.cancellationToken);
    if(!decoder.decoder) {
        qCDebug(ENGINE) << "Unable to prepare next track, no decoder available for" << track.filepath();
        return {};
    }

    const ActiveDecoderRegistration activeDecoder{context.activeDecoderChanged, decoder.decoder.get()};
    auto* sourceDevice     = decoder.input.device.get();
    const auto openTimeout = decoder.input.source.remoteOpenTimeout;

    if(cancelled()) {
        return {};
    }

    if(!decoderContext.init(std::move(decoder), track)) {
        qCDebug(ENGINE) << "Unable to prepare next track, failed to initialise decoder for" << track.filepath();
        return {};
    }

    state.format                   = decoderContext.format();
    state.allowsConcurrentDecoding = decoderContext.allowsConcurrentDecoding();

    const bool sameFileSegmentHandoff = isMultiTrackFileTransition(context.currentTrack, track);
    const bool canPrimePreparedStream = context.playbackState == Engine::PlaybackState::Playing
                                     && context.currentAllowsConcurrentDecoding && state.allowsConcurrentDecoding
                                     && (decoderContext.isSeekable() || track.offset() == 0) && !sameFileSegmentHandoff;

    if(canPrimePreparedStream) {
        const int channels   = state.format.channelCount();
        const int sampleRate = state.format.sampleRate();

        if(channels > 0 && sampleRate > 0 && context.bufferLengthMs > 0) {
            const auto targetPrefillMs = std::max<uint64_t>(PreparedStreamPrefillMs, context.preferredPrefillMs);
            const uint64_t clampedPrefillMs
                = std::clamp<uint64_t>(targetPrefillMs, PreparedStreamPrefillMs, MaxPreparedStreamMs);
            const uint64_t preparedBufferMs
                = std::clamp<uint64_t>(std::max<uint64_t>(context.bufferLengthMs, clampedPrefillMs),
                                       PreparedStreamPrefillMs, MaxPreparedStreamMs);
            const size_t bufferSamples = bufferSamplesFromMs(preparedBufferMs, sampleRate, channels);
            const auto preparedStream  = decoderContext.createStream(bufferSamples);
            decoderContext.setActiveStream(preparedStream);

            if(track.offset() > 0 && decoderContext.isSeekable()) {
                decoderContext.seek(track.offset());
            }

            if(cancelled()) {
                return {};
            }

            decoderContext.start();

            auto chunksDecoded = decoderContext.prefillActiveStreamMs(clampedPrefillMs);
            // Wait for more network data up to the deadline, keeping any playable audio
            const auto deadline = std::chrono::steady_clock::now() + openTimeout;
            while(track.isRemote() && sourceDevice && !cancelled() && !preparedStream->endOfInput()
                  && preparedStream->bufferedDurationMs() < clampedPrefillMs
                  && decoderContext.lastDecodeNeededMoreInput() && std::chrono::steady_clock::now() < deadline) {
                sourceDevice->waitForReadyRead(50);
                chunksDecoded += decoderContext.prefillActiveStreamMs(clampedPrefillMs);
            }

            if(cancelled()) {
                return {};
            }
            if(track.isRemote() && preparedStream->bufferedSamples() == 0) {
                return {};
            }

            if(chunksDecoded > 0 && preparedStream->bufferedSamples() > 0) {
                state.preparedStream           = decoderContext.detachStream();
                state.preparedDecodePositionMs = decoderContext.currentPosition();
            }
        }
    }

    state.loadedDecoder = decoderContext.takeLoadedDecoder();

    return state;
}

NextTrackPrepareWorker::NextTrackPrepareWorker()
    : m_nextJobToken{1}
    , m_activeJobToken{0} // 0 == idle
    , m_activeDecoder{nullptr}
{ }

NextTrackPrepareWorker::~NextTrackPrepareWorker()
{
    stop();
}

void NextTrackPrepareWorker::start(CompletionHandler handler)
{
    const std::scoped_lock lock{m_mutex};

    m_completion = std::move(handler);

    if(m_worker.joinable()) {
        return;
    }

    m_cancellation = {};
    m_worker       = std::jthread{[this](std::stop_token stopToken) { run(stopToken); }};
}

void NextTrackPrepareWorker::stop()
{
    if(!m_worker.joinable()) {
        return;
    }

    std::stop_source cancellation;
    {
        const std::scoped_lock lock{m_mutex};
        cancellation = m_cancellation;
        m_pendingRequest.reset();
        m_activeJobToken.store(0, std::memory_order_relaxed);
    }

    cancellation.request_stop();
    requestActiveJobAbort();
    m_worker.request_stop();
    m_cv.notify_all();

    m_worker.join();
}

void NextTrackPrepareWorker::cancelPendingJobs()
{
    std::stop_source cancellation;
    {
        const std::scoped_lock lock{m_mutex};

        cancellation   = std::move(m_cancellation);
        m_cancellation = {};
        m_pendingRequest.reset();
        m_activeJobToken.store(0, std::memory_order_relaxed);
    }

    cancellation.request_stop();
    requestActiveJobAbort();
}

void NextTrackPrepareWorker::replacePending(Request request)
{
    {
        const std::scoped_lock lock{m_mutex};

        request.jobToken                     = m_nextJobToken++;
        request.context.cancellationToken    = m_cancellation.get_token();
        request.context.activeDecoderChanged = [this](AudioDecoder* decoder) {
            setActiveDecoder(decoder);
        };
        m_pendingRequest = std::move(request);
    }

    m_cv.notify_one();
}

uint64_t NextTrackPrepareWorker::activeJobToken() const
{
    return m_activeJobToken.load(std::memory_order_relaxed);
}

bool NextTrackPrepareWorker::preparingSource(const QString& sourceKey) const
{
    const std::scoped_lock lock{m_mutex};
    return Utils::physicalSourceKey(m_preparingTrack) == sourceKey
        || (m_pendingRequest && Utils::physicalSourceKey(m_pendingRequest->item.track) == sourceKey);
}

void NextTrackPrepareWorker::requestActiveJobAbort() const
{
    const std::scoped_lock lock{m_activeDecoderMutex};
    if(m_activeDecoder) {
        m_activeDecoder->requestAbort();
    }
}

void NextTrackPrepareWorker::setActiveDecoder(AudioDecoder* decoder)
{
    const std::scoped_lock lock{m_activeDecoderMutex};
    m_activeDecoder = decoder;
}

void NextTrackPrepareWorker::run(const std::stop_token& stopToken)
{
    while(true) {
        Request request;
        CompletionHandler completion;

        {
            std::unique_lock lock{m_mutex};
            m_cv.wait(lock, stopToken, [this] { return m_pendingRequest.has_value(); });

            if(stopToken.stop_requested()) {
                return;
            }

            if(!m_pendingRequest.has_value()) {
                continue;
            }

            request = std::move(*m_pendingRequest);
            m_pendingRequest.reset();
            completion       = m_completion;
            m_preparingTrack = request.item.track;

            m_activeJobToken.store(request.jobToken, std::memory_order_relaxed);
        }

        auto prepared = NextTrackPreparer::prepare(request.item.track, request.context);
        prepared.item = request.item;

        const bool cancelled = request.context.cancellationToken.stop_requested();

        const uint64_t currentActive = m_activeJobToken.load(std::memory_order_relaxed);
        const bool stale             = (currentActive != request.jobToken);

        if(!cancelled && !stale && completion) {
            completion(request.jobToken, request.requestId, request.purpose, request.item, std::move(prepared));
        }

        const std::scoped_lock lock{m_mutex};
        m_preparingTrack = {};
    }
}
} // namespace Fooyin
