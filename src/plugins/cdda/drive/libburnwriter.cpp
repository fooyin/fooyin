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

#include "libburnwriter.h"

#include "cdburnimage.h"
#include "cddadrivemanager.h"

#include <utils/scopeguard.h>

#include <QFile>
#include <QFileInfo>
#include <QStringList>

#include <libburn.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <mutex>
#include <thread>

namespace Fooyin::Cdda::Libburn {
namespace {
CdWriterMedia probeMedia(const burn::burn_drive_info& info)
{
    auto* drive = info.drive;
    if(!info.write_cdr && !info.write_cdrw) {
        return {.status = CdDriveManager::tr("This drive cannot write audio CDs.")};
    }

    const auto status = burn::burn_disc_get_status(drive);
    if(status == burn::BURN_DISC_EMPTY) {
        return {.status = CdDriveManager::tr("Insert a blank CD-R or CD-RW and refresh.")};
    }

    static constexpr int cdR  = 0x09;
    static constexpr int cdRw = 0x0A;

    int profile{0};
    char name[80]{};
    if(burn::burn_disc_get_profile(drive, &profile, name) != 1 || (profile != cdR && profile != cdRw)) {
        return {.status = CdDriveManager::tr("A CD-R or CD-RW is required.")};
    }
    if((profile == cdR && !info.write_cdr) || (profile == cdRw && !info.write_cdrw)) {
        return {.status = CdDriveManager::tr("This drive cannot write to this type of disc.")};
    }
    if(profile == cdRw && status == burn::BURN_DISC_FULL && burn::burn_disc_erasable(drive) > 0) {
        return {.status = CdDriveManager::tr("This CD-RW must be erased before recording."), .canErase = true};
    }
    if(status != burn::BURN_DISC_BLANK) {
        return {.status = CdDriveManager::tr("The disc is not blank.")};
    }

    int start{0};
    int leadOut{0};
    burn::burn_disc_read_atip(drive);
    if(burn::burn_drive_get_start_end_lba(drive, &start, &leadOut, 0) != 1 || leadOut <= 0) {
        return {.status = CdDriveManager::tr("Could not determine the disc capacity.")};
    }

    CdWriterMedia media{.status = QString::fromLatin1(name), .capacitySectors = leadOut};
    burn::burn_speed_descriptor* speeds{nullptr};
    if(burn::burn_drive_get_speedlist(drive, &speeds) == 1) {
        const auto release = scopeGuard([&] { burn::burn_drive_free_speedlist(&speeds); });
        for(const auto* entry = speeds; entry; entry = entry->next) {
            if(entry->write_speed > 0) {
                media.writeSpeeds.insert(entry->write_speed);
            }
        }
    }

    return media;
}

QString withWriter(const QString& driveId, const std::function<QString(const burn::burn_drive_info&)>& operation,
                   bool ejectOnSuccess = false)
{
    // libburn's drive registry and init are process-wide
    static std::mutex mutex;
    const std::unique_lock lock{mutex, std::try_to_lock};
    if(!lock.owns_lock()) {
        return CdDriveManager::tr("Another CD drive operation is in progress. Refresh the drive and try again.");
    }

    if(burn::burn_initialize() != 1) {
        return CdDriveManager::tr("Could not initialise libburn.");
    }

    const auto finish = scopeGuard([] { burn::burn_finish(); });

    auto address = QFile::encodeName(QFileInfo{driveId}.canonicalFilePath());
    if(address.isEmpty()) {
        return CdDriveManager::tr("The selected CD drive is no longer available.");
    }

    burn::burn_drive_info* info{nullptr};
    if(burn::burn_drive_scan_and_grab(&info, address.data(), 0) != 1) {
        return CdDriveManager::tr("Could not open the CD drive.");
    }

    bool eject{false};
    auto* drive{info->drive};

    const auto release = scopeGuard([drive, info, &eject] {
        burn::burn_drive_release(drive, eject);
        burn::burn_drive_info_free(info);
    });

    if(burn::burn_drive_get_drive_role(drive) != 1) {
        return CdDriveManager::tr("The selected device is not an optical drive.");
    }

    const auto error = operation(*info);
    eject            = ejectOnSuccess && error.isEmpty();
    return error;
}

using Disc         = std::unique_ptr<burn::burn_disc, decltype(&burn::burn_disc_free)>;
using Session      = std::unique_ptr<burn::burn_session, decltype(&burn::burn_session_free)>;
using BurnTrack    = std::unique_ptr<burn::burn_track, decltype(&burn::burn_track_free)>;
using Source       = std::unique_ptr<burn::burn_source, decltype(&burn::burn_source_free)>;
using WriteOptions = std::unique_ptr<burn::burn_write_opts, decltype(&burn::burn_write_opts_free)>;

QString addTracks(burn::burn_session* session, const CdBurnImage& image)
{
    const auto path = QFile::encodeName(image.path);
    const Source input{burn::burn_file_source_new(path.constData(), nullptr), burn::burn_source_free};
    if(!input) {
        return CdDriveManager::tr("Could not open the prepared audio image.");
    }

    burn::burn_source* previous{nullptr};
    for(size_t i{0}; i < image.trackStarts.size(); ++i) {
        const int start = image.trackStarts[i];
        const int end   = i + 1 < image.trackStarts.size() ? image.trackStarts[i + 1] : image.audioSectors;

        const Source source{burn::burn_offst_source_new(input.get(), previous,
                                                        static_cast<off_t>(start) * BytesPerSector,
                                                        static_cast<off_t>(end - start) * BytesPerSector, 1),
                            burn::burn_source_free};
        const BurnTrack track{burn::burn_track_create(), burn::burn_track_free};
        if(!track || !source) {
            return CdDriveManager::tr("Could not create the CD track layout.");
        }

        burn::burn_track_define_data(track.get(), 0, 0, 1, BURN_AUDIO);
        if(i > 0 && image.pauseSectors > 0
           && burn::burn_track_set_pregap_size(track.get(), image.pauseSectors, 0) <= 0) {
            return CdDriveManager::tr("Could not set the pause before track %1.").arg(i + 1);
        }
        if(burn::burn_track_set_source(track.get(), source.get()) != burn::BURN_SOURCE_OK
           || burn::burn_session_add_track(session, track.get(), BURN_POS_END) != 1) {
            return CdDriveManager::tr("Could not add track %1 to the disc.").arg(i + 1);
        }

        previous = source.get();
    }

    return {};
}

QString attachCdText(burn::burn_session* session, const CdText& text)
{
    if(text.empty()) {
        return {};
    }

    const auto setFields = [](auto* target, auto setter, const CdTextFields& fields) {
        const auto setText = [&](int type, const QString& value) {
            auto bytes = value.toLatin1();
            return setter(target, 0, type, nullptr, reinterpret_cast<unsigned char*>(bytes.data()),
                          static_cast<int>(bytes.size()) + 1, 0)
                 > 0;
        };
        return setText(0x80, fields.title) && setText(0x81, fields.performer);
    };

    if(!setFields(session, burn::burn_session_set_cdtext, text.disc)) {
        return CdDriveManager::tr("Could not set the disc’s CD-Text.");
    }

    int count{0};
    auto* const* tracks = burn::burn_session_get_tracks(session, &count);
    for(int i{0}; i < count; ++i) {
        const auto entry = text.tracks.find(i + 1);
        if(entry == text.tracks.end() || !setFields(tracks[i], burn::burn_track_set_cdtext, entry->second)) {
            return CdDriveManager::tr("Could not set CD-Text for track %1.").arg(i + 1);
        }
    }
    if(burn::burn_cdtext_from_session(session, nullptr, nullptr, 1) <= 0) {
        return CdDriveManager::tr("Could not generate CD-Text. Try shorter titles or disable CD-Text.");
    }
    return {};
}

void queueFailures()
{
    char queue[]{"FAILURE"};
    char print[]{"NEVER"};
    char prefix[]{"fooyin"};
    burn::burn_msgs_set_severities(queue, print, prefix);
}

QString driveFailure(const QString& messageText)
{
    char minimum[]{"FAILURE"};
    char message[BURN_MSGS_MESSAGE_LEN]{};
    char severity[80]{};
    int code{0};
    int error{0};

    QStringList details;
    while(burn::burn_msgs_obtain(minimum, &code, message, &error, severity) == 1) {
        details.append(QString::fromLocal8Bit(message).trimmed());
    }
    details.removeDuplicates();
    details.prepend(messageText);
    return details.join(u'\n');
}

QString eraseDisc(const burn::burn_drive_info& info, const std::function<CdEraseMode()>& confirm,
                  const CdDriveProgress& progress)
{
    if(!probeMedia(info).canErase) {
        return CdDriveManager::tr("The selected drive no longer contains an erasable CD-RW.");
    }

    const auto mode = confirm();
    if(mode == CdEraseMode::Cancel) {
        return CdDriveManager::tr("Erasing cancelled.");
    }

    auto* drive{info.drive};
    queueFailures();
    const auto status = mode == CdEraseMode::Quick ? CdDriveManager::tr("Quick erase in progress…")
                                                   : CdDriveManager::tr("Full erase in progress…");
    progress(0, status);
    burn::burn_disc_erase(drive, mode == CdEraseMode::Quick);

    burn::burn_progress current{};
    while(burn::burn_drive_get_status(drive, &current) != burn::BURN_DRIVE_IDLE) {
        if(current.sectors > 0 && current.sector > 0) {
            progress(static_cast<int>(std::min(99LL, 100LL * current.sector / current.sectors)), status);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{200});
    }

    if(burn::burn_drive_wrote_well(drive) != 1) {
        return driveFailure(CdDriveManager::tr("Could not erase the CD-RW."));
    }

    progress(100, CdDriveManager::tr("Checking the erased disc…"));

    if(burn::burn_drive_re_assess(drive, 0) != 1 || burn::burn_disc_get_status(drive) != burn::BURN_DISC_BLANK) {
        return CdDriveManager::tr("The drive could not confirm that the CD-RW is blank.");
    }
    return {};
}

QString monitorWrite(burn::burn_drive* drive, const CdBurnImage& image, std::stop_token token,
                     const CdDriveProgress& progress)
{
    bool cancelled{false};
    int percent{0};
    burn::burn_progress current{};
    while(true) {
        const auto state = burn::burn_drive_get_status(drive, &current);
        if(state == burn::BURN_DRIVE_IDLE) {
            break;
        }
        if(state == burn::BURN_DRIVE_WRITING) {
            if(token.stop_requested() && !cancelled) {
                burn::burn_drive_cancel(drive);
                cancelled = true;
            }
            if(!cancelled && current.track >= 0 && std::cmp_less(current.track, image.trackStarts.size())) {
                const auto written = image.trackStarts[current.track] + std::max(0, current.sector);
                percent            = std::clamp(static_cast<int>(100LL * written / image.audioSectors), percent, 99);
                progress(
                    percent,
                    CdDriveManager::tr("Writing track %1 of %2").arg(current.track + 1).arg(image.trackStarts.size()));
            }
        }
        else if(state == burn::BURN_DRIVE_WRITING_LEADOUT || state == burn::BURN_DRIVE_CLOSING_SESSION) {
            progress(100, CdDriveManager::tr("Finalising disc…"));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{200});
    }

    if(burn::burn_drive_wrote_well(drive) == 1) {
        return {};
    }
    if(cancelled) {
        return CdDriveManager::tr("Recording cancelled. The disc may be unusable.");
    }
    return driveFailure(CdDriveManager::tr("Could not write the audio CD."));
}

QString recordDisc(const burn::burn_drive_info& info, const CdBurnImage& image, const CdWriteOptions& settings,
                   std::stop_token token, const CdDriveProgress& progress)
{
    if(token.stop_requested()) {
        return CdDriveManager::tr("Recording cancelled before writing started.");
    }

    const Disc disc{burn::burn_disc_create(), burn::burn_disc_free};
    const Session session{burn::burn_session_create(), burn::burn_session_free};
    const WriteOptions options{burn::burn_write_opts_new(info.drive), burn::burn_write_opts_free};
    if(!disc || !session || !options || burn::burn_disc_add_session(disc.get(), session.get(), BURN_POS_END) != 1) {
        return CdDriveManager::tr("Could not create the recording session.");
    }

    if(auto error = addTracks(session.get(), image); !error.isEmpty()) {
        return error;
    }
    if(burn::burn_session_get_sectors(session.get()) != image.audioSectors) {
        return CdDriveManager::tr("The recording layout does not match the prepared audio.");
    }
    if(auto error = attachCdText(session.get(), settings.text); !error.isEmpty()) {
        return error;
    }
    if(burn::burn_write_opts_set_write_type(options.get(), burn::BURN_WRITE_SAO, burn::BURN_BLOCK_SAO) != 1) {
        return CdDriveManager::tr("The drive does not support session-at-once recording.");
    }

    burn::burn_write_opts_set_multi(options.get(), 0);
    burn::burn_write_opts_set_underrun_proof(options.get(), 1);

    char reasons[BURN_REASONS_LEN]{};
    if(burn::burn_precheck_write(options.get(), disc.get(), reasons, 1) != 1) {
        return CdDriveManager::tr("Cannot start recording. %1").arg(QString::fromLocal8Bit(reasons).trimmed());
    }

    burn::burn_drive_set_speed(info.drive, 0, settings.speed);
    queueFailures();
    if(token.stop_requested()) {
        return CdDriveManager::tr("Recording cancelled before writing started.");
    }

    progress(0, CdDriveManager::tr("Starting recording…"));
    burn::burn_disc_write(options.get(), disc.get());
    return monitorWrite(info.drive, image, token, progress);
}
} // namespace

CdWriterMedia inspectMedia(const QString& driveId)
{
    CdWriterMedia media;
    const auto error = withWriter(driveId, [&](const burn::burn_drive_info& info) {
        media = probeMedia(info);
        media.driveName
            = QStringList{QString::fromLatin1(info.vendor), QString::fromLatin1(info.product)}.join(u' ').simplified();
        return QString{};
    });
    if(!error.isEmpty()) {
        media.status = error;
    }
    return media;
}

QString erase(const QString& driveId, const std::function<CdEraseMode()>& confirm, const CdDriveProgress& progress)
{
    return withWriter(driveId, [&](const burn::burn_drive_info& info) { return eraseDisc(info, confirm, progress); });
}

QString write(const QString& driveId, const CdBurnImage& image, const CdWriteOptions& settings, std::stop_token token,
              const CdDriveProgress& progress)
{
    return withWriter(
        driveId,
        [&](const burn::burn_drive_info& info) {
            if(auto error = probeMedia(info).checkRecording(image.totalSectors(), settings.speed); !error.isEmpty()) {
                return error;
            }
            return recordDisc(info, image, settings, token, progress);
        },
        settings.eject);
}
} // namespace Fooyin::Cdda::Libburn
