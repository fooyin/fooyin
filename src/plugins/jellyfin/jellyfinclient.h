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
#include <gui/settings/library/libraryfolders.h>

#include <QElapsedTimer>
#include <QPromise>
#include <QUrlQuery>

#include <deque>
#include <stop_token>

namespace Fooyin::Jellyfin {
using Response = std::expected<QJsonObject, QString>;

class JellyfinClient : public QObject
{
    Q_OBJECT

public:
    JellyfinClient(std::shared_ptr<NetworkAccessManager> network, const QJsonObject& config, const QString& token,
                   QObject* parent = nullptr);
    ~JellyfinClient() override;

    static QString accessToken(const AccountStore::Values& credentials);
    static bool validId(const QString& id);
    static bool validServer(const QUrl& url);
    [[nodiscard]] bool usingAlternative() const;
    [[nodiscard]] bool matches(const QJsonObject& config, const QString& token) const;

    void attachSource();
    void detachSource();
    void shutdown();
    void logoutIfReplaced(QObject* owner, const QJsonObject& config, const QString& token) const;
    static void logout(QObject* owner, const std::shared_ptr<NetworkAccessManager>& network, const QJsonObject& config,
                       const QString& token);

    QFuture<Response> authenticate(const QString& username, const QString& password);
    QFuture<Response> startQuickConnect();
    QFuture<Response> checkQuickConnect(const QString& secret);
    QFuture<Response> authenticateQuickConnect(const QString& secret);

    QFuture<MusicFolderResult> musicFolders();
    QFuture<LibraryPlaylistResult> playlists(std::stop_token token);
    QFuture<LibraryPlaylistEntries> playlistEntries(const QString& id, std::stop_token token);

    QFuture<LibrarySourceWriteResult> setFavourite(const QString& id, bool loved, std::stop_token token);
    QFuture<Response> items(QUrlQuery query, std::stop_token token);
    QFuture<RemoteMedia> resolve(const QString& path, const QUrlQuery& query, std::stop_token token);

    void reportPlayback(const QString& id, const LibrarySourcePlaybackEvent& event, std::stop_token token);

private:
    enum class Auth : uint8_t
    {
        None = 0,
        Client,
        User,
    };

    struct Report
    {
        QString path;
        QByteArray body;
        std::stop_token token;
    };

    template <typename Result>
    struct PlaylistRequest;

    template <typename Result, typename Append>
    void requestPlaylistPage(const std::shared_ptr<PlaylistRequest<Result>>& state, Append append);

    void sendNextReport();
    QFuture<Response> selectServer();
    void probe(const QUrl& url);

    [[nodiscard]] RemoteMedia media(const QUrl& server, const QString& path, const QUrlQuery& query,
                                    Auth auth = Auth::User) const;
    QFuture<Response> request(const QString& path, const QUrlQuery& query, std::stop_token token,
                              const QByteArray& body = {}, bool remove = false);
    QFuture<Response> send(const QUrl& server, const QString& path, const QUrlQuery& query, Auth auth = Auth::User,
                           std::stop_token token = {}, const QByteArray& body = {}, bool remove = false);

    std::shared_ptr<NetworkAccessManager> m_network;
    QJsonObject m_config;
    QString m_token;
    QUrl m_primary;
    QUrl m_alternative;
    QUrl m_server;
    QElapsedTimer m_checked;
    QJsonObject m_serverInfo;
    std::vector<std::shared_ptr<QPromise<Response>>> m_waiters;
    QByteArray m_clientAuthorisation;
    QByteArray m_userAuthorisation;
    int m_sourceCount;
    std::stop_source m_stop;
    std::deque<Report> m_reports;
    QString m_playSession;
    uint64_t m_occurrence;
    bool m_paused;
    bool m_sending;
};
} // namespace Fooyin::Jellyfin
