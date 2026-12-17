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

#include "pendingtrackwrites.h"

#include <core/library/libraryutils.h>
#include <core/library/musiclibrary.h>

#include <algorithm>
#include <ranges>

namespace Fooyin {
const QString& PendingTrackWrites::activeSourceKey() const
{
    return m_activeSourceKey;
}

bool PendingTrackWrites::setActiveSource(const Track& track)
{
    const auto key = Utils::physicalSourceKey(track).value_or(QString{});
    return std::exchange(m_activeSourceKey, key) != key;
}

bool PendingTrackWrites::isActiveSource(const Track& track) const
{
    const auto sourceKey = Utils::physicalSourceKey(track);
    return sourceKey.has_value() && *sourceKey == m_activeSourceKey;
}

void PendingTrackWrites::queueStats(const Track& track, Track::Stats stats, std::optional<Track::Stats> fileTagStats)
{
    const auto sourceKey = Utils::physicalSourceKey(track);
    if(!sourceKey.has_value() || stats == Track::Stats{}) {
        return;
    }

    auto& pending = m_pending[*sourceKey];
    if(pending.metadata) {
        mergeTrackStats(pending.track, track, stats);
    }
    else {
        Track merged{track};
        mergeTrackStats(merged, pending.track, pending.stats & ~stats);
        pending.track = merged;
    }
    pending.stats |= stats;
    // A later ordinary update restores the configured write policy for its fields
    pending.fileTagOverrides = (pending.fileTagOverrides & ~stats) | (fileTagStats ? stats : Track::Stats{});
    pending.fileTagStats     = (pending.fileTagStats & ~stats) | (fileTagStats.value_or(Track::Stats{}) & stats);
}

void PendingTrackWrites::queueMetadata(const Track& track)
{
    const auto sourceKey = Utils::physicalSourceKey(track);
    if(!sourceKey.has_value()) {
        return;
    }

    auto& pending = m_pending[*sourceKey];
    Track updated{track};
    mergeTrackStats(updated, pending.track, pending.stats);
    pending.track    = updated;
    pending.metadata = true;
}

void PendingTrackWrites::queueCovers(const Track& track, const TrackCovers& covers)
{
    const auto sourceKey = Utils::physicalSourceKey(track);
    if(!sourceKey.has_value() || covers.empty()) {
        return;
    }

    auto& pending = m_pending[*sourceKey];
    if(!pending.metadata && pending.stats == Track::Stat::None) {
        pending.track = track;
    }
    for(const auto& [type, cover] : covers) {
        pending.covers[type] = cover;
    }
    pending.coverRevision = ++m_revision;

    const std::scoped_lock lock{m_mutex};
    auto& overrides = m_coverOverrides[*sourceKey];
    for(const auto& [type, image] : pending.covers) {
        overrides[type] = {.image = image, .revision = pending.coverRevision};
    }
}

std::vector<PendingTrackWrites::Write> PendingTrackWrites::takeInactive(Track::Stats defaults)
{
    std::vector<Write> writes;
    for(auto it = m_pending.begin(); it != m_pending.end();) {
        auto& [key, entry] = *it;
        if(key == m_activeSourceKey) {
            ++it;
            continue;
        }
        std::optional<Track::Stats> fileTagStats;
        if(entry.fileTagOverrides != Track::Stat::None) {
            fileTagStats = (defaults & ~entry.fileTagOverrides) | entry.fileTagStats;
        }
        writes.push_back({.sourceKey     = key,
                          .track         = entry.track,
                          .metadata      = entry.metadata,
                          .stats         = entry.stats,
                          .fileTagStats  = fileTagStats,
                          .covers        = std::move(entry.covers),
                          .coverRevision = entry.coverRevision});
        it = m_pending.erase(it);
    }
    return writes;
}

void PendingTrackWrites::coversWritten(const QString& key, uint64_t revision)
{
    const std::scoped_lock lock{m_mutex};
    if(auto it = m_coverOverrides.find(key); it != m_coverOverrides.end()) {
        // A newer edit may already be queued for the same source
        std::erase_if(it->second, [revision](const auto& item) { return item.second.revision == revision; });
        if(it->second.empty()) {
            m_coverOverrides.erase(it);
        }
    }
}

std::optional<PendingTrackCover> PendingTrackWrites::pendingTrackCover(const Track& track, Track::Cover type) const
{
    const std::scoped_lock lock{m_mutex};
    if(m_coverOverrides.empty()) {
        return {};
    }

    const auto key = Utils::physicalSourceKey(track);
    if(!key) {
        return {};
    }

    if(const auto it = m_coverOverrides.find(*key); it != m_coverOverrides.end()) {
        if(const auto cover = it->second.find(type); cover != it->second.end()) {
            return cover->second;
        }
    }
    return {};
}

void PendingTrackWrites::refreshStatistics(const MusicLibrary& library)
{
    for(auto& entry : m_pending | std::views::values) {
        if(const auto current = library.trackForId(entry.track.id()); current.isValid()) {
            entry.track.replaceStatistics(current, Track::Stat::All);
            entry.track.setStatisticsKey(current.statisticsKey());
            entry.track.setStatisticsRevision(current.statisticsRevision());
        }
    }
}
} // namespace Fooyin
