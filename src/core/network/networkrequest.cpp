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

#include <core/network/networkrequest.h>

#include "networkreply.h"

#include <QPromise>

#include <memory>

namespace Fooyin::Network {
QFuture<Response> send(const std::shared_ptr<QNetworkAccessManager>& manager, Request request)
{
    const auto promise = std::make_shared<QPromise<Response>>();
    promise->start();

    auto future = promise->future();
    if(!manager) {
        promise->addResult(Response{.error = QNetworkReply::UnknownNetworkError});
        promise->finish();
        return future;
    }

    const bool parseJson = request.parseJson;

    QMetaObject::invokeMethod(manager.get(), [network = manager, request = std::move(request), promise] {
        const auto finish = [promise](Response response) {
            promise->addResult(std::move(response));
            promise->finish();
        };
        if(request.cancellation.stop_requested() || request.lifetime.stop_requested() || promise->isCanceled()) {
            finish({.error = QNetworkReply::OperationCanceledError});
            return;
        }

        QNetworkReply* reply{nullptr};
        switch(request.operation) {
            case QNetworkAccessManager::GetOperation:
                reply = network->get(request.request);
                break;
            case QNetworkAccessManager::PostOperation:
                reply = network->post(request.request, request.body);
                break;
            case QNetworkAccessManager::DeleteOperation:
                reply = network->deleteResource(request.request);
                break;
            default:
                finish({.error = QNetworkReply::ProtocolInvalidOperationError});
                return;
        }
        readNetworkReply(reply, request.maxBytes, request.cancellation, request.lifetime, finish);
    });

    if(!parseJson) {
        return future;
    }

    return future.then(QtFuture::Launch::Async, [](Response response) {
        if(response.error == QNetworkReply::NoError && !response.tooLarge) {
            response.json = QJsonDocument::fromJson(response.data);
            response.data.clear();
        }
        return response;
    });
}

QFuture<Response> getJson(const std::shared_ptr<QNetworkAccessManager>& manager, const QNetworkRequest& request,
                          std::stop_token cancellation, std::stop_token lifetime)
{
    return send(manager, {.request = request, .parseJson = true, .cancellation = cancellation, .lifetime = lifetime});
}
} // namespace Fooyin::Network
