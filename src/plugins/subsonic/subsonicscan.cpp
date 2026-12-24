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

#include "subsonicscan.h"

#include "subsonicclient.h"

#include <core/constants.h>
#include <utils/async.h>

#include <QDateTime>
#include <QJsonArray>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <set>

using namespace Qt::StringLiterals;

constexpr auto PageSize = 250;

namespace Fooyin::Subsonic {
namespace {
qint64 integerValue(const QJsonObject& object, QLatin1StringView key)
{
    const auto value = object.value(key);
    return value.isString() ? value.toString().toLongLong() : value.toInteger();
}

double realValue(const QJsonObject& object, QLatin1StringView key)
{
    const auto value = object.value(key);
    return value.isString() ? value.toString().toDouble() : value.toDouble();
}

QStringList names(const QJsonObject& object, QLatin1StringView multiple, QLatin1StringView single)
{
    const auto values = object.value(multiple).toArray();

    QStringList result;
    for(const auto& value : values) {
        if(const auto name = value.toObject().value("name"_L1).toString(); !name.isEmpty()) {
            result.push_back(name);
        }
    }
    if(result.empty()) {
        if(const auto name = object.value(single).toString(); !name.isEmpty()) {
            result.push_back(name);
        }
    }
    return result;
}

QFuture<Response> request(const SubsonicScanContext& context, const QString& method, QUrlQuery query,
                          std::stop_token token)
{
    if(!context.remoteId.isEmpty()
       && (method == "search3"_L1 || method == "getIndexes"_L1 || method == "getAlbumList2"_L1)) {
        query.addQueryItem(u"musicFolderId"_s, context.remoteId);
    }
    if(!token.stop_possible() || context.cancellation.stop_requested()) {
        token = context.cancellation;
    }
    return context.client->request(method, std::move(query), token);
}

QString coverUrl(const SubsonicScanContext& context, const QString& id)
{
    return id.isEmpty() ? QString{}
                        : librarySourceUrl(context.providerId, context.uuid, id).toString(QUrl::FullyEncoded);
}

LibrarySourceEntry songEntry(const SubsonicScanContext& context, const QJsonObject& song,
                             const QString& directoryId = {})
{
    Track track;
    track.setTitle(song.value("title"_L1).toString());
    track.setArtists(names(song, "artists"_L1, "artist"_L1));
    track.setAlbumArtists(names(song, "albumArtists"_L1, "albumArtist"_L1));
    track.setAlbum(song.value("album"_L1).toString());
    track.setGenres(names(song, "genres"_L1, "genre"_L1));
    track.setComment(song.value("comment"_L1).toString());

    const auto number = [&song](QLatin1StringView name) {
        const auto value = integerValue(song, name);
        return value > 0 ? QString::number(value) : QString{};
    };

    track.setTrackNumber(number("track"_L1));
    track.setDiscNumber(number("discNumber"_L1));
    track.setDate(number("year"_L1)); // The db stores the date tag and derives the year from it on reload
    track.setDuration(static_cast<uint64_t>(std::llround(std::max(0.0, realValue(song, "duration"_L1)) * 1000.0)));
    track.setFileSize(static_cast<uint64_t>(std::max<qint64>(0, integerValue(song, "size"_L1))));
    track.setBitrate(static_cast<int>(integerValue(song, "bitRate"_L1)));
    track.setSampleRate(static_cast<int>(integerValue(song, "samplingRate"_L1)));
    track.setChannels(static_cast<int>(integerValue(song, "channelCount"_L1)));

    if(const auto depth = integerValue(song, "bitDepth"_L1); depth > 0) {
        track.setBitDepth(static_cast<int>(depth));
    }

    track.setCodec(song.value("codec"_L1).toString());

    const auto path = song.value("path"_L1).toString();
    if(!path.isEmpty()) {
        track.setExtraProperty(QLatin1StringView{Constants::PlaybackSource::Path}, path);
    }

    const auto suffix = song.value("suffix"_L1).toString();
    if(!suffix.isEmpty()) {
        track.setExtraProperty(QLatin1StringView{Constants::PlaybackSource::Suffix}, suffix);
    }

    // Airsonic reports the parent directory’s cover on every song, even in mixed folders
    // Only trust a directory ID when the album record independently supplies it
    const auto cover = jsonId(song.value("coverArt"_L1));
    if(!cover.isEmpty() && cover != directoryId && cover != jsonId(song.value("parent"_L1))) {
        track.replaceExtraTag(u"COVERART"_s, coverUrl(context, cover));
    }

    const auto mbid = song.value("musicBrainzId"_L1).toString();
    if(!mbid.isEmpty()) {
        track.replaceExtraTag(u"MUSICBRAINZ_TRACKID"_s, mbid);
    }

    const auto replayGain = song.value("replayGain"_L1).toObject();

    const auto readGain = [&track, &replayGain](QLatin1StringView key, auto setter) {
        bool valid{false};
        if(const float value = replayGain.value(key).toVariant().toFloat(&valid); valid && std::isfinite(value)) {
            (track.*setter)(value);
        }
    };

    readGain("trackGain"_L1, &Track::setRGTrackGain);
    readGain("albumGain"_L1, &Track::setRGAlbumGain);
    readGain("trackPeak"_L1, &Track::setRGTrackPeak);
    readGain("albumPeak"_L1, &Track::setRGAlbumPeak);

    track.setMetadataWasRead(true);

    LibrarySourceEntry entry{.id = jsonId(song.value("id"_L1)), .track = track};

    const auto& caps = context.statistics;
    if(caps.readable.testFlag(Track::Stat::Playcount)) {
        const auto count = integerValue(song, "playCount"_L1);
        if(count > 0 && count < std::numeric_limits<int>::max()) {
            entry.track.setPlayCount(static_cast<int>(count));
        }

        const auto played = QDateTime::fromString(song.value("played"_L1).toString(), Qt::ISODateWithMs);
        if(played.isValid() && played.toMSecsSinceEpoch() > 0) {
            entry.track.setLastPlayed(static_cast<uint64_t>(played.toMSecsSinceEpoch()));
        }
    }
    if(caps.synchronised.testFlag(Track::Stat::Loved)) {
        entry.loved = !song.value("starred"_L1).toString().isEmpty();
    }
    if(caps.synchronised.testFlag(Track::Stat::Rating)) {
        const auto raw  = song.value("userRating"_L1);
        const int steps = caps.ratingSteps;

        bool valid{false};
        const int value = raw.isString() ? raw.toString().toInt(&valid) : raw.toInt(-1);
        if((valid || raw.isDouble()) && value >= 0 && value <= steps) {
            entry.rating = value == 0 ? -1.0F : static_cast<float>(value) / static_cast<float>(steps);
        }
        else if(raw.isUndefined() && context.client->isNavidrome()) {
            // Navidrome omits userRating on unrated tracks
            entry.rating = -1.0F;
        }
    }

    return entry;
}

struct AlbumMetadata
{
    QStringList artists;
    QString cover;

