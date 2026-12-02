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

#include "cuewriter.h"

#include <QFileInfo>

using namespace Qt::StringLiterals;

namespace Fooyin::CueWriter {
namespace {
QString quotedValue(QString value)
{
    value.replace(u'"', u'\'');
    value.replace(u'\r', u' ');
    value.replace(u'\n', u' ');
    value.remove(QChar{0});
    return u'"' + value + u'"';
}

QString indexTime(uint64_t sector)
{
    return u"%1:%2:%3"_s.arg(sector / 4500, 2, 10, QChar{u'0'})
        .arg((sector / 75) % 60, 2, 10, QChar{u'0'})
        .arg(sector % 75, 2, 10, QChar{u'0'});
}
} // namespace

std::expected<QByteArray, QString> generate(const QString& filename, const TrackList& tracks,
                                            std::span<const uint64_t> startFrames, int sampleRate, bool writeMetadata,
                                            std::span<const std::optional<uint64_t>> pregapFrames)
{
    if(tracks.empty() || tracks.size() > 99 || tracks.size() != startFrames.size() || sampleRate <= 0
       || startFrames.front() != 0 || (!pregapFrames.empty() && pregapFrames.size() != tracks.size())) {
        return std::unexpected{u"Invalid track layout for CUE sheet"_s};
    }
    if(filename.contains(u'"') || filename.contains(u'\r') || filename.contains(u'\n') || filename.contains(QChar{0})) {
        return std::unexpected{u"Output filename cannot be represented in a CUE sheet"_s};
    }

    const QString extension = QFileInfo{filename}.suffix().toLower();
    // Formats without a dedicated CUE file type use WAVE, as with FLAC
    QString fileType{u"WAVE"_s};
    if(extension == "mp3"_L1) {
        fileType = u"MP3"_s;
    }
    else if(extension == "aif"_L1 || extension == "aiff"_L1 || extension == "aifc"_L1) {
        fileType = u"AIFF"_s;
    }

    QString sheet;

    const auto addField = [&sheet](const QString& indent, const QString& name, const QString& value) {
        if(!value.isEmpty()) {
            sheet += indent + name + u' ' + quotedValue(value) + u"\r\n"_s;
        }
    };

    const Track& album = tracks.front();
    const QString albumArtist
        = album.hasAlbumArtists() ? album.albumArtistsJoined(u"; "_s) : album.artistsJoined(u"; "_s);
    if(writeMetadata) {
        addField({}, u"REM GENRE"_s, album.genresJoined(u"; "_s));
        addField({}, u"REM DATE"_s, album.date());
        addField({}, u"REM DISCNUMBER"_s, album.discNumber());
        addField({}, u"PERFORMER"_s, albumArtist);
        addField({}, u"TITLE"_s, album.album());
    }

    sheet += u"FILE "_s + quotedValue(filename) + u' ' + fileType + u"\r\n"_s;

    uint64_t previousSector{0};
    const auto rate = static_cast<uint64_t>(sampleRate);
    for(size_t i{0}; i < tracks.size(); ++i) {
        const uint64_t frames = startFrames[i];
        if(frames / rate >= 60'000) {
            return std::unexpected{u"CUE track position is too large"_s};
        }

        const uint64_t sector = ((frames / rate) * 75) + ((((frames % rate) * 75) + (rate / 2)) / rate);
        if(sector >= 4500ULL * 1000 || (i > 0 && sector <= previousSector)) {
            return std::unexpected{u"Track boundaries cannot be represented in a CUE sheet"_s};
        }

        sheet += u"  TRACK %1 AUDIO\r\n"_s.arg(i + 1, 2, 10, QChar{u'0'});

        if(writeMetadata) {
            const Track& track = tracks[i];
            addField(u"    "_s, u"TITLE"_s, track.title());

            const QString artist = track.artistsJoined(u"; "_s);
            if(artist != albumArtist) {
                addField(u"    "_s, u"PERFORMER"_s, artist);
            }
            addField(u"    "_s, u"SONGWRITER"_s, track.composers().join(u"; "_s));
        }

        if(!pregapFrames.empty() && pregapFrames[i]) {
            const uint64_t gapFrame = *pregapFrames[i];
            if(i == 0 || gapFrame < startFrames[i - 1] || gapFrame >= frames) {
                return std::unexpected{u"Invalid pregap position for CUE sheet"_s};
            }

            const uint64_t gapSector = ((gapFrame / rate) * 75) + ((((gapFrame % rate) * 75) + (rate / 2)) / rate);
            if(gapSector < previousSector || gapSector >= sector) {
                return std::unexpected{u"Pregap boundaries cannot be represented in a CUE sheet"_s};
            }

            sheet += u"    INDEX 00 "_s + indexTime(gapSector) + u"\r\n"_s;
        }

        sheet += u"    INDEX 01 "_s + indexTime(sector) + u"\r\n"_s;
        previousSector = sector;
    }

    return sheet.toUtf8();
}
} // namespace Fooyin::CueWriter
