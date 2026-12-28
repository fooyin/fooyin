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

#include <core/engine/audioloader.h>
#include <core/track.h>

namespace Fooyin {
class AudioLoader;

namespace CueMetadataIO {
CueMetadata fromTrack(const Track& track);
void storeOriginalMetadata(Track& track);
void apply(Track& track, const CueMetadata& metadata, bool onlyMissing = false);

FYCORE_EXPORT CueEditDestination editDestination(const Track& track, MetadataEditDestination preferred
                                                                     = MetadataEditDestination::Automatic);
FYCORE_EXPORT bool canWrite(const AudioLoader& loader, const Track& track, CueEditDestination destination);
FYCORE_EXPORT bool write(const AudioLoader& loader, const Track& track, AudioReader::WriteOptions options,
                         CueEditDestination destination);
} // namespace CueMetadataIO
} // namespace Fooyin
