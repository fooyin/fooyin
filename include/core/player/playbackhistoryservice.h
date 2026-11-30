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

#include <core/library/librarystatistics.h>
#include <core/player/playbackhistorydefs.h>
#include <utils/database/dbconnectionpool.h>

#include <QFuture>
#include <QObject>

#include <memory>
#include <optional>

namespace Fooyin {
class PlaybackHistoryServicePrivate;
class PlayerController;

class FYCORE_EXPORT PlaybackHistoryService : public QObject
{
    Q_OBJECT

public:
    PlaybackHistoryService(PlayerController* playerController, DbConnectionPoolPtr dbPool, QObject* parent = nullptr);
    ~PlaybackHistoryService() override;

    /** Returns the live event once its database identity is available, or the live totals-only session. */
    [[nodiscard]] std::optional<PlaybackEvent> currentEvent() const;
    [[nodiscard]] PlaybackSourceKind currentSourceKind() const;
    [[nodiscard]] QFuture<PlaybackHistoryOverview> queryOverview(PlaybackHistoryScope scope) const;
    [[nodiscard]] QFuture<PlaybackHistoryOverview> queryOverview(PlaybackHistoryScope scope,
                                                                 const std::optional<PlaybackEvent>& liveEvent) const;
    [[nodiscard]] QFuture<PlaybackHistoryPage> queryHistory(const PlaybackHistoryQuery& query) const;
    [[nodiscard]] QFuture<std::vector<StreamMetadataSpan>> queryMetadataSpans(qint64 eventId) const;
    [[nodiscard]] QFuture<std::vector<PlaybackSourceRanking>>
    querySourceRankings(const PlaybackRankingQuery& query) const;
    [[nodiscard]] QFuture<std::vector<PlaybackSourceRanking>>
    querySourceRankings(const PlaybackRankingQuery& query, const std::optional<PlaybackEvent>& liveEvent) const;
    [[nodiscard]] QFuture<LibraryStatistics> queryLibraryStatistics() const;
    [[nodiscard]] QFuture<std::vector<LibraryGroupStatistics>> queryLibraryBreakdown(const QString& script) const;

    /** Changes recording mode from now, keeping previously recorded statistics. */
    void setTrackingMode(int mode);
    /**
     * Removes recorded history asynchronously and resumes recording from now if playback is active.
     * Finishes after the service applies the result on its owning thread.
     * Returns false if clearing fails, another clear is pending, or the service has shut down.
     */
    QFuture<bool> clearHistory();

    /** Finalises the active event after a playback/decode error. */
    void playbackError();
    void shutdown();

Q_SIGNALS:
    void historyChanged(qint64 eventId);
    void historyCleared();

protected:
    void timerEvent(QTimerEvent* event) override;

private:
    std::unique_ptr<PlaybackHistoryServicePrivate> p;
};
} // namespace Fooyin
