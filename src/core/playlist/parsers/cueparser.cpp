/*
 * Fooyin
 * Copyright © 2024, Luke Taylor <luket@pm.me>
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

#include "cueparser.h"

#include <core/constants.h>
#include <core/coresettings.h>
#include <core/playlist/cuedocument.h>
#include <core/playlist/cuemetadata.h>

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QRegularExpression>

#include <map>

Q_LOGGING_CATEGORY(CUE, "fy.cue")

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
QString resolveFile(const QString& name, const QDir& dir, const PlaylistParser::ReadPlaylistEntry& readEntry)
{
    QString path = QDir::isAbsolutePath(name) ? QDir::cleanPath(name) : QDir::cleanPath(dir.absoluteFilePath(name));
    if(QFile::exists(path)) {
        return path;
    }

    const QFileInfo info{path};
    const QDir parent = info.absoluteDir();
    const auto files  = parent.entryList(QDir::Files);
    for(const auto& candidate : files) {
        if(candidate.compare(info.fileName(), Qt::CaseInsensitive) == 0) {
            return parent.absoluteFilePath(candidate);
        }
    }

    for(const auto& candidate : files) {
        const QFileInfo alternative{candidate};
        if(alternative.suffix().compare("cue"_L1, Qt::CaseInsensitive) != 0
           && alternative.completeBaseName().compare(info.completeBaseName(), Qt::CaseInsensitive) == 0
           && (!readEntry.canLoadTrack || readEntry.canLoadTrack(Track{parent.absoluteFilePath(candidate)}))) {
            return parent.absoluteFilePath(candidate);
        }
    }

    return path;
}

void applyEmbeddedCueTrackTags(const Track& sourceTrack, TrackList& tracks)
{
    static const QRegularExpression tagPattern{u"^CUE_TRACK(\\d+)_(.+)$"_s, QRegularExpression::CaseInsensitiveOption};

    std::map<int, CueMetadata> overrides;
    for(const auto& [tag, values] : sourceTrack.extraTags()) {
        const auto match = tagPattern.match(tag);
        if(match.hasMatch() && !values.empty()) {
            overrides[match.captured(1).toInt()][match.captured(2).toUpper()] = values;
        }
    }

    for(auto& track : tracks) {
        const auto inherited = track.extraTags();
        track.clearExtraTags();
        for(const auto& [tag, values] : inherited) {
            if(!tagPattern.match(tag).hasMatch()) {
                track.addExtraTag(tag, values);
            }
        }

        const auto properties = track.extraProperties();
        const auto* number    = properties.find(QString::fromLatin1(CueTrackNumberProperty));
        if(const auto entry = overrides.find(number ? number->toInt() : track.trackNumber().toInt());
           entry != overrides.end()) {
            CueMetadata metadata{entry->second};
            metadata.erase(u"TRACK"_s);
            metadata.erase(u"TRACKNUMBER"_s);
            CueMetadataIO::apply(track, metadata);
        }
    }
}
} // namespace

QString CueParser::name() const
{
    return u"CUE"_s;
}

QStringList CueParser::supportedExtensions() const
{
    return {u"cue"_s};
}

bool CueParser::saveIsSupported() const
{
    return false;
}

size_t CueParser::countEntries(QIODevice* device, const QString&, const QDir&) const
{
    return CueDocument::parse(QString::fromUtf8(toUtf8(device))).tracks().size();
}

TrackList CueParser::readPlaylist(QIODevice* device, const QString& filepath, const QDir& dir,
                                  const ReadPlaylistEntry& readEntry, bool skipNotFound)
{
    const FySettings settings;
    const int choice    = settings.value(QString::fromLatin1(CueMetadataPriorityKey), 0).toInt();
    const auto priority = choice >= 0 && choice <= static_cast<int>(CueMetadataPriority::CueSheet)
                            ? static_cast<CueMetadataPriority>(choice)
                            : CueMetadataPriority::Automatic;
    return readPlaylist(device, filepath, dir, readEntry, skipNotFound, priority);
}

TrackList CueParser::readPlaylist(QIODevice* device, const QString& filepath, const QDir& dir,
                                  const ReadPlaylistEntry& readEntry, bool skipNotFound, CueMetadataPriority priority)
{
    const bool embedded = dir.path() == "."_L1;
    const auto document = CueDocument::parse(QString::fromUtf8(toUtf8(device)));

    std::map<QString, Track> sources;

    std::vector<QString> paths;
    paths.reserve(document.tracks().size());
    for(const auto& entry : document.tracks()) {
        paths.push_back(embedded ? filepath : resolveFile(entry.file, dir, readEntry));
    }

    CueMetadata album{document.metadata()};
    const bool trackArtists = std::ranges::any_of(
        document.tracks(), [](const auto& entry) { return entry.metadata.contains(u"ARTIST"_s); });
    if(!trackArtists) {
        if(const auto performer = album.find(u"ALBUMARTIST"_s); performer != album.end()) {
            album[u"ARTIST"_s] = performer->second;
            album.erase(performer);
        }
    }

    const auto modified        = QFileInfo{filepath}.lastModified();
    const uint64_t cueModified = modified.isValid() ? static_cast<uint64_t>(modified.toMSecsSinceEpoch()) : 0;

    TrackList tracks;
    for(size_t i{0}; i < document.tracks().size(); ++i) {
        if(readEntry.cancel) {
            return {};
        }

        const auto& entry = document.tracks()[i];
        if(!entry.index01 || (!embedded && entry.file.isEmpty())
           || entry.type.compare("AUDIO"_L1, Qt::CaseInsensitive) != 0) {
            continue;
        }

        const auto& path = paths[i];
        if(!embedded && skipNotFound && !QFile::exists(path)) {
            continue;
        }

        auto source = sources.find(path);
        if(source == sources.end()) {
            Track loaded = readEntry.readTrack(Track{path});
            if(readEntry.cancel) {
                return {};
            }
            if(!loaded.metadataWasRead() && readEntry.canLoadTrack && !readEntry.canLoadTrack(loaded)) {
                loaded.setIsEnabled(false);
            }
            source = sources.emplace(path, std::move(loaded)).first;
        }

        const bool individual = !embedded && *entry.index01 == 0 && std::ranges::count(paths, path) == 1;
        const auto kind       = embedded   ? CueSourceKind::Embedded
                              : individual ? CueSourceKind::IndividualFile
                                           : CueSourceKind::SharedFile;
        const bool preferFiles
            = priority == CueMetadataPriority::AudioFiles || (priority == CueMetadataPriority::Automatic && individual);

        CueMetadata metadata{album};
        for(const auto& [field, values] : entry.metadata) {
            metadata.insert_or_assign(field, values);
        }
        metadata[u"TRACKNUMBER"_s] = {entry.number};

        Track track{source->second};
        CueMetadataIO::apply(track, metadata, preferFiles);

        if(!individual) {
            track.setTrackNumber(entry.number);
        }
        track.setCuePath(embedded ? u"Embedded"_s : filepath);
        track.setOffset(*entry.index01 * 1000 / 75);
        track.setExtraProperty(QString::fromLatin1(Constants::CueIndex01Sector), QString::number(*entry.index01));
        track.setExtraProperty(QString::fromLatin1(CueTrackNumberProperty), entry.number);
        track.setExtraProperty(QString::fromLatin1(CueSourceKindProperty), QString::number(static_cast<int>(kind)));
        track.setModifiedTime(std::max(track.modifiedTime(), cueModified));
        if(track.duration() > track.offset()) {
            track.setDuration(track.duration() - track.offset());
        }

        tracks.push_back(std::move(track));
    }

    for(size_t i{0}; i + 1 < tracks.size(); ++i) {
        auto& current    = tracks[i];
        const auto& next = tracks[i + 1];
        if(current.filepath() == next.filepath() && current.offset() < next.offset()) {
            current.setDuration(next.offset() - current.offset());
            const auto properties = next.extraProperties();
            if(const auto* end = properties.find(QString::fromLatin1(Constants::CueIndex01Sector))) {
                current.setExtraProperty(QString::fromLatin1(Constants::CueEndSector), *end);
            }
        }
    }

    if(embedded && !sources.empty()) {
        applyEmbeddedCueTrackTags(sources.begin()->second, tracks);
    }

    for(auto& track : tracks) {
        CueMetadataIO::storeOriginalMetadata(track);
    }

    return tracks;
}
} // namespace Fooyin
