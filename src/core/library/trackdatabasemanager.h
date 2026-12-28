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

#include "database/trackdatabase.h"

#include <core/engine/audioinput.h>
#include <core/library/musiclibrary.h>
#include <core/library/playbackstatistics.h>
#include <core/trackmetadatastore.h>
#include <utils/database/dbconnectionhandler.h>
#include <utils/worker.h>

#include <map>
#include <memory>
#include <stop_token>
#include <vector>

namespace Fooyin {
class Database;
class AudioLoader;
class SettingsManager;
struct TrackCoverData;

class TrackDatabaseManager : public Worker
{
    Q_OBJECT

public:
    struct TrackStatsBatch
    {
        TrackList tracks;
        Track::Stats stats;
        bool writeToFiles{false};
        std::optional<Track::Stats> fileTagStats{};
        bool statisticsCommitted{false};
    };

    explicit TrackDatabaseManager(DbConnectionPoolPtr dbPool, std::shared_ptr<AudioLoader> audioLoader,
                                  SettingsManager* settings, std::shared_ptr<TrackMetadataStore> metadataStore = {},
                                  QObject* parent = nullptr);

    void initialiseThread() override;

    void updateTrackStats(const std::vector<TrackStatsBatch>& batches, std::stop_token workerToken);
    PlaybackStatisticsDatabase::MaintenanceResult
    manageStatistics(const PlaybackStatisticsRequest& request, const QString& activeSourceKey,
                     std::stop_token workerToken, QPromise<PlaybackStatisticsResult>* progress = nullptr);

Q_SIGNALS:
    void gotTracks(const Fooyin::TrackList& tracks);
    void updatedTracks(const Fooyin::TrackList& tracks);
    void updatedTracksFileProperties(const Fooyin::TrackList& tracks);
    void availabilityChecked(const Fooyin::TrackList& tracks);
    void sourceStatsSaveFailed();
    void updatedTracksStats(const Fooyin::TrackList& tracks, Fooyin::Track::Stats stats);
    void removedTracks(const Fooyin::TrackList& tracks);
    void trackWriteCompleted(int operationId, const Fooyin::TrackList& tracks, int failed, bool cancelled);
    void trackCoverWriteCompleted(int operationId, const Fooyin::TrackList& tracks, int failed, bool cancelled);
    void tracksDeleted(int operationId, const Fooyin::TrackList& tracks, int failed, bool cancelled);
    void unavailableTracksRemoved(int operationId, const Fooyin::TrackList& tracks, int failed, bool cancelled);

public Q_SLOTS:
    void getAllTracks(std::stop_token workerToken);
    void checkTrackAvailability(const Fooyin::TrackList& tracks, std::stop_token workerToken);
    void updateTracks(const Fooyin::TrackList& tracks, bool write, std::stop_token workerToken);
    void updateTrackStats(const Fooyin::TrackList& tracks, Fooyin::Track::Stats updatedStats, bool writeToFiles,
                          std::stop_token workerToken);
    void writeCovers(const Fooyin::TrackCoverData& tracks, std::stop_token workerToken);
    void deleteTracks(const Fooyin::TrackList& tracks, std::stop_token workerToken);
    void removeUnavailbleTracks(const Fooyin::TrackList& tracks, std::stop_token workerToken);
    void cleanupTracks(std::stop_token workerToken);

    void updateTracks(const std::vector<MetadataWrite>& writes, bool write, int operationId, std::stop_token stopToken,
                      std::stop_token workerToken, std::optional<Track::Stats> fileTagStats = {},
                      bool statisticsCommitted                                      = false,
                      const std::map<int, MetadataOverrides::LocalEdit>& localEdits = {});
    void writeCovers(const Fooyin::TrackCoverData& tracks, int operationId, std::stop_token stopToken,
                     std::stop_token workerToken);
    void deleteTracks(const Fooyin::TrackList& tracks, int operationId, std::stop_token stopToken,
                      std::stop_token workerToken);
    void removeUnavailbleTracks(const Fooyin::TrackList& tracks, int operationId, std::stop_token stopToken,
                                std::stop_token workerToken);

private:
    struct TrackStatsWriteResult
    {
        TrackList tracks;
        int failedTagWrites{0};
        bool sourceSaveFailed{false};
    };
    TrackStatsWriteResult writeTrackStats(const TrackStatsBatch& batch);

    DbConnectionPoolPtr m_dbPool;
    std::shared_ptr<AudioLoader> m_audioLoader;
    SettingsManager* m_settings;
    std::shared_ptr<TrackMetadataStore> m_metadataStore;

    std::unique_ptr<DbConnectionHandler> m_dbHandler;
    TrackDatabase m_trackDatabase;
};
} // namespace Fooyin
