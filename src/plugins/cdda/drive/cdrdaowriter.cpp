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

#include "cdrdaowriter.h"

#include "cdburnimage.h"
#include "cddadrivemanager.h"
#include "cdwritermedia.h"

#include <QFile>
#include <QProcess>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>
#include <cstring>

using namespace Qt::StringLiterals;

namespace Fooyin::Cdda {
namespace {
QByteArray sectorTime(int sectors)
{
    return QString::asprintf("%02d:%02d:%02d", sectors / (60 * SectorsPerSecond), sectors / SectorsPerSecond % 60,
                             sectors % SectorsPerSecond)
        .toLatin1();
}

QByteArray textValue(const QString& value)
{
    // Octal escapes keep CD-Text independent of the TOC file encoding and quoting rules
    QByteArray result;
    const auto latinValue = value.toLatin1();
    for(const unsigned char c : latinValue) {
        if(c < 32 || c > 126 || c == '"' || c == '\\') {
            result += QString::asprintf("\\%03o", c).toLatin1();
        }
        else {
            result += static_cast<char>(c);
        }
    }
    return result;
}

void appendText(QByteArray& toc, const CdTextFields& fields, bool disc)
{
    toc += "CD_TEXT {\n";
    if(disc) {
        toc += "  LANGUAGE_MAP { 0 : EN }\n";
    }
    toc += "  LANGUAGE 0 {\n    TITLE \"" + textValue(fields.title) + "\"\n    PERFORMER \""
         + textValue(fields.performer) + "\"\n  }\n}\n";
}

QString writeToc(const CdBurnImage& image, const CdText& text)
{
    QByteArray toc{"CD_DA\n"};
    if(!text.empty()) {
        appendText(toc, text.disc, true);
    }

    for(size_t i{0}; i < image.trackStarts.size(); ++i) {
        toc += "\nTRACK AUDIO\n";
        if(!text.empty()) {
            const auto entry = text.tracks.find(static_cast<int>(i + 1));
            if(entry == text.tracks.end()) {
                return CdDriveManager::tr("Could not set CD-Text for track %1.").arg(i + 1);
            }
            appendText(toc, entry->second, false);
        }

        if(i > 0 && image.pauseSectors > 0) {
            toc += "PREGAP " + sectorTime(image.pauseSectors) + '\n';
        }

        const int start = image.trackStarts[i];
        const int end   = i + 1 < image.trackStarts.size() ? image.trackStarts[i + 1] : image.audioSectors;
        toc += "FILE \"audio.pcm\" " + sectorTime(start) + ' ' + sectorTime(end - start) + '\n';
    }

    QFile file{image.directory.filePath(u"disc.toc"_s)};
    if(!file.open(QIODevice::WriteOnly) || file.write(toc) != toc.size() || !file.flush()) {
        return CdDriveManager::tr("Could not write the cdrdao TOC file. %1").arg(file.errorString());
    }
    return {};
}

void readProgress(QByteArray& buffer, bool simulate, const CdDriveProgress& progress)
{
    // cdrdao --remote sends a sync marker followed by native ints
    // Only the first five fields are needed
    static constexpr int leadIn    = 3;
    static constexpr int trackData = 4;
    static constexpr int leadOut   = 5;

    static const auto marker = "\xff\x00\xff\x00"_ba;

    struct Message
    {
        int phase{0};
        int tracks{0};
        int track{0};
        int trackProgress{0};
        int totalProgress{0};
    };

    while(true) {
        const auto start = buffer.indexOf(marker);
        if(start < 0) {
            buffer = buffer.right(marker.size() - 1);
            return;
        }

        const auto offset = start + marker.size();
        if(buffer.size() - offset < static_cast<qsizetype>(sizeof(Message))) {
            return;
        }

        Message msg{};
        std::memcpy(&msg, buffer.constData() + offset, sizeof(msg));
        buffer.remove(0, offset + sizeof(msg));

        switch(msg.phase) {
            case leadIn:
                progress(1, simulate ? CdDriveManager::tr("Simulating the lead-in…")
                                     : CdDriveManager::tr("Writing the lead-in…"));
                break;
            case trackData:
                progress(std::clamp(msg.totalProgress / 10, 2, 98),
                         (simulate ? CdDriveManager::tr("Simulating track %1 of %2")
                                   : CdDriveManager::tr("Writing track %1 of %2"))
                             .arg(msg.track)
                             .arg(msg.tracks));
                break;
            case leadOut:
                progress(100, simulate ? CdDriveManager::tr("Simulating the lead-out…")
                                       : CdDriveManager::tr("Finalising disc…"));
                break;
            default:
                break;
        }
    }
}
} // namespace

QString blankCdRw(const QString& driveId, CdEraseMode mode)
{
    if(mode == CdEraseMode::Cancel) {
        return CdDriveManager::tr("Erasing cancelled.");
    }

    const auto cdrdao = QStandardPaths::findExecutable(u"cdrdao"_s);
    if(cdrdao.isEmpty()) {
        return CdDriveManager::tr("Could not find cdrdao.");
    }

    QProcess process;
    process.start(cdrdao, {u"blank"_s, u"--device"_s, driveId, u"--blank-mode"_s,
                           mode == CdEraseMode::Quick ? u"minimal"_s : u"full"_s});
    if(!process.waitForStarted()) {
        return CdDriveManager::tr("Could not start cdrdao. %1").arg(process.errorString());
    }

    process.closeWriteChannel();

    // Blanking can't be interrupted
    // Its remote progress is a repeating timer
    if(!process.waitForFinished(-1) || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        const auto detail
            = QString::fromLocal8Bit(process.readAllStandardError()).trimmed().section(u'\n', -1).simplified();
        return CdDriveManager::tr("Could not erase the CD-RW. %1").arg(detail).trimmed();
    }
    return {};
}

QString runCdrdao(const QString& driveId, const CdBurnImage& image, const CdWriteOptions& settings,
                  std::stop_token token, const CdDriveProgress& progress)
{
    if(auto error = writeToc(image, settings.text); !error.isEmpty()) {
        return error;
    }

    const auto media = inspectCdrdaoMedia(driveId);
    if(auto error = media.checkRecording(image.totalSectors(), settings.speed); !error.isEmpty()) {
        return error;
    }

    if(token.stop_requested()) {
        return settings.simulate ? CdDriveManager::tr("Simulation cancelled.")
                                 : CdDriveManager::tr("Recording cancelled before writing started.");
    }

    const auto cdrdao = QStandardPaths::findExecutable(u"cdrdao"_s);
    if(cdrdao.isEmpty()) {
        return CdDriveManager::tr("Could not find cdrdao.");
    }
    // Use stdout for remote progress
    // The prepared raw PCM is little-endian
    QStringList args{settings.simulate ? u"simulate"_s : u"write"_s,
                     u"--device"_s,
                     driveId,
                     u"--remote"_s,
                     u"1"_s,
                     u"--swap"_s,
                     u"-n"_s};
    if(settings.speed > 0) {
        const auto speed = std::lround(settings.speed * 1000.0 / (BytesPerSector * SectorsPerSecond));
        args << u"--speed"_s << QString::number(speed);
    }
    if(!settings.simulate && settings.eject) {
        args << u"--eject"_s;
    }
    args << u"disc.toc"_s;

    QProcess process;
    process.setWorkingDirectory(image.directory.path());
    process.start(cdrdao, args);
    if(!process.waitForStarted()) {
        return CdDriveManager::tr("Could not start cdrdao. %1").arg(process.errorString());
    }

    process.closeWriteChannel();

    QByteArray buffer;
    QByteArray diagnostics;
    bool terminationRequested{false};
    while(process.state() != QProcess::NotRunning) {
        if(token.stop_requested() && !terminationRequested) {
            process.terminate();
            terminationRequested = true;
        }
        process.waitForFinished(100);
        buffer += process.readAllStandardOutput();
        readProgress(buffer, settings.simulate, progress);
        diagnostics += process.readAllStandardError();
        diagnostics = diagnostics.right(4096);
    }

    if(process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0) {
        // A late termination request can race with successful finalisation
        return {};
    }
    const auto detail = QString::fromLocal8Bit(diagnostics).trimmed().section(u'\n', -1).simplified();
    if(terminationRequested) {
        // cdrdao uses the same exit code for cancellation and write failures
        const auto message
            = settings.simulate
                ? CdDriveManager::tr("Simulation stopped after cancellation was requested.")
                : CdDriveManager::tr("Recording stopped after cancellation was requested. The disc may be unusable.");
        return detail.isEmpty() ? message : message + u'\n' + detail;
    }
    if(process.exitStatus() != QProcess::NormalExit) {
        return CdDriveManager::tr("cdrdao stopped unexpectedly. %1").arg(detail).trimmed();
    }
    return detail.isEmpty() ? CdDriveManager::tr("cdrdao exited with code %1.").arg(process.exitCode())
                            : (settings.simulate ? CdDriveManager::tr("Simulation failed. %1")
                                                 : CdDriveManager::tr("Recording failed. %1"))
                                  .arg(detail);
}
} // namespace Fooyin::Cdda
