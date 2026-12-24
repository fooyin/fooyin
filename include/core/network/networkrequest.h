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

#include <QFuture>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>

#include <memory>
#include <stop_token>

namespace Fooyin::Network {
struct Request
{
    QNetworkRequest request;
    QNetworkAccessManager::Operation operation{QNetworkAccessManager::GetOperation};
    QByteArray body{};
    qsizetype maxBytes{16 * 1024UL * 1024};
    bool parseJson{false};
    std::stop_token cancellation{};
    std::stop_token lifetime{};
};

struct Response
{
    QNetworkReply::NetworkError error{QNetworkReply::NoError};
    int status{0};
    bool tooLarge{false};
    QList<QNetworkReply::RawHeaderPair> headers{};
    QByteArray data{};
    QJsonDocument json{};
};

/*!
 * Runs a bounded GET, POST or DELETE on the manager’s thread, with either stop token cancelling the request.
 * Set the transfer timeout on the QNetworkRequest.
 * If Request::parseJson is enabled, successful replies are decoded on the thread pool.
 * The resulting document is stored in Response::json and the raw data is discarded.
 * Invalid or empty JSON produces a null document.
 */
FYCORE_EXPORT QFuture<Response> send(const std::shared_ptr<QNetworkAccessManager>& manager, Request request);
/*!
 * Sends a GET request with Request::parseJson enabled.
 */
FYCORE_EXPORT QFuture<Response> getJson(const std::shared_ptr<QNetworkAccessManager>& manager,
                                        const QNetworkRequest& request, std::stop_token cancellation = {},
                                        std::stop_token lifetime = {});
} // namespace Fooyin::Network
