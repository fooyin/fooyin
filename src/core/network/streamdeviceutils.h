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

#include <core/network/networkutils.h>
#include <core/plugins/remotetrackprovider.h>

#include <functional>
#include <memory>
#include <mutex>
#include <optional>

#include <QByteArray>
#include <QNetworkReply>

namespace Fooyin::StreamUtils {
struct MediaSource
{
    std::optional<RemoteMedia> media;
    std::stop_token cancellation;
    std::optional<std::stop_callback<std::function<void()>>> revoke;

    template <typename State>
    void attach(const std::shared_ptr<State>& state, RemoteMedia request, std::stop_token token)
    {
        media        = std::move(request);
        cancellation = token;
        revoke.emplace(token, [weak = std::weak_ptr{state}] {
            if(const auto stream = weak.lock()) {
                {
                    const std::scoped_lock lock{stream->mutex};
                    stream->aborted = true;
                    stream->streamBuffer.data.clear();
                    stream->readMode.readWouldBlock = false;
                    if(stream->reply) {
                        QMetaObject::invokeMethod(stream->reply, &QNetworkReply::abort, Qt::QueuedConnection);
                    }
                }
                stream->ready.notify_all();
            }
        });
    }
};

struct BufferState
{
    QByteArray data;
    size_t maxBytes{0};
    quint64 bytesReceived{0};
    quint64 bytesRead{0};
    quint64 requestStartBytesReceived{0};

    void reset();
};

struct ReadModeState
{
    bool nonBlockingReadsEnabled{false};
    bool readWouldBlock{false};
    quint64 readWouldBlockCount{0};

    void reset();
};

size_t clampedBufferBytes(size_t maxBufferedBytes);
void appendReplyData(BufferState& streamBuffer, QNetworkReply* reply);
QNetworkRequest mediaRequest(const RemoteMedia& media, NetworkRequestOptions options = {});
} // namespace Fooyin::StreamUtils
