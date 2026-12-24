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

#include "jellyfinclient.h"

#include <core/network/networkrequest.h>
#include <core/network/networkutils.h>
#include <utils/async.h>

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QNetworkReply>
#include <QPromise>
#include <QRegularExpression>
#include <QUuid>

#include <set>

using namespace Qt::StringLiterals;

Q_LOGGING_CATEGORY(JELLYFIN, "fy.jellyfin")

constexpr auto PlaylistPageSize = 250;

namespace Fooyin::Jellyfin {
JellyfinClient::JellyfinClient(std::shared_ptr<NetworkAccessManager> network, const QJsonObject& config,
                               const QString& token, QObject* parent)
    : QObject{parent}
    , m_network{std::move(network)}
    , m_config{config}
    , m_token{token}
    , m_primary{QUrl{config.value("server"_L1).toString()}.adjusted(QUrl::StripTrailingSlash)}
    , m_alternative{QUrl{config.value("alternativeServer"_L1).toString()}.adjusted(QUrl::StripTrailingSlash)}
    , m_server{m_primary}
    , m_clientAuthorisation{R"(MediaBrowser Client="fooyin", Device="fooyin", DeviceId=")"
                            + QUrl::toPercentEncoding(config.value("deviceId"_L1).toString()) + "\", Version=\""
                            + QUrl::toPercentEncoding(QCoreApplication::applicationVersion()) + "\""}
    , m_sourceCount{0}
    , m_occurrence{0}
    , m_paused{false}
    , m_sending{false}
{
    if(!token.isEmpty()) {
        m_userAuthorisation = m_clientAuthorisation + ", Token=\"" + QUrl::toPercentEncoding(token) + "\"";
    }
}

JellyfinClient::~JellyfinClient()
{
    shutdown();
}

QString JellyfinClient::accessToken(const AccountStore::Values& credentials)
{
    const auto it = credentials.find(u"accessToken"_s);
    return it == credentials.end() ? QString{} : it->second;
}

bool JellyfinClient::validId(const QString& id)
{
    static const QRegularExpression pattern{u"\\A(?:[a-f0-9]{32}|[a-f0-9]{8}(?:-[a-f0-9]{4}){3}-[a-f0-9]{12})\\z"_s,
                                            QRegularExpression::CaseInsensitiveOption};
    return pattern.match(id).hasMatch();
}

bool JellyfinClient::validServer(const QUrl& url)
{
    return url.isValid() && (url.scheme() == "https"_L1 || url.scheme() == "http"_L1) && !url.host().isEmpty()
        && url.userInfo().isEmpty() && !url.hasQuery() && !url.hasFragment();
}

bool JellyfinClient::usingAlternative() const
{
    return m_server != m_primary;
}

bool JellyfinClient::matches(const QJsonObject& config, const QString& token) const
{
    return !m_stop.stop_requested() && m_config == config && m_token == token;
}

void JellyfinClient::attachSource()
{
    ++m_sourceCount;
}

void JellyfinClient::detachSource()
{
    if(--m_sourceCount == 0) {
        shutdown();
    }
}

void JellyfinClient::shutdown()
{
    m_stop.request_stop();
    m_reports.clear();
    m_waiters.clear();
}

void JellyfinClient::logoutIfReplaced(QObject* owner, const QJsonObject& config, const QString& token) const
{
    if(!token.isEmpty() && !m_token.isEmpty() && token != m_token
       && config.value("deviceId"_L1) != m_config.value("deviceId"_L1)) {
        logout(owner, m_network, m_config, m_token);
    }
}

void JellyfinClient::logout(QObject* owner, const std::shared_ptr<NetworkAccessManager>& network,
                            const QJsonObject& config, const QString& token)
{
    // The dialog or source can disappear before logout completes
    auto* client = new JellyfinClient(network, config, token, owner);
    client->request(u"/Sessions/Logout"_s, {}, {}, "{}").then(client, [client](const Response&) {
        client->deleteLater();
    });
}

