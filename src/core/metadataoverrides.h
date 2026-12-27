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

namespace Fooyin::MetadataOverrides {
using Values = std::map<QString, QStringList>;

bool hasOverrides(const Track& track);
FYCORE_EXPORT Values originalValues(const Track& track);

void restoreAll(Track& track);
FYCORE_EXPORT bool restore(Track& track, const QString& field);

bool save(Track& track, const Track& previous, const Track& current);
void mergeReloaded(Track& track, const Track& previous);
} // namespace Fooyin::MetadataOverrides
