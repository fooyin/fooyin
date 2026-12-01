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

#include "cuedocument.h"

#include <core/engine/audioinput.h>
#include <core/track.h>

namespace Fooyin {
class AudioLoader;

namespace CueMetadataIO {
CueMetadata fromTrack(const Track& track);
void storeOriginalMetadata(Track& track);
void apply(Track& track, const CueMetadata& metadata, bool onlyMissing = false);

FYCORE_EXPORT CueEditDestination editDestination(const Track& track);
FYCORE_EXPORT void setEditDestination(Track& track, CueEditDestination destination);

bool canWrite(const AudioLoader& loader, const Track& track);
bool write(const AudioLoader& loader, const Track& track, AudioReader::WriteOptions options);
} // namespace CueMetadataIO
} // namespace Fooyin
