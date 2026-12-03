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

#include "listenbrainzservice.h"

#include <core/accountstore.h>
#include <core/constants.h>
#include <core/coresettings.h>
#include <core/network/networkaccessmanager.h>
#include <core/network/networkutils.h>
#include <utils/settings/settingsmanager.h>

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTimerEvent>
#include <QUrlQuery>

using namespace Qt::StringLiterals;

constexpr auto ApiUrl = "https://api.listenbrainz.org";

constexpr auto MaxScrobblesPerRequest  = 10;
constexpr auto RecordingLookupCacheMs  = 24 * 60 * 60 * 1000;
constexpr auto MissingRecordingCacheMs = 15 * 60 * 1000;

namespace {
QString normaliseLookupText(const QString& value)
{
    return value.normalized(QString::NormalizationForm_C).simplified().toCaseFolded();
}

QString normaliseMusicBrainzId(QString value)
{
    value = value.trimmed();
    if(value.isEmpty()) {
        return {};
    }

    static const QRegularExpression mbidRegex{
        uR"(^\{?([0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12})\}?$)"_s};

    const QRegularExpressionMatch match = mbidRegex.match(value);
    if(!match.hasMatch()) {
        return {};
    }

    return match.captured(1).toLower();
}

void insertMusicBrainzId(QJsonObject& object, const QString& key, const QString& value)
{
    if(const QString mbid = normaliseMusicBrainzId(value); !mbid.isEmpty()) {
        object.insert(key, mbid);
    }
    else if(!value.trimmed().isEmpty()) {
        qCDebug(SCROBBLER) << "Skipping invalid ListenBrainz MBID field" << key << value;
    }
}

QJsonObject getTrackMetadata(const Fooyin::Scrobbler::Metadata& metadata)
{
    QJsonObject metaObj;

    metaObj.insert(u"artist_name"_s, metadata.artist);

    if(!metadata.album.isEmpty()) {
        metaObj.insert(u"release_name"_s, metadata.album);
    }

    metaObj.insert(u"track_name"_s, metadata.title);

    QJsonObject infoObj;

    if(metadata.duration > 0) {
        infoObj.insert(u"duration_ms"_s, static_cast<qint64>(metadata.duration) * 1000);
    }
    if(!metadata.trackNum.isEmpty()) {
        infoObj.insert(u"tracknumber"_s, metadata.trackNum);
    }
    insertMusicBrainzId(infoObj, u"recording_mbid"_s, metadata.musicBrainzId);
    insertMusicBrainzId(infoObj, u"release_mbid"_s, metadata.musicBrainzAlbumId);

    infoObj.insert(u"media_player"_s, QCoreApplication::applicationName());
    infoObj.insert(u"media_player_version"_s, QCoreApplication::applicationVersion());
    infoObj.insert(u"submission_client"_s, QCoreApplication::applicationName());
    infoObj.insert(u"submission_client_version"_s, QCoreApplication::applicationVersion());

    metaObj.insert(u"additional_info"_s, infoObj);

    return metaObj;
}

QString previewReplyBody(const QByteArray& data)
{
    QString body = QString::fromUtf8(data).simplified();

    static constexpr auto MaxPreviewLength = 512;
    if(body.size() > MaxPreviewLength) {
        body = body.left(MaxPreviewLength - 3) + "..."_L1;
    }

    return body;
}

QString describeReply(QNetworkReply* reply)
{
    return u"HTTP %1, network error %2 (%3)"_s.arg(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt())
        .arg(reply->errorString())
        .arg(reply->error());
}

int replyApiErrorCode(const QJsonObject& obj)
{
    return obj.value("code"_L1).toInt();
}

QString replyApiErrorText(const QJsonObject& obj)
{
    return obj.value("error"_L1).toString();
}
} // namespace