    void apply(Track& track) const
    {
        if(!track.hasAlbumArtists()) {
            track.setAlbumArtists(artists);
        }
        if(!cover.isEmpty() && !track.hasExtraTag(u"COVERART"_s)) {
            track.replaceExtraTag(u"COVERART"_s, cover);
        }
    }
};

AlbumMetadata albumMetadata(const SubsonicScanContext& context, const QJsonObject& album)
{
    return {.artists = names(album, "artists"_L1, "artist"_L1),
            .cover   = coverUrl(context, jsonId(album.value("coverArt"_L1)))};
}

bool needsAlbum(const Track& track, const QString& albumId)
{
    return !albumId.isEmpty() && (!track.hasAlbumArtists() || !track.hasExtraTag(u"COVERART"_s));
}

std::optional<QJsonArray> directoryItems(const QJsonValue& value)
{
    if(value.isUndefined()) {
        return QJsonArray{};
    }
    if(value.isObject()) {
        return QJsonArray{value.toObject()};
    }
    if(value.isArray()) {
        return value.toArray();
    }
    return {};
}

bool isTrue(const QJsonValue& value)
{
    return value.toBool() || value == "true"_L1;
}

struct TrackReadState
{
    TrackReadState(SubsonicScanContext scanContext, const std::vector<QString>& trackIds)
        : context{std::move(scanContext)}
        , ids{trackIds}
    { }

