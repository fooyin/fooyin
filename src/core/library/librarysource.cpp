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

#include <core/library/librarysource.h>

#include <core/network/remotetrackregistry.h>
#include <utils/async.h>

#include <QCoreApplication>
#include <QJsonArray>

using namespace Qt::StringLiterals;

namespace Fooyin {
bool LibraryPlaylistSelection::includes(const QString& id) const
{
    return includeByDefault != ids.contains(id);
}

LibraryPlaylistSelection LibraryPlaylistSelection::read(const QJsonObject& configuration)
{
    const auto mode = configuration.value("playlistSync"_L1).toString();
    if(mode != "all"_L1 && mode != "selected"_L1) {
        return {};
    }

    LibraryPlaylistSelection selection;
    selection.includeByDefault = mode == "all"_L1;
    for(const auto& id : configuration.value("playlistIds"_L1).toArray()) {
        selection.ids.insert(id.toString());
    }
    return selection;
}

void LibraryPlaylistSelection::write(QJsonObject& configuration) const
{
    configuration.remove(u"playlistSync"_s);
    configuration.remove(u"playlistIds"_s);

    if(includeByDefault || !ids.empty()) {
        configuration.insert(u"playlistSync"_s, includeByDefault ? u"all"_s : u"selected"_s);
        QJsonArray array;
        for(const auto& id : ids) {
            array.append(id);
        }
        configuration.insert(u"playlistIds"_s, array);
    }
}

LibrarySourceScan::~LibrarySourceScan() = default;

LibrarySource::~LibrarySource() = default;

void LibrarySource::playbackEvent(const QString& /*id*/, const LibrarySourcePlaybackEvent& /*event*/) { }

std::chrono::milliseconds LibrarySource::playbackProgressInterval() const
{
    return std::chrono::milliseconds::zero();
}

void LibrarySource::scrobble(const QString& /*id*/, qint64 /*startedAtMs*/) { }

LibrarySourceStatistics LibrarySource::statistics() const
{
    return {};
}

Track::Stats LibrarySource::pendingStatistics(const QString& /*id*/) const
{
    return {};
}

QFuture<LibrarySourceWriteResult> LibrarySource::setLoved(const QString& /*id*/, bool /*loved*/)
{
    return Utils::makeReadyFuture(LibrarySourceWriteResult{.status = LibrarySourceWriteResult::Status::Rejected});
}

QFuture<LibrarySourceWriteResult> LibrarySource::setRating(const QString& /*id*/, float /*rating*/)
{
    return Utils::makeReadyFuture(LibrarySourceWriteResult{.status = LibrarySourceWriteResult::Status::Rejected});
}

bool LibrarySource::canWriteMetadata(const QString& /*id*/) const
{
    return false;
}

QFuture<LibrarySourceWriteResult> LibrarySource::writeMetadata(const QString& /*id*/, const Track& /*track*/,
                                                               std::stop_token /*token*/)
{
    return Utils::makeReadyFuture(LibrarySourceWriteResult{.status = LibrarySourceWriteResult::Status::Rejected});
}

bool LibrarySource::supportsPlaylists() const
{
    return false;
}

QFuture<LibraryPlaylistResult> LibrarySource::playlists(std::stop_token /*token*/)
{
    return Utils::makeReadyFuture(LibraryPlaylistResult{
        std::unexpected(QCoreApplication::translate("LibrarySource", "Playlists are not supported."))});
}

QFuture<LibraryPlaylistEntries> LibrarySource::playlistEntries(const QString& /*id*/, std::stop_token /*token*/)
{
    return Utils::makeReadyFuture(LibraryPlaylistEntries{
        std::unexpected(QCoreApplication::translate("LibrarySource", "Playlists are not supported."))});
}

QString LibrarySource::artworkCacheKey(const QString& /*id*/) const
{
    return {};
}

QUrl librarySourceUrl(const QString& providerId, const QString& uuid, const QString& itemId)
{
    QUrl url;
    url.setScheme(providerId);
    url.setHost(uuid);
    url.setPath(u"/"_s + QString::fromLatin1(QUrl::toPercentEncoding(itemId)), QUrl::StrictMode);
    return url;
}

bool isLibrarySourceUrl(const QUrl& url)
{
    return RemoteTrackRegistry::instance().isLibraryUrl(url);
}

bool isLibrarySourcePath(const QString& path)
{
    return path.contains("://"_L1) && isLibrarySourceUrl(QUrl{path});
}

QString librarySourceItemId(const QUrl& url)
{
    return isLibrarySourceUrl(url) ? QUrl::fromPercentEncoding(url.path(QUrl::FullyEncoded).mid(1).toUtf8())
                                   : QString{};
}
} // namespace Fooyin
