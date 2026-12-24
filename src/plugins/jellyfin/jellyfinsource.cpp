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

#include "jellyfinsource.h"

#include "jellyfinscan.h"

#include <utils/async.h>

using namespace Qt::StringLiterals;

namespace Fooyin::Jellyfin {
JellyfinSource::JellyfinSource(const LibrarySourceInfo& info, std::shared_ptr<JellyfinClient> client)
    : m_uuid{info.uuid}
    , m_folder{info.remoteId}
    , m_client{std::move(client)}
    , m_reportPlayback{info.configuration.value("reportPlayback"_L1).toBool()}
    , m_syncLoved{info.configuration.value("syncLoved"_L1).toBool()}
    , m_importPlaybackStats{info.configuration.value("importPlaybackStats"_L1).toBool()}
{
    m_client->attachSource();
}

JellyfinSource::~JellyfinSource()
{
    JellyfinSource::shutdown();
}

void JellyfinSource::shutdown()
{
    if(m_stop.request_stop()) {
        m_favourites.clear();
        m_client->detachSource();
    }
}

std::unique_ptr<LibrarySourceScan> JellyfinSource::createScan()
{
    return std::make_unique<JellyfinScan>(m_client, m_uuid, m_folder, m_importPlaybackStats);
}

QFuture<LibrarySourcePage> JellyfinSource::readTracks(const std::vector<QString>& ids, std::stop_token token)
{
    return JellyfinScan::readTracks(m_client, m_uuid, ids, token, m_importPlaybackStats);
}

QFuture<RemoteMedia> JellyfinSource::resolveMedia(const QString& id, std::stop_token token)
{
    if(m_stop.stop_requested() || token.stop_requested() || !JellyfinClient::validId(id)) {
        return Utils::makeReadyFuture(RemoteMedia{.error = tr("The track is unavailable.")});
    }
    return m_client->resolve(u"/Audio/%1/stream"_s.arg(id), QUrlQuery{u"static=true"_s}, token);
}

QFuture<RemoteMedia> JellyfinSource::resolveArtwork(const QString& id, std::stop_token token)
{
    const auto item = id.section(':'_L1, 0, 0);
    if(m_stop.stop_requested() || token.stop_requested() || !JellyfinClient::validId(item)) {
        return Utils::makeReadyFuture(RemoteMedia{.error = tr("The artwork is unavailable.")});
    }
    return m_client->resolve(u"/Items/%1/Images/Primary"_s.arg(item), QUrlQuery{u"maxWidth=1024&maxHeight=1024"_s},
                             token);
}

void JellyfinSource::playbackEvent(const QString& id, const LibrarySourcePlaybackEvent& event)
{
    if(m_reportPlayback && !m_stop.stop_requested() && JellyfinClient::validId(id)) {
        m_client->reportPlayback(id, event, m_stop.get_token());
    }
}

std::chrono::milliseconds JellyfinSource::playbackProgressInterval() const
{
    using namespace std::chrono_literals;
    return m_reportPlayback ? 10s : 0s;
}

LibrarySourceStatistics JellyfinSource::statistics() const
{
    Track::Stats enabled;
    enabled.setFlag(Track::Stat::Loved, m_syncLoved);

    Track::Stats readable{Track::Stat::Loved};
    readable.setFlag(Track::Stat::Playcount, m_importPlaybackStats);

    return {.readable = readable, .writable = Track::Stat::Loved, .synchronised = enabled};
}

Track::Stats JellyfinSource::pendingStatistics(const QString& id) const
{
    return m_favourites.contains(id) ? Track::Stats{Track::Stat::Loved} : Track::Stats{};
}

QFuture<LibrarySourceWriteResult> JellyfinSource::writeStatistics(const QString& id, const Track& track,
                                                                  Track::Stats fields)
{
    if(!m_syncLoved || fields != Track::Stat::Loved || !JellyfinClient::validId(id) || m_stop.stop_requested()) {
        return LibrarySource::writeStatistics(id, track, fields);
    }

    auto promise = std::make_shared<QPromise<LibrarySourceWriteResult>>();
    promise->start();

    auto future = promise->future();

    Favourite change{.loved = track.isLoved(), .promise = std::move(promise)};
    auto [it, inserted] = m_favourites.try_emplace(id, std::move(change), std::nullopt);
    if(inserted) {
        sendFavourite(id);
    }
    else {
        it->second.pending = std::move(change);
    }

    return future;
}

bool JellyfinSource::supportsPlaylists() const
{
    return true;
}

QFuture<LibraryPlaylistResult> JellyfinSource::playlists(std::stop_token token)
{
    return m_client->playlists(token.stop_possible() ? token : m_stop.get_token());
}

QFuture<LibraryPlaylistEntries> JellyfinSource::playlistEntries(const QString& id, std::stop_token token)
{
    return m_client->playlistEntries(id, token.stop_possible() ? token : m_stop.get_token());
}

void JellyfinSource::sendFavourite(const QString& id)
{
    const auto loved = m_favourites.at(id).current.loved;

    m_client->setFavourite(id, loved, m_stop.get_token())
        .then(this, [this, id](const LibrarySourceWriteResult& result) {
            if(m_stop.stop_requested()) {
                return;
            }

            auto& changes      = m_favourites.at(id);
            const auto promise = std::move(changes.current.promise);
            if(changes.pending) {
                changes.current = std::move(*changes.pending);
                changes.pending.reset();
                sendFavourite(id);
            }
            else {
                m_favourites.erase(id);
            }
            promise->addResult(result);
            promise->finish();
        });
}
} // namespace Fooyin::Jellyfin
