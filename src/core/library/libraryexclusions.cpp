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

#include "libraryexclusions.h"

#include "libraryscanutils.h"

#include <core/constants.h>
#include <core/library/librarysource.h>

#include <QDir>

namespace Fooyin {
namespace {
QString sourcePath(const Track& track)
{
    auto path = track.extraProperties().value(QLatin1StringView{Constants::PlaybackSource::Path});
    return QDir::cleanPath(path.replace(u'\\', u'/'));
}
} // namespace

QString LibraryExclusions::sourceTrackPath(const Track& track, bool folder)
{
    const auto path = sourcePath(track);
    if(!folder) {
        return path.isEmpty() ? track.filepath() : path;
    }

    const auto parent = QFileInfo{path}.path();
    return path.isEmpty() || parent == QLatin1StringView{"."} ? QString{} : parent;
}

QString LibraryExclusions::trackPath(const Track& track, bool folder)
{
    if(isLibrarySourcePath(track.filepath())) {
        return sourceTrackPath(track, folder);
    }

    const auto path = physicalTrackPath(track);
    return folder ? QFileInfo{path}.absolutePath() : path;
}

bool LibraryExclusions::contains(const QString& path) const
{
    if(files.empty() && folders.empty()) {
        return false;
    }

    return matchesPath(normalisePath(path));
}

bool LibraryExclusions::containsSourceTrack(const Track& track) const
{
    if(files.empty() && folders.empty()) {
        return false;
    }
    if(files.contains(track.filepath())) {
        return true;
    }
    const auto path = sourcePath(track);
    return !path.isEmpty() && matchesPath(path);
}

bool LibraryExclusions::matchesPath(const QString& normalisedPath) const
{
    if(files.contains(normalisedPath)) {
        return true;
    }

    return std::ranges::any_of(folders, [&normalisedPath](const QString& folder) {
        const QString prefix = folder.endsWith(u'/') ? folder : folder + u'/';
        return normalisedPath == folder || normalisedPath.startsWith(prefix);
    });
}
} // namespace Fooyin
