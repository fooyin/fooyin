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

#include <core/track.h>

#include <map>
#include <optional>
#include <set>

namespace Fooyin::MetadataOverrides {
constexpr auto DatabaseOnlyKey = "Library/MetadataDatabaseOnly";

using Values = std::map<QString, QStringList>;

struct LocalEdit
{
    Track previous;
    std::optional<std::set<QString>> changedFields;
};

FYCORE_EXPORT std::set<QString> changedReplayGainFields(const Track& previous, const Track& edited);
FYCORE_EXPORT std::set<QString> changedFields(const Track& previous, const Track& edited);
bool hasOverrides(const Track& track);
FYCORE_EXPORT Values originalValues(const Track& track);

FYCORE_EXPORT bool hasReplayGain(const Track& track);
FYCORE_EXPORT bool restoreReplayGain(Track& track);

void restoreAll(Track& track);
FYCORE_EXPORT bool restore(Track& track, const QString& field);

bool save(Track& track, const LocalEdit& edit, const Track& current);
void mergeReloaded(Track& track, const Track& previous);
} // namespace Fooyin::MetadataOverrides
