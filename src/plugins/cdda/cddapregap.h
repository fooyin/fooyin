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

#include "drive/cddrivebackend.h"

#include <QByteArrayView>

#include <functional>
#include <optional>

namespace Fooyin::Cdda {
struct CdSubchannelPosition
{
    int track{0};
    int index{0};
    int sector{0};

    bool operator==(const CdSubchannelPosition&) const = default;
};

// Valid MCN/ISRC packets contain no position and return an empty value.
std::expected<std::optional<CdSubchannelPosition>, CdError> parseSubchannelQ(QByteArrayView block, int expectedSector);
// An empty position means no INDEX 00. Failures must not be interpreted as an absent pregap.
std::expected<std::optional<int>, CdError> discoverPregap(CdDriveSession& session, const CdToc& toc, int trackNumber,
                                                          const std::function<bool()>& shouldCancel);
} // namespace Fooyin::Cdda