    SubsonicScanContext context;
    std::vector<QString> ids;
    size_t index{0};
    LibrarySourcePage page;
    std::map<QString, AlbumMetadata> albums;
};

QFuture<LibrarySourcePage> readRequestedTracks(const std::shared_ptr<TrackReadState>& state, std::stop_token token)
{
    if(state->index == state->ids.size()) {
        state->page.finished = true;
        return Utils::makeReadyFuture(std::move(state->page));
    }

    const auto id = state->ids.at(state->index++);

    QUrlQuery query;
    query.addQueryItem(u"id"_s, id);

    return request(state->context, u"getSong"_s, query, token)
        .then(QtFuture::Launch::Async,
              [state, id, token](const Response& response) -> QFuture<LibrarySourcePage> {
                  if(!response.error.isEmpty()) {
                      state->page.error = response.error;
                      return Utils::makeReadyFuture(std::move(state->page));
                  }

                  const auto song = response.object.value("song"_L1).toObject();
                  auto entry      = songEntry(state->context, song);
                  if(entry.id != id) {
                      state->page.error = SubsonicScan::tr("The server returned a different song than requested.");
                      return Utils::makeReadyFuture(std::move(state->page));
                  }

                  auto& track = state->page.entries.emplace_back(std::move(entry)).track;

                  const auto albumId = jsonId(song.value("albumId"_L1));
                  if(!needsAlbum(track, albumId)) {
                      return readRequestedTracks(state, token);
                  }
                  if(const auto it = state->albums.find(albumId); it != state->albums.end()) {
                      it->second.apply(track);
                      return readRequestedTracks(state, token);
                  }

                  QUrlQuery albumQuery;
                  albumQuery.addQueryItem(u"id"_s, albumId);

                  return request(state->context, u"getAlbum"_s, albumQuery, token)
                      .then(QtFuture::Launch::Async,
                            [state, albumId, token](const Response& result) {
                                if(!result.error.isEmpty()) {
                                    state->page.error = result.error;
                                    return Utils::makeReadyFuture(std::move(state->page));
                                }

                                const auto album = result.object.value("album"_L1).toObject();
                                if(jsonId(album.value("id"_L1)) == albumId) {
                                    auto metadata = albumMetadata(state->context, album);
                                    metadata.apply(state->page.entries.back().track);
                                    state->albums.emplace(albumId, std::move(metadata));
                                }

                                return readRequestedTracks(state, token);
                            })
                      .unwrap();
              })
        .unwrap();
}
} // namespace

struct SubsonicScan::State
{
    explicit State(SubsonicScanContext scanContext)
        : context{std::move(scanContext)}
    { }

    SubsonicScanContext context;
    int offset{0};
    bool initialised{false};
    bool openSubsonic{false};
    bool indexRead{false};
    std::vector<QString> directories;
    std::set<QString> seenDirectories;
    std::set<QString> seenTracks;

    std::map<QString, AlbumMetadata> albums;
    int albumOffset{0};
    bool albumsRead{false};
    LibrarySourcePage pending;
    std::vector<std::pair<size_t, QString>> missing;

    void append(LibrarySourcePage& page, const QJsonObject& song, const QString& directoryId = {})
    {
        auto entry = songEntry(context, song, directoryId);

        const auto albumId = jsonId(song.value("albumId"_L1));
        if(needsAlbum(entry.track, albumId)) {
            if(!albumsRead) {
                missing.emplace_back(page.entries.size(), albumId);
            }
            else if(const auto it = albums.find(albumId); it != albums.end()) {
                it->second.apply(entry.track);
            }
        }

        page.entries.push_back(std::move(entry));
    }

