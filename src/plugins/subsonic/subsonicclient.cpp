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

#include "subsonicclient.h"

#include <core/network/networkutils.h>
#include <utils/async.h>

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkRequest>
#include <QTimerEvent>
#include <QUuid>

#include <algorithm>
#include <set>

using namespace Qt::StringLiterals;

// 1.13.0 is the earliest API version supporting salted-token authentication
constexpr auto ApiVersion = "1.13.0"_L1;

namespace Fooyin::Subsonic {
QString jsonId(const QJsonValue& value)
{
    if(value.isDouble()) {
        if(const auto id = value.toInteger(); value == QJsonValue{id}) {
            return QString::number(id);
        }
    }
    return value.toString();
}

SubsonicClient::SubsonicClient(QJsonObject config, AccountStore::Values credentials,
                               std::shared_ptr<QNetworkAccessManager> network)
    : m_config{std::move(config)}
    , m_credentials{std::move(credentials)}
    , m_network{std::move(network)}
    , m_primary{serverUrl(m_config.value(u"server"_s).toString())}
    , m_alternative{serverUrl(m_config.value(u"alternativeServer"_s).toString())}
    , m_server{m_alternative.isValid() && m_alternative != m_primary ? Server::Unknown : Server::Primary}
    , m_navidrome{false}
    , m_openSubsonic{false}
    , m_identified{false}
    , m_discovering{false}
    , m_playbackReportSupport{PlaybackReportSupport::Unknown}
    , m_reporting{false}
    , m_paused{false}
    , m_sourceCount{0}
    , m_stopping{false}
{ }

SubsonicClient::~SubsonicClient()
{
    shutdown();
}

void SubsonicClient::attachSource(const QString& providerId)
{
    if(providerId == QLatin1StringView{NavidromeId}) {
        m_navidrome.store(true);
    }
    ++m_sourceCount;
}

void SubsonicClient::detachSource()
{
    if(--m_sourceCount == 0) {
        shutdown();
    }
}

void SubsonicClient::shutdown()
{
    m_stopping.store(true);
    m_reports.clear();

    finishSelection({.object = {}, .error = tr("The library source is unavailable.")});

    while(!m_requests.empty()) {
        auto [reply, promise] = *m_requests.begin();
        m_requests.erase(m_requests.begin());

        QObject::disconnect(reply, nullptr, this, nullptr);
        reply->abort();
        reply->deleteLater();

        promise->addResult(Response{.object = {}, .error = tr("The library source is unavailable.")});
        promise->finish();
    }
}

bool SubsonicClient::matches(const QJsonObject& configuration, const AccountStore::Values& credentials) const
{
    return !m_stopping.load() && m_config == configuration && m_credentials == credentials;
}

QFuture<Response> SubsonicClient::request(const QString& method, QUrlQuery query, std::stop_token token)
{
    if(token.stop_requested() || m_stopping.load()) {
        return Utils::makeReadyFuture(Response{.object = {}, .error = tr("The library source is unavailable.")});
    }

    const auto server = m_server.load();
    if(server != Server::Unknown) {
        auto result = send(url(server, method, query), token);
        if(!m_alternative.isValid() || m_primary == m_alternative) {
            return result;
        }

        return result
            .then(this,
                  [this, server, method, query, token](const Response& response) {
                      if(!response.transportFailure || token.stop_requested() || m_stopping.load()) {
                          return Utils::makeReadyFuture(response);
                      }

                      auto failed{server};
                      m_server.compare_exchange_strong(failed, Server::Unknown);
                      // A failed submission may already have been recorded by the server
                      if(method == "scrobble"_L1 || method == "reportPlayback"_L1 || method == "star"_L1
                         || method == "unstar"_L1 || method == "setRating"_L1) {
                          return Utils::makeReadyFuture(response);
                      }

                      return selectServer()
                          .then(this,
                                [this, method, query, token](const Response& ping) {
                                    if(!ping.error.isEmpty() || method == "ping"_L1) {
                                        return Utils::makeReadyFuture(ping);
                                    }
                                    return send(url(m_server.load(), method, query), token);
                                })
                          .unwrap();
                  })
            .unwrap();
    }

    auto selection = selectServer();
    if(method == "ping"_L1) {
        return selection;
    }
    return selection
        .then(this,
              [this, method, query, token](const Response& response) {
                  if(!response.error.isEmpty()) {
                      return Utils::makeReadyFuture(response);
                  }
                  return request(method, query, token);
              })
        .unwrap();
}

QFuture<MusicFolderResult> SubsonicClient::musicFolders(bool navidrome)
{
    return request(u"ping"_s, {}, {})
        .then(this,
              [this](const Response& ping) {
                  if(!ping.error.isEmpty()) {
                      return Utils::makeReadyFuture(ping);
                  }
                  return request(u"getMusicFolders"_s, {}, {});
              })
        .unwrap()
        .then(this, [this, navidrome](const Response& response) -> MusicFolderResult {
            if(!response.error.isEmpty()) {
                return std::unexpected{response.error};
            }

            const auto folders = response.object.value("musicFolders"_L1).toObject().value("musicFolder"_L1);
            const auto entries = folders.isObject() ? QJsonArray{folders} : folders.toArray();

            MusicFolders result;
            std::set<QString> ids;
            for(const auto& value : entries) {
                const auto folder = value.toObject();
                const auto id     = jsonId(folder.value("id"_L1));
                if(!id.isEmpty() && ids.emplace(id).second) {
                    const auto name = folder.value("name"_L1).toString().trimmed();
                    result.push_back({.id = id, .name = name.isEmpty() ? id : name});
                }
            }
            if(result.empty()) {
                if(navidrome || isNavidrome()) {
                    return std::unexpected{tr("No libraries are available for this account.")};
                }
                result.push_back({.id = {}, .name = tr("All music folders")});
            }
            return result;
        });
}

QFuture<LibraryPlaylistResult> SubsonicClient::playlists(std::stop_token token)
{
    return request(u"getPlaylists"_s, {}, token).then([](const Response& response) -> LibraryPlaylistResult {
        if(!response.error.isEmpty()) {
            return std::unexpected{response.error};
        }

        const auto container = response.object.value("playlists"_L1);
        const auto items     = container.toObject().value("playlist"_L1);
        if(!container.isObject() || (!items.isArray() && !items.isObject() && !container.toObject().isEmpty())) {
            return std::unexpected{tr("Invalid playlist response.")};
        }

        std::vector<LibraryPlaylist> playlists;
        std::set<QString> ids;

        const auto itemArray = items.isObject() ? QJsonArray{items} : items.toArray();
        for(const auto& item : itemArray) {
            const auto object = item.toObject();

            const auto id   = jsonId(object.value("id"_L1));
            const auto name = object.value("name"_L1).toString();
            if(id.isEmpty() || name.trimmed().isEmpty() || !ids.insert(id).second) {
                return std::unexpected{tr("Invalid playlist information.")};
            }

            playlists.push_back({.id         = id,
                                 .name       = name,
                                 .changed    = object.value("changed"_L1).toString(),
                                 .trackCount = object.value("songCount"_L1).toInt(-1)});
        }
        return playlists;
    });
}

QFuture<RemoteMedia> SubsonicClient::resolve(const QString& method, QUrlQuery query, std::stop_token token)
{
    // Recheck both routes, as playback can be the first request after a network change
    const bool recheck = method == "stream"_L1 && m_alternative.isValid() && m_alternative != m_primary;

    const auto server = m_server.load();
    if(!recheck && server != Server::Unknown) {
        return Utils::makeReadyFuture(RemoteMedia{.url = url(server, method, std::move(query)), .error = {}});
    }

    return selectServer(recheck).then(this, [this, method, query, token](const Response& response) {
        if(!response.error.isEmpty() || token.stop_requested()) {
            return RemoteMedia{.url = {}, .error = response.error};
        }
        return RemoteMedia{.url = url(m_server.load(), method, query), .error = {}};
    });
}

QUrl SubsonicClient::serverUrl(const QString& address)
{
    QUrl result{address.trimmed(), QUrl::StrictMode};
    if(!result.isValid() || result.host().isEmpty() || (result.scheme() != "https"_L1 && result.scheme() != "http"_L1)
       || !result.userInfo().isEmpty() || result.hasQuery() || result.hasFragment()) {
        return {};
    }

    QString path = result.path();
    while(path.endsWith(u'/')) {
        path.chop(1);
    }
    if(path.endsWith("/rest"_L1)) {
        path.chop(5);
    }
    result.setPath(path + "/rest/"_L1);
    return result;
}

bool SubsonicClient::usingAlternative() const
{
    return m_server.load() == Server::Alternative;
}

bool SubsonicClient::isNavidrome() const
{
    return m_navidrome.load();
}

bool SubsonicClient::isOpenSubsonic() const
{
    return m_openSubsonic.load();
}

SubsonicClient::PlaybackReportSupport SubsonicClient::playbackReportSupport() const
{
    return m_playbackReportSupport;
}

void SubsonicClient::reportPlayback(const QString& id, const LibrarySourcePlaybackEvent& event, std::stop_token token)
{
    if(token.stop_requested() || m_stopping.load()) {
        return;
    }

    const auto enqueue = [&](const QString& state, bool updatePosition = false) {
        m_reports.push_back({.id             = id,
                             .positionMs     = event.positionMs,
                             .state          = state,
                             .updatePosition = updatePosition,
                             .token          = token});
    };

    switch(event.type) {
        case LibrarySourcePlaybackEvent::Type::Started:
            if(isOpenSubsonic() && m_playbackReportSupport == PlaybackReportSupport::Unknown && !m_discovering
               && m_server.load() != Server::Unknown) {
                discoverExtensions();
            }
            m_paused = false;
            // The track has already been committed
            enqueue(u"starting"_s);
            enqueue(u"playing"_s);
            break;
        case LibrarySourcePlaybackEvent::Type::Paused:
            m_paused = true;
            enqueue(u"paused"_s);
            break;
        case LibrarySourcePlaybackEvent::Type::Resumed:
            m_paused = false;
            enqueue(u"playing"_s, true);
            break;
        case LibrarySourcePlaybackEvent::Type::Seeked:
            enqueue(m_paused ? u"paused"_s : u"playing"_s, true);
            break;
        case LibrarySourcePlaybackEvent::Type::Progress:
            enqueue(u"playing"_s);
            break;
        case LibrarySourcePlaybackEvent::Type::Stopped:
        case LibrarySourcePlaybackEvent::Type::Finished:
            enqueue(u"stopped"_s);
            break;
    }

    sendNextReport();
}

void SubsonicClient::timerEvent(QTimerEvent* event)
{
    if(event->timerId() == m_alternativeTimer.timerId()) {
        m_alternativeTimer.stop();
        probe(Server::Alternative);
        return;
    }
    QObject::timerEvent(event);
}

void SubsonicClient::identifyServer(const QJsonObject& response)
{
    m_identified = true;

    if(response.value("type"_L1).toString().compare(QLatin1StringView{NavidromeId}, Qt::CaseInsensitive) == 0) {
        m_navidrome.store(true);
    }
    if(response.value("openSubsonic"_L1).toBool() && !m_openSubsonic.exchange(true) && m_sourceCount > 0) {
        discoverExtensions();
    }
    else if(!isOpenSubsonic()) {
        m_playbackReportSupport = PlaybackReportSupport::Unsupported;
    }
}

void SubsonicClient::discoverExtensions()
{
    m_discovering           = true;
    m_playbackReportSupport = PlaybackReportSupport::Unknown;
    // Optional discovery shouldn't delay scans on failure
    send(url(m_server.load(), u"getOpenSubsonicExtensions"_s, {}), {}).then(this, [this](const Response& response) {
        m_discovering = false;
        // Leave support unknown after a transient failure so the next track retries discovery
        if(response.error.isEmpty()) {
            const auto extensions   = response.object.value("openSubsonicExtensions"_L1).toArray();
            const bool supported    = std::ranges::any_of(extensions, [](const QJsonValue& value) {
                const auto extension = value.toObject();
                return extension.value("name"_L1) == "playbackReport"_L1
                    && extension.value("versions"_L1).toArray().contains(1);
            });
            m_playbackReportSupport = supported ? PlaybackReportSupport::Supported : PlaybackReportSupport::Unsupported;
        }
        else if(!response.transportFailure && response.httpStatus != 429 && response.httpStatus < 500) {
            m_playbackReportSupport = PlaybackReportSupport::Unsupported;
        }
        sendNextReport();
    });
}

void SubsonicClient::sendNextReport()
{
    if(m_reporting || m_discovering || m_stopping.load() || m_reports.empty()) {
        return;
    }

    if(!m_identified) {
        // Playback can precede the first library scan
        m_reporting = true;

        request(u"ping"_s, {}, {}).then(this, [this](const Response& response) {
            m_reporting = false;
            if(!response.error.isEmpty()) {
                m_reports.clear();
                return;
            }
            sendNextReport();
        });
        return;
    }

    const bool timeline = m_playbackReportSupport == PlaybackReportSupport::Supported;
    while(!m_reports.empty()) {
        const auto report = std::move(m_reports.front());
        m_reports.pop_front();
        if(report.token.stop_requested()) {
            continue;
        }

        QUrlQuery query;
        if(timeline) {
            query.addQueryItem(u"mediaId"_s, report.id);
            query.addQueryItem(u"mediaType"_s, u"song"_s);
            query.addQueryItem(u"positionMs"_s, QString::number(report.positionMs));
            query.addQueryItem(u"state"_s, report.state);
            query.addQueryItem(u"ignoreScrobble"_s, u"true"_s);
        }
        else {
            if(report.state != "starting"_L1 && !(isNavidrome() && report.updatePosition)) {
                continue;
            }

            query.addQueryItem(u"id"_s, report.id);
            query.addQueryItem(u"submission"_s, u"false"_s);
            if(isNavidrome()) {
                query.addQueryItem(u"position"_s, QString::number(report.positionMs / 1000));
            }
        }

        m_reporting = true;

        request(timeline ? u"reportPlayback"_s : u"scrobble"_s, query, report.token)
            .then(this, [this, timeline, report](const Response& response) {
                m_reporting = false;

                if(timeline && response.httpStatus == 404) {
                    m_playbackReportSupport = PlaybackReportSupport::Unsupported;
                    m_reports.push_front(report);
                }
                else if(!response.error.isEmpty() && !report.token.stop_requested()) {
                    qWarning() << "Subsonic playback reporting failed:" << response.error;
                }

                sendNextReport();
            });
        return;
    }
}

QFuture<Response> SubsonicClient::selectServer(bool recheck)
{
    const auto promise = std::make_shared<QPromise<Response>>();
    promise->start();

    auto future = promise->future();
    QMetaObject::invokeMethod(this, [this, promise, recheck]() {
        if(m_stopping.load()) {
            promise->addResult(Response{.object = {}, .error = tr("The library source is unavailable.")});
            promise->finish();
            return;
        }

        if(m_server.load() != Server::Unknown
           && (!recheck || (m_lastProbe.isValid() && !m_lastProbe.hasExpired(30000)))) {
            promise->addResult(m_selectedPing);
            promise->finish();
            return;
        }

        m_waiters.push_back(promise);
        if(m_waiters.size() == 1) {
            m_probeStop  = std::stop_source{};
            m_probeError = {};
            m_alternativeTimer.start(350, this);
            probe(Server::Primary);
        }
    });
    return future;
}

void SubsonicClient::probe(Server server)
{
    const auto token = m_probeStop.get_token();
    send(url(server, u"ping"_s, {}), token).then(this, [this, server, token](const Response& response) {
        if(token.stop_requested()) {
            return;
        }

        if(response.error.isEmpty()) {
            m_lastProbe.start();
            m_selectedPing = response;
            m_server.store(server);
            identifyServer(response.object);
            finishSelection(response);
        }
        else if(!m_probeError.error.isEmpty()) {
            const auto primary     = server == Server::Primary ? response.error : m_probeError.error;
            const auto alternative = server == Server::Alternative ? response.error : m_probeError.error;
            auto failure           = response.transportFailure ? m_probeError : response;
            failure.error          = tr("Primary server: %1\nAlternative server: %2").arg(primary, alternative);
            finishSelection(failure);
        }
        else {
            m_probeError = response;
            if(m_alternativeTimer.isActive()) {
                m_alternativeTimer.stop();
                probe(Server::Alternative);
            }
        }
    });
}

void SubsonicClient::finishSelection(const Response& response)
{
    m_alternativeTimer.stop();
    m_probeStop.request_stop();

    const auto waiters = std::exchange(m_waiters, {});
    for(const auto& waiter : waiters) {
        waiter->addResult(response);
        waiter->finish();
    }
}

QFuture<Response> SubsonicClient::send(const QUrl& requestUrl, std::stop_token token)
{
    const auto promise = std::make_shared<QPromise<Response>>();
    promise->start();

    auto future = promise->future();
    QMetaObject::invokeMethod(this, [this, promise, requestUrl, token]() {
        if(token.stop_requested() || m_stopping.load() || !requestUrl.isValid()) {
            promise->addResult(Response{
                .object = {}, .error = tr("The library source is unavailable or its configuration is invalid.")});
            promise->finish();
            return;
        }

        auto request = makeNetworkRequest(requestUrl, NetworkRequestOption::Private);
        request.setTransferTimeout(15000);

        auto* reply = m_network->get(request);
        m_requests.emplace(reply, promise);

        const auto cancellation = std::make_shared<std::stop_callback<std::function<void()>>>(
            token, [reply] { QMetaObject::invokeMethod(reply, &QNetworkReply::abort, Qt::QueuedConnection); });

        QObject::connect(reply, &QNetworkReply::finished, this, [this, reply, promise, cancellation]() {
            m_requests.erase(reply);

            auto result = parseResponse(*reply);
            if(result.error.isEmpty()) {
                if(m_server.load() != Server::Unknown) {
                    identifyServer(result.object);
                }
                Q_EMIT authenticated();
            }

            reply->deleteLater();
            promise->addResult(std::move(result));
            promise->finish();
        });
    });
    return future;
}

Response SubsonicClient::parseResponse(QNetworkReply& reply)
{
    Response result;
    result.httpStatus        = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    result.retryAfterSeconds = reply.rawHeader("Retry-After").toInt();

    if(reply.error() != QNetworkReply::NoError || result.httpStatus >= 400) {
        result.transportFailure = result.httpStatus == 0 && reply.error() != QNetworkReply::OperationCanceledError;
        result.error = result.httpStatus >= 400
                         ? tr("The server request failed (HTTP %1).").arg(result.httpStatus)
                         : tr("The server request failed (network error %1).").arg(static_cast<int>(reply.error()));
        return result;
    }

    const auto document = QJsonDocument::fromJson(reply.readAll());
    result.object       = document.object().value("subsonic-response"_L1).toObject();
    if(result.object.isEmpty()) {
        result.error = tr("The server returned an invalid Subsonic response.");
    }
    else if(result.object.value("status"_L1) != "ok"_L1) {
        const auto failure = result.object.value("error"_L1).toObject();
        result.errorCode   = failure.value("code"_L1).toVariant().toInt();
        result.error       = failure.value("message"_L1).toString();
        if(result.error.isEmpty()) {
            result.error = tr("The Subsonic request failed.");
        }
    }
    return result;
}

QUrl SubsonicClient::url(Server server, const QString& method, QUrlQuery query) const
{
    QUrl result = server == Server::Alternative ? m_alternative : m_primary;
    if(!result.isValid()) {
        return {};
    }

    result.setPath(result.path() + method);

    const bool useHex = m_config.value("authMethod"_L1).toString() == "hex"_L1;
    const auto apiKey = m_credentials.find(u"apiKey"_s);
    if(!useHex && apiKey != m_credentials.end() && !apiKey->second.isEmpty()) {
        query.addQueryItem(u"apiKey"_s, apiKey->second);
    }
    else {
        query.addQueryItem(u"u"_s, m_config.value("username"_L1).toString());

        const auto password      = m_credentials.find(u"password"_s);
        const auto passwordBytes = password != m_credentials.end() ? password->second.toUtf8() : QByteArray{};
        if(useHex) {
            query.addQueryItem(u"p"_s, u"enc:"_s + QString::fromLatin1(passwordBytes.toHex()));
        }
        else {
            const auto salt                 = QUuid::createUuid().toString(QUuid::Id128);
            const QByteArray saltedPassword = passwordBytes + salt.toUtf8();
            query.addQueryItem(u"s"_s, salt);
            query.addQueryItem(
                u"t"_s, QString::fromLatin1(QCryptographicHash::hash(saltedPassword, QCryptographicHash::Md5).toHex()));
        }
    }

    query.addQueryItem(u"v"_s, ApiVersion);
    query.addQueryItem(u"c"_s, u"fooyin"_s);
    query.addQueryItem(u"f"_s, u"json"_s);
    result.setQuery(query);
    return result;
}
} // namespace Fooyin::Subsonic
