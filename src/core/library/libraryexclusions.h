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

#include <QString>

#include <set>

namespace Fooyin {
class Track;

struct FYCORE_EXPORT LibraryExclusions
{
    std::set<QString> files;
    std::set<QString> folders;

    bool operator==(const LibraryExclusions& other) const = default;

    static QString sourceTrackPath(const Track& track, bool folder);
    static QString trackPath(const Track& track, bool folder);
    [[nodiscard]] bool contains(const QString& path) const;
    [[nodiscard]] bool containsSourceTrack(const Track& track) const;

private:
    [[nodiscard]] bool matchesPath(const QString& path) const;
};
} // namespace Fooyin
