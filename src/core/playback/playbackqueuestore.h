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

#include "core/database/playbackqueuedatabase.h"

#include <core/player/playbackqueue.h>
#include <utils/database/dbconnectionpool.h>
#include <utils/database/dbexecutor.h>

namespace Fooyin {
class MusicLibrary;
class PlaylistHandler;

class FYCORE_EXPORT PlaybackQueueStore
{
public:
    using LoadResult = std::expected<std::vector<PlaybackQueueInfo>, QSqlError>;

    PlaybackQueueStore(DbConnectionPoolPtr dbPool, MusicLibrary* library, PlaylistHandler* playlistHandler);

    void save(const PlaybackQueue& queue);
    QFuture<LoadResult> load();
    [[nodiscard]] PlaybackQueueSnapshot resolve(const std::vector<PlaybackQueueInfo>& savedQueue) const;
    void shutdown();

private:
    MusicLibrary* m_library;
    PlaylistHandler* m_playlistHandler;
    DbExecutor m_executor;
};
} // namespace Fooyin
