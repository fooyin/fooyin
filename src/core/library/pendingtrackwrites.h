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

#include <core/library/musiclibrary.h>
#include <core/library/pendingtrackcoverprovider.h>

#include <map>
#include <mutex>
#include <vector>

namespace Fooyin {
class FileAccessCoordinator;
class MusicLibrary;

// Only pendingTrackCover() is called from other threads
class PendingTrackWrites final : public PendingTrackCoverProvider
{
public:
    struct Write
    {
        QString sourceKey;
        MetadataWrite edit;
        Track::Stats stats;
        std::optional<Track::Stats> fileTagStats;
        TrackCovers covers;
        uint64_t coverRevision{0};
    };

    [[nodiscard]] const QString& activeSourceKey() const;
    bool setActiveSource(const Track& track);
    [[nodiscard]] bool isActiveSource(const Track& track) const;
    [[nodiscard]] bool hasActiveFileWrite(Track::Stats defaults) const;

    void queueStats(const Track& track, Track::Stats stats, std::optional<Track::Stats> fileTagStats = {});
    void queueMetadata(MetadataWrite edit);
    void queueCovers(const Track& track, const TrackCovers& covers);

    std::vector<Write> takeWritable(const FileAccessCoordinator& coordinator, Track::Stats defaults,
                                    const QString& grantedSource = {});
    void coversWritten(const QString& key, uint64_t revision);
    [[nodiscard]] std::optional<PendingTrackCover> pendingTrackCover(const Track& track,
                                                                     Track::Cover type) const override;

    void refreshStatistics(const MusicLibrary& library);

private:
    struct Entry
    {
        [[nodiscard]] Track::Stats enabledTags(Track::Stats defaults) const
        {
            return (defaults & ~fileTagOverrides) | fileTagStats;
        }

        MetadataWrite edit;
        Track::Stats stats;
        Track::Stats fileTagOverrides;
        Track::Stats fileTagStats;
        TrackCovers covers;
        uint64_t coverRevision{0};
    };

    QString m_activeSourceKey;
    std::map<QString, Entry> m_pending;
    uint64_t m_revision{0};

    mutable std::mutex m_mutex;
    std::map<QString, std::map<Track::Cover, PendingTrackCover>> m_coverOverrides;
};
} // namespace Fooyin
