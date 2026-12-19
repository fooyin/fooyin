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

#include <core/library/librarysource.h>
#include <core/playlist/playlist.h>

#include <map>

namespace Fooyin {
class LibraryManager;
class LibraryScanCoordinator;
class PlaylistHandler;

namespace RemotePlaylist {
QString connectionKey();
QString remoteIdKey();
QString remoteNameKey();
QString changedKey();

Playlist* find(const PlaylistHandler& handler, const QString& uuid, const QString& id);
} // namespace RemotePlaylist

class FYCORE_EXPORT LibraryPlaylistSync : public QObject
{
    Q_OBJECT

public:
    LibraryPlaylistSync(LibraryManager* manager, MusicLibrary* library, const LibraryScanCoordinator* scans,
                        PlaylistHandler* handler);

    void refresh(const Playlist& playlist);
    void stop(const Playlist& playlist, bool remove);

Q_SIGNALS:
    void tracksReady(const QString& uuid, const Fooyin::LibraryPlaylist& remote, const Fooyin::TrackList& tracks,
                     bool complete);
    void renameRequested(const Fooyin::UId& id, const QString& name);
    void detachRequested(const Fooyin::UId& id, bool remove);

private:
    struct Request;

    void reconcile();
    void refreshConnection(const QString& uuid, const QString& forceId = {});
    void indexTracks(const std::shared_ptr<Request>& request);
    void readNext(const std::shared_ptr<Request>& request);
    void finish(const std::shared_ptr<Request>& request);

    LibraryManager* m_manager;
    MusicLibrary* m_library;
    const LibraryScanCoordinator* m_coordinator;
    const PlaylistHandler* m_handler;
    std::map<QString, QString> m_deferred;
    std::map<int, QString> m_scans;
    std::map<QString, std::shared_ptr<Request>> m_requests;
};
} // namespace Fooyin