QFuture<Response> JellyfinClient::authenticate(const QString& username, const QString& password)
{
    return selectServer()
        .then(this,
              [this, username, password](const Response& info) {
                  if(!info) {
                      return Utils::makeReadyFuture(info);
                  }

                  if(!m_token.isEmpty()) {
                      return send(m_server, u"/Users/Me"_s, {})
                          .then([info, token = m_token](const Response& user) -> Response {
                              if(!user) {
                                  return std::unexpected{user.error()};
                              }
                              return QJsonObject{
                                  {u"AccessToken"_s, token}, {u"ServerId"_s, info->value("Id"_L1)}, {u"User"_s, *user}};
                          });
                  }

                  const QJsonObject login{{u"Username"_s, username}, {u"Pw"_s, password}};
                  return send(m_server, u"/Users/AuthenticateByName"_s, {}, Auth::Client, {},
                              QJsonDocument{login}.toJson(QJsonDocument::Compact));
              })
        .unwrap();
}

QFuture<Response> JellyfinClient::startQuickConnect()
{
    return selectServer()
        .then(this,
              [this](const Response& info) {
                  return info ? send(m_server, u"/QuickConnect/Enabled"_s, {}, Auth::Client)
                              : Utils::makeReadyFuture(info);
              })
        .unwrap()
        .then(this,
              [this](const Response& enabled) {
                  return enabled ? send(m_server, u"/QuickConnect/Initiate"_s, {}, Auth::Client, {}, "{}")
                                 : Utils::makeReadyFuture(enabled);
              })
        .unwrap();
}

QFuture<Response> JellyfinClient::checkQuickConnect(const QString& secret)
{
    return send(m_server, u"/QuickConnect/Connect"_s,
                {{u"secret"_s, QString::fromLatin1(QUrl::toPercentEncoding(secret))}}, Auth::Client);
}

QFuture<Response> JellyfinClient::authenticateQuickConnect(const QString& secret)
{
    const QJsonObject login{{u"Secret"_s, secret}};
    return send(m_server, u"/Users/AuthenticateWithQuickConnect"_s, {}, Auth::Client, {},
                QJsonDocument{login}.toJson(QJsonDocument::Compact))
        .then(this, [this](const Response& result) -> Response {
            if(result && result->value("ServerId"_L1) != m_serverInfo.value("Id"_L1)) {
                return std::unexpected{tr("The address does not match this Jellyfin server.")};
            }
            return result;
        });
}

QFuture<MusicFolderResult> JellyfinClient::musicFolders()
{
    return request(u"/UserViews"_s, {}, {}).then([](const Response& response) -> MusicFolderResult {
        if(!response) {
            return std::unexpected{response.error()};
        }
        if(!response->value("Items"_L1).isArray()) {
            return std::unexpected{tr("Invalid Jellyfin library list.")};
        }

        MusicFolders folders;

        const auto items = response->value("Items"_L1).toArray();
        for(const auto& value : items) {
            const auto view = value.toObject();
            const auto id   = view.value("Id"_L1).toString();
            const auto name = view.value("Name"_L1).toString().trimmed();
            if(validId(id) && !name.isEmpty()
               && view.value("CollectionType"_L1).toString().compare("music"_L1, Qt::CaseInsensitive) == 0) {
                folders.push_back({.id = id, .name = name});
            }
        }
        if(folders.empty()) {
            return std::unexpected{tr("No music libraries are available for this account.")};
        }

        return folders;
    });
}

template <typename Result>
struct JellyfinClient::PlaylistRequest
{
    QString path;
    QUrlQuery query;
    std::stop_token token;
    QPromise<Result> promise;
    Result::value_type result;
    int offset{0};
    int total{-1};
};

template <typename Result, typename Append>
void JellyfinClient::requestPlaylistPage(const std::shared_ptr<PlaylistRequest<Result>>& state, Append append)
{
    auto query{state->query};
    query.addQueryItem(u"StartIndex"_s, QString::number(state->offset));
    query.addQueryItem(u"Limit"_s, QString::number(PlaylistPageSize));

    request(state->path, query, state->token)
        .then(this, [this, state, append = std::move(append)](const Response& response) mutable {
            const auto fail = [&](const QString& error) {
                state->promise.addResult(Result{std::unexpected{error}});
                state->promise.finish();
            };
            if(!response) {
                return fail(response.error());
            }
            if(state->token.stop_requested() || m_stop.stop_requested()) {
                return fail(tr("Request cancelled."));
            }

            const auto items = response->value("Items"_L1);
            const auto rows  = items.toArray();
            const int total  = response->value("TotalRecordCount"_L1).toInt(-1);
            if(!items.isArray() || total < 0 || (state->total >= 0 && total != state->total)
               || response->value("StartIndex"_L1).toInt(state->offset) != state->offset
               || rows.size() > PlaylistPageSize || rows.size() > total - state->offset
               || (rows.isEmpty() && state->offset < total)) {
                return fail(tr("Incomplete Jellyfin playlist response."));
            }

            for(const auto& value : rows) {
                if(const auto error = append(state->result, value.toObject()); !error.isEmpty()) {
                    return fail(error);
                }
            }

            // Filtered entries still count towards the server’s offset
            state->offset += static_cast<int>(rows.size());
            state->total = total;
            if(state->offset < total) {
                requestPlaylistPage(state, std::move(append));
                return;
            }
            state->promise.addResult(Result{std::move(state->result)});
            state->promise.finish();
        });
}

