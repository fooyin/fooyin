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

#include "database/playbackstatisticsdatabase.h"

#include <core/library/libraryinfo.h>
#include <core/library/musiclibrary.h>
#include <core/library/pendingtrackcoverprovider.h>
#include <core/track.h>
#include <utils/database/dbconnectionpool.h>

#include <QObject>

namespace Fooyin {
class AudioLoader;
class LibraryThreadHandlerPrivate;
class MusicLibrary;
class PlaylistLoader;
class RemoteIoService;
class TrackMetadataStore;
struct ScanProgress;
struct ScanResult;
struct ScanRequest;
class SettingsManager;
struct TrackCoverData;
struct WriteRequest;

class LibraryThreadHandler : public QObject,
                             public PendingTrackCoverProvider
{
    Q_OBJECT

public:
    explicit LibraryThreadHandler(DbConnectionPoolPtr dbPool, MusicLibrary* library,
                                  std::shared_ptr<PlaylistLoader> playlistLoader,
                                  std::shared_ptr<TrackMetadataStore> metadataStore,
                                  std::shared_ptr<AudioLoader> audioLoader, std::shared_ptr<RemoteIoService> remoteIo,
                                  SettingsManager* settings, QObject* parent = nullptr);
    ~LibraryThreadHandler() override;

    void getAllTracks();

    void setupWatchers(const LibraryInfoMap& libraries, bool monitorDirectories, bool monitorTrackFiles);
    [[nodiscard]] bool hasPendingLibraryScan(int libraryId) const;

    ScanRequest refreshLibrary(const LibraryInfo& library);
    ScanRequest refreshDirectory(const LibraryInfo& library, const QString& directory);
    ScanRequest scanLibrary(const LibraryInfo& library);
    void cancelScan(int id);
    ScanRequest scanTracks(const TrackList& tracks, bool onlyModified);
    ScanRequest scanFiles(const QList<QUrl>& files);
    ScanRequest loadPlaylist(const QList<QUrl>& files);
    void acknowledgeScanResultApplied(int id);
    void acknowledgeTracksScanned(int id);

    void saveUpdatedTracks(const TrackList& tracks);
    WriteRequest writeUpdatedTracks(const TrackList& tracks);
    WriteRequest writeTrackCovers(const TrackCoverData& tracks);
    [[nodiscard]] std::optional<PendingTrackCover> pendingTrackCover(const Track& track,
                                                                     Track::Cover type) const override;

    using StatisticsUpdate = PlaybackStatisticsDatabase::MaintenanceResult;
    QFuture<StatisticsUpdate> manageStatistics(const PlaybackStatisticsRequest& request,
                                               std::shared_ptr<QPromise<PlaybackStatisticsResult>> progress = {});
    void finishStatisticsOperation(const StatisticsUpdate& update);

    void setActivePlaybackTrack(const Track& track);
    void flushPendingWrites();
    void saveUpdatedTrackStats(const TrackList& tracks, Track::Stats stats);
    void checkTrackAvailability(const TrackList& tracks);

    WriteRequest removeUnavailbleTracks(const TrackList& tracks);
    WriteRequest deleteTracks(const TrackList& tracks);
    void cleanupTracks();
    void libraryRemoved(int id);

Q_SIGNALS:
    void progressChanged(const Fooyin::ScanProgress& progress);
    void scannedTracks(int id, const Fooyin::TrackList& tracks);
    void playlistLoaded(int id, const Fooyin::TrackList& tracks);
    void scanFinished(int id, Fooyin::ScanRequest::Type type, bool cancelled);
    void scanFailed(int id, Fooyin::ScanRequest::Type type, const QString& error);
    void statusChanged(const Fooyin::LibraryInfo& library);
    void scanUpdate(int id, Fooyin::ScanRequest::Type type, const Fooyin::ScanResult& result);
    void tracksUpdated(const Fooyin::TrackList& tracks);
    void tracksFilePropertiesUpdated(const Fooyin::TrackList& tracks);
    void tracksAvailabilityUpdated(const Fooyin::TrackList& tracks);
    void tracksStatsUpdated(const Fooyin::TrackList& tracks, Fooyin::Track::Stats stats);
    void tracksRemoved(const Fooyin::TrackList& tracks);

    void gotTracks(Fooyin::TrackList result);

protected:
    void timerEvent(QTimerEvent* event) override;

private:
    std::unique_ptr<LibraryThreadHandlerPrivate> p;
};
} // namespace Fooyin
