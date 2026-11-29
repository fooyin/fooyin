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

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>

namespace Fooyin {
struct CueTrackInfo
{
    QString sourceId;
    uint64_t firstFrame{0};
    uint64_t endFrame{0};
    std::optional<uint64_t> pregapFrame;
};

// Optional decoder capability. Positions use the decoder's source PCM sample rate.
class FYCORE_EXPORT ConversionCueProvider
{
public:
    virtual ~ConversionCueProvider() = default;

    virtual std::expected<CueTrackInfo, QString> cueTrackInfo(const std::function<bool()>& shouldCancel) = 0;
};
} // namespace Fooyin
