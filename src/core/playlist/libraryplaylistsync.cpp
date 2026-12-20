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

#include "libraryplaylistsync.h"

#include "library/librarymanager.h"
#include "library/libraryscancoordinator.h"

#include <core/library/librarysourceregistry.h>
#include <core/library/musiclibrary.h>
#include <core/playlist/playlisthandler.h>
#include <utils/async.h>

#include <algorithm>
#include <ranges>
#include <set>
#include <unordered_map>

using namespace Qt::StringLiterals;

namespace Fooyin {
QString RemotePlaylist::connectionKey()
{
    return u"core/playlistConnection"_s;
}

QString RemotePlaylist::remoteIdKey()
{
    return u"core/remotePlaylist"_s;
}

QString RemotePlaylist::remoteNameKey()
{
    return u"core/remoteName"_s;
}

QString RemotePlaylist::changedKey()
{
    return u"core/playlistChanged"_s;
}

Playlist* RemotePlaylist::find(const PlaylistHandler& handler, const QString& uuid, const QString& id)
{
    const auto playlists = handler.playlists();
    for(auto* playlist : playlists) {
        if(playlist->isRemote()) {
            const auto props = playlist->extraProperties();
            if(props.value(connectionKey()) == uuid && props.value(remoteIdKey()) == id) {
                return playlist;
            }
        }
    }
    return nullptr;
}

struct LibraryPlaylistSync::Request
{
    LibrarySourceHandle handle;
    std::vector<LibraryPlaylist> pending;
    std::unordered_map<QString, int> tracks;
    std::set<QString> excluded;
    bool repeat{false};
    QString forceId;
};

LibraryPlaylistSync::LibraryPlaylistSync(LibraryManager* manager, MusicLibrary* library,
                                         const LibraryScanCoordinator* scans, PlaylistHandler* handler)
    : m_manager{manager}
    , m_library{library}
    , m_coordinator{scans}
    , m_handler{handler}
{
    handler->connectPlaylistSync(this);

    QObject::connect(handler, &PlaylistHandler::playlistsPopulated, this, &LibraryPlaylistSync::reconcile);
    QObject::connect(manager, &LibraryManager::librariesChanged, this, &LibraryPlaylistSync::reconcile,
                     Qt::QueuedConnection);
    QObject::connect(library, &MusicLibrary::scanProgress, this, [this](const ScanProgress& progress) {
        if(progress.type == ScanRequest::Library && !m_scans.contains(progress.id)) {
            if(const auto info = m_manager->sourceInfo(progress.info.id)) {
                m_scans.emplace(progress.id, info->connection.uuid);
            }
        }
    });
    QObject::connect(library, &MusicLibrary::scanSummary, this, [this](int id) {
        if(const auto it = m_scans.find(id); it != m_scans.end()) {
            m_deferred.try_emplace(it->second);
        }
    });
    QObject::connect(library, &MusicLibrary::scanFinished, this, [this](int id) {
        m_scans.erase(id);
        if(m_coordinator->isIdle()) {
            for(const auto& [uuid, forceId] : std::exchange(m_deferred, {})) {
                refreshConnection(uuid, forceId);
            }
        }
    });
}

void LibraryPlaylistSync::refresh(const Playlist& playlist)
{
    const auto props = playlist.extraProperties();
    refreshConnection(props.value(RemotePlaylist::connectionKey()), props.value(RemotePlaylist::remoteIdKey()));
}

void LibraryPlaylistSync::stop(const Playlist& playlist, bool remove)
{
    const auto props    = playlist.extraProperties();
    const auto uuid     = props.value(RemotePlaylist::connectionKey());
    const auto remoteId = props.value(RemotePlaylist::remoteIdKey());

    m_manager->stopPlaylistSync(uuid, remoteId)
        .then(this, [this, remove, uuid, remoteId, playlistId = playlist.id()](bool saved) {
            if(!saved) {
                Q_EMIT m_library->sourceWriteFailed(PlaylistHandler::tr("Could not stop synchronising the playlist."));
                return;
            }
            if(const auto it = m_requests.find(uuid); it != m_requests.end()) {
                it->second->excluded.emplace(remoteId);
            }
            Q_EMIT detachRequested(playlistId, remove);
        });
}

void LibraryPlaylistSync::reconcile()
{
    std::map<QString, LibraryPlaylistSelection> selections;

    const auto libraries = m_manager->allLibraries();
    for(const auto& id : libraries | std::views::keys) {
        if(const auto info = m_manager->sourceInfo(id)) {
            selections.emplace(info->connection.uuid, LibraryPlaylistSelection::read(info->connection.configuration));
        }
    }

    const auto playlists = m_handler->playlists();
    for(const auto* playlist : playlists) {
        if(playlist->isRemote()) {
            const auto props = playlist->extraProperties();
            const auto it    = selections.find(props.value(RemotePlaylist::connectionKey()));
            if(it == selections.end() || !it->second.includes(props.value(RemotePlaylist::remoteIdKey()))) {
                Q_EMIT detachRequested(playlist->id(), false);
            }
        }
    }

    for(const auto& [uuid, selection] : selections) {
        if(selection.includeByDefault || !selection.ids.empty()) {
            refreshConnection(uuid);
        }
    }
}

void LibraryPlaylistSync::refreshConnection(const QString& uuid, const QString& forceId)
{
    // Playlist inserts and renames mustn't compete with the scanner’s db transaction
    if(!m_coordinator->isIdle()) {
        auto& pending = m_deferred[uuid];
        if(!forceId.isEmpty()) {
            pending = forceId;
        }
        return;
    }

    if(const auto it = m_requests.find(uuid); it != m_requests.end()) {
        it->second->repeat = true;
        if(!forceId.isEmpty()) {
            it->second->forceId = forceId;
        }
        return;
    }

    const auto libraries = m_manager->allLibraries();
    for(const auto& id : libraries | std::views::keys) {
        const auto info = m_manager->sourceInfo(id);
        if(!info || info->connection.uuid != uuid) {
            continue;
        }

        const auto selection = LibraryPlaylistSelection::read(info->connection.configuration);
        if(!selection.includeByDefault && selection.ids.empty()) {
            return;
        }

        auto request    = std::make_shared<Request>();
        request->handle = m_manager->sourceRegistry()->source(info->uuid);
        if(!request->handle.source || !request->handle.source->supportsPlaylists()) {
            continue;
        }

        m_requests.emplace(uuid, request);

        request->handle.source->playlists(request->handle.cancellation)
            .then(this, [this, request, selection, uuid, forceId](const LibraryPlaylistResult& result) {
                if(!result || request->handle.cancellation.stop_requested()) {
                    if(!result && !request->handle.cancellation.stop_requested()) {
                        qWarning() << "Could not list playlists:" << result.error();
                    }
                    finish(request);
                    return;
                }

                if(!m_coordinator->isIdle()) {
                    request->repeat = true;
                    if(request->forceId.isEmpty()) {
                        request->forceId = forceId;
                    }
                    finish(request);
                    return;
                }

                std::set<QString> listed;
                for(const auto& remote : *result) {
                    if(!selection.includes(remote.id) || request->excluded.contains(remote.id)) {
                        continue;
                    }

                    listed.emplace(remote.id);

                    if(const auto* playlist = RemotePlaylist::find(*m_handler, uuid, remote.id)) {
                        const auto props = playlist->extraProperties();
                        if(props.value(RemotePlaylist::remoteNameKey()) != remote.name) {
                            Q_EMIT renameRequested(playlist->id(), remote.name);
                        }
                        if(forceId != remote.id && !remote.changed.isEmpty()
                           && props.value(RemotePlaylist::changedKey()) == remote.changed
                           && playlist->trackCount() == remote.trackCount) {
                            continue;
                        }
                    }
                    request->pending.push_back(remote);
                }

                const auto playlists = m_handler->playlists();
                for(const auto* playlist : playlists) {
                    const auto props = playlist->extraProperties();
                    if(props.value(RemotePlaylist::connectionKey()) == uuid
                       && !listed.contains(props.value(RemotePlaylist::remoteIdKey()))) {
                        Q_EMIT detachRequested(playlist->id(), false);
                    }
                }

                if(request->pending.empty()) {
                    finish(request);
                    return;
                }

                std::ranges::reverse(request->pending);
                indexTracks(request);
            });
        return;
    }
}

void LibraryPlaylistSync::indexTracks(const std::shared_ptr<Request>& request)
{
    std::set<int> libraries;

    const auto allLibraries = m_manager->allLibraries();
    for(const auto& id : allLibraries | std::views::keys) {
        if(const auto info = m_manager->sourceInfo(id);
           info && info->connection.uuid == request->handle.info.connection.uuid) {
            libraries.emplace(id);
        }
    }

    Utils::asyncExec([tracks = m_library->libraryTracks(), libraries = std::move(libraries),
                      token = request->handle.cancellation] {
        std::unordered_map<QString, int> index;
        for(const auto& track : tracks) {
            if(token.stop_requested()) {
                break;
            }
            if(libraries.contains(track.libraryId())) {
                index.emplace(librarySourceItemId(QUrl{track.filepath()}), track.id());
            }
        }
        return index;
    }).then(this, [this, request](std::unordered_map<QString, int> index) {
        request->tracks = std::move(index);
        readNext(request);
    });
}

void LibraryPlaylistSync::readNext(const std::shared_ptr<Request>& request)
{
    if(request->pending.empty() || request->handle.cancellation.stop_requested()) {
        finish(request);
        return;
    }

    const auto remote = request->pending.back();
    request->pending.pop_back();

    request->handle.source->playlistEntries(remote.id, request->handle.cancellation)
        .then(this, [this, request, remote](const LibraryPlaylistEntries& entries) {
            if(request->handle.cancellation.stop_requested()) {
                finish(request);
                return;
            }

            if(!m_coordinator->isIdle()) {
                request->repeat = true;
                finish(request);
                return;
            }
            if(request->excluded.contains(remote.id)) {
                readNext(request);
                return;
            }

            if(entries) {
                TrackIds ids;
                for(const auto& id : *entries) {
                    if(const auto it = request->tracks.find(id); it != request->tracks.end()) {
                        ids.push_back(it->second);
                    }
                }
                const auto tracks = m_library->tracksForIds(ids);
                Q_EMIT tracksReady(request->handle.info.connection.uuid, remote, tracks,
                                   tracks.size() == entries->size());
            }
            else {
                qWarning() << "Could not read playlist:" << entries.error();
            }

            readNext(request);
        });
}

void LibraryPlaylistSync::finish(const std::shared_ptr<Request>& request)
{
    const auto& uuid = request->handle.info.connection.uuid;
    m_requests.erase(uuid);
    if(request->repeat) {
        refreshConnection(uuid, request->forceId);
    }
}
} // namespace Fooyin

#include "moc_libraryplaylistsync.cpp"
