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

#include <utils/id.h>

#include <atomic>
#include <cstdint>

namespace Fooyin::PlaylistEntryIds {
inline uint64_t reserve(uint64_t count)
{
    static std::atomic<uint64_t> next{1};
    return next.fetch_add(count, std::memory_order_relaxed);
}

// Keep the public UId layout and use UUIDv8 to distinguish runtime counters from random UUIDv4 IDs.
// TODO (1.0): Replace PlaylistTrack::entryId and its lookup keys with a dedicated 64-bit ID.
inline UId fromCounter(uint64_t value)
{
    return UId{QUuid{static_cast<quint32>(value >> 32), static_cast<quint16>(value >> 16), 0x8000, 0x80, 0, 0, 0, 0, 0,
                     static_cast<quint8>(value >> 8), static_cast<quint8>(value)}};
}

inline UId create()
{
    return fromCounter(reserve(1));
}
} // namespace Fooyin::PlaylistEntryIds