namespace Fooyin::Scrobbler {
QUrl ListenBrainzService::url() const
{
    return isCustom() ? details().url : QString::fromLatin1(ApiUrl);
}

QString ListenBrainzService::username() const
{
    return m_usernameToken == userToken() && m_usernameUrl == url() ? m_username : QString{};
}

bool ListenBrainzService::requiresAuthentication() const
{
    return false;
}

bool ListenBrainzService::isAuthenticated() const
{
    return !userToken().trimmed().isEmpty();
}

bool ListenBrainzService::supportsLoved() const
{
    return true;
}

bool ListenBrainzService::supportsTrackStatsSync() const
{
    return true;
}

bool ListenBrainzService::supportsPlayCountSync() const
{
    return false;
}

void ListenBrainzService::saveSession()
{
    FySettings settings;
    settings.beginGroup(accountName());

    settings.setValue("IsEnabled", details().isEnabled);
    settings.setValue("SubmitLoved", details().submitLoved);
    settings.setValue("SyncPlaybackStats", details().syncPlaybackStats);

    AccountStore::Values account{{u"UserToken"_s, details().token}};
    if(isCustom()) {
        account.emplace(u"URL"_s, details().url.toString(QUrl::FullyEncoded));
    }
    accountStore().saveAsync(accountName(), account).then([serviceName = name()](bool saved) {
        if(!saved) {
            qCWarning(SCROBBLER) << "Unable to persist account:" << serviceName;
        }
    });

    settings.endGroup();
}

void ListenBrainzService::loadSession()
{
    FySettings settings;
    settings.beginGroup(accountName());

    if(settings.contains("IsEnabled")) {
        detailsRef().isEnabled = settings.value("IsEnabled").toBool();
    }
    detailsRef().submitLoved       = settings.value("SubmitLoved", false).toBool();
    detailsRef().syncPlaybackStats = settings.value("SyncPlaybackStats", false).toBool();

    std::vector fields{u"UserToken"_s};
    if(isCustom()) {
        fields.emplace_back(u"URL"_s);
    }
    if(const auto account = accountStore().load(accountName(), fields); account && !account->empty()) {
        detailsRef().token = account->at(u"UserToken"_s);
        if(isCustom()) {
            detailsRef().url = account->at(u"URL"_s);
        }
    }

    settings.endGroup();
    synchroniseAccount();
}

void ListenBrainzService::deleteSession()
{
    FySettings settings;
    settings.beginGroup(accountName());

    settings.remove("IsEnabled");

    std::vector fields{u"UserToken"_s};
    if(isCustom()) {
        fields.emplace_back(u"URL"_s);
    }
    accountStore().removeAsync(accountName(), fields).then([serviceName = name()](bool removed) {
        if(!removed) {
            qCWarning(SCROBBLER) << "Unable to delete account:" << serviceName;
        }
    });

    settings.endGroup();
}

void ListenBrainzService::logout()
{
    stopSubmissions();
    m_recordingLookups.clear();
    m_username.clear();
    m_usernameToken.clear();
    m_usernameUrl.clear();
    detailsRef().token.clear();
    saveSession();
}

void ListenBrainzService::testApi()
{
    const QUrl reqUrl{u"%1/1/validate-token"_s.arg(QString::fromUtf8(url().toEncoded()))};

    QNetworkReply* reply = createRequest(RequestType::Get, reqUrl);
    QObject::connect(reply, &QNetworkReply::finished, this, [this, reply]() { testFinished(reply); });
}

void ListenBrainzService::updateNowPlaying()
{
    QJsonObject metaObj;
    metaObj.insert(u"track_metadata"_s, getTrackMetadata(Metadata{scriptParser(), settings(), currentTrack()}));

    QJsonArray payload;
    payload.append(metaObj);

    QJsonObject object;
    object.insert(u"listen_type"_s, u"playing_now"_s);
    object.insert(u"payload"_s, payload);
    object.insert(u"token"_s, userToken());

    const QJsonDocument doc{object};
    const QUrl reqUrl{u"%1/1/submit-listens"_s.arg(QString::fromUtf8(url().toEncoded()))};

    QNetworkReply* reply = createRequest(RequestType::Post, reqUrl, doc);
    QObject::connect(reply, &QNetworkReply::finished, this, [this, reply]() { updateNowPlayingFinished(reply); });
}

void ListenBrainzService::submit()
{
    if(!synchroniseAccount()) {
        return;
    }

    const CacheItemList items = cache()->items();
    CacheItemList sentItems;

    QJsonArray array;
    for(const auto& item : items) {
        if(item->submitted) {
            continue;
        }
        if(item->hasError && !sentItems.empty()) {
            break;
        }
        item->submitted = true;
        sentItems.emplace_back(item);

        QJsonObject obj;
        obj.insert(u"listened_at"_s, static_cast<qint64>(item->timestamp));
        obj.insert(u"track_metadata"_s, getTrackMetadata(item->metadata));
        array.append(obj);

        if(sentItems.size() >= MaxScrobblesPerRequest || item->hasError) {
            break;
        }
    }

    if(sentItems.empty()) {
        return;
    }

    qCDebug(SCROBBLER) << "Preparing scrobble request for" << name() << "count" << sentItems.size() << "pending"
                       << items.size() << "timestamps" << sentItems.front()->timestamp << "to"
                       << sentItems.back()->timestamp;

    setSubmitted(true);

    QJsonObject object;
    object.insert(u"listen_type"_s, u"import"_s);
    object.insert(u"payload"_s, array);
    object.insert(u"token"_s, userToken());

    const QJsonDocument doc{object};
    const QUrl reqUrl{u"%1/1/submit-listens"_s.arg(QString::fromUtf8(url().toEncoded()))};
    QNetworkReply* reply = createRequest(RequestType::Post, reqUrl, doc);
    QObject::connect(reply, &QNetworkReply::finished, this,
                     [this, reply, sentItems]() { scrobbleFinished(reply, sentItems); });
}

void ListenBrainzService::fetchTrackStats(const Track& track)
{
    if(!isAuthenticated()) {
        return;
    }

    std::erase_if(m_trackStatsReplies,
                  [](const auto& entry) { return entry.second.isNull() || entry.second->isFinished(); });
    const QString key = track.uniqueFilepath();
    if(m_trackStatsReplies.contains(key)) {
        return;
    }

    const QString user{username()};
    if(user.isEmpty()) {
        const QUrl reqUrl{u"%1/1/validate-token"_s.arg(QString::fromUtf8(url().toEncoded()))};
        QNetworkReply* reply = createRequest(RequestType::Get, reqUrl);
        m_trackStatsReplies.insert_or_assign(key, reply);
        QObject::connect(reply, &QNetworkReply::finished, this,
                         [this, reply, key, track]() { usernameFinished(reply, key, track); });
        return;
    }

    const Metadata metadata{scriptParser(), settings(), track};
    resolveRecordingMbid(metadata, [this, track](std::optional<QString> recordingMbid) {
        if(recordingMbid && !recordingMbid->isEmpty()) {
            requestTrackStats(track, *recordingMbid);
        }
    });
}

QString ListenBrainzService::tokenSetting() const
{
    return u"%1/UserToken"_s.arg(name());
}

QUrl ListenBrainzService::tokenUrl() const
{
    return u"https://listenbrainz.org/settings/"_s;
}

ScrobblerService::ReplyResult ListenBrainzService::getJsonFromReply(QNetworkReply* reply, QJsonObject* obj,
                                                                    QString* errorDesc)
{
    ReplyResult replyResult{ReplyResult::ServerError};
    const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

    if(reply->error() == QNetworkReply::NoError) {
        if(httpStatus == 200) {
            replyResult = ReplyResult::Success;
        }
        else {
            *errorDesc = u"Received HTTP code %1"_s.arg(httpStatus);
        }
    }
    else {
        *errorDesc = u"%1 (%2)"_s.arg(reply->errorString()).arg(reply->error());
    }

    if(reply->error() == QNetworkReply::NoError || reply->error() >= 200) {
        const QByteArray data = reply->readAll();
        bool parsed{false};

        if(!data.isEmpty()) {
            QJsonParseError error;
            const QJsonDocument document = QJsonDocument::fromJson(data, &error);
            parsed                       = error.error == QJsonParseError::NoError && document.isObject();
            if(parsed) {
                *obj = document.object();
            }
            else {
                *errorDesc
                    = error.error == QJsonParseError::NoError ? u"JSON reply is not an object"_s : error.errorString();
            }
        }
        else {
            *errorDesc = u"Empty response body"_s;
        }

        if(!parsed && replyResult == ReplyResult::Success) {
            replyResult = ReplyResult::ServerError;
        }

        if(parsed) {
            if(obj->contains("error"_L1) && obj->contains("error_description"_L1)) {
                *errorDesc  = obj->value("error_description"_L1).toString();
                replyResult = ReplyResult::ApiError;
            }
            else if(obj->contains("code"_L1) && obj->contains("error"_L1)) {
                *errorDesc  = u"%1 (%2)"_s.arg(obj->value("error"_L1).toString()).arg(obj->value("code"_L1).toInt());
                replyResult = ReplyResult::ApiError;
            }

            const auto error = reply->error();
            if(error == QNetworkReply::ContentAccessDenied || error == QNetworkReply::AuthenticationRequiredError
               || error == QNetworkReply::ContentOperationNotPermittedError) {
                logout();
            }
        }

        if(replyResult != ReplyResult::Success) {
            qCWarning(SCROBBLER) << "ListenBrainz reply details:" << describeReply(reply);
            if(!data.isEmpty()) {
                qCWarning(SCROBBLER) << "ListenBrainz reply body:" << previewReplyBody(data);
            }
        }
    }
    else if(replyResult != ReplyResult::Success) {
        qCWarning(SCROBBLER) << "ListenBrainz reply details:" << describeReply(reply);
    }

    return replyResult;
}

void ListenBrainzService::submitLoved(const LovedItem& item)
{
    resolveRecordingMbid(item.metadata, [this, item](std::optional<QString> recordingMbid) {
        if(!lovedCache()->contains(item)) {
            lovedUpdateFinished(item, LovedUpdateResult::Discard);
            return;
        }
        if(!recordingMbid || !details().submitLoved || !isEnabled() || !isAuthenticated()) {
            lovedUpdateFinished(item, LovedUpdateResult::Retry);
            return;
        }
        if(recordingMbid->isEmpty()) {
            qCInfo(SCROBBLER) << "Unable to resolve a recording MBID for ListenBrainz Loved state:"
                              << item.metadata.artist << u"-"_s << item.metadata.title;
            lovedUpdateFinished(item, LovedUpdateResult::Discard);
            return;
        }

        QJsonObject object;
        object.insert(u"recording_mbid"_s, *recordingMbid);
        object.insert(u"score"_s, item.loved ? 1 : 0);

        const QUrl reqUrl{u"%1/1/feedback/recording-feedback"_s.arg(QString::fromUtf8(url().toEncoded()))};
        QNetworkReply* reply = createRequest(RequestType::Post, reqUrl, QJsonDocument{object});
        QObject::connect(reply, &QNetworkReply::finished, this, [this, reply, item]() { lovedFinished(reply, item); });
    });
}

QNetworkReply* ListenBrainzService::createRequest(RequestType type, const QUrl& url, const QJsonDocument& json)
{
    QNetworkRequest req = makeNetworkRequest(url);
    req.setHeader(QNetworkRequest::ContentTypeHeader, u"application/json"_s);
    req.setRawHeader("Authorization", u"Token %1"_s.arg(userToken()).toUtf8());
    const QByteArray payload = json.toJson();

    qCDebug(SCROBBLER) << (type == RequestType::Get ? "GET queued to network manager for"
                                                    : "POST queued to network manager for")
                       << name() << "url" << url.toString() << "bodyBytes" << payload.size();

    switch(type) {
        case RequestType::Get:
            return addReply(network()->get(req));
        case RequestType::Post:
            return addReply(network()->post(req, payload));
    }

    return nullptr;
}

void ListenBrainzService::resolveRecordingMbid(const Metadata& metadata, RecordingMbidCallback callback)
{
    if(const QString recordingMbid = normaliseMusicBrainzId(metadata.musicBrainzId); !recordingMbid.isEmpty()) {
        callback(recordingMbid);
        return;
    }
    if(metadata.artist.trimmed().isEmpty() || metadata.title.trimmed().isEmpty()) {
        callback(QString{});
        return;
    }

    std::erase_if(m_recordingLookups, [](const auto& entry) {
        const auto& lookup = entry.second;
        return lookup.callbacks.empty() ? lookup.expires.hasExpired()
                                        : lookup.reply.isNull() || lookup.reply->isFinished();
    });

    static constexpr QLatin1StringView separator{Constants::UnitSeparator};
    const QString key = url().toString(QUrl::FullyEncoded) + separator + normaliseLookupText(metadata.artist)
                      + separator + normaliseLookupText(metadata.title) + separator
                      + normaliseLookupText(metadata.album);
    if(const auto cached = m_recordingLookups.find(key); cached != m_recordingLookups.cend()) {
        if(!cached->second.callbacks.empty()) {
            cached->second.callbacks.emplace_back(std::move(callback));
        }
        else {
            callback(cached->second.recordingMbid);
        }
        return;
    }

    QUrl reqUrl{u"%1/1/metadata/lookup/"_s.arg(QString::fromUtf8(url().toEncoded()))};
    QUrlQuery query;
    query.addQueryItem(u"artist_name"_s, metadata.artist.trimmed());
    query.addQueryItem(u"recording_name"_s, metadata.title.trimmed());
    if(!metadata.album.trimmed().isEmpty()) {
        query.addQueryItem(u"release_name"_s, metadata.album.trimmed());
    }
    reqUrl.setQuery(query);

    QNetworkReply* reply = createRequest(RequestType::Get, reqUrl);
    auto& lookup         = m_recordingLookups[key];
    lookup.reply         = reply;
    lookup.callbacks.emplace_back(std::move(callback));
    QObject::connect(reply, &QNetworkReply::finished, this,
                     [this, reply, key, metadata]() { recordingMbidFinished(reply, key, metadata); });
}

void ListenBrainzService::requestTrackStats(const Track& track, const QString& recordingMbid)
{
    const QString user{username()};
    if(user.isEmpty()) {
        return;
    }

    const QString key = track.uniqueFilepath();
    if(const auto pending = m_trackStatsReplies.find(key);
       pending != m_trackStatsReplies.cend() && !pending->second.isNull() && !pending->second->isFinished()) {
        return;
    }

    QJsonObject object;
    object.insert(u"recording_mbids"_s, QJsonArray{recordingMbid});

    const QUrl reqUrl{u"%1/1/feedback/user/%2/get-feedback-for-recordings"_s.arg(
        QString::fromUtf8(url().toEncoded()), QString::fromLatin1(QUrl::toPercentEncoding(user)))};
    QNetworkReply* reply = createRequest(RequestType::Post, reqUrl, QJsonDocument{object});
    m_trackStatsReplies.insert_or_assign(key, reply);
    QObject::connect(reply, &QNetworkReply::finished, this, [this, reply, key, track, recordingMbid]() {
        trackStatsFinished(reply, key, track, recordingMbid);
    });
}

void ListenBrainzService::testFinished(QNetworkReply* reply)
{
    if(!removeReply(reply)) {
        return;
    }

    QJsonObject obj;
    QString errorStr;
    if(getJsonFromReply(reply, &obj, &errorStr) != ReplyResult::Success) {
        handleTestError(errorStr.toUtf8().constData());
        return;
    }

    if(!obj.contains("valid"_L1)) {
        handleTestError("Json reply from server is missing valid");
        return;
    }

    const bool valid = obj.value("valid"_L1).toBool();
    if(!valid) {
        handleTestError("Token could not be authenticated");
    }
    else {
        updateUsername(obj);
        Q_EMIT testApiFinished(true);
    }
}

void ListenBrainzService::updateNowPlayingFinished(QNetworkReply* reply)
{
    if(!removeReply(reply)) {
        return;
    }

    QJsonObject obj;
    QString errorStr;
    if(getJsonFromReply(reply, &obj, &errorStr) != ReplyResult::Success) {
        qCWarning(SCROBBLER) << errorStr;
        return;
    }

    if(!obj.contains("status"_L1)) {
        qCWarning(SCROBBLER) << "Json reply from server is missing status";
        return;
    }

    const QString status = obj.value("status"_L1).toString();
    if(status.compare("ok"_L1, Qt::CaseInsensitive) != 0) {
        qCWarning(SCROBBLER) << "Error on receiving status for now playing:" << status;
    }
}

void ListenBrainzService::scrobbleFinished(QNetworkReply* reply, const CacheItemList& items)
{
    if(!removeReply(reply)) {
        return;
    }
    setSubmitted(false);

    QJsonObject obj;
    QString errorStr;
    ReplyResult result   = getJsonFromReply(reply, &obj, &errorStr);
    const QString status = obj.value("status"_L1).toString();
    qCDebug(SCROBBLER) << "Scrobble response from" << name() << describeReply(reply) << "status" << status << "count"
                       << items.size();
    if(result == ReplyResult::Success && status != "ok"_L1) {
        errorStr = u"Scrobble response is missing status ‘ok’ (received ‘%1’)"_s.arg(status);
        result   = ReplyResult::ServerError;
    }

    if(result == ReplyResult::Success) {
        cache()->flush(items);
        setSubmitError(false);
    }
    else {
        const int apiErrorCode = replyApiErrorCode(obj);
        const QString apiError = replyApiErrorText(obj);

        if(apiErrorCode == 400 && items.size() == 1 && items.front()->hasError) {
            qCWarning(SCROBBLER) << "Discarding cached ListenBrainz scrobble after repeated validation failure:"
                                 << items.front()->metadata.artist << u"-"_s << items.front()->metadata.title
                                 << "timestamp" << items.front()->timestamp << "error" << apiError;
            cache()->flush(items);
            setSubmitError(false);
            doDelayedSubmit();
            return;
        }

        setSubmitError(true);
        qCWarning(SCROBBLER) << "Unable to scrobble for" << name() << "count" << items.size() << ":" << errorStr;
        std::ranges::for_each(items, [](const auto& item) {
            item->submitted = false;
            item->hasError  = true;
        });
    }

    doDelayedSubmit();
}

void ListenBrainzService::lovedFinished(QNetworkReply* reply, const LovedItem& item)
{
    if(!removeReply(reply)) {
        return;
    }

    QJsonObject object;
    QString error;
    const ReplyResult result = getJsonFromReply(reply, &object, &error);
    if(result == ReplyResult::Success) {
        lovedUpdateFinished(item, LovedUpdateResult::Success);
        return;
    }

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    qCWarning(SCROBBLER) << "Unable to update Loved state for" << name() << item.metadata.artist << u"-"_s
                         << item.metadata.title << ':' << error;
    lovedUpdateFinished(item, status == 400 ? LovedUpdateResult::Discard : LovedUpdateResult::Retry);
}

void ListenBrainzService::usernameFinished(QNetworkReply* reply, const QString& key, const Track& track)
{
    m_trackStatsReplies.erase(key);
    if(!removeReply(reply)) {
        return;
    }

    QJsonObject object;
    QString error;
    if(getJsonFromReply(reply, &object, &error) != ReplyResult::Success) {
        qCWarning(SCROBBLER) << "Unable to fetch username for" << name() << ':' << error;
        return;
    }

    updateUsername(object);
    if(username().isEmpty()) {
        qCWarning(SCROBBLER) << "Token validation response from" << name() << "is missing a valid username";
        return;
    }

    fetchTrackStats(track);
}

void ListenBrainzService::trackStatsFinished(QNetworkReply* reply, const QString& key, const Track& track,
                                             const QString& recordingMbid)
{
    m_trackStatsReplies.erase(key);
    if(!removeReply(reply)) {
        return;
    }

    QJsonObject object;
    QString error;
    if(getJsonFromReply(reply, &object, &error) != ReplyResult::Success) {
        qCWarning(SCROBBLER) << "Unable to fetch Loved status for" << name() << track.filepath() << ':' << error;
        return;
    }

    const QJsonValue feedback = object.value("feedback"_L1);
    if(feedback.isArray()) {
        for(const auto& value : feedback.toArray()) {
            const QJsonObject item = value.toObject();
            if(normaliseMusicBrainzId(item.value("recording_mbid"_L1).toString()) != recordingMbid) {
                continue;
            }

            const int score = item.value("score"_L1).toInt(2);
            if(score == -1 || score == 0 || score == 1) {
                Q_EMIT trackStatsFetched(RemoteTrackStats{.track = track, .loved = score == 1, .playCount = {}});
                return;
            }
        }
    }

    qCWarning(SCROBBLER) << "Loved status response from" << name() << "is missing valid feedback for" << recordingMbid;
}

void ListenBrainzService::recordingMbidFinished(QNetworkReply* reply, const QString& key, const Metadata& metadata)
{
    const auto lookup = m_recordingLookups.find(key);
    if(lookup == m_recordingLookups.cend() || lookup->second.reply != reply) {
        removeReply(reply);
        return;
    }

    const auto callbacks = std::move(lookup->second.callbacks);
    m_recordingLookups.erase(lookup);
    if(!removeReply(reply)) {
        return;
    }

    QJsonObject object;
    QString error;
    const ReplyResult result = getJsonFromReply(reply, &object, &error);
    if(!isAuthenticated()) {
        return;
    }

    std::optional<QString> recordingMbid;
    if(result == ReplyResult::Success) {
        if(object.isEmpty()) {
            recordingMbid = QString{};
        }
        else if(const QString mbid = normaliseMusicBrainzId(object.value("recording_mbid"_L1).toString());
                !mbid.isEmpty()) {
            const bool matches = normaliseLookupText(object.value("artist_credit_name"_L1).toString())
                                  == normaliseLookupText(metadata.artist)
                              && normaliseLookupText(object.value("recording_name"_L1).toString())
                                     == normaliseLookupText(metadata.title)
                              && (metadata.album.trimmed().isEmpty()
                                  || normaliseLookupText(object.value("release_name"_L1).toString())
                                         == normaliseLookupText(metadata.album));
            recordingMbid      = matches ? mbid : QString{};
            if(!matches) {
                qCDebug(SCROBBLER) << "Skipping ListenBrainz recording lookup with mismatched metadata:"
                                   << metadata.artist << u"-"_s << metadata.title;
            }
        }
        else {
            qCWarning(SCROBBLER) << "Recording lookup response from" << name() << "is missing a valid recording MBID";
        }
    }
    else {
        qCWarning(SCROBBLER) << "Unable to look up recording for" << name() << metadata.artist << u"-"_s
                             << metadata.title << ':' << error;
        if(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 400) {
            recordingMbid = QString{};
        }
    }

    if(recordingMbid) {
        m_recordingLookups.insert_or_assign(
            key, RecordingLookup{.recordingMbid = *recordingMbid,
                                 .expires       = QDeadlineTimer{recordingMbid->isEmpty() ? MissingRecordingCacheMs
                                                                                          : RecordingLookupCacheMs},
                                 .reply         = {},
                                 .callbacks     = {}});
    }
    for(const auto& callback : callbacks) {
        callback(recordingMbid);
    }
}

void ListenBrainzService::updateUsername(const QJsonObject& object)
{
    m_username      = object.value("valid"_L1).toBool() ? object.value("user_name"_L1).toString().trimmed() : QString{};
    m_usernameToken = userToken();
    m_usernameUrl   = url();
}

QString ListenBrainzService::userToken() const
{
    return details().token;
}
} // namespace Fooyin::Scrobbler
