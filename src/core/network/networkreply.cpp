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

#include "networkreply.h"

#include <algorithm>
#include <limits>

constexpr qsizetype ReadBufferBytes = 256 * 1024UL;

namespace Fooyin {
namespace {
struct AbortReply
{
    QObject* context;
    QNetworkReply* reply;

    void operator()() const
    {
        QMetaObject::invokeMethod(
            context,
            [reply = reply] {
                if(!reply->isFinished()) {
                    reply->abort();
                }
            },
            Qt::QueuedConnection);
    }
};

struct ReplyState : QObject
{
    ReplyState(QNetworkReply* reply, std::stop_token cancellation, std::stop_token lifetime)
        : QObject{reply}
        , cancel{cancellation, AbortReply{.context = this, .reply = reply}}
        , shutdown{lifetime, AbortReply{.context = this, .reply = reply}}
    { }

    QByteArray data;
    std::stop_callback<AbortReply> cancel;
    std::stop_callback<AbortReply> shutdown;
};

bool readAvailable(QNetworkReply* reply, QByteArray& data, qsizetype maxBytes)
{
    // Count the actual bytes read, including decompressed and chunked responses
    while(reply->isReadable() && reply->bytesAvailable() > 0 && data.size() <= maxBytes) {
        const auto chunk = reply->read(std::min(ReadBufferBytes, maxBytes - data.size() + 1));
        if(chunk.isEmpty()) {
            break;
        }
        data.append(chunk);
    }
    return data.size() <= maxBytes;
}
} // namespace

void readNetworkReply(QNetworkReply* reply, qsizetype maxBytes, std::stop_token cancellation, std::stop_token lifetime,
                      std::function<void(Network::Response)> complete)
{
    const auto limit = std::clamp<qsizetype>(maxBytes, 0, std::numeric_limits<qsizetype>::max() - 1);
    auto* state      = new ReplyState(reply, cancellation, lifetime);
    reply->setReadBufferSize(ReadBufferBytes);
    QObject::connect(reply, &QNetworkReply::readyRead, state, [reply, state, limit] {
        if(!readAvailable(reply, state->data, limit)) {
            reply->abort();
        }
    });

    auto finish = [reply, state, limit, complete = std::move(complete)] {
        reply->deleteLater();

        Network::Response response;
        response.error    = reply->error();
        response.status   = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        response.headers  = reply->rawHeaderPairs();
        response.tooLarge = !readAvailable(reply, state->data, limit);
        if(!response.tooLarge) {
            response.data = std::move(state->data);
        }
        complete(std::move(response));
    };

    if(reply->isFinished()) {
        finish();
    }
    else {
        QObject::connect(reply, &QNetworkReply::finished, state, std::move(finish), Qt::SingleShotConnection);
    }
}
} // namespace Fooyin
