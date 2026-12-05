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

#include "libraryexclusions.h"
#include "libraryscanutils.h"

#include <core/library/libraryinfo.h>
#include <core/track.h>

#include <functional>
#include <memory>
#include <stop_token>
#include <unordered_map>

class QFileInfo;
class QObject;
class QUrl;

namespace Fooyin {
class AudioLoader;
class LibraryScanState;
class LibraryScanWriter;
class PlaylistLoader;
class RemoteDownloadHandle;
class RemoteIoService;
class TrackDatabase;
class TrackMetadataStore;

class FYCORE_EXPORT LibraryTrackResolver
{
public:
    using FlushWritesHandler = std::function<void()>;

    LibraryTrackResolver(LibraryInfo currentLibrary, PlaylistLoader* playlistLoader, AudioLoader* audioLoader,
                         bool playlistSkipMissing, std::shared_ptr<RemoteIoService> remoteIo,
                         std::shared_ptr<TrackMetadataStore> metadataStore, TrackDatabase* trackDatabase,
                         LibraryScanState* state, LibraryScanWriter* writer, TrackReloadOptions reloadOptions,
                         FlushWritesHandler flushWrites);
    LibraryTrackResolver(LibraryInfo currentLibrary, PlaylistLoader* playlistLoader, AudioLoader* audioLoader,
                         bool playlistSkipMissing, std::shared_ptr<TrackMetadataStore> metadataStore,
                         TrackDatabase* trackDatabase, LibraryScanState* state, LibraryScanWriter* writer,
                         TrackReloadOptions reloadOptions, FlushWritesHandler flushWrites);

    void setReadCancellationToken(std::stop_token token);
    void setExclusions(LibraryExclusions exclusions);

    static TrackList readTrackFile(AudioLoader* audioLoader, const std::shared_ptr<TrackMetadataStore>& metadataStore,
                                   const QString& filepath, std::stop_token token);
    [[nodiscard]] TrackList readTracks(const QString& filepath);
    Track readUrlTrack(const Track& track);
    [[nodiscard]] TrackList readPlaylist(const QString& filepath);
    [[nodiscard]] TrackList readPlaylist(const QUrl& url);
    [[nodiscard]] TrackList readPlaylistTracks(const QString& path);
    [[nodiscard]] TrackList readPlaylistTracks(const QUrl& url);
    [[nodiscard]] std::shared_ptr<RemoteDownloadHandle>
    readPlaylistAsync(const QUrl& url, QObject* context,
                      std::function<void(bool completed, TrackList tracks)> callback);
    TrackList refreshExternalTracks(const TrackList& tracks);
    [[nodiscard]] size_t countPlaylistTracks(const QString& path) const;
    [[nodiscard]] size_t countPlaylistTracks(const QUrl& url) const;
    [[nodiscard]] TrackList readEmbeddedPlaylistTracks(const Track& track);

    void readCue(const QString& cue, bool onlyModified);
    void readCue(const QFileInfo& info, bool onlyModified);
    void readFile(const QString& file, bool onlyModified);
    void readFile(const QFileInfo& info, bool onlyModified);
    void readFile(const QFileInfo& info, const TrackList& tracks);

private:
    void readFile(const QFileInfo& info, bool onlyModified, const TrackList* loadedTracks);
    [[nodiscard]] TrackList readArchiveTracks(const QString& filepath);
    [[nodiscard]] bool canReuseCueTracks(const TrackList& existingTracks, const TrackList& parsedTracks,
                                         uint64_t cueModified) const;

    void setTrackProps(Track& track);
    void setTrackProps(Track& track, const QString& file);

    void updateExistingTrack(Track& track, const QString& file);
    void readNewTrack(const QString& file, const TrackList* loadedTracks);

    LibraryInfo m_currentLibrary;
    PlaylistLoader* m_playlistLoader;
    AudioLoader* m_audioLoader;
    std::shared_ptr<RemoteIoService> m_remoteIo;
    std::shared_ptr<TrackMetadataStore> m_metadataStore;
    TrackDatabase* m_trackDatabase;
    LibraryScanState* m_state;
    LibraryScanWriter* m_writer;
    TrackReloadOptions m_reloadOptions;
    LibraryExclusions m_exclusions;

    FlushWritesHandler m_flushWrites;
    std::stop_token m_readCancellationToken;
    std::unordered_map<QString, Track> m_remoteTracks;

    bool m_playlistSkipMissing;
};
} // namespace Fooyin