    bool addDirectory(const QJsonObject& directory)
    {
        const auto id = jsonId(directory.value("id"_L1));
        if(id.isEmpty()) {
            return false;
        }

        if(seenDirectories.insert(id).second) {
            directories.push_back(id);
        }
        return true;
    }

    bool addDirectories(const QJsonValue& value)
    {
        const auto items = directoryItems(value);
        if(!items) {
            return false;
        }

        return std::ranges::all_of(*items, [this](const auto& item) { return addDirectory(item.toObject()); });
    }

    bool readIndex(const QJsonObject& object)
    {
        const auto groups = directoryItems(object.value("index"_L1));
        if(!groups || !addDirectories(object.value("shortcut"_L1))) {
            return false;
        }

        return std::ranges::all_of(*groups, [this](const auto& group) {
            const auto artists = group.toObject().value("artist"_L1);
            return !artists.isUndefined() && addDirectories(artists);
        });
    }

    LibrarySourcePage parseDirectory(const QJsonObject& response, const QString& id)
    {
        const bool index    = id.isEmpty();
        const auto payload  = response.value(index ? "indexes"_L1 : "directory"_L1);
        const auto object   = payload.toObject();
        const auto children = directoryItems(object.value("child"_L1));
        if(!payload.isObject() || !children || (index && !readIndex(object))) {
            return {.error = tr("The server returned an invalid music directory.")};
        }

        LibrarySourcePage page;
        for(const auto& value : *children) {
            const auto child = value.toObject();
            if(isTrue(child.value("isDir"_L1))) {
                if(!addDirectory(child)) {
                    return {.error = tr("The server returned a directory without an identity.")};
                }
            }
            else if(!isTrue(child.value("isVideo"_L1))) {
                const auto trackId = jsonId(child.value("id"_L1));
                if(trackId.isEmpty()) {
                    return {.error = tr("The server returned a track without an identity.")};
                }
                if(seenTracks.insert(trackId).second) {
                    append(page, child, id);
                }
            }
        }

        page.continuation  = index ? u"index"_s : u"directory:"_s + id;
        page.finished      = directories.empty();
        page.authoritative = page.finished;
        return finishPage(std::move(page));
    }

