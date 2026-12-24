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

#include "jellyfinclient.h"

#include <map>
#include <optional>

namespace Fooyin::Jellyfin {
class JellyfinSource : public QObject,
                       public LibrarySource
{
    Q_OBJECT

public:
    JellyfinSource(const LibrarySourceInfo& info, std::shared_ptr<JellyfinClient> client);
    ~JellyfinSource() override;

    void shutdown() override;

    std::unique_ptr<LibrarySourceScan> createScan() override;
    QFuture<LibrarySourcePage> readTracks(const std::vector<QString>& ids, std::stop_token token) override;
    QFuture<RemoteMedia> resolveMedia(const QString& id, std::stop_token token) override;
    QFuture<RemoteMedia> resolveArtwork(const QString& id, std::stop_token token) override;

    void playbackEvent(const QString& id, const LibrarySourcePlaybackEvent& event) override;
    [[nodiscard]] std::chrono::milliseconds playbackProgressInterval() const override;

    [[nodiscard]] LibrarySourceStatistics statistics() const override;
    [[nodiscard]] Track::Stats pendingStatistics(const QString& id) const override;
    QFuture<LibrarySourceWriteResult> writeStatistics(const QString& id, const Track& track,
                                                      Track::Stats fields) override;

    [[nodiscard]] bool supportsPlaylists() const override;
    QFuture<LibraryPlaylistResult> playlists(std::stop_token token) override;
    QFuture<LibraryPlaylistEntries> playlistEntries(const QString& id, std::stop_token token) override;

private:
    struct Favourite
    {
        bool loved{false};
        std::shared_ptr<QPromise<LibrarySourceWriteResult>> promise;
    };

    struct FavouriteChanges
    {
        Favourite current;
        std::optional<Favourite> pending;
    };

    void sendFavourite(const QString& id);

    QString m_uuid;
    QString m_folder;
    std::shared_ptr<JellyfinClient> m_client;
    bool m_reportPlayback;
    bool m_syncLoved;
    bool m_importPlaybackStats;
    std::map<QString, FavouriteChanges> m_favourites;
    std::stop_source m_stop;
};
} // namespace Fooyin::Jellyfin