QFuture<LibraryPlaylistResult> JellyfinClient::playlists(std::stop_token token)
{
    const auto state = std::make_shared<PlaylistRequest<LibraryPlaylistResult>>();
    state->path      = u"/Items"_s;
    state->query     = QUrlQuery{
        u"IncludeItemTypes=Playlist&Recursive=true&EnableImages=false&EnableUserData=false&SortBy=SortName"_s};
    state->token = token;
    state->promise.start();

    auto future = state->promise.future();
    auto append = [seen = std::set<QString>{}](auto& playlists, const QJsonObject& item) mutable -> QString {
        const auto id   = item.value("Id"_L1).toString();
        const auto name = item.value("Name"_L1).toString().trimmed();
        if(item.value("Type"_L1).toString() != "Playlist"_L1 || !validId(id) || name.isEmpty()
           || !seen.emplace(id).second) {
            return tr("Invalid Jellyfin playlist.");
        }
        if(item.value("MediaType"_L1).toString() != "Video"_L1) {
            playlists.push_back({.id = id, .name = name, .changed = {}});
        }
        return {};
    };

    requestPlaylistPage(state, std::move(append));
    return future;
}

QFuture<LibraryPlaylistEntries> JellyfinClient::playlistEntries(const QString& id, std::stop_token token)
{
    if(!validId(id)) {
        return Utils::makeReadyFuture(LibraryPlaylistEntries{std::unexpected{tr("Invalid Jellyfin playlist.")}});
    }

    const auto state = std::make_shared<PlaylistRequest<LibraryPlaylistEntries>>();
    state->path      = u"/Playlists/%1/Items"_s.arg(id);
    state->query     = QUrlQuery{u"EnableImages=false&EnableUserData=false"_s};
    state->token     = token;
    state->promise.start();

    auto future = state->promise.future();
    requestPlaylistPage(state, [](auto& entries, const QJsonObject& item) -> QString {
        const auto trackId = item.value("Id"_L1).toString();
        if(!validId(trackId)) {
            return tr("Invalid Jellyfin playlist entry.");
        }
        if(item.value("Type"_L1).toString() == "Audio"_L1) {
            entries.push_back(trackId);
        }
        return {};
    });
    return future;
}

QFuture<LibrarySourceWriteResult> JellyfinClient::setFavourite(const QString& id, bool loved, std::stop_token token)
{
    return request(u"/UserFavoriteItems/%1"_s.arg(id), {}, token, loved ? QByteArray{"{}"} : QByteArray{}, !loved)
        .then([loved](const Response& response) -> LibrarySourceWriteResult {
            if(!response) {
                return {.status = LibrarySourceWriteResult::Status::Rejected, .error = response.error()};
            }
            if(response->value("IsFavorite"_L1) != QJsonValue{loved}) {
                return {.status = LibrarySourceWriteResult::Status::Rejected,
                        .error  = tr("Jellyfin did not confirm the favourite change.")};
            }
            return {};
        });
}

QFuture<Response> JellyfinClient::items(QUrlQuery query, std::stop_token token)
{
    query.addQueryItem(u"EnableUserData"_s, u"true"_s);
    query.addQueryItem(u"IncludeItemTypes"_s, u"Audio"_s);
    query.addQueryItem(u"Recursive"_s, u"true"_s);
    query.addQueryItem(u"Fields"_s, u"MediaSources,MediaStreams,Genres,People,ProviderIds"_s);
    return request(u"/Items"_s, query, token);
}

QFuture<RemoteMedia> JellyfinClient::resolve(const QString& path, const QUrlQuery& query, std::stop_token token)
{
    if(m_alternative.isEmpty()) {
        return Utils::makeReadyFuture(media(m_primary, path, query));
    }

    return selectServer().then(this, [this, path, query, token](const Response& info) -> RemoteMedia {
        if(!info || token.stop_requested()) {
            return {.error = info ? tr("Request cancelled.") : info.error()};
        }
        return media(m_server, path, query);
    });
}

