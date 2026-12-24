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

#include "subsonicsource.h"

#include "subsonicscan.h"

#include <utils/async.h>
#include <utils/fypaths.h>

#include <QAbstractEventDispatcher>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QTimerEvent>

#include <algorithm>
#include <cmath>
#include <limits>
#include <ranges>

using namespace Qt::StringLiterals;

namespace Fooyin::Subsonic {
namespace {
LibrarySourceWriteResult writeResult(const Response& response)
{
    using Status = LibrarySourceWriteResult::Status;

    if(response.error.isEmpty()) {
        return {};
    }

    const int code = response.errorCode;
    const int http = response.httpStatus;

    if(http == 401 || (code >= 40 && code < 50)) {
        return {.status = Status::AuthenticationRequired, .error = response.error};
    }
    if(http == 404 || code == 70) {
        return {.status = Status::NotFound, .error = response.error};
    }
    if(http == 408 || http == 429 || (http >= 500 && http != 501) || (http < 400 && code == 0)) {
        return {.status = Status::TemporaryFailure, .error = response.error};
    }

    return {.status = Status::Rejected, .error = response.error};
}

QString cacheIdentity(const QJsonArray& identity)
{
    const auto hash
        = QCryptographicHash::hash(QJsonDocument{identity}.toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
    return QString::fromLatin1(hash.toHex());
}

QString artworkPrefix(const LibraryConnectionInfo& connection, const AccountStore::Values& credentials)
{
    const auto& config  = connection.configuration;
    const auto server   = SubsonicClient::serverUrl(config.value("server"_L1).toString());
    const auto username = config.value("username"_L1).toString();
    const auto key      = credentials.find(u"apiKey"_s);
    if(!server.isValid() || (username.isEmpty() && (key == credentials.end() || key->second.isEmpty()))) {
        return {};
    }
    return cacheIdentity(
        {server.toString(QUrl::FullyEncoded), username, key == credentials.end() ? QString{} : key->second});
}

QString changeCachePath(const LibrarySourceInfo& info, const AccountStore::Values& credentials)
{
    const auto username = info.connection.configuration.value(u"username"_s).toString();
    const auto key      = credentials.find(u"apiKey"_s);
    if(info.uuid.isEmpty() || (username.isEmpty() && key == credentials.end())) {
        return {};
    }

    const QJsonArray identity{info.uuid, info.connection.configuration.value(u"server"_s), username,
                              key == credentials.end() ? QString{} : key->second};
    return Utils::cachePath(u"subsonic"_s) + u"/"_s + cacheIdentity(identity) + u".changes"_s;
}
} // namespace

SubsonicSource::SubsonicSource(LibrarySourceInfo info, const AccountStore::Values& credentials,
                               std::shared_ptr<SubsonicClient> client)
    : m_info{std::move(info)}
    , m_changeCache{changeCachePath(m_info, credentials)}
    , m_artworkPrefix{artworkPrefix(m_info.connection, credentials)}
    , m_client{std::move(client)}
    , m_authRequired{false}
    , m_sending{false}
{
    m_client->attachSource(m_info.connection.providerId);

    QObject::connect(m_client.get(), &SubsonicClient::authenticated, this, [this] {
        if(m_authRequired) {
            m_authRequired = false;
            sendNextChange();
        }
    });

    if(m_changeCache.isEmpty()) {
        return;
    }

    QFile file{m_changeCache};
    if(!file.open(QIODevice::ReadOnly)) {
        return;
    }

    const auto document = QJsonDocument::fromJson(file.readAll());
    if(!document.isObject()) {
        qWarning() << "Invalid pending Subsonic statistics cache";
        return;
    }
    const auto entries = document.object();
    file.close();

    const auto restore = [this, &entries](const QString& name, Track::Stat stat, int maximum) {
        const auto values = entries.value(name).toObject();
        for(auto it = values.begin(); it != values.end(); ++it) {
            const int value = it.value().toInt(-1);
            if(!it.key().isEmpty() && value >= 0 && value <= maximum) {
                m_pending.emplace(ChangeKey{it.key(), stat}, Change{.value = value});
            }
        }
    };

    const auto stats = SubsonicSource::statistics();
    if(stats.synchronised.testFlag(Track::Stat::Loved)) {
        restore(u"loved"_s, Track::Stat::Loved, 1);
    }
    if(stats.synchronised.testFlag(Track::Stat::Rating)) {
        restore(u"ratings"_s, Track::Stat::Rating, stats.ratingSteps);
    }

    if(m_pending.empty()) {
        file.remove();
    }
    else {
        QMetaObject::invokeMethod(this, &SubsonicSource::sendNextChange, Qt::QueuedConnection);
    }
}

SubsonicSource::~SubsonicSource()
{
    SubsonicSource::shutdown();
}

void SubsonicSource::shutdown()
{
    if(!m_stop.request_stop()) {
        return;
    }

    m_retryTimer.stop();
    m_client->detachSource();
    m_pending.merge(m_failed);
    saveChanges();

    for(const auto& change : m_pending | std::views::values) {
        if(change.promise) {
            change.promise->future().cancel();
            change.promise->finish();
        }
    }
    m_pending.clear();
}

std::unique_ptr<LibrarySourceScan> SubsonicSource::createScan()
{
    return std::make_unique<SubsonicScan>(scanContext());
}

QFuture<LibrarySourcePage> SubsonicSource::readTracks(const std::vector<QString>& ids, std::stop_token token)
{
    return SubsonicScan::readTracks(scanContext(), ids, token);
}

QFuture<RemoteMedia> SubsonicSource::resolveMedia(const QString& id, std::stop_token token)
{
    if(token.stop_requested() || m_stop.stop_requested()) {
        return Utils::makeReadyFuture(RemoteMedia{.url = {}, .error = tr("The library source is unavailable.")});
    }

    QUrlQuery query;
    query.addQueryItem(u"id"_s, id);
    query.addQueryItem(u"format"_s, u"raw"_s);
    return m_client->resolve(u"stream"_s, std::move(query), token);
}

QFuture<RemoteMedia> SubsonicSource::resolveArtwork(const QString& id, std::stop_token token)
{
    if(token.stop_requested() || m_stop.stop_requested()) {
        return Utils::makeReadyFuture(RemoteMedia{.url = {}, .error = tr("The library source is unavailable.")});
    }

    QUrlQuery query;
    query.addQueryItem(u"id"_s, id);
    query.addQueryItem(u"size"_s, u"1024"_s);
    return m_client->resolve(u"getCoverArt"_s, std::move(query), token);
}

void SubsonicSource::playbackEvent(const QString& id, const LibrarySourcePlaybackEvent& event)
{
    if(m_info.configuration.value("nowPlaying"_L1).toBool()) {
        m_client->reportPlayback(id, event, m_stop.get_token());
    }
}

std::chrono::milliseconds SubsonicSource::playbackProgressInterval() const
{
    if(m_info.configuration.value("nowPlaying"_L1).toBool()
       && m_client->playbackReportSupport() != SubsonicClient::PlaybackReportSupport::Unsupported) {
        return std::chrono::seconds{15};
    }
    return {};
}

void SubsonicSource::scrobble(const QString& id, qint64 startedAtMs)
{
    if(!m_info.configuration.value("scrobble"_L1).toBool()) {
        return;
    }

    QUrlQuery query;
    query.addQueryItem(u"id"_s, id);
    query.addQueryItem(u"submission"_s, u"true"_s);
    query.addQueryItem(u"time"_s, QString::number(startedAtMs));

    request(u"scrobble"_s, query, {}).then(this, [this](const Response& response) {
        if(!m_stop.stop_requested() && !response.error.isEmpty()) {
            qWarning() << "Subsonic scrobble failed:" << response.error;
        }
    });
}

LibrarySourceStatistics SubsonicSource::statistics() const
{
    static constexpr auto supported = Track::Stat::Loved | Track::Stat::Rating;

    Track::Stats enabled;
    enabled.setFlag(Track::Stat::Loved, m_info.configuration.value("syncLoved"_L1).toBool());
    enabled.setFlag(Track::Stat::Rating, m_info.configuration.value("syncRatings"_L1).toBool());

    auto readable{supported};
    readable.setFlag(Track::Stat::Playcount, m_info.configuration.value(u"importPlaybackStats"_s).toBool());
    return {.readable = readable, .writable = supported, .synchronised = enabled, .ratingSteps = 5};
}

Track::Stats SubsonicSource::pendingStatistics(const QString& id) const
{
    Track::Stats fields;
    for(const auto stat : {Track::Stat::Loved, Track::Stat::Rating}) {
        const ChangeKey key{id, stat};
        fields.setFlag(stat, m_pending.contains(key) || m_failed.contains(key));
    }
    return fields;
}

QFuture<LibrarySourceWriteResult> SubsonicSource::writeStatistics(const QString& id, const Track& track,
                                                                  Track::Stats fields)
{
    if(fields == Track::Stat::Loved) {
        return queueChange({id, Track::Stat::Loved}, track.isLoved());
    }
    if(fields == Track::Stat::Rating) {
        const int steps = statistics().ratingSteps;
        const int value
            = track.rating() > 0
                ? std::clamp(static_cast<int>(std::lround(track.rating() * static_cast<float>(steps))), 1, steps)
                : 0;
        return queueChange({id, Track::Stat::Rating}, value);
    }
    return LibrarySource::writeStatistics(id, track, fields);
}

bool SubsonicSource::supportsPlaylists() const
{
    return true;
}

QFuture<LibraryPlaylistResult> SubsonicSource::playlists(std::stop_token token)
{
    if(m_stop.stop_requested()) {
        return Utils::makeReadyFuture(LibraryPlaylistResult{std::unexpected(tr("The library source is unavailable."))});
    }
    return m_client->playlists(token.stop_possible() ? token : m_stop.get_token());
}

QFuture<LibraryPlaylistEntries> SubsonicSource::playlistEntries(const QString& id, std::stop_token token)
{
    return request(u"getPlaylist"_s, {{u"id"_s, id}}, token)
        .then(QtFuture::Launch::Async, [id](const Response& response) -> LibraryPlaylistEntries {
            if(!response.error.isEmpty()) {
                return std::unexpected{response.error};
            }

            const auto object = response.object.value("playlist"_L1).toObject();
            const auto items  = object.value("entry"_L1);
            const auto count  = object.value("songCount"_L1).toInt(-1);
            if(jsonId(object.value("id"_L1)) != id
               || (!items.isArray() && !items.isObject() && (!items.isUndefined() || count != 0))) {
                return std::unexpected{tr("Invalid playlist contents.")};
            }

            std::vector<QString> entries;
            const auto tracks = items.isObject() ? QJsonArray{items} : items.toArray();
            for(const auto& track : tracks) {
                const auto trackId = jsonId(track.toObject().value("id"_L1));
                if(trackId.isEmpty()) {
                    return std::unexpected{tr("Missing playlist track ID.")};
                }
                entries.push_back(trackId);
            }

            if(count >= 0 && count != std::ssize(entries)) {
                return std::unexpected{tr("Incomplete playlist contents.")};
            }
            return entries;
        });
}

QString SubsonicSource::artworkCacheKey(const QString& id) const
{
    return m_artworkPrefix.isEmpty() || id.isEmpty() ? QString{} : m_artworkPrefix + id;
}

void SubsonicSource::timerEvent(QTimerEvent* event)
{
    if(event->timerId() == m_retryTimer.timerId()) {
        m_retryTimer.stop();
        m_pending.merge(m_failed);
        sendNextChange();
        return;
    }
    QObject::timerEvent(event);
}

SubsonicScanContext SubsonicSource::scanContext() const
{
    return {.client       = m_client,
            .providerId   = m_info.connection.providerId,
            .uuid         = m_info.uuid,
            .remoteId     = m_info.remoteId,
            .statistics   = statistics(),
            .cancellation = m_stop.get_token()};
}

QFuture<Response> SubsonicSource::request(const QString& method, QUrlQuery query, std::stop_token token)
{
    if(m_stop.stop_requested()) {
        return Utils::makeReadyFuture(Response{.object = {}, .error = tr("The library source is unavailable.")});
    }

    return m_client->request(method, std::move(query), token.stop_possible() ? token : m_stop.get_token());
}

QFuture<LibrarySourceWriteResult> SubsonicSource::queueChange(const ChangeKey& key, int value)
{
    if(m_stop.stop_requested() || key.first.isEmpty() || !statistics().synchronised.testFlag(key.second)) {
        return Utils::makeReadyFuture(LibrarySourceWriteResult{.status = LibrarySourceWriteResult::Status::Rejected});
    }

    auto promise = std::make_shared<QPromise<LibrarySourceWriteResult>>();
    promise->start();
    promise->setProgressRange(0, 2);

    auto future = promise->future();
    if(m_failed.erase(key) && m_failed.empty()) {
        m_retryTimer.stop();
    }
    m_pending.insert_or_assign(key, Change{.value = value, .promise = std::move(promise)});
    sendNextChange();
    return future;
}

void SubsonicSource::sendNextChange()
{
    if(m_sending || m_authRequired || m_pending.empty() || m_stop.stop_requested()) {
        return;
    }

    m_sending = true;

    const auto [key, change] = *m_pending.begin();
    const int value          = change.value;

    QUrlQuery query;
    query.addQueryItem(u"id"_s, key.first);

    QString method;
    if(key.second == Track::Stat::Rating) {
        method = u"setRating"_s;
        query.addQueryItem(u"rating"_s, QString::number(value));
    }
    else {
        method = value ? u"star"_s : u"unstar"_s;
    }

    request(method, query, {}).then(this, [this, key, change](const Response& response) {
        m_sending = false;
        if(m_stop.stop_requested()) {
            return;
        }

        using Status = LibrarySourceWriteResult::Status;

        const auto result = writeResult(response);
        const bool latest = m_pending.at(key).promise == change.promise;
        if(result.status == Status::AuthenticationRequired) {
            m_authRequired = true;

            if(latest && change.promise) {
                change.promise->setProgressValueAndText(
                    1, tr("Sign in to the server to resume statistics synchronisation."));
            }
            qWarning() << "Statistics synchronisation paused until authentication succeeds";
            return;
        }

        if(latest && result.status == Status::TemporaryFailure) {
            m_failed.insert(m_pending.extract(key));
            const int delay = std::clamp(response.retryAfterSeconds, 30, std::numeric_limits<int>::max() / 1000);
            // A later failure must not shorten another write’s Retry-After
            const int delayMs = delay * 1000;
            if(!m_retryTimer.isActive()
               || (response.retryAfterSeconds > 0
                   && delayMs > QAbstractEventDispatcher::instance()->remainingTime(m_retryTimer.timerId()))) {
                m_retryTimer.start(delayMs, Qt::PreciseTimer, this);
            }
        }
        else {
            if(latest) {
                m_pending.erase(key);
                if(m_pending.empty() && m_failed.empty() && !m_changeCache.isEmpty()) {
                    QFile::remove(m_changeCache);
                }
            }
            if(change.promise) {
                change.promise->addResult(result);
                change.promise->finish();
            }
        }
        sendNextChange();
    });
}

void SubsonicSource::saveChanges() const
{
    if(m_changeCache.isEmpty() || m_pending.empty()) {
        return;
    }

    QJsonObject loved;
    QJsonObject ratings;
    for(const auto& [key, change] : m_pending) {
        auto& entries = key.second == Track::Stat::Rating ? ratings : loved;
        entries.insert(key.first, change.value);
    }

    const QJsonObject entries{{u"loved"_s, loved}, {u"ratings"_s, ratings}};
    const auto data = QJsonDocument{entries}.toJson(QJsonDocument::Compact);

    QSaveFile file{m_changeCache};
    if(!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        qWarning() << "Could not save pending Subsonic statistics changes";
    }
}
} // namespace Fooyin::Subsonic
