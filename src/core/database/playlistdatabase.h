/*
 * Fooyin
 * Copyright © 2023, Luke Taylor <luket@pm.me>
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

#include <core/track.h>
#include <utils/database/dbmodule.h>

#include <QSqlError>

#include <expected>

namespace Fooyin {
struct PlaylistInfo
{
    int dbId{-1};
    QString name;
    int index{-1};
    bool isAutoPlaylist{false};
    QString query;
    QString sortQuery;
    bool forceSorted{true};
    QByteArray extraProperties;

    bool operator==(const PlaylistInfo& other) const = default;
};

struct StoredPlaylist
{
    PlaylistInfo info;
    std::vector<int> trackIds;
};

struct PlaylistSave
{
    PlaylistInfo info;
    TrackList tracks;
    bool metadataModified{false};
    bool tracksModified{false};
};

class PlaylistDatabase : public DbModule
{
public:
    std::expected<std::vector<StoredPlaylist>, QSqlError> loadPlaylists() const;

    int insertPlaylist(const QString& name, int index, bool isAutoPlaylist, const QString& autoQuery,
                       const QString& autoSortQuery = {}, bool forceSorted = true,
                       const QByteArray& extraProperties = {});

    Track ensureTrack(Track track) const;
    bool savePlaylists(const std::vector<PlaylistSave>& playlists);
    bool removePlaylist(int id);
    bool renamePlaylist(int id, const QString& name);

private:
    bool writePlaylist(const PlaylistSave& playlist);
    bool insertPlaylistTrack(int playlistId, int trackId, int index);
    bool insertPlaylistTracks(int playlistId, const TrackList& tracks);
};
} // namespace Fooyin
