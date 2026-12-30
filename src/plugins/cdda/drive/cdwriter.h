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

#include "cddatypes.h"

#include <QString>

#include <functional>
#include <set>
#include <stop_token>

namespace Fooyin::Cdda {
class CdDriveManager;
struct CdBurnImage;

struct CdWriterMedia
{
    QString status;
    int capacitySectors{0};
    QString driveName{};
    bool canErase{false};
    std::set<int> writeSpeeds{}; // kB/s reported for the loaded medium

    [[nodiscard]] QString checkRecording(int sectors, int speed) const;
};

enum class CdWriter : uint8_t
{
    Cdrdao = 0,
    Libburn,
};

struct CdWriteOptions
{
    CdWriter writer{CdWriter::Cdrdao};
    bool simulate{false};
    int speed{0};
    bool eject{false};
    CdText text;
};

enum class CdEraseMode : uint8_t
{
    Cancel = 0,
    Quick,
    Full,
};

using CdDriveProgress = std::function<void(int percent, const QString& status)>;

CdWriterMedia inspectWriterMedia(CdDriveManager& manager, const QString& driveId, CdWriter writer);
QString eraseCdRw(CdDriveManager& manager, const QString& driveId, CdWriter writer,
                  const std::function<CdEraseMode()>& confirm, const CdDriveProgress& progress);
QString writeAudioCd(CdDriveManager& manager, const QString& driveId, const CdBurnImage& image,
                     const CdWriteOptions& settings, std::stop_token token, const CdDriveProgress& progress);
} // namespace Fooyin::Cdda
