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

#include "cdwritermedia.h"

#include "cddadrivemanager.h"
#include "cdrdaowriter.h"
#include "libcdiodrivebackend.h"

#include <utils/scopeguard.h>

#include <QFile>
#include <QFileInfo>
#include <QtEndian>

#include <cdio/mmc_ll_cmds.h>

#ifdef Q_OS_LINUX
#include <fcntl.h>
#include <linux/cdrom.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <memory>

namespace Fooyin::Cdda {
namespace {
using Drive = std::unique_ptr<CdIo_t, decltype(&cdio_destroy)>;

Drive openDrive(const QString& device)
{
    return {cdio_open(device.toLocal8Bit().constData(), DRIVER_DEVICE), cdio_destroy};
}

int leadOut(const uint8_t* msf)
{
    if(msf[0] > 99 || msf[1] >= 60 || msf[2] >= SectorsPerSecond) {
        return 0;
    }
    return std::max(0, (((msf[0] * 60) + msf[1]) * SectorsPerSecond) + msf[2] - LeadInSectors);
}

int atipCapacity(const CdIo_t* drive)
{
    std::array<uint8_t, 32> data{};

    mmc_cdb_t command{};
    command.field[0] = CDIO_MMC_GPCMD_READ_TOC;
    command.field[1] = 0x02; // MSF
    command.field[2] = CDIO_MMC_READTOC_FMT_ATIP;
    command.field[8] = data.size();

    if(mmc_run_cmd(drive, 0, &command, SCSI_MMC_DATA_READ, data.size(), data.data()) != DRIVER_OP_SUCCESS
       || qFromBigEndian<quint16>(data.data()) < 13) {
        return 0;
    }
    return leadOut(data.data() + 12);
}

std::set<int> writeSpeeds(CdIo_t* drive)
{
    std::set<int> speeds;
    std::array<uint8_t, 256> data{};
    if(mmc_mode_sense_10(drive, data.data(), data.size(), CDIO_MMC_CAPABILITIES_PAGE) == DRIVER_OP_SUCCESS) {
        const int length = std::min<int>(data.size(), 2 + qFromBigEndian<quint16>(data.data()));
        const int offset = 8 + qFromBigEndian<quint16>(data.data() + 6);
        if(offset + 32 <= length && (data[offset] & 0x3F) == CDIO_MMC_CAPABILITIES_PAGE) {
            const auto* page = data.data() + offset;
            const int size   = std::min(length - offset, page[1] + 2);
            const int count  = qFromBigEndian<quint16>(page + 30);
            for(int i{0}; i < count && 32 + (4 * (i + 1)) <= size; ++i) {
                const auto speed = qFromBigEndian<quint16>(page + 34 + (4 * i));
                if(speed && speed != 0xFFFF) {
                    speeds.insert(speed);
                }
            }
        }
    }
    if(!speeds.empty()) {
        return speeds;
    }

    static constexpr int descriptors = 64;

    std::array<uint8_t, 8 + (16 * descriptors)> performance{};
    mmc_cdb_t command{};
    command.field[0]  = CDIO_MMC_GPCMD_GET_PERFORMANCE;
    command.field[9]  = descriptors;
    command.field[10] = 3;

    if(mmc_run_cmd(drive, 0, &command, SCSI_MMC_DATA_READ, performance.size(), performance.data())
       == DRIVER_OP_SUCCESS) {
        const auto length = std::min<size_t>(performance.size() - 4, qFromBigEndian<quint32>(performance.data()));
        for(size_t offset = 8; offset + 16 <= length + 4; offset += 16) {
            const auto speed = qFromBigEndian<quint32>(performance.data() + offset + 12);
            if(speed && speed < 0xFFFF) {
                speeds.insert(static_cast<int>(speed));
            }
        }
    }
    return speeds;
}

CdWriterMedia probeMedia(CdIo_t* drive, cdio_drive_write_cap_t capabilities)
{
    std::array<uint8_t, 8> config{};
    if(mmc_get_configuration(drive, config.data(), config.size(), 0, 0, 0) != DRIVER_OP_SUCCESS) {
        return {.status = CdDriveManager::tr("Could not determine the disc type.")};
    }

    static constexpr int cdR  = 0x09;
    static constexpr int cdRw = 0x0a;

    const auto profile = qFromBigEndian<quint16>(config.data() + 6);
    if(!profile) {
        return {.status = CdDriveManager::tr("Insert a blank CD-R or CD-RW and refresh.")};
    }
    if(profile != cdR && profile != cdRw) {
        return {.status = CdDriveManager::tr("A CD-R or CD-RW is required.")};
    }
    if(!(capabilities & (profile == cdR ? CDIO_DRIVE_CAP_WRITE_CD_R : CDIO_DRIVE_CAP_WRITE_CD_RW))) {
        return {.status = CdDriveManager::tr("This drive cannot write to this type of disc.")};
    }

    std::array<uint8_t, 34> disc{};
    if(mmc_read_disc_information(drive, disc.data(), disc.size(), CDIO_MMC_READ_DISC_INFO_STANDARD, 0)
           != DRIVER_OP_SUCCESS
       || qFromBigEndian<quint16>(disc.data()) < 1) {
        return {.status = CdDriveManager::tr("Could not determine the disc status.")};
    }

    const auto status   = disc[2] & 0x03;
    const bool erasable = disc[2] & 0x10;
    if(profile == cdRw && erasable && (status == 1 || status == 2)) {
        return {.status = CdDriveManager::tr("This CD-RW must be erased before recording."), .canErase = true};
    }
    if(status != 0) {
        return {.status = CdDriveManager::tr("The disc is not blank.")};
    }

    int capacity = atipCapacity(drive);
    if(!capacity && qFromBigEndian<quint16>(disc.data()) >= 22 && disc[20] == 0) {
        capacity = leadOut(disc.data() + 21);
    }
    if(!capacity) {
        return {.status = CdDriveManager::tr("Could not determine the disc capacity.")};
    }

    return {.status          = profile == cdR ? QStringLiteral("CD-R") : QStringLiteral("CD-RW"),
            .capacitySectors = capacity,
            .writeSpeeds     = writeSpeeds(drive)};
}

CdWriterMedia inspectDrive(CdIo_t* drive, const QString& driveId)
{
    const auto [info, capabilities] = LibcdioDriveBackend::driveInfo(drive, driveId);

    auto media      = probeMedia(drive, capabilities);
    media.driveName = info.displayName;
    return media;
}
} // namespace

CdWriterMedia inspectCdrdaoMedia(const QString& driveId)
{
    const auto drive = openDrive(driveId);
    if(!drive) {
        return {.status = CdDriveManager::tr("Could not open the CD drive.")};
    }
    return inspectDrive(drive.get(), driveId);
}

QString eraseCdrdaoMedia(const QString& driveId, const std::function<CdEraseMode()>& confirm)
{
    const auto device = QFileInfo{driveId}.canonicalFilePath();
    if(device.isEmpty()) {
        return CdDriveManager::tr("The selected CD drive is no longer available.");
    }

    {
#ifdef Q_OS_LINUX
        const int fd = ::open(QFile::encodeName(device).constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if(fd < 0) {
            return CdDriveManager::tr("Could not open the CD drive.");
        }
        const auto unlock = scopeGuard([fd] {
            ::ioctl(fd, CDROM_LOCKDOOR, 0);
            ::close(fd);
        });
        if(::ioctl(fd, CDROM_LOCKDOOR, 1) < 0) {
            return CdDriveManager::tr("Could not lock the CD drive for erasing.");
        }
        const auto media = inspectCdrdaoMedia(device);
#else
        const auto drive = openDrive(device);
        if(!drive || mmc_prevent_allow_medium_removal(drive.get(), false, true, 0) != DRIVER_OP_SUCCESS) {
            return CdDriveManager::tr("Could not lock the CD drive for erasing.");
        }
        const auto unlock = scopeGuard([&] { mmc_prevent_allow_medium_removal(drive.get(), false, false, 0); });
        const auto media  = inspectDrive(drive.get(), device);
#endif
        if(!media.canErase) {
            return CdDriveManager::tr("The selected drive no longer contains an erasable CD-RW.");
        }
        // Keep the disc locked until cdrdao has finished blanking it
        if(auto error = blankCdRw(device, confirm()); !error.isEmpty()) {
            return error;
        }
    }

    if(inspectCdrdaoMedia(device).capacitySectors <= 0) {
        return CdDriveManager::tr("The drive could not confirm that the CD-RW is blank.");
    }

    return {};
}
} // namespace Fooyin::Cdda
