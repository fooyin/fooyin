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

#include <QFuture>
#include <QStringList>
#include <QUrl>
#include <QtPlugin>

#include <map>
#include <stop_token>

namespace Fooyin {
struct RemoteMedia
{
    QUrl url{};
    QString error{};
    //! HTTP headers for this URL, including any required authorisation.
    std::map<QByteArray, QByteArray> headers{};
};

/*!
 * Resolves stable plugin URLs to HTTP(S) file URLs for playback.
 * schemes() returns bare URL schemes. resolveMedia() may run on a decoder thread
 * and must return promptly, honour cancellation and dispatch network requests
 * to the network manager’s thread.
 */
class RemoteTrackProvider
{
public:
    virtual ~RemoteTrackProvider()                                                      = default;
    [[nodiscard]] virtual QStringList schemes() const                                   = 0;
    virtual QFuture<RemoteMedia> resolveMedia(const QUrl& track, std::stop_token token) = 0;
};
} // namespace Fooyin

Q_DECLARE_INTERFACE(Fooyin::RemoteTrackProvider, "org.fooyin.fooyin.plugin.remotetrackprovider/1.0")
