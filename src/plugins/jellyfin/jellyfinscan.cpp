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

#include "jellyfinscan.h"

#include <core/constants.h>
#include <utils/async.h>

#include <QDateTime>
#include <QJsonArray>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Fooyin::Jellyfin {
namespace {
QStringList names(const QJsonValue& values, QLatin1StringView type = {})
{
    QStringList result;
    const auto names = values.toArray();
    for(const auto& value : names) {
        const auto object = value.toObject();
        if(!type.isEmpty() && object.value("Type"_L1).toString() != type) {
            continue;
        }
        const auto name = (value.isObject() ? object.value("Name"_L1) : value).toString().trimmed();
        if(!name.isEmpty()) {
            result.push_back(name);
        }
    }
    return result;
}

QString releaseDate(const QJsonObject& item)
{
    const auto year = item.value("ProductionYear"_L1).toInt();
    const auto date = QDateTime::fromString(item.value("PremiereDate"_L1).toString(), Qt::ISODate).date();
    if(!date.isValid() || (year > 0 && date.year() != year)) {
        return year > 0 ? QString::number(year) : QString{};
    }

    // Jellyfin also uses January 1st for tags containing only a year e.g. 0001-01-01
    return date.month() == 1 && date.day() == 1 ? QString::number(date.year()) : date.toString(Qt::ISODate);
}

void readMusicBrainzIds(Track& track, const QJsonObject& ids)
{
    const auto readId = [&](QLatin1StringView field, const QString& tag) {
        if(const auto id = ids.value(field).toString().trimmed(); !id.isEmpty()) {
            track.replaceExtraTag(tag, id);
        }
    };

    readId("MusicBrainzRecording"_L1, u"MUSICBRAINZ_TRACKID"_s);
    readId("MusicBrainzTrack"_L1, u"MUSICBRAINZ_RELEASETRACKID"_s);
    readId("MusicBrainzAlbum"_L1, u"MUSICBRAINZ_ALBUMID"_s);
    readId("MusicBrainzReleaseGroup"_L1, u"MUSICBRAINZ_RELEASEGROUPID"_s);
    readId("MusicBrainzArtist"_L1, u"MUSICBRAINZ_ARTISTID"_s);
    readId("MusicBrainzAlbumArtist"_L1, u"MUSICBRAINZ_ALBUMARTISTID"_s);
}

Track parseTrack(const QJsonObject& item, const QString& uuid)
{
    Track track;
    track.setTitle(item.value("Name"_L1).toString());
    const auto artists = names(item.value("Artists"_L1));
    track.setArtists(artists.isEmpty() ? names(item.value("ArtistItems"_L1)) : artists);
    track.setAlbum(item.value("Album"_L1).toString());

    auto albumArtists = names(item.value("AlbumArtists"_L1));
    if(albumArtists.isEmpty()) {
        if(const auto artist = item.value("AlbumArtist"_L1).toString().trimmed(); !artist.isEmpty()) {
            albumArtists.push_back(artist);
        }
    }
    track.setAlbumArtists(albumArtists);

    const auto genres = names(item.value("Genres"_L1));
    track.setGenres(genres.isEmpty() ? names(item.value("GenreItems"_L1)) : genres);
    track.setComposers(names(item.value("People"_L1), "Composer"_L1));

    const auto number = [&](QLatin1StringView field) {
        const int value = item.value(field).toInt();
        return value > 0 ? QString::number(value) : QString{};
    };

    track.setTrackNumber(number("IndexNumber"_L1));
    track.setDiscNumber(number("ParentIndexNumber"_L1));
    track.setDate(releaseDate(item));

    // Jellyfin already converts measured LUFS to gain relative to −18 LUFS
    track.setRGTrackGain(static_cast<float>(item.value("NormalizationGain"_L1).toDouble(Constants::InvalidGain)));
    track.setRGAlbumGain(static_cast<float>(item.value("AlbumNormalizationGain"_L1).toDouble(Constants::InvalidGain)));

    track.setDuration(static_cast<uint64_t>(std::max<qint64>(0, item.value("RunTimeTicks"_L1).toInteger())) / 10000);

    const auto source = item.value("MediaSources"_L1).toArray().at(0).toObject();
    track.setFileSize(static_cast<uint64_t>(std::max<qint64>(0, source.value("Size"_L1).toInteger())));
    const auto suffix
        = source.value("Container"_L1).toString(item.value("Container"_L1).toString()).section(','_L1, 0, 0);
    if(!suffix.isEmpty()) {
        track.setExtraProperty(QLatin1StringView{Constants::PlaybackSource::Suffix}, suffix);
    }

    auto streams = item.value("MediaStreams"_L1).toArray();
    if(streams.isEmpty()) {
        streams = source.value("MediaStreams"_L1).toArray();
    }

    int bitrate = source.value("Bitrate"_L1).toInt();

    for(const auto& value : std::as_const(streams)) {
        const auto stream = value.toObject();
        if(stream.value("Type"_L1).toString() != "Audio"_L1) {
            continue;
        }
        track.setCodec(stream.value("Codec"_L1).toString());
        track.setCodecProfile(stream.value("Profile"_L1).toString());
        track.setSampleRate(stream.value("SampleRate"_L1).toInt());
        track.setChannels(stream.value("Channels"_L1).toInt());
        track.setBitDepth(stream.value("BitDepth"_L1).toInt());
        if(const int rate = stream.value("BitRate"_L1).toInt(); rate > 0) {
            bitrate = rate;
        }
        break;
    }

    track.setBitrate(std::max(0, bitrate) / 1000);
    readMusicBrainzIds(track, item.value("ProviderIds"_L1).toObject());

    auto tag   = item.value("ImageTags"_L1).toObject().value("Primary"_L1).toString();
    auto cover = item.value("Id"_L1).toString();
    if(tag.isEmpty()) {
        cover = item.value("AlbumId"_L1).toString();
        tag   = item.value("AlbumPrimaryImageTag"_L1).toString();
    }
    if(JellyfinClient::validId(cover) && !tag.isEmpty()) {
        const auto url = librarySourceUrl(u"jellyfin"_s, uuid, cover + u":"_s + tag);
        track.replaceExtraTag(u"COVERART"_s, url.toString(QUrl::FullyEncoded));
    }

    track.setMetadataWasRead(true);
    return track;
}

LibrarySourcePage parseItems(const Response& response, const QString& uuid, bool importStats)
{
    if(!response) {
        return {.error = response.error()};
    }
    if(!response->value("Items"_L1).isArray()) {
        return {.error = JellyfinClient::tr("Invalid Jellyfin track list.")};
    }

    LibrarySourcePage page;
    const auto items = response->value("Items"_L1).toArray();
    for(const auto& value : items) {
        const auto item = value.toObject();
        const auto id   = item.value("Id"_L1).toString();
        if(!JellyfinClient::validId(id) || item.value("Type"_L1).toString() != "Audio"_L1) {
            return {.error = JellyfinClient::tr("Invalid Jellyfin audio item.")};
        }

        const auto data  = item.value("UserData"_L1).toObject();
        const auto loved = data.value("IsFavorite"_L1);

        LibrarySourceEntry entry{.id = id, .track = parseTrack(item, uuid)};
        if(loved.isBool()) {
            entry.loved = loved.toBool();
        }
        if(importStats) {
            const int count = data.value("PlayCount"_L1).toInt();
            if(count > 0) {
                entry.track.setPlayCount(count);
            }

            const auto played = QDateTime::fromString(data.value("LastPlayedDate"_L1).toString(), Qt::ISODateWithMs);
            if(played.isValid() && played.toMSecsSinceEpoch() > 0) {
                entry.track.setLastPlayed(static_cast<uint64_t>(played.toMSecsSinceEpoch()));
            }
        }
        page.entries.push_back(std::move(entry));
    }

    return page;
}
} // namespace

