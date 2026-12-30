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

#include "database/playbackstatisticsdatabase.h"
#include "pendingtrackwrites.h"

#include <core/library/musiclibrary.h>

#include <QBasicTimer>
#include <QThread>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <unordered_map>

namespace Fooyin {
struct LibrarySourceItem;
class AudioLoader;
class LibrarySourceRegistry;
class TrackDatabaseManager;
class SettingsManager;

class LibraryWriteCoordinator : public QObject
{
    Q_OBJECT

public:
    LibraryWriteCoordinator(MusicLibrary* library, std::unique_ptr<TrackDatabaseManager> database,
                            std::shared_ptr<LibrarySourceRegistry> registry, std::shared_ptr<AudioLoader> loader,
                            SettingsManager* settings);
    ~LibraryWriteCoordinator() override;

    [[nodiscard]] bool isIdle() const;

    void getAllTracks();
    void saveUpdatedTracks(const TrackList& tracks);

    WriteRequest writeUpdatedTracks(std::vector<MetadataWrite> writes);
    WriteRequest writeTrackCovers(const TrackCoverData& tracks);

    [[nodiscard]] PendingTrackCoverProvider* pendingTrackCoverProvider();

    void editTrackStats(const TrackList& tracks, Track::Stats stats);
    void applySourceStatsChanges(const TrackList& tracks, Track::Stats stats);

    [[nodiscard]] Track::Stats configuredFileTagStats() const;
    using StatisticsUpdate = PlaybackStatisticsDatabase::MaintenanceResult;
    QFuture<StatisticsUpdate> manageStatistics(const PlaybackStatisticsRequest& request,
                                               std::shared_ptr<QPromise<PlaybackStatisticsResult>> progress = {});
    void finishStatisticsOperation(const StatisticsUpdate& update);

    void setActivePlaybackTrack(const Track& track);
    void flushPendingWrites();
    void saveUpdatedTrackStats(const TrackList& tracks, Track::Stats stats);
    void checkTrackAvailability(const TrackList& tracks);

    WriteRequest removeUnavailableTracks(const TrackList& tracks);
    WriteRequest deleteTracks(const TrackList& tracks);

    void finishDatabaseWork();

Q_SIGNALS:
    void writesFinished();
    void tracksUpdated(const Fooyin::TrackList& tracks);
    void tracksFilePropertiesUpdated(const Fooyin::TrackList& tracks);
    void tracksAvailabilityUpdated(const Fooyin::TrackList& tracks);
    void tracksStatsUpdated(const Fooyin::TrackList& tracks, Fooyin::Track::Stats stats);
    void tracksRemoved(const Fooyin::TrackList& tracks);
    void gotTracks(Fooyin::TrackList result);

protected:
    void timerEvent(QTimerEvent* event) override;

private:
    struct PendingTrackStatsUpdate
    {
        Track track;
        Track::Stats stats;
    };

    struct SourceEdit
    {
        Track confirmed;
        std::stop_token cancellation;
        uint64_t revision{0};
        uint64_t confirmedRevision{0};
    };

    struct WriteOperation
    {
        std::stop_source stopSource;
        std::shared_ptr<QPromise<WriteResult>> promise;
        int accepted{0};
        int rejected{0};
    };

    struct WriteOperationToken
    {
        int id{-1};
        std::stop_token stopToken;
        WriteRequest request;
    };

    WriteOperationToken addWriteOperation(int accepted = 0, int rejected = 0);
    void finishWriteOperation(int operationId, int succeeded, int failed, bool cancelled);
    void cancelWriteOperations();

    void queueTrackStats(const Track& track, Track::Stats stats);
    void sendSourceEdit(const LibrarySourceItem& item, const Track& track, Track::Stat field);
    void postDatabaseTask(std::function<void()> task);
    [[nodiscard]] Track applyTrackStatsUpdate(const PendingTrackStatsUpdate& pendingUpdate) const;
    bool flushTrackStatsUpdates();
    void requestActiveWrite();
    void fileWriteGranted();
    void fileWriteReleased();
    void flushWritableSources(const QString& grantedSource = {});

    MusicLibrary* m_library;
    SettingsManager* m_settings;
    const std::shared_ptr<LibrarySourceRegistry> m_sourceRegistry;
    const std::shared_ptr<AudioLoader> m_audioLoader;

    QThread m_databaseThread;
    std::unique_ptr<TrackDatabaseManager> m_trackDatabaseManager;
    PendingTrackWrites m_pending;
    QString m_requestedSource;
    bool m_requestAgain{false};
    QBasicTimer m_statsTimer;
    bool m_statsMaintenance{false};
    std::optional<Track::Stats> m_statsFileTagStats;
    std::vector<std::function<void()>> m_deferredDatabaseTasks;
    std::unordered_map<QString, PendingTrackStatsUpdate> m_pendingTrackStats;
    std::map<std::pair<QString, Track::Stat>, SourceEdit> m_sourceEdits;
    uint64_t m_nextSourceEdit{0};
    uint64_t m_flushedSourceEdit{0};
    int m_nextWriteOperationId{0};
    std::unordered_map<int, WriteOperation> m_writeOperations;
};
} // namespace Fooyin