void JellyfinClient::reportPlayback(const QString& id, const LibrarySourcePlaybackEvent& event, std::stop_token token)
{
    if(token.stop_requested() || m_stop.stop_requested() || m_token.isEmpty()) {
        return;
    }

    using Type = LibrarySourcePlaybackEvent::Type;

    const bool starting = event.type == Type::Started;
    const bool stopping = event.type == Type::Stopped || event.type == Type::Finished;
    if(starting) {
        m_occurrence  = event.occurrenceId;
        m_playSession = QUuid::createUuid().toString(QUuid::Id128);
        m_paused      = false;
    }
    else if(m_playSession.isEmpty() || event.occurrenceId != m_occurrence) {
        return;
    }
    else if(event.type == Type::Paused || event.type == Type::Resumed) {
        m_paused = event.type == Type::Paused;
    }

    QString path{u"/Sessions/Playing"_s};
    QJsonObject data{{u"ItemId"_s, id},
                     {u"PlaySessionId"_s, m_playSession},
                     {u"PositionTicks"_s, static_cast<qint64>(event.positionMs * 10000)}};
    if(stopping) {
        path += u"/Stopped"_s;
        m_playSession.clear();
    }
    else {
        data.insert(u"IsPaused"_s, m_paused);
        data.insert(u"CanSeek"_s, true);
        data.insert(u"PlayMethod"_s, u"DirectPlay"_s);
        if(!starting) {
            path += u"/Progress"_s;
        }
    }

    // Only the latest unsent position matters
    if(!starting && !stopping && !m_reports.empty() && m_reports.back().path == path) {
        m_reports.pop_back();
    }
    m_reports.push_back({.path = path, .body = QJsonDocument{data}.toJson(QJsonDocument::Compact), .token = token});
    sendNextReport();
}

void JellyfinClient::sendNextReport()
{
    if(m_sending || m_stop.stop_requested()) {
        return;
    }

    while(!m_reports.empty() && m_reports.front().token.stop_requested()) {
        m_reports.pop_front();
    }
    if(m_reports.empty()) {
        return;
    }

    const auto report = std::move(m_reports.front());
    m_reports.pop_front();
    m_sending = true;

    request(report.path, {}, report.token, report.body)
        .then(this, [this, token = report.token](const Response& response) {
            m_sending = false;
            if(!response && !token.stop_requested() && !m_stop.stop_requested()) {
                qCWarning(JELLYFIN) << "Playback report failed:" << response.error();
            }
            sendNextReport();
        });
}

QFuture<Response> JellyfinClient::selectServer()
{
    const auto promise = std::make_shared<QPromise<Response>>();
    promise->start();

    auto future = promise->future();
    QMetaObject::invokeMethod(this, [this, promise] {
        if(m_stop.stop_requested()) {
            promise->addResult(Response{std::unexpected{tr("Request cancelled.")}});
            promise->finish();
            return;
        }
        if(m_checked.isValid() && m_checked.elapsed() < 30000) {
            promise->addResult(Response{m_serverInfo});
            promise->finish();
            return;
        }
        m_waiters.push_back(promise);
        if(m_waiters.size() == 1) {
            probe(m_server);
        }
    });
    return future;
}

void JellyfinClient::probe(const QUrl& url)
{
    send(url, u"/System/Info/Public"_s, {}, Auth::None).then(this, [this, url](Response info) {
        if(m_stop.stop_requested()) {
            return;
        }

        if(info) {
            const auto id = info->value("Id"_L1).toString();
            if(id.isEmpty() || m_config.value("serverId"_L1).toString(id) != id) {
                info = std::unexpected{tr("The address does not match this Jellyfin server.")};
            }
        }
        if(!info && url == m_server && validServer(m_alternative) && m_primary != m_alternative) {
            probe(usingAlternative() ? m_primary : m_alternative);
            return;
        }

        if(info) {
            m_server     = url;
            m_serverInfo = *info;
            m_checked.start();
        }

        for(const auto& waiter : std::exchange(m_waiters, {})) {
            waiter->addResult(info);
            waiter->finish();
        }
    });
}