JellyfinScan::JellyfinScan(std::shared_ptr<JellyfinClient> client, QString uuid, QString folder, bool importStats)
    : m_client{std::move(client)}
    , m_uuid{std::move(uuid)}
    , m_folder{std::move(folder)}
    , m_importStats{importStats}
    , m_progress{std::make_shared<Progress>()}
{ }

QFuture<LibrarySourcePage> JellyfinScan::nextPage(std::stop_token token)
{
    if(!JellyfinClient::validId(m_folder)) {
        return Utils::makeReadyFuture(LibrarySourcePage{.error = JellyfinClient::tr("Invalid Jellyfin library.")});
    }

    const auto offset = m_progress->offset;

    QUrlQuery query;
    query.addQueryItem(u"ParentId"_s, m_folder);
    query.addQueryItem(u"StartIndex"_s, QString::number(offset));
    query.addQueryItem(u"Limit"_s, u"250"_s);
    query.addQueryItem(u"SortBy"_s, u"SortName"_s);

    return m_client->items(query, token)
        .then(QtFuture::Launch::Async,
              [progress = m_progress, uuid = m_uuid, importStats = m_importStats, offset,
               token](const Response& response) -> LibrarySourcePage {
                  auto page = parseItems(response, uuid, importStats);
                  if(!page.error.isEmpty()) {
                      return page;
                  }
                  if(token.stop_requested()) {
                      return {.finished = true};
                  }

                  const int total = response->value("TotalRecordCount"_L1).toInt(-1);
                  if(total < 0 || response->value("StartIndex"_L1).toInteger(offset) != offset
                     || (page.entries.empty() && offset < total)) {
                      return {.error = JellyfinClient::tr("Jellyfin returned an incomplete catalogue page.")};
                  }

                  // Indexing can shift tracks across page boundaries
                  // Advance by rows received, including overlaps
                  progress->offset += std::ssize(page.entries);
                  if((progress->total >= 0 && total != progress->total) || progress->offset > total) {
                      progress->stable = false;
                  }
                  progress->total = total;

                  std::erase_if(page.entries,
                                [&](const auto& entry) { return !progress->seen.insert(entry.id).second; });

                  page.finished = progress->offset >= total;
                  // Only a complete, stable scan may remove absent tracks
                  page.authoritative = page.finished && progress->stable && std::ssize(progress->seen) == total;
                  if(!page.finished) {
                      page.continuation = QString::number(progress->offset);
                  }
                  return page;
              });
}

QFuture<LibrarySourcePage> JellyfinScan::readTracks(const std::shared_ptr<JellyfinClient>& client, const QString& uuid,
                                                    const std::vector<QString>& ids, std::stop_token token,
                                                    bool importStats)
{
    if(ids.empty()) {
        return Utils::makeReadyFuture(LibrarySourcePage{.finished = true});
    }
    if(!std::ranges::all_of(ids, JellyfinClient::validId)) {
        return Utils::makeReadyFuture(LibrarySourcePage{.error = JellyfinClient::tr("Invalid Jellyfin track ID.")});
    }

    QUrlQuery query;
    query.addQueryItem(u"Ids"_s, QStringList{ids.begin(), ids.end()}.join(','_L1));

    return client->items(query, token).then(QtFuture::Launch::Async, [uuid, importStats](const Response& response) {
        auto page     = parseItems(response, uuid, importStats);
        page.finished = true;
        return page;
    });
}
} // namespace Fooyin::Jellyfin
