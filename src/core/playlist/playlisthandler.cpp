/*
 * Fooyin
 * Copyright © 2022, Luke Taylor <luket@pm.me>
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

#include <core/playlist/playlisthandler.h>

#include "application.h"
#include "database/playlistdatabase.h"
#include "internalcoresettings.h"
#include "libraryplaylistsync.h"
#include "playback/playbackstatestore.h"
#include "playback/playlistnavigator.h"
#include "playlistentryid.h"

#include <core/coresettings.h>
#include <core/library/libraryutils.h>
#include <core/library/musiclibrary.h>
#include <core/player/playerdefs.h>
#include <core/playlist/playlist.h>
#include <core/scripting/trackqueryfilter.h>
#include <utils/async.h>
#include <utils/crypto.h>
#include <utils/database/dbexecutor.h>
#include <utils/database/dbtransaction.h>
#include <utils/helpers.h>
#include <utils/settings/settingsmanager.h>
#include <utils/stringcollator.h>

#include <QFileInfo>
#include <QFuture>
#include <QLoggingCategory>
#include <QPointer>

#include <deque>
#include <ranges>
#include <set>
#include <stop_token>
#include <unordered_map>

Q_LOGGING_CATEGORY(PL_HANDLER, "fy.playlisthandler")

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
using TrackKeySet        = std::unordered_set<QString>;
using RemovedPlaylistMap = std::unordered_map<QString, std::shared_ptr<Playlist>>;

QString removedPlaylistKey(const QString& name)
{
    return name.toCaseFolded();
}

TrackKeySet playlistTrackKeySet(const TrackList& tracks)
{
    TrackKeySet result;
    result.reserve(tracks.size());
    for(const auto& track : tracks) {
        result.emplace(track.identityKey());
    }
    return result;
}

enum class PreservationMode : uint8_t
{
    Preserve,
    Ignore,
};

struct AutoPlaylistSnapshot
{
    UId playlistId;
    uint64_t revision{0};
    QString query;
    QString sortQuery;
    bool forceSorted{false};
    PlaylistTrackList tracks;
};

struct AutoPlaylistResult
{
    UId playlistId;
    uint64_t revision{0};
    PlaylistTrackList tracks;
    std::optional<PlaylistChangeset> changeSet;
};

PlaylistTrackList preservePlaylistEntries(const UId& playlistId, const PlaylistTrackList& oldTracks,
                                          const TrackList& tracks)
{
    std::unordered_map<QString, std::deque<UId>> preservedEntries;
    preservedEntries.reserve(oldTracks.size());

    for(const auto& oldTrack : oldTracks) {
        preservedEntries[oldTrack.track.identityKey()].push_back(oldTrack.entryId);
    }

    PlaylistTrackList result;
    result.reserve(tracks.size());

    for(int index{0}; const auto& track : tracks) {
        const QString key      = track.identityKey();
        const auto preservedIt = preservedEntries.find(key);
        const UId entryId      = preservedIt != preservedEntries.cend() && !preservedIt->second.empty()
                                   ? preservedIt->second.front()
                                   : PlaylistEntryIds::create();
        if(preservedIt != preservedEntries.cend() && !preservedIt->second.empty()) {
            preservedIt->second.pop_front();
        }
        result.emplace_back(track, playlistId, entryId, index++);
    }

    return result;
}

PlaylistTrackList rebuildPlaylistTracks(const Playlist* playlist, const TrackList& tracks,
                                        PreservationMode mode = PreservationMode::Ignore)
{
    if(!playlist) {
        return {};
    }
    if(mode == PreservationMode::Ignore) {
        return PlaylistTrack::fromTracks(tracks, playlist->id());
    }
    return preservePlaylistEntries(playlist->id(), playlist->playlistTracks(), tracks);
}

bool playlistTracksSameData(const PlaylistTrackList& lhs, const PlaylistTrackList& rhs)
{
    if(lhs.size() != rhs.size()) {
        return false;
    }

    return std::ranges::equal(lhs, rhs, [](const PlaylistTrack& left, const PlaylistTrack& right) {
        return left.playlistId == right.playlistId && left.entryId == right.entryId
            && left.indexInPlaylist == right.indexInPlaylist && left.track.sameDataAs(right.track);
    });
}

PlaylistInfo playlistInfo(const Playlist& playlist)
{
    return {.dbId            = playlist.dbId(),
            .name            = playlist.name(),
            .index           = playlist.index(),
            .isAutoPlaylist  = playlist.isAutoPlaylist(),
            .query           = playlist.query(),
            .sortQuery       = playlist.sortQuery(),
            .forceSorted     = playlist.forceSorted(),
            .extraProperties = playlist.serialiseExtraProperties()};
}

struct InitialPlaylistTracks
{
    std::vector<int> ids;
    uint64_t revision{0};
};

struct PlaylistSaveAcknowledgement
{
    UId id;
    PlaylistInfo info;
    uint64_t revision{0};
    bool metadataModified{false};
    bool tracksModified{false};
};

struct PendingPlaylistSave
{
    std::vector<PlaylistSaveAcknowledgement> acknowledgements;
    QFuture<bool> work;
};
} // namespace

using PlaylistPtrList = std::vector<std::shared_ptr<Playlist>>;

class PlaylistHandlerPrivate
{
public:
    PlaylistHandlerPrivate(PlaylistHandler* self, DbConnectionPoolPtr dbPool, std::shared_ptr<AudioLoader> audioLoader,
                           MusicLibrary* library, SettingsManager* settings);

    void reloadPlaylists();
    void populatePlaylists();
    void regenerateAutoPlaylists(const TrackList& updatedTracks = {});
    void updateAutoPlaylists(const TrackList& tracks);
    void startAutoPlaylistUpdates();
    bool noConcretePlaylists();

    void handleTracksChanged(const TrackList& tracks);
    void handleTracksDeleted(const TrackList& tracks);
    void handleTracksReplaced(const TrackList& originals, const TrackList& replacements);
    void handleTracksUpdated(const TrackList& tracks);

    void prepareUpcomingTrack();
    [[nodiscard]] PlaylistTrack currentTrack() const;
    [[nodiscard]] PlaylistTrack nextTrackChange(int delta, Playlist::PlayModes mode);
    [[nodiscard]] PlaylistTrack nextTrack(int delta, Playlist::PlayModes mode) const;

    void resetShuffleOrder();
    void updateIndices();
    void savePlaylists();
    void queuePlaylistSaves(const PlaylistList& playlists);
    void applyFinishedSaves();
    void finishPendingSaves();
    int insertPlaylist(const PlaylistInfo& info);
    bool renamePlaylist(int id, const QString& name);
    bool removePlaylist(int id);

    template <typename Func>
    auto databaseTask(Func task)
    {
        return m_dbExecutor.submit([task = std::move(task)](const DbConnectionProvider& provider) mutable {
            PlaylistDatabase database;
            database.initialise(provider);
            return task(database);
        });
    }

    PlaylistTrackList ensureDatabaseTracks(Playlist* playlist, PlaylistTrackList tracks);
    void replaceWithNewEntries(Playlist* playlist, const TrackList& tracks);
    void replacePlaylistTracks(Playlist* playlist, const PlaylistTrackList& tracks,
                               PlaylistTrackChangeSource source           = PlaylistTrackChangeSource::External,
                               const TrackEntryIdSet& updatedTrackEntries = {});
    void applyRemoteTracks(const QString& uuid, const LibraryPlaylist& remote, const TrackList& tracks, bool complete);
    void renameRemotePlaylist(const UId& id, const QString& name);
    void detachRemotePlaylist(const UId& id, bool remove);
    void cancelPendingRemovedPlaylist(const QString& name, Playlist* expected = nullptr);
    void trackPendingRemovedPlaylist(const std::shared_ptr<Playlist>& playlist);

    [[nodiscard]] QString findUniqueName(const QString& name) const;
    [[nodiscard]] int indexFromName(const PlaylistPtrList& list, const QString& name) const;
    [[nodiscard]] int nextValidIndex() const;
    [[nodiscard]] bool validId(const UId& id) const;
    [[nodiscard]] bool validName(const QString& name) const;
    [[nodiscard]] bool validIndex(int index) const;

    void restoreActivePlaylist();
    Playlist* appendPlaylist(std::shared_ptr<Playlist> playlist);
    Playlist* addNewPlaylist(const QString& name, bool isTemporary = false);
    Playlist* addNewAutoPlaylist(const QString& name, const QString& query, const QString& sortQuery, bool forceSorted);

    PlaylistHandler* m_self;

    DbExecutor m_dbExecutor;
    PlaylistNavigator m_playlistNavigator;
    MusicLibrary* m_library;
    SettingsManager* m_settings;
    QPointer<LibraryPlaylistSync> m_sync;
    bool m_databaseReady{false};
    bool m_populated{false};
    std::unordered_map<int, InitialPlaylistTracks> m_initialTracks;
    std::deque<PendingPlaylistSave> m_pendingSaves;

    PlaylistPtrList m_playlists;
    PlaylistPtrList m_removedPlaylists;
    RemovedPlaylistMap m_pendingRemovedPlaylists;

    Playlist* m_activePlaylist{nullptr};
    uint64_t m_autoPlaylistGeneration{0};
    bool m_autoPlaylistPending{false};
    bool m_autoPlaylistRunning{false};
    bool m_stopping{false};
    std::stop_source m_autoPlaylistStop;
    QFuture<std::vector<AutoPlaylistResult>> m_autoPlaylistFuture;
};

PlaylistHandlerPrivate::PlaylistHandlerPrivate(PlaylistHandler* self, DbConnectionPoolPtr dbPool,
                                               std::shared_ptr<AudioLoader> audioLoader, MusicLibrary* library,
                                               SettingsManager* settings)
    : m_self{self}
    , m_dbExecutor{std::move(dbPool)}
    , m_playlistNavigator{std::move(audioLoader)}
    , m_library{library}
    , m_settings{settings}
{ }

void PlaylistHandlerPrivate::reloadPlaylists()
{
    const auto loaded
        = databaseTask([](PlaylistDatabase& database) { return database.loadPlaylists(); })
              .onFailed([] -> std::expected<std::vector<StoredPlaylist>, QSqlError> {
                  return std::unexpected{QSqlError{u"Could not load playlists"_s, {}, QSqlError::UnknownError}};
              })
              .result();
    if(!loaded) {
        qCWarning(PL_HANDLER) << "Failed to load playlists:" << loaded.error();
        return;
    }
    m_databaseReady = true;

    for(const auto& stored : *loaded) {
        const auto& info{stored.info};

        std::shared_ptr<Playlist> playlist;
        if(info.isAutoPlaylist) {
            playlist = Playlist::createAuto(info.dbId, info.name, info.index, info.query, info.sortQuery,
                                            info.forceSorted, m_settings);
        }
        else {
            playlist = Playlist::create(info.dbId, info.name, info.index, m_settings);
        }
        playlist->storeExtraProperties(info.extraProperties);

        m_initialTracks.emplace(info.dbId,
                                InitialPlaylistTracks{.ids = stored.trackIds, .revision = playlist->contentRevision()});
        appendPlaylist(std::move(playlist));
    }
}

void PlaylistHandlerPrivate::populatePlaylists()
{
    ++m_autoPlaylistGeneration;
    m_autoPlaylistPending = false;
    m_autoPlaylistStop.request_stop();

    const TrackList tracks        = m_library->tracks();
    const TrackList libraryTracks = m_library->libraryTracks();

    std::unordered_map<int, Track> idTracks;
    for(const auto& track : tracks) {
        idTracks.emplace(track.id(), track);
    }

    for(const auto& playlist : m_playlists) {
        const auto initial = m_initialTracks.find(playlist->dbId());
        if(initial != m_initialTracks.end() && playlist->contentRevision() == initial->second.revision
           && !playlist->tracksModified() && (!playlist->isAutoPlaylist() || !playlist->forceSorted())) {
            TrackList restored;
            restored.reserve(initial->second.ids.size());
            for(const int id : initial->second.ids) {
                if(const auto it = idTracks.find(id); it != idTracks.end()) {
                    restored.push_back(it->second);
                }
            }
            playlist->replaceTracks(restored);
            if(playlist->isAutoPlaylist()) {
                playlist->setTracksModified(false);
            }
        }
        if(playlist->isAutoPlaylist()) {
            playlist->regenerateTracks(libraryTracks);
        }
    }
    handleTracksChanged(tracks);
    m_initialTracks.clear();

    if(!m_populated && !m_activePlaylist) {
        restoreActivePlaylist();
    }
    m_populated = true;
    Q_EMIT m_self->playlistsPopulated();
}

void PlaylistHandlerPrivate::regenerateAutoPlaylists(const TrackList& updatedTracks)
{
    ++m_autoPlaylistGeneration;
    m_autoPlaylistPending = false;
    m_autoPlaylistStop.request_stop();

    const TrackList tracks            = m_library->libraryTracks();
    const TrackKeySet updatedTrackIds = playlistTrackKeySet(updatedTracks);

    for(const auto& playlist : m_playlists) {
        if(!playlist->isAutoPlaylist()) {
            continue;
        }

        const PlaylistTrackList oldTracks = playlist->playlistTracks();
        const TrackList regeneratedTracks = playlist->autoPlaylistTracks(tracks);
        const PlaylistTrackList newTracks
            = rebuildPlaylistTracks(playlist.get(), regeneratedTracks, PreservationMode::Preserve);

        TrackEntryIdSet updatedEntries;
        updatedEntries.reserve(oldTracks.size());

        for(const auto& track : oldTracks) {
            if(updatedTrackIds.contains(track.track.identityKey())) {
                updatedEntries.emplace(track.entryId);
            }
        }

        const auto changeSet = buildPlaylistChangeset(oldTracks, newTracks, updatedEntries);
        const bool unchanged = changeSet && changeSet->isEmpty();

        if(!unchanged) {
            if(changeSet) {
                playlist->applyTrackChanges(newTracks, *changeSet);
            }
            else {
                playlist->replaceTracks(newTracks);
            }

            if(changeSet) {
                Q_EMIT m_self->tracksPatched(playlist.get(), changeSet.value(), PlaylistTrackChangeSource::External);
            }
            else {
                Q_EMIT m_self->tracksChanged(playlist.get(), {}, PlaylistTrackChangeSource::External);
            }
        }
    }
}

void PlaylistHandlerPrivate::updateAutoPlaylists(const TrackList& tracks)
{
    if(m_stopping) {
        return;
    }

    ++m_autoPlaylistGeneration;
    m_autoPlaylistPending = true;
    m_autoPlaylistStop.request_stop();

    // Match the library state so worker results don't repeat a metadata patch
    TrackList updatedTracks{tracks};
    for(auto& track : updatedTracks) {
        if(track.metadataWasModified()) {
            track.clearWasModified();
        }
    }

    for(const auto& playlist : m_playlists) {
        if(!playlist->isAutoPlaylist()) {
            continue;
        }

        const auto indexes = playlist->updateTrackMetadata(updatedTracks);
        if(indexes.empty()) {
            continue;
        }

        PlaylistChangeset changeSet;
        changeSet.updatedEntries.reserve(indexes.size());
        for(const int index : indexes) {
            changeSet.updatedEntries.push_back(playlist->playlistTrack(index)->entryId);
        }
        Q_EMIT m_self->tracksPatched(playlist.get(), changeSet, PlaylistTrackChangeSource::External);
    }

    startAutoPlaylistUpdates();
}

void PlaylistHandlerPrivate::startAutoPlaylistUpdates()
{
    if(m_stopping || m_autoPlaylistRunning || !m_autoPlaylistPending) {
        return;
    }

    std::vector<AutoPlaylistSnapshot> snapshots;
    for(const auto& playlist : m_playlists) {
        if(playlist->isAutoPlaylist()) {
            AutoPlaylistSnapshot snapshot{.playlistId  = playlist->id(),
                                          .revision    = playlist->contentRevision(),
                                          .query       = playlist->query(),
                                          .sortQuery   = playlist->sortQuery(),
                                          .forceSorted = playlist->forceSorted(),
                                          .tracks      = playlist->playlistTracks()};
            snapshots.push_back(std::move(snapshot));
        }
    }
    m_autoPlaylistPending = false;
    if(snapshots.empty()) {
        return;
    }

    TrackList libraryTracks  = m_library->libraryTracks();
    auto libraries           = m_library->libraryInfoForTracks(libraryTracks);
    const auto searchOptions = TrackQueryFilter::defaultSearchOptions();
    const auto generation{m_autoPlaylistGeneration};
    m_autoPlaylistStop    = std::stop_source{};
    m_autoPlaylistRunning = true;

    m_autoPlaylistFuture = Utils::asyncExec([snapshots = std::move(snapshots), libraryTracks = std::move(libraryTracks),
                                             libraries = std::move(libraries), searchOptions,
                                             token     = m_autoPlaylistStop.get_token()] {
        std::vector<AutoPlaylistResult> results;

        for(const auto& snapshot : snapshots) {
            if(token.stop_requested()) {
                break;
            }

            const auto previousTracks = PlaylistTrack::toTracks(snapshot.tracks);
            const auto tracks = Playlist::calculateAutoPlaylistTracks(libraryTracks, previousTracks, snapshot.query,
                                                                      snapshot.sortQuery, snapshot.forceSorted,
                                                                      searchOptions, libraries);
            if(token.stop_requested()) {
                break;
            }

            auto entries   = preservePlaylistEntries(snapshot.playlistId, snapshot.tracks, tracks);
            auto changeSet = buildPlaylistChangeset(snapshot.tracks, entries);
            results.push_back({.playlistId = snapshot.playlistId,
                               .revision   = snapshot.revision,
                               .tracks     = std::move(entries),
                               .changeSet  = std::move(changeSet)});
        }

        return results;
    });

    m_autoPlaylistFuture.then(
        m_self, [this, generation, searchOptions](const std::vector<AutoPlaylistResult>& results) {
            m_autoPlaylistRunning = false;
            if(m_stopping) {
                return;
            }

            const auto currentSearchOptions = TrackQueryFilter::defaultSearchOptions();
            const bool searchChanged        = searchOptions.script != currentSearchOptions.script
                                           || searchOptions.mode != currentSearchOptions.mode;
            if(searchChanged) {
                m_autoPlaylistPending = true;
            }
            if(generation == m_autoPlaylistGeneration && !searchChanged) {
                for(const auto& result : results) {
                    auto* playlist = m_self->playlistById(result.playlistId);
                    if(!playlist) {
                        continue;
                    }

                    if(playlist->contentRevision() != result.revision) {
                        m_autoPlaylistPending = true;
                        continue;
                    }
                    if(result.changeSet && result.changeSet->isEmpty()) {
                        continue;
                    }

                    if(result.changeSet) {
                        playlist->applyTrackChanges(result.tracks, *result.changeSet);
                        Q_EMIT m_self->tracksPatched(playlist, *result.changeSet, PlaylistTrackChangeSource::External);
                    }
                    else {
                        playlist->replaceTracks(result.tracks);
                        Q_EMIT m_self->tracksChanged(playlist, {}, PlaylistTrackChangeSource::External);
                    }

                    if(generation != m_autoPlaylistGeneration) {
                        break;
                    }
                }
            }
            startAutoPlaylistUpdates();
        });
}

bool PlaylistHandlerPrivate::noConcretePlaylists()
{
    return m_playlists.empty()
        || std::ranges::all_of(m_playlists, [](const auto& playlist) { return playlist->isTemporary(); });
}

void PlaylistHandlerPrivate::handleTracksChanged(const TrackList& tracks)
{
    for(const auto& playlist : m_playlists) {
        if(playlist->isAutoPlaylist()) {
            continue;
        }

        const auto updatedIndexes = playlist->updateTrackMetadata(tracks);

        if(!updatedIndexes.empty()) {
            Q_EMIT m_self->tracksChanged(playlist.get(), updatedIndexes, PlaylistTrackChangeSource::External);
        }
    }
}

void PlaylistHandlerPrivate::handleTracksDeleted(const TrackList& tracks)
{
    if(tracks.empty()) {
        return;
    }

    const TrackKeySet deletedTrackKeys = playlistTrackKeySet(tracks);

    for(const auto& playlist : m_playlists) {
        if(playlist->isAutoPlaylist()) {
            continue;
        }

        std::vector<int> indexesToRemove;
        indexesToRemove.reserve(playlist->trackCount());

        const TrackList playlistTracks = playlist->tracks();
        for(int i{0}; const auto& track : playlistTracks) {
            if(deletedTrackKeys.contains(track.identityKey())) {
                indexesToRemove.emplace_back(i);
            }
            ++i;
        }

        if(indexesToRemove.empty()) {
            continue;
        }

        const auto removedIndexes = playlist->removeTracks(indexesToRemove);
        Q_EMIT m_self->tracksRemoved(playlist.get(), removedIndexes);
    }
}

void PlaylistHandlerPrivate::handleTracksReplaced(const TrackList& originals, const TrackList& replacements)
{
    for(const auto& playlist : m_playlists) {
        if(playlist->isAutoPlaylist()) {
            continue;
        }

        auto entries{playlist->playlistTracks()};
        bool changed{false};
        for(auto& entry : entries) {
            if(const auto original = std::ranges::find(originals, entry.track.id(), &Track::id);
               original != originals.end()) {
                entry.track = replacements.at(std::distance(originals.begin(), original));
                changed     = true;
            }
        }
        if(changed) {
            replacePlaylistTracks(playlist.get(), entries, PlaylistTrackChangeSource::External);
        }
    }
}

void PlaylistHandlerPrivate::handleTracksUpdated(const TrackList& tracks)
{
    for(const auto& playlist : m_playlists) {
        if(playlist->isAutoPlaylist()) {
            continue;
        }

        const auto updatedIndexes = playlist->updateTrackMetadata(tracks);

        if(!updatedIndexes.empty()) {
            Q_EMIT m_self->tracksUpdated(playlist.get(), updatedIndexes);
        }
    }
}

PlaylistTrack PlaylistHandlerPrivate::currentTrack() const
{
    return m_playlistNavigator.currentTrack(m_activePlaylist);
}

PlaylistTrack PlaylistHandlerPrivate::nextTrackChange(int delta, Playlist::PlayModes mode)
{
    return m_playlistNavigator.advanceRelativeTrack(m_activePlaylist, mode, delta);
}

PlaylistTrack PlaylistHandlerPrivate::nextTrack(int delta, Playlist::PlayModes mode) const
{
    return m_playlistNavigator.previewRelativeTrack(m_activePlaylist, mode, delta);
}

void PlaylistHandlerPrivate::prepareUpcomingTrack()
{
    const auto mode = static_cast<Playlist::PlayModes>(m_settings->value<Settings::Core::PlayMode>());
    m_playlistNavigator.previewRelativeTrack(m_activePlaylist, mode, 1);
}

void PlaylistHandlerPrivate::resetShuffleOrder()
{
    for(const auto& playlist : m_playlists) {
        (*playlist).reset();
    }
}

void PlaylistHandlerPrivate::updateIndices()
{
    for(int index{0}; const auto& playlist : m_playlists) {
        if(!playlist->isTemporary()) {
            playlist->setIndex(index++);
        }
    }
}

void PlaylistHandlerPrivate::savePlaylists()
{
    PlaylistList playlistsToSave;
    for(const auto& playlist : m_playlists) {
        playlistsToSave.push_back(playlist.get());
    }
    queuePlaylistSaves(playlistsToSave);

    if(!m_activePlaylist) {
        return;
    }

    if(m_activePlaylist->isTemporary()) {
        PlaybackState::clearActivePlaylistDbId();
    }
    else {
        PlaybackState::saveActivePlaylistDbId(m_activePlaylist->dbId());
    }
}

void PlaylistHandlerPrivate::queuePlaylistSaves(const PlaylistList& playlists)
{
    if(!m_databaseReady) {
        return;
    }

    std::vector<PlaylistSave> snapshots;
    std::vector<PlaylistSaveAcknowledgement> acknowledgements;

    for(const auto* playlist : playlists) {
        if(playlist->isTemporary() || (!playlist->modified() && !playlist->tracksModified())) {
            continue;
        }
        const auto info = playlistInfo(*playlist);
        snapshots.push_back({.info             = info,
                             .tracks           = playlist->entriesModified() ? playlist->tracks() : TrackList{},
                             .metadataModified = playlist->modified(),
                             .tracksModified   = playlist->entriesModified()});
        acknowledgements.push_back({.id               = playlist->id(),
                                    .info             = info,
                                    .revision         = playlist->contentRevision(),
                                    .metadataModified = playlist->modified(),
                                    .tracksModified   = playlist->tracksModified()});
    }

    if(snapshots.empty()) {
        return;
    }

    auto work = databaseTask([snapshots = std::move(snapshots)](PlaylistDatabase& database) {
                    return database.savePlaylists(snapshots);
                }).onFailed([] { return false; });
    m_pendingSaves.emplace_back(std::move(acknowledgements), work);
    work.then(QtFuture::Launch::Sync, [this](bool saved) {
        if(!saved) {
            qCWarning(PL_HANDLER) << "Failed to save modified playlists";
        }
        QMetaObject::invokeMethod(m_self, [this] { applyFinishedSaves(); }, Qt::QueuedConnection);
    });
}

void PlaylistHandlerPrivate::applyFinishedSaves()
{
    while(!m_pendingSaves.empty() && m_pendingSaves.front().work.isFinished()) {
        const auto pending = std::move(m_pendingSaves.front());
        m_pendingSaves.pop_front();
        if(!pending.work.result()) {
            continue;
        }

        for(const auto& saved : pending.acknowledgements) {
            auto* playlist = m_self->playlistById(saved.id);
            if(!playlist || playlist->dbId() != saved.info.dbId) {
                continue;
            }
            if(saved.metadataModified && playlistInfo(*playlist) == saved.info) {
                playlist->setModified(false);
            }
            if(saved.tracksModified && playlist->contentRevision() == saved.revision) {
                playlist->setTracksModified(false);
            }
        }
    }
}

void PlaylistHandlerPrivate::finishPendingSaves()
{
    while(!m_pendingSaves.empty()) {
        m_pendingSaves.back().work.waitForFinished();
        applyFinishedSaves();
    }
}

int PlaylistHandlerPrivate::insertPlaylist(const PlaylistInfo& info)
{
    if(!m_databaseReady) {
        return -1;
    }
    return databaseTask([info](PlaylistDatabase& database) {
               return database.insertPlaylist(info.name, info.index, info.isAutoPlaylist, info.query, info.sortQuery,
                                              info.forceSorted, info.extraProperties);
           })
        .onFailed([] {
            qCWarning(PL_HANDLER) << "Failed to create playlist";
            return -1;
        })
        .result();
}

bool PlaylistHandlerPrivate::renamePlaylist(int id, const QString& name)
{
    return m_databaseReady
        && databaseTask([id, name](PlaylistDatabase& database) { return database.renamePlaylist(id, name); })
               .onFailed([] {
                   qCWarning(PL_HANDLER) << "Failed to rename playlist";
                   return false;
               })
               .result();
}

bool PlaylistHandlerPrivate::removePlaylist(int id)
{
    return m_databaseReady
        && databaseTask([id](PlaylistDatabase& database) { return database.removePlaylist(id); })
               .onFailed([] {
                   qCWarning(PL_HANDLER) << "Failed to remove playlist";
                   return false;
               })
               .result();
}

PlaylistTrackList PlaylistHandlerPrivate::ensureDatabaseTracks(Playlist* playlist, PlaylistTrackList tracks)
{
    if(!playlist || playlist->isTemporary() || !m_databaseReady || std::ranges::all_of(tracks, [](const auto& track) {
           return !track.track.isValid() || track.track.id() >= 0;
       })) {
        return tracks;
    }

    return databaseTask([tracks](PlaylistDatabase& database) {
               DbTransaction transaction{database.db()};
               if(!transaction) {
                   return tracks;
               }
               auto persistent = tracks;
               for(auto& track : persistent) {
                   track.track = database.ensureTrack(track.track);
                   if(track.track.isValid() && !track.track.isInDatabase()) {
                       return tracks;
                   }
               }
               return transaction.commit() ? persistent : tracks;
           })
        .onFailed([tracks] {
            qCWarning(PL_HANDLER) << "Failed to persist playlist tracks";
            return tracks;
        })
        .result();
}

void PlaylistHandlerPrivate::replaceWithNewEntries(Playlist* playlist, const TrackList& tracks)
{
    if(tracks.empty()) {
        replacePlaylistTracks(playlist, {});
        return;
    }

    m_initialTracks.erase(playlist->dbId());

    const auto entries = ensureDatabaseTracks(playlist, PlaylistTrack::fromTracks(tracks, playlist->id()));

    PlaylistChangeset changeSet;
    changeSet.replacesAllEntries = playlist->trackCount() > 0;
    changeSet.requiresReset      = true;

    playlist->applyTrackChanges(entries, changeSet);
    Q_EMIT m_self->tracksPatched(playlist, changeSet, PlaylistTrackChangeSource::External);
}

void PlaylistHandlerPrivate::replacePlaylistTracks(Playlist* playlist, const PlaylistTrackList& tracks,
                                                   PlaylistTrackChangeSource source,
                                                   const TrackEntryIdSet& updatedTrackEntries)
{
    if(!playlist) {
        return;
    }

    const bool supersededRestore = m_initialTracks.erase(playlist->dbId()) > 0;

    const PlaylistTrackList oldTracks = playlist->playlistTracks();
    const PlaylistTrackList newTracks = PlaylistTrack::updateIndexes(ensureDatabaseTracks(playlist, tracks));
    if(playlistTracksSameData(oldTracks, newTracks)) {
        if(supersededRestore) {
            playlist->setTracksModified(true);
            Q_EMIT m_self->tracksChanged(playlist, {}, source);
        }
        return;
    }

    const auto changeSet = buildPlaylistChangeset(oldTracks, newTracks, updatedTrackEntries);
    if(changeSet) {
        playlist->applyTrackChanges(newTracks, *changeSet);
    }
    else {
        playlist->replaceTracks(newTracks);
    }

    if(changeSet && !changeSet->isEmpty()) {
        Q_EMIT m_self->tracksPatched(playlist, *changeSet, source);
    }
    else {
        Q_EMIT m_self->tracksChanged(playlist, {}, source);
    }
}

void PlaylistHandlerPrivate::applyRemoteTracks(const QString& uuid, const LibraryPlaylist& remote,
                                               const TrackList& tracks, bool complete)
{
    auto* playlist   = RemotePlaylist::find(*m_self, uuid, remote.id);
    const bool isNew = !playlist;
    if(isNew) {
        playlist = addNewPlaylist(findUniqueName(remote.name));
        if(!playlist) {
            return;
        }
        playlist->setExtraProperty(RemotePlaylist::connectionKey(), uuid);
        playlist->setExtraProperty(RemotePlaylist::remoteIdKey(), remote.id);
        playlist->setExtraProperty(RemotePlaylist::remoteNameKey(), remote.name);
    }
    else if(!complete && playlist->hasExtraProperty(RemotePlaylist::changedKey())) {
        // Keep the last complete snapshot until all tracks can be resolved
        return;
    }

    playlist->setExtraProperty(RemotePlaylist::changedKey(), complete ? remote.changed : QString{});
    replacePlaylistTracks(playlist, rebuildPlaylistTracks(playlist, tracks), PlaylistTrackChangeSource::External);

    if(isNew) {
        Q_EMIT m_self->playlistAdded(playlist);
    }
    else {
        Q_EMIT m_self->playlistUpdated(playlist);
    }
}

void PlaylistHandlerPrivate::renameRemotePlaylist(const UId& id, const QString& name)
{
    if(auto* playlist = m_self->playlistById(id); playlist && playlist->isRemote()) {
        m_self->renamePlaylist(id, name);
        playlist->setExtraProperty(RemotePlaylist::remoteNameKey(), name);
        Q_EMIT m_self->playlistUpdated(playlist);
    }
}

void PlaylistHandlerPrivate::detachRemotePlaylist(const UId& id, bool remove)
{
    auto* playlist = m_self->playlistById(id);
    if(!playlist || !playlist->isRemote()) {
        return;
    }

    playlist->removeExtraProperty(RemotePlaylist::connectionKey());
    playlist->removeExtraProperty(RemotePlaylist::remoteIdKey());
    playlist->removeExtraProperty(RemotePlaylist::remoteNameKey());
    playlist->removeExtraProperty(RemotePlaylist::changedKey());

    if(remove) {
        m_self->removePlaylist(id);
    }
    else {
        Q_EMIT m_self->playlistUpdated(playlist);
    }
}

void PlaylistHandlerPrivate::cancelPendingRemovedPlaylist(const QString& name, Playlist* expected)
{
    if(name.isEmpty()) {
        return;
    }

    const auto pendingIt = m_pendingRemovedPlaylists.find(removedPlaylistKey(name));
    if(pendingIt != m_pendingRemovedPlaylists.cend() && (!expected || pendingIt->second.get() == expected)) {
        m_pendingRemovedPlaylists.erase(pendingIt);
    }
}

void PlaylistHandlerPrivate::trackPendingRemovedPlaylist(const std::shared_ptr<Playlist>& playlist)
{
    if(playlist && !playlist->isTemporary()) {
        m_pendingRemovedPlaylists[removedPlaylistKey(playlist->name())] = playlist;
    }
}

QString PlaylistHandlerPrivate::findUniqueName(const QString& name) const
{
    return Utils::findUniqueString(name, m_playlists, [](const auto& playlist) { return playlist->name(); });
}

int PlaylistHandlerPrivate::indexFromName(const PlaylistPtrList& list, const QString& name) const
{
    if(name.isEmpty()) {
        return -1;
    }

    const auto it = std::ranges::find_if(
        list, [name](const auto& playlist) { return playlist->name().compare(name, Qt::CaseInsensitive) == 0; });

    if(it == list.cend()) {
        return -1;
    }

    return static_cast<int>(std::ranges::distance(list.cbegin(), it));
}

int PlaylistHandlerPrivate::nextValidIndex() const
{
    if(m_playlists.empty()) {
        return 0;
    }

    auto indices = m_playlists | std::ranges::views::transform([](const auto& playlist) { return playlist->index(); });
    const auto maxIndex = std::ranges::max_element(indices);

    const int nextValidIndex = *maxIndex + 1;

    return nextValidIndex;
}

bool PlaylistHandlerPrivate::validId(const UId& id) const
{
    const auto it
        = std::ranges::find_if(std::as_const(m_playlists), [id](const auto& playlist) { return playlist->id() == id; });
    return it != m_playlists.cend();
}

bool PlaylistHandlerPrivate::validName(const QString& name) const
{
    const auto it = std::ranges::find_if(std::as_const(m_playlists),
                                         [name](const auto& playlist) { return playlist->name() == name; });
    return it != m_playlists.cend();
}

bool PlaylistHandlerPrivate::validIndex(int index) const
{
    return (index >= 0 && std::cmp_less(index, m_playlists.size()));
}

void PlaylistHandlerPrivate::restoreActivePlaylist()
{
    const auto lastId = PlaybackState::activePlaylistDbId();
    if(!lastId.has_value()) {
        return;
    }

    const auto playlist
        = std::ranges::find_if(std::as_const(m_playlists), [lastId](const auto& pl) { return pl->dbId() == *lastId; });
    if(playlist == m_playlists.cend()) {
        return;
    }

    m_activePlaylist = playlist->get();
    Q_EMIT m_self->activePlaylistChanged(m_activePlaylist);
}

Playlist* PlaylistHandlerPrivate::appendPlaylist(std::shared_ptr<Playlist> playlist)
{
    playlist->setMusicLibrary(m_library);
    return m_playlists.emplace_back(std::move(playlist)).get();
}

Playlist* PlaylistHandlerPrivate::addNewPlaylist(const QString& name, bool isTemporary)
{
    const auto existingIndex = indexFromName(m_playlists, name);
    if(existingIndex >= 0) {
        return m_playlists.at(existingIndex).get();
    }

    if(isTemporary) {
        const QString tempName = !name.isEmpty() ? name : findUniqueName(u"TempPlaylist"_s);
        return appendPlaylist(Playlist::create(tempName, m_settings));
    }

    const QString playlistName = !name.isEmpty() ? name : findUniqueName(u"Playlist"_s);
    cancelPendingRemovedPlaylist(playlistName);

    const int index = nextValidIndex();
    PlaylistInfo info;
    info.name  = playlistName;
    info.index = index;
    if(const int dbId = insertPlaylist(info); dbId >= 0) {
        return appendPlaylist(Playlist::create(dbId, playlistName, index, m_settings));
    }

    return nullptr;
}

Playlist* PlaylistHandlerPrivate::addNewAutoPlaylist(const QString& name, const QString& query,
                                                     const QString& sortQuery, bool forceSorted)
{
    const auto existingIndex = indexFromName(m_playlists, name);

    if(existingIndex >= 0) {
        return m_playlists.at(existingIndex).get();
    }

    const QString playlistName = !name.isEmpty() ? name : findUniqueName(u"Auto Playlist"_s);
    cancelPendingRemovedPlaylist(playlistName);

    const int index = nextValidIndex();

    PlaylistInfo info;
    info.name           = playlistName;
    info.index          = index;
    info.isAutoPlaylist = true;
    info.query          = query;
    info.sortQuery      = sortQuery;
    info.forceSorted    = forceSorted;

    if(const int dbId = insertPlaylist(info); dbId >= 0) {
        return appendPlaylist(
            Playlist::createAuto(dbId, playlistName, index, query, sortQuery, forceSorted, m_settings));
    }

    return nullptr;
}

PlaylistHandler::PlaylistHandler(DbConnectionPoolPtr dbPool, std::shared_ptr<AudioLoader> audioLoader,
                                 MusicLibrary* library, SettingsManager* settings, QObject* parent)
    : QObject{parent}
    , p{std::make_unique<PlaylistHandlerPrivate>(this, std::move(dbPool), std::move(audioLoader), library, settings)}
{
    p->reloadPlaylists();

    if(p->m_databaseReady && p->noConcretePlaylists()) {
        PlaylistHandler::createPlaylist(u"Default"_s, {});
    }

    QObject::connect(p->m_library, &MusicLibrary::tracksLoaded, this, [this] { p->populatePlaylists(); });
    QObject::connect(p->m_library, &MusicLibrary::tracksAdded, this, [this] { p->regenerateAutoPlaylists(); });
    QObject::connect(p->m_library, &MusicLibrary::tracksSorted, this, [this] { p->updateAutoPlaylists({}); });
    QObject::connect(p->m_library, &MusicLibrary::tracksMetadataChanged, this, [this](const TrackList& tracks) {
        p->handleTracksChanged(tracks);
        p->updateAutoPlaylists(tracks);
    });
    QObject::connect(p->m_library, &MusicLibrary::tracksUpdated, this, [this](const TrackList& tracks) {
        p->handleTracksUpdated(tracks);
        p->updateAutoPlaylists(tracks);
    });
    QObject::connect(p->m_library, &MusicLibrary::tracksReplaced, this,
                     [this](const TrackList& originals, const TrackList& replacements) {
                         p->handleTracksReplaced(originals, replacements);
                     });

    p->m_settings->subscribe<Settings::Core::ShuffleAlbumsGroupScript>(this, [this] { p->resetShuffleOrder(); });
    p->m_settings->subscribe<Settings::Core::ShuffleAlbumsSortScript>(this, [this] { p->resetShuffleOrder(); });
}

PlaylistHandler::~PlaylistHandler()
{
    p->m_stopping = true;
    p->m_autoPlaylistStop.request_stop();
    p->m_autoPlaylistFuture.waitForFinished();
    p->m_dbExecutor.shutdown();
    p->m_playlists.clear();
}

Playlist* PlaylistHandler::playlistById(const UId& id) const
{
    if(!id.isValid()) {
        return nullptr;
    }

    const auto playlist = std::ranges::find_if(p->m_playlists, [id](const auto& pl) { return pl->id() == id; });
    if(playlist != p->m_playlists.cend()) {
        return playlist->get();
    }

    return nullptr;
}

Playlist* PlaylistHandler::playlistByDbId(int id) const
{
    if(id < 0) {
        return nullptr;
    }

    const auto playlist = std::ranges::find_if(p->m_playlists, [id](const auto& pl) { return pl->dbId() == id; });
    if(playlist != p->m_playlists.cend()) {
        return playlist->get();
    }

    return nullptr;
}

Playlist* PlaylistHandler::playlistByIndex(int index) const
{
    if(index < 0) {
        return nullptr;
    }

    const auto playlist
        = std::ranges::find_if(p->m_playlists, [index](const auto& pl) { return pl->index() == index; });
    if(playlist != p->m_playlists.cend()) {
        return playlist->get();
    }

    return nullptr;
}

Playlist* PlaylistHandler::playlistByName(const QString& name) const
{
    const auto playlist = std::ranges::find_if(p->m_playlists, [name](const auto& pl) { return pl->name() == name; });
    if(playlist != p->m_playlists.cend()) {
        return playlist->get();
    }

    return nullptr;
}

PlaylistList PlaylistHandler::playlists() const
{
    PlaylistList playlists;

    for(const auto& playlist : p->m_playlists) {
        if(!playlist->isTemporary()) {
            playlists.emplace_back(playlist.get());
        }
    }

    return playlists;
}

PlaylistList PlaylistHandler::removedPlaylists() const
{
    PlaylistList playlists;

    for(const auto& playlist : p->m_removedPlaylists) {
        if(!playlist->isTemporary()) {
            playlists.emplace_back(playlist.get());
        }
    }

    return playlists;
}

PlaylistList PlaylistHandler::pendingRemovedPlaylists() const
{
    PlaylistList playlists;

    for(const auto& playlist : p->m_pendingRemovedPlaylists | std::views::values) {
        playlists.emplace_back(playlist.get());
    }

    return playlists;
}

Playlist* PlaylistHandler::createEmptyPlaylist()
{
    const QString name = p->findUniqueName(u"Playlist"_s);
    return createPlaylist(name);
}

Playlist* PlaylistHandler::createTempEmptyPlaylist()
{
    const QString name = p->findUniqueName(u"TempPlaylist"_s);
    return createTempPlaylist(name);
}

Playlist* PlaylistHandler::createPlaylist(const QString& name)
{
    const bool isNew = p->indexFromName(p->m_playlists, name) < 0;
    auto* playlist   = p->addNewPlaylist(name);

    if(playlist && isNew) {
        Q_EMIT playlistAdded(playlist);
    }

    return playlist;
}

Playlist* PlaylistHandler::createTempPlaylist(const QString& name)
{
    return p->addNewPlaylist(name, true);
}

Playlist* PlaylistHandler::createPlaylist(const QString& name, const TrackList& tracks)
{
    const bool isNew = p->indexFromName(p->m_playlists, name) < 0;
    auto* playlist   = p->addNewPlaylist(name);

    if(playlist) {
        if(!isNew && playlist->isLocked()) {
            return playlist;
        }
        p->replaceWithNewEntries(playlist, tracks);
        if(isNew) {
            Q_EMIT playlistAdded(playlist);
        }
    }

    return playlist;
}

Playlist* PlaylistHandler::createTempPlaylist(const QString& name, const TrackList& tracks)
{
    auto* playlist = p->addNewPlaylist(name, true);
    if(playlist) {
        p->replaceWithNewEntries(playlist, tracks);
    }

    return playlist;
}

Playlist* PlaylistHandler::createNewPlaylist(const QString& name)
{
    const QString newName = p->findUniqueName(name);
    auto* playlist        = p->addNewPlaylist(newName);

    if(playlist) {
        Q_EMIT playlistAdded(playlist);
    }

    return playlist;
}

Playlist* PlaylistHandler::createNewTempPlaylist(const QString& name)
{
    const QString newName = p->findUniqueName(name);
    return p->addNewPlaylist(newName, true);
}

Playlist* PlaylistHandler::createNewPlaylist(const QString& name, const TrackList& tracks)
{
    const QString newName = p->findUniqueName(name);
    auto* playlist        = p->addNewPlaylist(newName);

    if(playlist) {
        p->replaceWithNewEntries(playlist, tracks);
        Q_EMIT playlistAdded(playlist);
    }

    return playlist;
}

Playlist* PlaylistHandler::createNewTempPlaylist(const QString& name, const TrackList& tracks)
{
    const QString newName = p->findUniqueName(name);
    auto* playlist        = p->addNewPlaylist(newName, true);
    if(playlist) {
        p->replaceWithNewEntries(playlist, tracks);
    }

    return playlist;
}

Playlist* PlaylistHandler::createAutoPlaylist(const QString& name, const QString& query, const QString& sortQuery,
                                              bool forceSorted)
{
    const bool isNew = p->indexFromName(p->m_playlists, name) < 0;
    auto* playlist   = p->addNewAutoPlaylist(name, query, sortQuery, forceSorted);

    if(playlist) {
        const bool queryChanged       = playlist->query() != query;
        const bool sortQueryChanged   = playlist->sortQuery() != sortQuery;
        const bool forceSortedChanged = playlist->forceSorted() != forceSorted;
        if(isNew || queryChanged || sortQueryChanged || forceSortedChanged) {
            playlist->setQuery(query);
            playlist->setSortQuery(sortQuery);
            playlist->setForceSorted(forceSorted);

            const TrackList regeneratedTracks      = playlist->autoPlaylistTracks(p->m_library->libraryTracks());
            const PlaylistTrackList playlistTracks = rebuildPlaylistTracks(playlist, regeneratedTracks);

            if(!playlistTracksSameData(playlist->playlistTracks(), PlaylistTrack::updateIndexes(playlistTracks))) {
                p->replacePlaylistTracks(playlist, playlistTracks);
            }
            else if(!isNew) {
                Q_EMIT playlistUpdated(playlist);
            }
        }
        if(isNew) {
            Q_EMIT playlistAdded(playlist);
        }
    }

    return playlist;
}

Playlist* PlaylistHandler::createNewAutoPlaylist(const QString& name, const QString& query, const QString& sortQuery,
                                                 bool forceSorted)
{
    const QString newName = p->findUniqueName(name);
    auto* playlist        = p->addNewAutoPlaylist(newName, query, sortQuery, forceSorted);

    if(playlist) {
        const TrackList regeneratedTracks = playlist->autoPlaylistTracks(p->m_library->libraryTracks());
        p->replacePlaylistTracks(playlist, rebuildPlaylistTracks(playlist, regeneratedTracks));
        Q_EMIT playlistAdded(playlist);
    }

    return playlist;
}

void PlaylistHandler::appendToPlaylist(const UId& id, const TrackList& tracks)
{
    if(auto* playlist = playlistById(id)) {
        if(playlist->isAutoPlaylist() || playlist->isLocked()) {
            return;
        }
        auto playlistTracks       = playlist->playlistTracks();
        const auto appendedTracks = PlaylistTrack::fromTracks(tracks, id);
        playlistTracks.insert(playlistTracks.end(), appendedTracks.cbegin(), appendedTracks.cend());
        p->replacePlaylistTracks(playlist, playlistTracks);
    }
}

void PlaylistHandler::replacePlaylistTracks(const UId& id, const TrackList& tracks, PlaylistTrackChangeSource source)
{
    if(auto* playlist = playlistById(id)) {
        if(playlist->isLocked()) {
            return;
        }
        p->replacePlaylistTracks(playlist, rebuildPlaylistTracks(playlist, tracks), source);
    }
}

void PlaylistHandler::replacePlaylistTracks(const UId& id, const PlaylistTrackList& tracks,
                                            PlaylistTrackChangeSource source)
{
    if(auto* playlist = playlistById(id)) {
        if(playlist->isLocked()) {
            return;
        }
        p->replacePlaylistTracks(playlist, tracks, source);
    }
}

void PlaylistHandler::movePlaylistTracks(const UId& id, const UId& replaceId)
{
    if(const auto* playlist = playlistById(id)) {
        if(auto* replacePlaylist = playlistById(replaceId)) {
            if(replacePlaylist->isLocked()) {
                return;
            }
            createPlaylist(replacePlaylist->name(), playlist->tracks());
            replacePlaylist->changeCurrentIndex(playlist->currentTrackIndex());

            Q_EMIT playlistReferencesRemapRequested(id, replaceId);
            if(p->m_activePlaylist == playlist) {
                changeActivePlaylist(replacePlaylist);
            }
        }
    }
}

void PlaylistHandler::removePlaylistTracks(const UId& id, const std::vector<int>& indexes)
{
    if(auto* playlist = playlistById(id)) {
        if(playlist->isLocked()) {
            return;
        }
        auto playlistTracks = playlist->playlistTracks();
        std::set<int> indexesToRemove{indexes.cbegin(), indexes.cend()};
        for(const int index : indexesToRemove | std::views::reverse) {
            if(index >= 0 && std::cmp_less(index, playlistTracks.size())) {
                playlistTracks.erase(playlistTracks.begin() + index);
            }
        }
        p->replacePlaylistTracks(playlist, playlistTracks);
    }
}

void PlaylistHandler::clearPlaylistTracks(const UId& id)
{
    replacePlaylistTracks(id, TrackList{});
}

std::vector<int> PlaylistHandler::duplicateTrackIndexes(const UId& id) const
{
    const auto genHash = [](const Track& track) {
        QString title = track.title();
        if(title.isEmpty()) {
            title = track.directory() + track.filename();
        }

        return Utils::generateHash(track.artist(), track.album(), track.discNumber(), track.trackNumber(), title,
                                   QString::number(track.subsong()), QString::number(track.duration()));
    };

    if(const auto* playlist = playlistById(id)) {
        const TrackList tracks = playlist->tracks();
        if(tracks.empty()) {
            return {};
        }

        std::unordered_set<QString> seen;
        std::vector<int> duplicateIndexes;

        const auto count = static_cast<int>(tracks.size());
        for(int i{0}; i < count; ++i) {
            const QString& key = genHash(tracks.at(i));
            if(!seen.insert(key).second) {
                duplicateIndexes.push_back(i);
            }
        }

        return duplicateIndexes;
    }

    return {};
}

std::vector<int> PlaylistHandler::deadTrackIndexes(const UId& id) const
{
    if(const auto* playlist = playlistById(id)) {
        const TrackList tracks = playlist->tracks();
        if(tracks.empty()) {
            return {};
        }

        std::vector<int> deadIndexes;

        const auto count = static_cast<int>(tracks.size());
        for(int i{0}; i < count; ++i) {
            const Track& track = tracks.at(i);

            if(!track.isInArchive()) {
                if(!QFileInfo::exists(track.filepath())) {
                    deadIndexes.emplace_back(i);
                }
            }
            else {
                if(!QFileInfo::exists(track.archivePath())) {
                    deadIndexes.emplace_back(i);
                }
            }
        }

        return deadIndexes;
    }

    return {};
}

void PlaylistHandler::handleTracksDeleted(const TrackList& tracks)
{
    p->handleTracksDeleted(tracks);
    p->regenerateAutoPlaylists(tracks);
}

void PlaylistHandler::changePlaylistIndex(const UId& id, int index)
{
    auto* playlist = playlistById(id);
    if(!playlist || playlist->isTemporary() || index < 0 || index >= playlistCount() || index == playlist->index()) {
        return;
    }

    auto* target        = playlistByIndex(index);
    const auto sourceIt = std::ranges::find_if(
        p->m_playlists, [playlist](const auto& candidate) { return candidate.get() == playlist; });
    const auto targetIt
        = std::ranges::find_if(p->m_playlists, [target](const auto& candidate) { return candidate.get() == target; });
    if(sourceIt == p->m_playlists.end() || targetIt == p->m_playlists.end()) {
        return;
    }

    Utils::move(p->m_playlists, static_cast<size_t>(std::distance(p->m_playlists.begin(), sourceIt)),
                static_cast<size_t>(std::distance(p->m_playlists.begin(), targetIt)));
    p->updateIndices();
    Q_EMIT playlistIndexChanged(playlist);
}

void PlaylistHandler::changeActivePlaylist(const UId& id)
{
    const auto playlist
        = std::ranges::find_if(std::as_const(p->m_playlists), [id](const auto& pl) { return pl->id() == id; });
    if(playlist != p->m_playlists.cend()) {
        p->m_activePlaylist = playlist->get();
        Q_EMIT activePlaylistChanged(playlist->get());
    }
}

void PlaylistHandler::changeActivePlaylist(Playlist* playlist)
{
    p->m_activePlaylist = playlist;
    Q_EMIT activePlaylistChanged(playlist);
}

bool PlaylistHandler::sortPlaylistsByName(Qt::SortOrder order)
{
    struct NamedPlaylist
    {
        UId id;
        QString name;
        int originalIndex;
    };

    std::vector<NamedPlaylist> playlists;
    playlists.reserve(static_cast<size_t>(playlistCount()));

    for(int index{0}; index < playlistCount(); ++index) {
        if(const auto* playlist = playlistByIndex(index)) {
            playlists.push_back({.id = playlist->id(), .name = playlist->name(), .originalIndex = index});
        }
    }

    if(std::cmp_not_equal(playlists.size(), playlistCount())) {
        return false;
    }

    StringCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);

    std::ranges::sort(playlists, [&collator, order](const auto& left, const auto& right) {
        const int cmp = collator.compare(left.name, right.name);
        if(cmp == 0) {
            return left.originalIndex < right.originalIndex;
        }
        return order == Qt::AscendingOrder ? cmp < 0 : cmp > 0;
    });

    for(int index{0}; std::cmp_less(index, playlists.size()); ++index) {
        changePlaylistIndex(playlists.at(index).id, index);
    }

    for(int index{0}; std::cmp_less(index, playlists.size()); ++index) {
        const auto* playlist = playlistByIndex(index);
        if(!playlist || playlist->id() != playlists.at(index).id) {
            return false;
        }
    }

    return true;
}

PlaylistTrack PlaylistHandler::currentTrack() const
{
    return p->currentTrack();
}

PlaylistTrack PlaylistHandler::peekRelativeTrack(Playlist::PlayModes mode, int delta) const
{
    return p->nextTrack(delta, mode);
}

PlaylistTrack PlaylistHandler::advanceRelativeTrack(Playlist::PlayModes mode, int delta)
{
    return p->nextTrackChange(delta, mode);
}

void PlaylistHandler::renamePlaylist(const UId& id, const QString& name)
{
    if(playlistCount() < 1) {
        return;
    }

    auto* playlist = playlistById(id);
    if(!playlist) {
        qCDebug(PL_HANDLER) << "Playlist could not be renamed to" << name;
        return;
    }

    const QString newName = p->findUniqueName(name.isEmpty() ? u"Playlist"_s : name);

    if(!playlist->isTemporary() && !p->renamePlaylist(playlist->dbId(), newName)) {
        qCDebug(PL_HANDLER) << "Playlist could not be renamed to" << name;
        return;
    }

    playlist->setName(newName);
    p->cancelPendingRemovedPlaylist(newName);

    Q_EMIT playlistRenamed(playlist);
}

void PlaylistHandler::setPlaylistLocked(const UId& id, bool locked)
{
    auto* playlist = playlistById(id);
    if(!playlist || playlist->isAutoPlaylist() || playlist->isRemote() || playlist->isLocked() == locked) {
        return;
    }

    playlist->setLocked(locked);
    Q_EMIT playlistUpdated(playlist);
}

void PlaylistHandler::connectPlaylistSync(LibraryPlaylistSync* sync)
{
    p->m_sync = sync;

    QObject::connect(sync, &LibraryPlaylistSync::tracksReady, this,
                     [this](const QString& uuid, const LibraryPlaylist& remote, const TrackList& tracks,
                            bool complete) { p->applyRemoteTracks(uuid, remote, tracks, complete); });
    QObject::connect(sync, &LibraryPlaylistSync::renameRequested, this,
                     [this](const UId& id, const QString& name) { p->renameRemotePlaylist(id, name); });
    QObject::connect(sync, &LibraryPlaylistSync::detachRequested, this,
                     [this](const UId& id, bool remove) { p->detachRemotePlaylist(id, remove); });
}

void PlaylistHandler::refreshRemotePlaylist(const UId& id)
{
    if(const auto* playlist = playlistById(id); p->m_sync && playlist && playlist->isRemote()) {
        p->m_sync->refresh(*playlist);
    }
}

void PlaylistHandler::stopPlaylistSync(const UId& id)
{
    if(const auto* playlist = playlistById(id); p->m_sync && playlist && playlist->isRemote()) {
        p->m_sync->stop(*playlist, false);
    }
}

void PlaylistHandler::removePlaylist(const UId& id)
{
    auto* playlist = playlistById(id);
    if(!playlist) {
        return;
    }

    if(playlist->name() == "Default"_L1 && playlist->trackCount() == 0 && playlistCount() == 1
       && !playlist->isTemporary()) {
        return;
    }

    if(playlist->isRemote()) {
        if(p->m_sync) {
            p->m_sync->stop(*playlist, true);
        }
        return;
    }

    const auto createDefaultIfEmpty = [this] {
        if(p->noConcretePlaylists()) {
            createPlaylist(u"Default"_s, {});
        }
    };

    if(!playlist->isTemporary() && !p->removePlaylist(playlist->dbId())) {
        createDefaultIfEmpty();
        return;
    }

    if(playlist == p->m_activePlaylist) {
        p->m_activePlaylist = nullptr;
        Q_EMIT activePlaylistChanged(nullptr);
        Q_EMIT activePlaylistDeleted();
    }

    const int index      = p->indexFromName(p->m_playlists, playlist->name());
    auto removedPlaylist = std::move(p->m_playlists.at(index));
    p->m_playlists.erase(p->m_playlists.begin() + index);
    p->m_removedPlaylists.emplace_back(std::move(removedPlaylist));
    p->trackPendingRemovedPlaylist(p->m_removedPlaylists.back());

    p->updateIndices();

    Q_EMIT playlistRemoved(playlist);

    createDefaultIfEmpty();
}

Playlist* PlaylistHandler::restorePlaylist(const UId& id)
{
    if(!id.isValid()) {
        return nullptr;
    }

    const auto playlistIt = std::ranges::find_if(p->m_removedPlaylists, [&id](const auto& playlist) {
        return playlist && !playlist->isTemporary() && playlist->id() == id;
    });
    if(playlistIt == p->m_removedPlaylists.cend()) {
        return nullptr;
    }

    auto* playlist = playlistIt->get();

    const QString oldName = playlist->name();
    const QString newName = p->findUniqueName(oldName.isEmpty() ? u"Playlist"_s : oldName);
    const int index       = p->nextValidIndex();

    auto info      = playlistInfo(*playlist);
    info.name      = newName;
    info.index     = index;
    const int dbId = p->insertPlaylist(info);
    if(dbId < 0) {
        return nullptr;
    }

    auto restoredPlaylist = std::move(*playlistIt);
    p->m_removedPlaylists.erase(playlistIt);

    playlist = restoredPlaylist.get();
    playlist->setName(newName);
    playlist->setDbId(dbId);
    playlist->setIndex(index);
    playlist->setTracksModified(true);

    p->cancelPendingRemovedPlaylist(oldName, playlist);
    p->m_playlists.emplace_back(std::move(restoredPlaylist));
    if(playlist->isAutoPlaylist()) {
        p->regenerateAutoPlaylists();
    }
    p->queuePlaylistSaves({playlist});
    p->finishPendingSaves();

    Q_EMIT playlistAdded(playlist);

    return playlist;
}

void PlaylistHandler::purgeRemovedPlaylists(const std::vector<UId>& ids)
{
    if(ids.empty()) {
        return;
    }

    std::erase_if(p->m_removedPlaylists, [&ids](const auto& playlist) {
        return playlist && std::ranges::find(ids, playlist->id()) != ids.cend();
    });
}

void PlaylistHandler::ensurePlaylistItemVisible(const UId& id, int index)
{
    auto* playlist = playlistById(id);
    if(playlist && index >= 0 && index < playlist->trackCount()) {
        Q_EMIT playlistItemEnsureVisible(playlist, index);
    }
}

Playlist* PlaylistHandler::activePlaylist() const
{
    return p->m_activePlaylist;
}

int PlaylistHandler::playlistCount() const
{
    return static_cast<int>(
        std::ranges::count_if(p->m_playlists, [](const auto& playlist) { return !playlist->isTemporary(); }));
}

void PlaylistHandler::prepareUpcomingTrack()
{
    p->prepareUpcomingTrack();
}

void PlaylistHandler::savePlaylists()
{
    savePlaylistsAsync();
    p->finishPendingSaves();
}

void PlaylistHandler::savePlaylistsAsync()
{
    p->updateIndices();
    p->savePlaylists();
}

void PlaylistHandler::savePlaylist(const UId& id)
{
    if(auto* playlistToSave = playlistById(id); playlistToSave && !playlistToSave->isTemporary()) {
        p->updateIndices();
        p->queuePlaylistSaves({playlistToSave});
        p->finishPendingSaves();
    }
}

void PlaylistHandler::finishPendingUpdates()
{
    const bool pending = p->m_autoPlaylistPending || p->m_autoPlaylistRunning;
    p->m_stopping      = true;
    p->m_autoPlaylistStop.request_stop();
    p->m_autoPlaylistFuture.waitForFinished();
    if(pending) {
        p->regenerateAutoPlaylists();
    }
    p->finishPendingSaves();
}
} // namespace Fooyin

#include "core/playlist/moc_playlisthandler.cpp"