RemoteMedia JellyfinClient::media(const QUrl& server, const QString& path, const QUrlQuery& query, Auth auth) const
{
    if(m_stop.stop_requested() || !validServer(server) || (auth == Auth::User && m_token.isEmpty())) {
        return {.error = tr("Check the Jellyfin server address and sign in again.")};
    }

    auto url{server};
    url.setPath(url.path(QUrl::FullyEncoded) + path, QUrl::StrictMode);
    url.setQuery(query);

    RemoteMedia result{.url = url};
    if(auth != Auth::None) {
        result.headers.emplace("Authorization", auth == Auth::Client ? m_clientAuthorisation : m_userAuthorisation);
    }
    return result;
}

QFuture<Response> JellyfinClient::request(const QString& path, const QUrlQuery& query, std::stop_token token,
                                          const QByteArray& body, bool remove)
{
    if(m_alternative.isEmpty()) {
        return send(m_primary, path, query, Auth::User, token, body, remove);
    }

    return selectServer()
        .then(this,
              [this, path, query, token, body, remove](const Response& info) {
                  if(!info) {
                      return Utils::makeReadyFuture(info);
                  }
                  return send(m_server, path, query, Auth::User, token, body, remove);
              })
        .unwrap();
}

QFuture<Response> JellyfinClient::send(const QUrl& server, const QString& path, const QUrlQuery& query, Auth auth,
                                       std::stop_token token, const QByteArray& body, bool remove)
{
    const auto target = media(server, path, query, auth);
    if(token.stop_requested() || !target.error.isEmpty()) {
        return Utils::makeReadyFuture(
            Response{std::unexpected{token.stop_requested() ? tr("Request cancelled.") : target.error}});
    }

    auto request = makeNetworkRequest(target.url, NetworkRequestOption::Private);
    for(const auto& [key, value] : target.headers) {
        request.setRawHeader(key, value);
    }
    request.setRawHeader("Accept", "application/json");
    request.setTransferTimeout(path == "/System/Info/Public"_L1 ? 4000 : 15000);
    if(!body.isEmpty()) {
        request.setHeader(QNetworkRequest::ContentTypeHeader, u"application/json"_s);
    }

    const bool noContent = path.startsWith("/Sessions/"_L1);
    const bool enabled   = path == "/QuickConnect/Enabled"_L1;
    const auto operation = remove         ? QNetworkAccessManager::DeleteOperation
                         : body.isEmpty() ? QNetworkAccessManager::GetOperation
                                          : QNetworkAccessManager::PostOperation;
    return Network::send(m_network, {.request      = request,
                                     .operation    = operation,
                                     .body         = body,
                                     .parseJson    = !noContent && !enabled,
                                     .cancellation = token,
                                     .lifetime     = m_stop.get_token()})
        .then(this, [this, path, noContent, enabled, token](const Network::Response& reply) -> Response {
            if(token.stop_requested() || m_stop.stop_requested()) {
                return std::unexpected{tr("Request cancelled.")};
            }
            if(reply.tooLarge) {
                return std::unexpected{tr("Jellyfin response is too large.")};
            }

            const bool polling = path == "/QuickConnect/Connect"_L1;
            const int status   = reply.status;
            if(polling && status == 404) {
                return std::unexpected{tr("The Quick Connect code has expired.")};
            }
            if(path.startsWith("/QuickConnect/"_L1) && (status == 401 || status == 403 || status == 404)) {
                return std::unexpected{tr("Quick Connect is unavailable on this server.")};
            }
            if(status == 401 || status == 403) {
                return std::unexpected{tr("Jellyfin denied access. Check your credentials and permissions.")};
            }
            if(reply.error != QNetworkReply::NoError || (status != 200 && (!noContent || status != 204))) {
                if(!status) {
                    m_checked.invalidate();
                }
                return std::unexpected{
                    status    ? tr("Jellyfin request failed (HTTP %1).").arg(status)
                    : polling ? tr("Couldn’t check the Quick Connect code.")
                              : tr("Jellyfin request failed (network error %1).").arg(static_cast<int>(reply.error))};
            }
            if(noContent) {
                return QJsonObject{};
            }
            if(enabled) {
                const auto value = reply.data.trimmed();
                if(value == "false") {
                    return std::unexpected{tr("Quick Connect is disabled on this server.")};
                }
                if(value == "true") {
                    return QJsonObject{};
                }
            }
            if(!reply.json.isObject()) {
                return std::unexpected{tr("Invalid Jellyfin response.")};
            }
            return reply.json.object();
        });
}
} // namespace Fooyin::Jellyfin
