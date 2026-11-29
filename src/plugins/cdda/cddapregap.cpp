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

#include "cddapregap.h"

#include "cddatoc.h"

#include <QCoreApplication>

#include <cstdint>

namespace Fooyin::Cdda {
namespace {
CdError layoutError()
{
    return {.code = CdDriveError::ReadFailed,
            .message
            = QCoreApplication::translate("Fooyin::Cdda::Pregap", "Invalid or inconsistent CD Q subchannel data"),
            .platformCode = 0};
}

CdError cancelledError()
{
    return {.code         = CdDriveError::Cancelled,
            .message      = QCoreApplication::translate("Fooyin::Cdda::Pregap", "CD pregap discovery was cancelled"),
            .platformCode = 0};
}

int decodeBcd(unsigned char value)
{
    return (value & 15) <= 9 && (value >> 4) <= 9 ? (value >> 4) * 10 + (value & 15) : -1;
}

std::expected<std::optional<CdSubchannelPosition>, CdError> readPosition(CdDriveSession& session, int sector,
                                                                         const std::function<bool()>& shouldCancel)
{
    std::optional<CdSubchannelPosition> previous;
    bool havePrevious{false};
    CdError error{layoutError()};

    for(int attempt{0}; attempt < 4; ++attempt) {
        if(shouldCancel && shouldCancel()) {
            return std::unexpected{cancelledError()};
        }

        const auto block = session.readSubchannelQ(sector);
        if(!block) {
            if(block.error().code != CdDriveError::ReadFailed) {
                return std::unexpected{block.error()};
            }
            havePrevious = false;
            error        = block.error();
            continue;
        }

        const auto position = parseSubchannelQ(*block, sector);
        if(!position) {
            havePrevious = false;
            error        = position.error();
            continue;
        }
        if(havePrevious && previous == *position) {
            return *position;
        }

        previous     = *position;
        havePrevious = true;
    }

    error.message = QCoreApplication::translate("Fooyin::Cdda::Pregap", "Could not read CD position at sector %1: %2")
                        .arg(sector)
                        .arg(error.message);
    return std::unexpected{error};
}

std::expected<CdSubchannelPosition, CdError> nearbyPosition(CdDriveSession& session, int sector, int lower, int upper,
                                                            const std::function<bool()>& shouldCancel)
{
    for(int distance{0}; distance <= 8; ++distance) {
        for(const int candidate : {sector + distance, sector - distance}) {
            if(candidate < lower || candidate > upper) {
                continue;
            }

            const auto position = readPosition(session, candidate, shouldCancel);
            if(!position) {
                return std::unexpected{position.error()};
            }
            if(*position) {
                return **position;
            }

            if(distance == 0) {
                break;
            }
        }
    }
    return std::unexpected{layoutError()};
}
} // namespace

std::expected<std::optional<CdSubchannelPosition>, CdError> parseSubchannelQ(QByteArrayView block, int expectedSector)
{
    if(block.size() != 16) {
        return std::unexpected{layoutError()};
    }

    const auto byte = [block](int i) {
        return static_cast<unsigned char>(block[i]);
    };

    uint16_t crc{0};
    for(int i{0}; i < 10; ++i) {
        crc ^= static_cast<uint16_t>(byte(i)) << 8;
        for(int bit{0}; bit < 8; ++bit) {
            crc = static_cast<uint16_t>((crc << 1) ^ ((crc & 0x8000) != 0 ? 0x1021 : 0));
        }
    }

    if(static_cast<uint16_t>(~crc) != static_cast<uint16_t>((byte(10) << 8) | byte(11))) {
        return std::unexpected{layoutError()};
    }

    const int adr = byte(0) & 15;
    if(adr == 2 || adr == 3) {
        return std::optional<CdSubchannelPosition>{};
    }
    // ADR 1 contains track positions
    // The control data flag must identify audio
    if(adr != 1 || (byte(0) & 0x40) != 0 || byte(6) != 0) {
        return std::unexpected{layoutError()};
    }

    const int track   = decodeBcd(byte(1));
    const int index   = decodeBcd(byte(2));
    const int minutes = decodeBcd(byte(7));
    const int seconds = decodeBcd(byte(8));
    const int frames  = decodeBcd(byte(9));
    if(track < 1 || index < 0 || minutes < 0 || seconds < 0 || seconds >= 60 || frames < 0 || frames >= 75
       || decodeBcd(byte(3)) < 0 || decodeBcd(byte(4)) < 0 || decodeBcd(byte(4)) >= 60 || decodeBcd(byte(5)) < 0
       || decodeBcd(byte(5)) >= 75) {
        return std::unexpected{layoutError()};
    }

    const int sector = ((minutes * 60 + seconds) * SectorsPerSecond) + frames - LeadInSectors;
    if(sector != expectedSector) {
        return std::unexpected{layoutError()};
    }
    return std::optional{CdSubchannelPosition{.track = track, .index = index, .sector = sector}};
}

std::expected<std::optional<int>, CdError> discoverPregap(CdDriveSession& session, const CdToc& toc, int trackNumber,
                                                          const std::function<bool()>& shouldCancel)
{
    if(shouldCancel && shouldCancel()) {
        return std::unexpected{cancelledError()};
    }
    if(!validateToc(toc)) {
        return std::unexpected{layoutError()};
    }

    const auto track = std::ranges::find(toc.tracks, trackNumber, &CdTocTrack::number);
    if(track == toc.tracks.end() || !track->isAudio) {
        return std::unexpected{layoutError()};
    }
    if(track == toc.tracks.begin() && track->firstSector == 0) {
        return std::optional<int>{};
    }
    if(track == toc.tracks.begin() || !(track - 1)->isAudio) {
        return std::unexpected{
            CdError{.code    = CdDriveError::Unsupported,
                    .message = QCoreApplication::translate(
                        "Fooyin::Cdda::Pregap", "Pregap discovery before the first audio range is unavailable"),
                    .platformCode = 0}};
    }

    const auto start
        = nearbyPosition(session, track->firstSector, track->firstSector, track->firstSector, shouldCancel);
    if(!start) {
        return std::unexpected{start.error()};
    }
    if(start->track != trackNumber || start->index != 1) {
        return std::unexpected{layoutError()};
    }

    const int previousTrack = (track - 1)->number;
    const auto isPregap     = [&](int sector, int lower, int upper) -> std::expected<std::pair<int, bool>, CdError> {
        const auto position = nearbyPosition(session, sector, lower, upper, shouldCancel);
        if(!position) {
            return std::unexpected{position.error()};
        }
        if(position->track == trackNumber && position->index == 0) {
            return std::pair{position->sector, true};
        }
        if(position->track == previousTrack && position->index >= 1) {
            return std::pair{position->sector, false};
        }
        return std::unexpected{layoutError()};
    };

    int upper       = track->firstSector - 1;
    const auto last = isPregap(upper, upper, upper);
    if(!last) {
        return std::unexpected{last.error()};
    }
    if(!last->second) {
        return std::optional<int>{};
    }

    const int lowerLimit = (track - 1)->firstSector;
    int lower{upper};
    int64_t step{150};
    while(true) {
        lower = static_cast<int>(std::max<int64_t>(lowerLimit, static_cast<int64_t>(upper) - step));

        const auto gap = isPregap(lower, lowerLimit, upper - 1);
        if(!gap) {
            return std::unexpected{gap.error()};
        }

        lower = gap->first;
        if(!gap->second) {
            break;
        }
        if(lower == lowerLimit) {
            return std::unexpected{layoutError()};
        }

        upper = lower;
        step *= 2;
    }

    while(upper - lower > 1) {
        const int middle = lower + ((upper - lower) / 2);
        const auto gap   = isPregap(middle, lower + 1, upper - 1);
        if(!gap) {
            return std::unexpected{gap.error()};
        }
        if(gap->second) {
            upper = gap->first;
        }
        else {
            lower = gap->first;
        }
    }
    // Re-read both sides after searching to verify the final sector
    const auto before = isPregap(upper - 1, upper - 1, upper - 1);
    const auto after  = isPregap(upper, upper, upper);
    if(!before) {
        return std::unexpected{before.error()};
    }
    if(!after) {
        return std::unexpected{after.error()};
    }
    if(before->second || !after->second) {
        return std::unexpected{layoutError()};
    }

    return std::optional{upper};
}
} // namespace Fooyin::Cdda
