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

#pragma once

#include "scrobblerservice.h"

#include <QJsonDocument>
#include <QPointer>

#include <functional>
#include <unordered_map>

namespace Fooyin::Scrobbler {
class ScrobblerAuthSession;
class ScrobblerCache;

class ListenBrainzService : public ScrobblerService
{
public:
    using ScrobblerService::ScrobblerService;

    [[nodiscard]] QUrl url() const override;
    [[nodiscard]] QString username() const override;
    [[nodiscard]] bool requiresAuthentication() const override;
    [[nodiscard]] bool isAuthenticated() const override;
    [[nodiscard]] bool supportsLoved() const override;
    [[nodiscard]] bool supportsTrackStatsSync() const override;
    [[nodiscard]] bool supportsPlayCountSync() const override;

    void loadSession() override;
    void deleteSession() override;
    void logout() override;

    void testApi() override;
    void updateNowPlaying() override;
    void submit() override;
    void fetchTrackStats(const Track& track) override;

    [[nodiscard]] QString tokenSetting() const override;
    [[nodiscard]] QUrl tokenUrl() const override;

protected:
    [[nodiscard]] AccountStore::Values credentials() const override;
    ReplyResult getJsonFromReply(QNetworkReply* reply, QJsonObject* obj, QString* errorDesc) override;
    void submitLoved(const LovedItem& item) override;

private:
    using RecordingMbidCallback = std::function<void(std::optional<QString>)>;

    struct RecordingLookup
    {
        QString recordingMbid;
        QDeadlineTimer expires{0};
        QPointer<QNetworkReply> reply;
        std::vector<RecordingMbidCallback> callbacks;
    };

    QNetworkReply* createRequest(RequestType type, const QUrl& url, const QJsonDocument& json = {});
    void resolveRecordingMbid(const Metadata& metadata, RecordingMbidCallback callback);
    void requestTrackStats(const Track& track, const QString& recordingMbid);

    void testFinished(QNetworkReply* reply);
    void updateNowPlayingFinished(QNetworkReply* reply);
    void scrobbleFinished(QNetworkReply* reply, const CacheItemList& items);
    void lovedFinished(QNetworkReply* reply, const LovedItem& item);
    void usernameFinished(QNetworkReply* reply, const QString& key, const Track& track);
    void trackStatsFinished(QNetworkReply* reply, const QString& key, const Track& track, const QString& recordingMbid);
    void recordingMbidFinished(QNetworkReply* reply, const QString& key, const Metadata& metadata);
    void updateUsername(const QJsonObject& object);

    [[nodiscard]] QString userToken() const;

    QString m_username;
    QString m_usernameToken;
    QUrl m_usernameUrl;
    std::unordered_map<QString, QPointer<QNetworkReply>> m_trackStatsReplies;
    std::unordered_map<QString, RecordingLookup> m_recordingLookups;
};
} // namespace Fooyin::Scrobbler
