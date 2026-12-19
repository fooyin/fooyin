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

#include "cuemetadata.h"

#include "parsers/cueparser.h"

#include <core/constants.h>
#include <core/coresettings.h>
#include <core/engine/audioloader.h>
#include <core/playlist/playlistparser.h>
#include <utils/stringutils.h>

#include <QBuffer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStringDecoder>
#include <QStringEncoder>

#include <mutex>
#include <ranges>

using namespace Qt::StringLiterals;

constexpr auto OriginalMetadataProperty = "_CUE_ORIGINAL_METADATA";

namespace Fooyin::CueMetadataIO {
namespace {
QString first(const QStringList& values)
{
    return values.isEmpty() ? QString{} : values.front();
}

bool internalTag(const QString& tag)
{
    return tag == "CUESHEET"_L1 || tag.startsWith("CUE_TRACK"_L1);
}

std::optional<size_t> findEntry(const CueDocument& document, const Track& track)
{
    const auto properties  = track.extraProperties();
    const auto* number     = properties.find(QString::fromLatin1(CueTrackNumberProperty));
    const QString expected = number ? *number : track.trackNumber();

    std::optional<size_t> found;
    for(size_t i{0}; i < document.tracks().size(); ++i) {
        if(document.tracks()[i].number.toInt() == expected.toInt()) {
            if(found) {
                return {};
            }
            found = i;
        }
    }
    return found;
}

QByteArray encodeCueText(const QString& text, const QByteArray& encoding, bool writeBom)
{
    auto flags = QStringConverter::Flags{QStringConverter::Flag::Stateless};
    if(writeBom) {
        flags |= QStringConverter::Flag::WriteBom;
    }

    if(!encoding.isEmpty()) {
        QStringEncoder encoder{encoding.constData(), flags};
        QStringDecoder decoder{encoding.constData(), QStringConverter::Flag::Stateless};
        if(encoder.isValid() && decoder.isValid()) {
            const QByteArray encoded = encoder(text);
            if(!encoder.hasError() && QString{decoder(encoded)} == text && !decoder.hasError()) {
                return encoded;
            }
        }
    }

    QStringEncoder utf8{QStringConverter::Utf8, flags};
    return utf8(text);
}
} // namespace

CueMetadata fromTrack(const Track& track)
{
    CueMetadata result{
        {u"TITLE"_s, {track.title()}},
        {u"ARTIST"_s, track.artists()},
        {u"ALBUM"_s, {track.album()}},
        {u"ALBUMARTIST"_s, track.albumArtists()},
        {u"GENRE"_s, track.genres()},
        {u"COMPOSER"_s, track.composers()},
        {u"PERFORMER"_s, track.performers()},
        {u"COMMENT"_s, {track.comment()}},
        {u"DATE"_s, {track.date()}},
        {u"TRACKNUMBER"_s, {track.trackNumber()}},
        {u"TRACKTOTAL"_s, {track.trackTotal()}},
        {u"DISCNUMBER"_s, {track.discNumber()}},
        {u"DISCTOTAL"_s, {track.discTotal()}},
    };

    const auto tags = track.extraTags();
    for(const auto& [name, values] : tags) {
        if(!internalTag(name)) {
            result.insert_or_assign(name, values);
        }
    }
    if(track.hasTrackGain()) {
        result[u"REPLAYGAIN_TRACK_GAIN"_s] = {QString::number(track.rgTrackGain(), 'f', 2)};
    }
    if(track.hasTrackPeak()) {
        result[u"REPLAYGAIN_TRACK_PEAK"_s] = {QString::number(track.rgTrackPeak(), 'g', 9)};
    }
    if(track.hasAlbumGain()) {
        result[u"REPLAYGAIN_ALBUM_GAIN"_s] = {QString::number(track.rgAlbumGain(), 'f', 2)};
    }
    if(track.hasAlbumPeak()) {
        result[u"REPLAYGAIN_ALBUM_PEAK"_s] = {QString::number(track.rgAlbumPeak(), 'g', 9)};
    }

    return result;
}

void storeOriginalMetadata(Track& track)
{
    QJsonObject metadata;

    const auto cueMetadata = fromTrack(track);
    for(const auto& [field, values] : cueMetadata) {
        metadata.insert(field, QJsonArray::fromStringList(values));
    }
    track.setExtraProperty(QString::fromLatin1(OriginalMetadataProperty),
                           QString::fromUtf8(QJsonDocument{metadata}.toJson(QJsonDocument::Compact)));
}

void apply(Track& track, const CueMetadata& metadata, bool onlyMissing)
{
    const auto current = onlyMissing ? fromTrack(track) : CueMetadata{};
    for(const auto& [field, values] : metadata) {
        const auto existing = current.find(field);
        if(onlyMissing && existing != current.end() && !existing->second.isEmpty()
           && !first(existing->second).isEmpty()) {
            continue;
        }

        const QString value = first(values);
        if(field == "TITLE"_L1) {
            track.setTitle(value);
        }
        else if(field == "ARTIST"_L1) {
            track.setArtists(values);
        }
        else if(field == "ALBUM"_L1) {
            track.setAlbum(value);
        }
        else if(field == "ALBUMARTIST"_L1) {
            track.setAlbumArtists(values);
        }
        else if(field == "GENRE"_L1) {
            track.setGenres(values);
        }
        else if(field == "COMPOSER"_L1) {
            track.setComposers(values);
        }
        else if(field == "PERFORMER"_L1) {
            track.setPerformers(values);
        }
        else if(field == "COMMENT"_L1) {
            track.setComment(value);
        }
        else if(field == "DATE"_L1) {
            track.setDate(value);
        }
        else if(field == "TRACKNUMBER"_L1 || field == "TRACK"_L1) {
            track.setTrackNumber(value);
        }
        else if(field == "TRACKTOTAL"_L1) {
            track.setTrackTotal(value);
        }
        else if(field == "DISCNUMBER"_L1 || field == "DISC"_L1) {
            track.setDiscNumber(value);
        }
        else if(field == "DISCTOTAL"_L1) {
            track.setDiscTotal(value);
        }
        else if(field.startsWith("REPLAYGAIN_"_L1)) {
            bool ok{false};
            const float number = value.section(u' ', 0, 0).toFloat(&ok);
            if(ok || value.isEmpty()) {
                if(field == "REPLAYGAIN_TRACK_GAIN"_L1) {
                    track.setRGTrackGain(ok ? number : Constants::InvalidGain);
                }
                else if(field == "REPLAYGAIN_TRACK_PEAK"_L1) {
                    track.setRGTrackPeak(ok ? number : Constants::InvalidPeak);
                }
                else if(field == "REPLAYGAIN_ALBUM_GAIN"_L1) {
                    track.setRGAlbumGain(ok ? number : Constants::InvalidGain);
                }
                else if(field == "REPLAYGAIN_ALBUM_PEAK"_L1) {
                    track.setRGAlbumPeak(ok ? number : Constants::InvalidPeak);
                }
            }
        }
        else if(Track::isExtraTag(field) && !internalTag(field)) {
            track.replaceExtraTag(field, values);
        }
    }
}

CueEditDestination editDestination(const Track& track)
{
    const auto properties     = track.extraProperties();
    const auto* overrideValue = properties.find(QString::fromLatin1(CueEditDestinationProperty));

    const FySettings settings;
    const int choice = overrideValue ? overrideValue->toInt()
                                     : settings.value(QString::fromLatin1(CueEditDestinationKey), 0).toInt();
    if(choice == static_cast<int>(CueEditDestination::AudioFiles)) {
        return CueEditDestination::AudioFiles;
    }
    if(choice == static_cast<int>(CueEditDestination::CueSheet)) {
        return CueEditDestination::CueSheet;
    }

    const auto* kind = properties.find(QString::fromLatin1(CueSourceKindProperty));
    return kind && *kind == QString::number(static_cast<int>(CueSourceKind::IndividualFile))
             ? CueEditDestination::AudioFiles
             : CueEditDestination::CueSheet;
}

void setEditDestination(Track& track, CueEditDestination destination)
{
    const QString key = QString::fromLatin1(CueEditDestinationProperty);
    if(!track.hasCue() || destination == CueEditDestination::Automatic) {
        track.removeExtraProperty(key);
    }
    else {
        track.setExtraProperty(key, QString::number(static_cast<int>(destination)));
    }
}

bool canWrite(const AudioLoader& loader, const Track& track)
{
    if(track.isInArchive() || track.isRemote()) {
        return false;
    }

    if(editDestination(track) == CueEditDestination::AudioFiles) {
        const auto properties = track.extraProperties();
        const auto* kind      = properties.find(QString::fromLatin1(CueSourceKindProperty));
        if(!kind || *kind != QString::number(static_cast<int>(CueSourceKind::IndividualFile))) {
            return false;
        }

        Track source{track};
        source.setCuePath({});
        return loader.canWriteMetadata(source);
    }

    if(track.hasEmbeddedCue()) {
        const Track source{track.filepath(), track.subsong(), track.metadataStore()};
        return loader.canWriteMetadata(source);
    }

    const QFileInfo file{track.cuePath()};
    return file.isFile() && file.isWritable() && QFileInfo{file.absolutePath()}.isWritable();
}

bool write(const AudioLoader& loader, const Track& track, AudioReader::WriteOptions options)
{
    if(!canWrite(loader, track)) {
        return false;
    }

    if(editDestination(track) == CueEditDestination::AudioFiles) {
        QFile cue{track.cuePath()};
        if(!cue.open(QIODevice::ReadOnly)) {
            return false;
        }

        const auto document = CueDocument::parse(QString::fromUtf8(PlaylistParser::toUtf8(&cue)));
        const auto entry    = findEntry(document, track);
        if(!entry || document.sourceKind(*entry) != CueSourceKind::IndividualFile) {
            return false;
        }

        Track source{track};
        source.setCuePath({});
        return loader.writeTrackMetadata(source, options);
    }

    if(!options.testFlag(AudioReader::Metadata)) {
        return true;
    }

    // Several tracks may share a sheet. Read the latest version for every edit and serialise replacements.
    static std::mutex writeMutex;
    const std::scoped_lock lock{writeMutex};

    Track parent{track.filepath(), track.subsong(), track.metadataStore()};
    QFile file{track.cuePath()};
    QFileDevice::Permissions permissions{};
    QDateTime modified;

    Utils::DecodedText decoded;
    bool writeBom{false};
    if(track.hasEmbeddedCue()) {
        if(!loader.readTrackMetadata(parent)) {
            return false;
        }

        const auto sheets = parent.extraTag(u"CUESHEET"_s);
        if(sheets.size() != 1) {
            return false;
        }

        decoded.text = sheets.front();
    }
    else {
        if(!file.open(QIODevice::ReadOnly)) {
            return false;
        }

        permissions = file.permissions();
        modified    = file.fileTime(QFileDevice::FileModificationTime);

        const auto content = file.readAll();
        writeBom           = QStringConverter::encodingForData(content).has_value();

        const FySettings settings;
        decoded = Utils::decodeTextWithEncoding(
            content,
            {.preferredFallbackEncoding
             = settings.value(QString::fromLatin1(Utils::PreferredFallbackEncodingSetting)).toString().toLatin1()},
            false);
        file.close();
    }

    auto document    = CueDocument::parse(decoded.text);
    const auto entry = findEntry(document, track);
    if(!entry) {
        return false;
    }

    QByteArray data = decoded.text.toUtf8();
    QBuffer buffer{&data};
    if(!buffer.open(QIODevice::ReadOnly)) {
        return false;
    }

    PlaylistParser::ReadPlaylistEntry readEntry;
    readEntry.readTrack = [&loader](const Track& source) {
        Track loaded{source};
        (void)loader.readTrackMetadata(loaded);
        return loaded;
    };

    CueParser parser;
    const auto original = parser.readPlaylist(
        &buffer, track.hasEmbeddedCue() ? track.filepath() : track.cuePath(),
        track.hasEmbeddedCue() ? QDir{} : QFileInfo{track.cuePath()}.absoluteDir(), readEntry, false);
    const auto originalTrack = std::ranges::find_if(original, [&track](const Track& candidate) {
        const auto props       = candidate.extraProperties();
        const auto* number     = props.find(QString::fromLatin1(CueTrackNumberProperty));
        const auto targetProps = track.extraProperties();
        const auto* target     = targetProps.find(QString::fromLatin1(CueTrackNumberProperty));
        return number && number->toInt() == (target ? *target : track.trackNumber()).toInt()
            && candidate.filepath() == track.filepath();
    });
    if(originalTrack == original.end()) {
        return false;
    }

    auto before           = fromTrack(*originalTrack);
    const auto properties = track.extraProperties();
    if(const auto* saved = properties.find(QString::fromLatin1(OriginalMetadataProperty))) {
        if(const auto metadata = QJsonDocument::fromJson(saved->toUtf8()); metadata.isObject()) {
            before.clear();
            const auto object = metadata.object();
            for(auto it = object.begin(); it != object.end(); ++it) {
                QStringList values;
                for(const auto& value : it.value().toArray()) {
                    values.append(value.toString());
                }
                before[it.key()] = values;
            }
        }
    }

    const auto after = fromTrack(track);
    CueMetadata changes;
    for(const auto& [field, values] : after) {
        const auto previous = before.find(field);
        if(previous == before.end() || previous->second != values) {
            changes[field] = values;
        }
    }
    for(const auto& field : before | std::views::keys) {
        if(!after.contains(field)) {
            changes[field] = {};
        }
    }
    if(changes.empty()) {
        return true;
    }

    const auto scope = CueMetadataScope::fromSettings();
    if(!document.updateTrack(*entry, changes, scope)) {
        return false;
    }

    if(track.hasEmbeddedCue()) {
        parent.replaceExtraTag(u"CUESHEET"_s, document.text());
        static const QRegularExpression overridePattern{u"^CUE_TRACK(\\d+)_(.+)$"_s};
        for(const auto& [name, values] : parent.extraTags()) {
            const auto match = overridePattern.match(name);
            if(match.hasMatch() && changes.contains(match.captured(2))
               && (scope.isGlobalField(match.captured(2))
                   || match.captured(1).toInt() == document.tracks()[*entry].number.toInt())) {
                parent.removeExtraTag(name);
            }
        }
        return loader.writeTrackMetadata(parent, options & ~AudioReader::Rating & ~AudioReader::Playcount);
    }

    QSaveFile output{track.cuePath()};
    output.setDirectWriteFallback(false);
    if(!output.open(QIODevice::WriteOnly)) {
        return false;
    }
    if(!output.setPermissions(permissions)) {
        return false;
    }

    const auto encoded = encodeCueText(document.text(), decoded.encoding, writeBom);
    if(output.write(encoded) != encoded.size() || !output.commit()) {
        return false;
    }

    if((options.testFlag(AudioReader::PreserveTimestamps) && modified.isValid())
       && (!file.open(QIODevice::ReadWrite) || !file.setFileTime(modified, QFileDevice::FileModificationTime))) {
        return false;
    }
    return true;
}
} // namespace Fooyin::CueMetadataIO