    LibrarySourcePage finishPage(LibrarySourcePage page)
    {
        if(missing.empty() || !page.error.isEmpty()) {
            return page;
        }
        pending = std::move(page);
        return {.continuation = u"albums:0"_s};
    }
};

SubsonicScan::SubsonicScan(SubsonicScanContext context)
    : m_state{std::make_shared<State>(std::move(context))}
{ }

QFuture<LibrarySourcePage> SubsonicScan::nextPage(std::stop_token token)
{
    if(std::exchange(m_state->initialised, true)) {
        return readPage(m_state, token);
    }

    return request(m_state->context, u"ping"_s, {}, token)
        .then(QtFuture::Launch::Async,
              [state = m_state, token](const Response& response) -> QFuture<LibrarySourcePage> {
                  if(!response.error.isEmpty()) {
                      return Utils::makeReadyFuture(LibrarySourcePage{.entries = {}, .error = response.error});
                  }
                  state->openSubsonic = state->context.client->isOpenSubsonic();
                  return readPage(state, token);
              })
        .unwrap();
}

QFuture<LibrarySourcePage> SubsonicScan::readTracks(SubsonicScanContext context, const std::vector<QString>& ids,
                                                    std::stop_token token)
{
    return readRequestedTracks(std::make_shared<TrackReadState>(std::move(context), ids), token);
}

QFuture<LibrarySourcePage> SubsonicScan::readPage(const std::shared_ptr<State>& state, std::stop_token token)
{
    // Only fetch the album index once a song actually needs it
    if(!state->missing.empty()) {
        return readAlbumPage(state, token);
    }
    return state->openSubsonic ? readSongPage(state, token) : readDirectoryPage(state, token);
}

QFuture<LibrarySourcePage> SubsonicScan::readAlbumPage(const std::shared_ptr<State>& state, std::stop_token token)
{
    QUrlQuery query;
    query.addQueryItem(u"type"_s, u"alphabeticalByName"_s);
    query.addQueryItem(u"size"_s, QString::number(PageSize));
    query.addQueryItem(u"offset"_s, QString::number(state->albumOffset));

    return request(state->context, u"getAlbumList2"_s, query, token)
        .then(QtFuture::Launch::Async, [state](const Response& response) {
            if(!response.error.isEmpty()) {
                return LibrarySourcePage{.error = response.error};
            }

            const auto value    = response.object.value(u"albumList2"_s).toObject().value(u"album"_s);
            const auto albums   = value.isObject() ? QJsonArray{value} : value.toArray();
            const auto previous = state->albums.size();

            for(const auto& item : albums) {
                const auto album = item.toObject();
                const auto id    = jsonId(album.value(u"id"_s));
                if(!id.isEmpty()) {
                    state->albums.emplace(id, albumMetadata(state->context, album));
                }
            }

            if(state->albums.size() > previous) {
                state->albumOffset += static_cast<int>(albums.size());
                return LibrarySourcePage{.continuation = u"albums:%1"_s.arg(state->albumOffset)};
            }

            state->albumsRead = true;

            for(const auto& [index, id] : state->missing) {
                if(const auto it = state->albums.find(id); it != state->albums.end()) {
                    it->second.apply(state->pending.entries.at(index).track);
                }
            }
            state->missing.clear();

            return std::move(state->pending);
        });
}

QFuture<LibrarySourcePage> SubsonicScan::readSongPage(const std::shared_ptr<State>& state, std::stop_token token)
{
    QUrlQuery query;
    query.addQueryItem(u"query"_s, {});
    query.addQueryItem(u"artistCount"_s, u"0"_s);
    query.addQueryItem(u"albumCount"_s, u"0"_s);
    query.addQueryItem(u"songCount"_s, QString::number(PageSize));
    query.addQueryItem(u"songOffset"_s, QString::number(state->offset));

    return request(state->context, u"search3"_s, query, token)
        .then(QtFuture::Launch::Async, [state](const Response& response) {
            LibrarySourcePage page;
            page.error = response.error;
            if(!page.error.isEmpty()) {
                return page;
            }

            const auto result = response.object.value(u"searchResult3"_s);
            if(!result.isObject()) {
                page.error = tr("The server returned an invalid song catalogue.");
                return page;
            }

            const auto songsValue = result.toObject().value(u"song"_s);
            if(!songsValue.isUndefined() && !songsValue.isArray()) {
                page.error = tr("The server returned an invalid song catalogue.");
                return page;
            }

            const auto songs = songsValue.toArray();
            for(const auto& value : songs) {
                state->append(page, value.toObject());
            }

            state->offset += static_cast<int>(songs.size());
            // Request the next page even after a short response: servers may apply their own page limit
            page.continuation  = u"songs:%1"_s.arg(state->offset);
            page.finished      = songs.isEmpty();
            page.authoritative = page.finished && page.error.isEmpty();
            return state->finishPage(std::move(page));
        });
}

QFuture<LibrarySourcePage> SubsonicScan::readDirectoryPage(const std::shared_ptr<State>& state, std::stop_token token)
{
    if(state->indexRead && state->directories.empty()) {
        return Utils::makeReadyFuture(LibrarySourcePage{.finished = true, .authoritative = true});
    }

    const bool index = !state->indexRead;
    state->indexRead = true;

    QUrlQuery query;
    QString id;
    if(!index) {
        id = state->directories.back();
        state->directories.pop_back();
        query.addQueryItem(u"id"_s, id);
    }

    return request(state->context, index ? u"getIndexes"_s : u"getMusicDirectory"_s, query, token)
        .then(QtFuture::Launch::Async, [state, id](const Response& response) {
            if(!response.error.isEmpty()) {
                return LibrarySourcePage{.error = response.error};
            }
            return state->parseDirectory(response.object, id);
        });
}
} // namespace Fooyin::Subsonic
