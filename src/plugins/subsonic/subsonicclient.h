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

#pragma once

#include <core/accountstore.h>
#include <core/library/librarysource.h>
#include <core/network/networkaccessmanager.h>

#include <QBasicTimer>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QNetworkReply>
#include <QPromise>
#include <QUrlQuery>

#include <atomic>
#include <deque>
#include <expected>
#include <map>
#include <vector>

namespace Fooyin::Subsonic {
constexpr auto NavidromeId = "navidrome";

QString jsonId(const QJsonValue& value);

struct MusicFolder
{
    QString id;
    QString name;
};
using MusicFolders      = std::vector<MusicFolder>;
using MusicFolderResult = std::expected<MusicFolders, QString>;

struct Response
{
    QJsonObject object;
    QString error;
    bool transportFailure{false};
    int httpStatus{0};
    int errorCode{0};
    int retryAfterSeconds{0};
};

class SubsonicClient : public QObject
{
    Q_OBJECT

public:
    enum class PlaybackReportSupport : uint8_t
    {
        Unknown = 0,
        Supported,
        Unsupported,
    };

    SubsonicClient(QJsonObject config, AccountStore::Values credentials,
                   std::shared_ptr<QNetworkAccessManager> network);
    ~SubsonicClient() override;

    void attachSource(const QString& providerId);
    void detachSource();

    void shutdown();

    [[nodiscard]] bool matches(const QJsonObject& configuration, const AccountStore::Values& credentials) const;
    QFuture<Response> request(const QString& method, QUrlQuery query, std::stop_token token);
    QFuture<MusicFolderResult> musicFolders(bool navidrome);
    QFuture<LibraryPlaylistResult> playlists(std::stop_token token);
    QFuture<RemoteMedia> resolve(const QString& method, QUrlQuery query, std::stop_token token);

    static QUrl serverUrl(const QString& address);
    [[nodiscard]] bool usingAlternative() const;
    [[nodiscard]] bool isNavidrome() const;
    [[nodiscard]] bool isOpenSubsonic() const;
    [[nodiscard]] PlaybackReportSupport playbackReportSupport() const;

    void reportPlayback(const QString& id, const LibrarySourcePlaybackEvent& event, std::stop_token token);

Q_SIGNALS:
    void authenticated();

protected:
    void timerEvent(QTimerEvent* event) override;

private:
    enum class Server : uint8_t
    {
        Unknown = 0,
        Primary,
        Alternative,
    };

    struct PlaybackReport
    {
        QString id;
        uint64_t positionMs;
        QString state;
        bool updatePosition;
        std::stop_token token;
    };

    void identifyServer(const QJsonObject& response);
    void discoverExtensions();
    void sendNextReport();
    QFuture<Response> selectServer(bool recheck = false);
    void probe(Server server);
    void finishSelection(const Response& response);
    QFuture<Response> send(const QUrl& requestUrl, std::stop_token token);
    static Response parseResponse(QNetworkReply& reply);
    [[nodiscard]] QUrl url(Server server, const QString& method, QUrlQuery query) const;

    QJsonObject m_config;
    AccountStore::Values m_credentials;
    std::shared_ptr<QNetworkAccessManager> m_network;
    std::map<QNetworkReply*, std::shared_ptr<QPromise<Response>>> m_requests;
    QUrl m_primary;
    QUrl m_alternative;
    std::atomic<Server> m_server;
    QBasicTimer m_alternativeTimer;
    std::stop_source m_probeStop;
    std::vector<std::shared_ptr<QPromise<Response>>> m_waiters;
    Response m_selectedPing;
    Response m_probeError;
    QElapsedTimer m_lastProbe;
    std::atomic_bool m_navidrome;
    std::atomic_bool m_openSubsonic;
    bool m_identified;
    bool m_discovering;
    PlaybackReportSupport m_playbackReportSupport;
    std::deque<PlaybackReport> m_reports;
    bool m_reporting;
    bool m_paused;
    int m_sourceCount;
    std::atomic_bool m_stopping;
};
} // namespace Fooyin::Subsonic
