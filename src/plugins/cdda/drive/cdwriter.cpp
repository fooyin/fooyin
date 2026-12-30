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

#include "cdwriter.h"

#include "cdburnimage.h"
#include "cddadrivemanager.h"
#include "cdrdaowriter.h"
#include "cdwritermedia.h"

#ifdef HAVE_LIBBURN
#include "libburnwriter.h"
#endif

#include <QFileInfo>

namespace Fooyin::Cdda {
QString CdWriterMedia::checkRecording(int sectors, int speed) const
{
    if(capacitySectors <= 0) {
        return status;
    }
    if(sectors > capacitySectors) {
        return CdDriveManager::tr("The prepared audio exceeds the disc capacity.");
    }
    if(speed && !writeSpeeds.contains(speed)) {
        return CdDriveManager::tr("The selected write speed is unavailable for this disc.");
    }
    return {};
}

CdWriterMedia inspectWriterMedia(CdDriveManager& manager, const QString& driveId, CdWriter writer)
{
    CdWriterMedia media;

    const auto result = manager.withReservedDrive(driveId, [&] {
#ifdef HAVE_LIBBURN
        if(writer == CdWriter::Libburn) {
            media = Libburn::inspectMedia(driveId);
            return;
        }
#else
        Q_UNUSED(writer)
#endif
        media = inspectCdrdaoMedia(driveId);
    });
    if(!result) {
        return {.status = result.error().message};
    }

    return media;
}

QString eraseCdRw(CdDriveManager& manager, const QString& driveId, CdWriter writer,
                  const std::function<CdEraseMode()>& confirm, const CdDriveProgress& progress)
{
    QString error;

    const auto result = manager.withReservedDrive(driveId, [&] {
#ifdef HAVE_LIBBURN
        if(writer == CdWriter::Libburn) {
            error = Libburn::erase(driveId, confirm, progress);
        }
        else
#else
        Q_UNUSED(writer)
        Q_UNUSED(progress)
#endif
        {
            error = eraseCdrdaoMedia(driveId, confirm);
        }
        manager.invalidateDrive(driveId);
    });

    return result ? error : result.error().message;
}

QString writeAudioCd(CdDriveManager& manager, const QString& driveId, const CdBurnImage& image,
                     const CdWriteOptions& settings, std::stop_token token, const CdDriveProgress& progress)
{
    if(image.trackStarts.empty() || image.trackStarts.size() > MaximumTracks || image.trackStarts.front() != 0) {
        return CdDriveManager::tr("Invalid CD track layout.");
    }
    if(QFileInfo{image.path}.size() != static_cast<qint64>(image.audioSectors) * BytesPerSector) {
        return CdDriveManager::tr("The prepared audio image is missing or incomplete.");
    }

    for(size_t i{0}; i < image.trackStarts.size(); ++i) {
        const int start = image.trackStarts[i];
        const int end   = i + 1 < image.trackStarts.size() ? image.trackStarts[i + 1] : image.audioSectors;
        if(end > image.audioSectors || end - start < 4 * SectorsPerSecond) {
            return CdDriveManager::tr("Invalid CD track layout.");
        }
    }

    QString error;

    const auto result = manager.withReservedDrive(driveId, [&] {
        const auto device = QFileInfo{driveId}.canonicalFilePath();
        if(device.isEmpty()) {
            error = CdDriveManager::tr("The selected CD drive is no longer available.");
            return;
        }
#ifdef HAVE_LIBBURN
        if(settings.writer == CdWriter::Libburn && !settings.simulate) {
            error = Libburn::write(device, image, settings, token, progress);
        }
        else
#endif
        {
            error = runCdrdao(device, image, settings, token, progress);
        }
        manager.invalidateDrive(driveId);
    });

    return result ? error : result.error().message;
}
} // namespace Fooyin::Cdda
