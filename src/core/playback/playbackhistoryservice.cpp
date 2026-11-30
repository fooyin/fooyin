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

#include <core/player/playbackhistoryservice.h>

#include "core/database/librarydatabase.h"
#include "core/database/playbackhistorydatabase.h"
#include "core/database/trackdatabase.h"

#include <core/constants.h>
#include <core/player/playbacklisteningtracker.h>
#include <core/player/playercontroller.h>
#include <core/scripting/scriptparser.h>
#include <core/track.h>
#include <utils/async.h>
#include <utils/database/dbconnectionhandler.h>
#include <utils/database/dbconnectionprovider.h>
#include <utils/database/dbexecutor.h>
#include <utils/database/dbtransaction.h>
#include <utils/stringcollator.h>

#include <QBasicTimer>
#include <QDateTime>
#include <QLoggingCategory>
#include <QPromise>
#include <QTimerEvent>
#include <QUrl>

#include <map>
#include <ranges>

using namespace Qt::StringLiterals;

Q_LOGGING_CATEGORY(HISTORY_SERVICE, "fy.playbackhistory")

constexpr int CheckpointIntervalMs = 30000;

namespace Fooyin {
namespace {
qint64 currentTimeMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

QString rawStreamTitle(const Track& track)
{
    for(const auto& tag : {u"STREAMTITLE"_s, u"ICY_TITLE"_s}) {
        const QString value = track.extraTag(tag).join(QLatin1StringView{Constants::UnitSeparator});
        if(!value.isEmpty()) {
            return value;
        }
    }
    return {};
}

PlaybackEvent eventForTrack(const Track& track, qint64 timestamp)
{
    PlaybackEvent event;
    event.startedAt        = timestamp;
    event.lastCheckpointAt = timestamp;
    event.title            = track.title();
    event.artists          = track.artists();
    event.album            = track.album();
    event.albumArtists     = track.albumArtists();
    event.genres           = track.genres();
    event.composers        = track.composers();
    event.date             = track.date();
    event.year             = track.year();
    event.trackNumber      = track.trackNumber();
    event.discNumber       = track.discNumber();
    event.filepath         = track.filepath();
    event.durationMs       = track.duration();
    event.codec            = track.codec();
    event.codecProfile     = track.codecProfile();
    event.encoding         = track.encoding();
    event.bitrate          = track.bitrate();
    event.bitDepth         = track.bitDepth();
    event.sampleRate       = track.sampleRate();
    return event;
}
} // namespace

class PlaybackHistoryServicePrivate
{
public:
    enum class Write : uint8_t
    {
        Start = 0,
        ResumeAfterClear,
        Checkpoint,
        Finalise,
        Metadata,
    };

    struct Reset
    {
        uint64_t revision{0};
        PlaybackEvent before;
        PlaybackEvent after;
    };

    struct Session
    {
        ListeningHistoryMode mode{ListeningHistoryMode::FullHistory};
        PlaybackSource source{};
        // Only the main thread accesses this revision; submissions capture it by value
        uint64_t mainRevision{0};
        // Only the executor accesses persistence state after the session is submitted
        std::shared_ptr<const Reset> reset{};
        qint64 eventId{-1};
        qint64 sourceId{-1};
        qint64 spanId{-1};
        uint64_t checkpointMs{0};
        bool finalised{false};
    };

    struct ClearRequest
    {
        std::shared_ptr<Session> session;
        std::shared_ptr<const Reset> reset{};
        std::optional<StreamMetadataSpan> span;
        QFuture<bool> finished;
    };

    PlaybackHistoryServicePrivate(PlaybackHistoryService* service, PlayerController* controller,
                                  DbConnectionPoolPtr pool);

    void recoverOpenEvents();
    void finishHistoryClear(bool cleared);
    void notifyHistoryWrite(QFuture<PlaybackEvent> result);
    void startEvent(uint64_t itemId, const Track& track);
    void finaliseEvent();
    void checkpointEvent();
    void updateCheckpointTime();
    void updateStreamMetadata(const Track& track, bool allowTitleOnly = false);
    void handlePlayState(Player::PlayState state);

    QFuture<PlaybackEvent> write(const std::shared_ptr<Session>& target, PlaybackEvent event, Write kind,
                                 std::optional<StreamMetadataSpan> span = {});
    [[nodiscard]] std::shared_ptr<Session> liveSession(const std::optional<PlaybackEvent>& live,
                                                       const std::optional<PlaybackEvent>& current) const;

    static std::optional<PlaybackEvent> liveSnapshot(std::optional<PlaybackEvent> live,
                                                     const std::shared_ptr<Session>& target, uint64_t revision);

    static PlaybackEvent resetEvent(PlaybackEvent event, const Reset& reset);

    PlaybackHistoryService* self;
    PlayerController* playerController;
    DbConnectionPoolPtr dbPool;
    DbExecutor executor;
    std::optional<PlaybackEvent> currentEvent;
    std::optional<StreamMetadataSpan> currentSpan;
    uint64_t currentItemId{0};
    QBasicTimer checkpointTimer;
    ListeningHistoryMode trackingMode{ListeningHistoryMode::FullHistory};
    qint64 totalsSessionId{-1};
    bool shutdown{false};
    std::shared_ptr<Session> session;
    std::shared_ptr<ClearRequest> clearRequest;
    uint64_t generation{0};
};

PlaybackHistoryServicePrivate::PlaybackHistoryServicePrivate(PlaybackHistoryService* service,
                                                             PlayerController* controller, DbConnectionPoolPtr pool)
    : self{service}
    , playerController{controller}
    , dbPool{std::move(pool)}
    , executor{dbPool}
{
    recoverOpenEvents();

    const auto* tracker = playerController->listeningTracker();
    QObject::connect(tracker, &PlaybackListeningTracker::sessionStarted, self,
                     [this](const ListeningSession& listeningSession) {
                         startEvent(listeningSession.itemId, listeningSession.track);
                     });
    QObject::connect(tracker, &PlaybackListeningTracker::sessionEnded, self, [this] { finaliseEvent(); });
    QObject::connect(tracker, &PlaybackListeningTracker::listeningTimeChanged, self,
                     [this](uint64_t itemId, uint64_t deltaMs) {
                         if(currentEvent && itemId == currentItemId) {
                             currentEvent->listeningTimeMs += deltaMs;
                             currentEvent->lastCheckpointAt = currentTimeMs();
                         }
                     });
    QObject::connect(playerController, &PlayerController::trackPlayed, self, [this](const Track& track) {
        if(trackingMode == ListeningHistoryMode::FullHistory && currentEvent && !track.isRemote()
           && !currentEvent->playedAt) {
            currentEvent->playedAt = currentTimeMs();
            checkpointEvent();
        }
    });
    QObject::connect(playerController, &PlayerController::playStateChanged, self,
                     [this](Player::PlayState state) { handlePlayState(state); });
    QObject::connect(tracker, &PlaybackListeningTracker::metadataChanged, self,
                     [this](const ListeningSession& listeningSession) {
                         if(currentEvent && listeningSession.track.isRemote()) {
                             updateStreamMetadata(listeningSession.track, true);
                         }
                     });
}

PlaybackHistoryService::PlaybackHistoryService(PlayerController* playerController, DbConnectionPoolPtr dbPool,
                                               QObject* parent)
    : QObject{parent}
    , p{std::make_unique<PlaybackHistoryServicePrivate>(this, playerController, std::move(dbPool))}
{ }

PlaybackHistoryService::~PlaybackHistoryService()
{
    shutdown();
}

std::optional<PlaybackEvent> PlaybackHistoryService::currentEvent() const
{
    if(p->trackingMode == ListeningHistoryMode::FullHistory && p->currentEvent && p->currentEvent->id < 0) {
        return {};
    }
    return p->currentEvent;
}

PlaybackSourceKind PlaybackHistoryService::currentSourceKind() const
{
    return p->playerController->currentTrack().isRemote() ? PlaybackSourceKind::RemoteStream
                                                          : PlaybackSourceKind::LocalTrack;
}

QFuture<PlaybackHistoryOverview> PlaybackHistoryService::queryOverview(PlaybackHistoryScope scope) const
{
    return queryOverview(scope, currentEvent());
}

QFuture<PlaybackHistoryOverview>
PlaybackHistoryService::queryOverview(PlaybackHistoryScope scope, const std::optional<PlaybackEvent>& liveEvent) const
{
    const qint64 generatedAt = currentTimeMs();
    const auto session       = p->liveSession(liveEvent, p->currentEvent);
    return p->executor
        .submit([scope, generatedAt, liveEvent, session,
                 revision = session ? session->mainRevision : 0](const DbConnectionProvider& provider) {
            PlaybackHistoryDatabase database;
            database.initialise(provider);
            return database.overview(scope, generatedAt,
                                     PlaybackHistoryServicePrivate::liveSnapshot(liveEvent, session, revision));
        })
        .onFailed([scope] {
            qCWarning(HISTORY_SERVICE) << "Unable to query listening history";
            PlaybackHistoryOverview overview;
            overview.scope = scope;
            return overview;
        });
}

QFuture<PlaybackHistoryPage> PlaybackHistoryService::queryHistory(const PlaybackHistoryQuery& query) const
{
    return p->executor
        .submit([query, liveEvent = currentEvent(), session = p->session,
                 revision = p->session ? p->session->mainRevision : 0](const DbConnectionProvider& provider) {
            PlaybackHistoryDatabase database;
            database.initialise(provider);
            return database.history(query, PlaybackHistoryServicePrivate::liveSnapshot(liveEvent, session, revision));
        })
        .onFailed([] {
            qCWarning(HISTORY_SERVICE) << "Unable to query listening history";
            return PlaybackHistoryPage{};
        });
}

QFuture<std::vector<StreamMetadataSpan>> PlaybackHistoryService::queryMetadataSpans(qint64 eventId) const
{
    return p->executor
        .submit([eventId](const DbConnectionProvider& provider) {
            PlaybackHistoryDatabase database;
            database.initialise(provider);
            return database.metadataSpans(eventId);
        })
        .onFailed([] {
            qCWarning(HISTORY_SERVICE) << "Unable to query listening history metadata";
            return std::vector<StreamMetadataSpan>{};
        });
}

QFuture<std::vector<PlaybackSourceRanking>>
PlaybackHistoryService::querySourceRankings(const PlaybackRankingQuery& query) const
{
    return querySourceRankings(query, currentEvent());
}

QFuture<std::vector<PlaybackSourceRanking>>
PlaybackHistoryService::querySourceRankings(const PlaybackRankingQuery& query,
                                            const std::optional<PlaybackEvent>& liveEvent) const
{
    const auto session = p->liveSession(liveEvent, p->currentEvent);
    return p->executor
        .submit([query, liveEvent, session,
                 revision = session ? session->mainRevision : 0](const DbConnectionProvider& provider) {
            PlaybackHistoryDatabase database;
            database.initialise(provider);
            return database.sourceRankings(query,
                                           PlaybackHistoryServicePrivate::liveSnapshot(liveEvent, session, revision));
        })
        .onFailed([] {
            qCWarning(HISTORY_SERVICE) << "Unable to query listening history rankings";
            return std::vector<PlaybackSourceRanking>{};
        });
}

QFuture<LibraryStatistics> PlaybackHistoryService::queryLibraryStatistics() const
{
    return Utils::asyncExec([dbPool = p->dbPool]() {
        const DbConnectionHandler connectionHandler{dbPool};
        PlaybackHistoryDatabase database;
        database.initialise(DbConnectionProvider{dbPool});
        return database.libraryStatistics();
    });
}

QFuture<std::vector<LibraryGroupStatistics>> PlaybackHistoryService::queryLibraryBreakdown(const QString& script) const
{
    return Utils::asyncExec([dbPool = p->dbPool, script]() -> std::vector<LibraryGroupStatistics> {
        ScriptParser parser;
        const auto parsed = parser.parse(script);
        if(script.trimmed().isEmpty() || !parsed.isValid()) {
            return {};
        }

        const DbConnectionHandler connectionHandler{dbPool};
        const DbConnectionProvider provider{dbPool};

        TrackDatabase tracks;
        tracks.initialise(provider);
        LibraryDatabase libraryDatabase;
        libraryDatabase.initialise(provider);
        LibraryInfoMap libraries;
        libraryDatabase.getAllLibraries(libraries);

        const ScriptContext context{.libraries = &libraries};

        std::map<QString, LibraryGroupStatistics> grouped;
        for(const auto& track : tracks.getAllTracks()) {
            if(track.libraryId() < 0) {
                continue;
            }

            const QString name = parser.evaluate(parsed, track, context);
            auto& group        = grouped[name];
            group.name         = name;
            ++group.trackCount;
            group.totalDurationMs += track.duration();
            group.totalFileSize += track.fileSize();
            group.totalPlayCount += std::max(0, track.playCount());
        }

        std::vector<LibraryGroupStatistics> groups;
        groups.reserve(grouped.size());

        for(auto& group : grouped | std::views::values) {
            groups.push_back(std::move(group));
        }

        StringCollator collator;
        collator.setCaseSensitivity(Qt::CaseInsensitive);

        std::ranges::sort(groups, [&collator](const auto& lhs, const auto& rhs) {
            return lhs.trackCount != rhs.trackCount ? lhs.trackCount > rhs.trackCount
                                                    : collator.compare(lhs.name, rhs.name) < 0;
        });

        return groups;
    });
}

void PlaybackHistoryService::setTrackingMode(int mode)
{
    const auto selected = static_cast<ListeningHistoryMode>(std::clamp(mode, 0, 2));
    if(p->shutdown || p->trackingMode == selected) {
        return;
    }

    p->finaliseEvent();
    p->trackingMode = selected;
    if(const auto session = p->playerController->listeningTracker()->currentSession()) {
        p->startEvent(session->itemId, session->track);
    }
}

QFuture<bool> PlaybackHistoryService::clearHistory()
{
    if(p->shutdown || p->clearRequest) {
        QPromise<bool> promise;
        promise.start();
        promise.addResult(false);
        promise.finish();
        return promise.future();
    }

    p->updateCheckpointTime();

    const auto request = std::make_shared<PlaybackHistoryServicePrivate::ClearRequest>();
    request->session   = p->session;
    if(p->currentEvent) {
        auto reset      = std::make_shared<PlaybackHistoryServicePrivate::Reset>();
        reset->revision = p->session->mainRevision;
        reset->before   = *p->currentEvent;
        reset->after    = eventForTrack(p->playerController->currentTrack(), currentTimeMs());
        if(p->trackingMode == ListeningHistoryMode::TotalsOnly) {
            reset->after.id = --p->totalsSessionId;
        }
        request->reset = std::move(reset);

        const auto track = p->playerController->currentTrack();
        if(p->trackingMode == ListeningHistoryMode::FullHistory && track.isRemote()) {
            StreamMetadataSpan span;
            span.rawStreamTitle  = rawStreamTitle(track);
            span.title           = track.title();
            span.artists         = track.artists();
            span.album           = track.album();
            span.startedOffsetMs = p->currentEvent->listeningTimeMs;
            if(!span.rawStreamTitle.isEmpty() || !span.artists.isEmpty() || !span.album.isEmpty()) {
                request->span = std::move(span);
            }
        }
    }

    ++p->generation;
    p->clearRequest   = request;
    request->finished = p->executor
                            .submit([request](const DbConnectionProvider& provider) {
                                PlaybackHistoryDatabase database;
                                database.initialise(provider);
                                if(!database.clearHistory()) {
                                    return false;
                                }
                                if(request->session) {
                                    auto& session        = *request->session;
                                    session.reset        = request->reset;
                                    session.eventId      = -1;
                                    session.sourceId     = -1;
                                    session.spanId       = -1;
                                    session.checkpointMs = 0;
                                    session.finalised    = false;
                                }
                                return true;
                            })
                            .onFailed([] {
                                qCWarning(HISTORY_SERVICE) << "Unable to clear listening history";
                                return false;
                            });
    if(request->session) {
        p->notifyHistoryWrite(p->write(request->session, request->reset->before,
                                       PlaybackHistoryServicePrivate::Write::ResumeAfterClear, request->span));
    }

    return request->finished.then(this, [this, request](bool cleared) {
        if(p->clearRequest == request) {
            p->finishHistoryClear(cleared);
        }
        return cleared;
    });
}

void PlaybackHistoryService::playbackError()
{
    p->finaliseEvent();
}

void PlaybackHistoryService::shutdown()
{
    if(std::exchange(p->shutdown, true)) {
        return;
    }

    if(p->clearRequest) {
        p->finishHistoryClear(p->clearRequest->finished.result());
    }
    p->finaliseEvent();
    p->executor.shutdown();
}

void PlaybackHistoryService::timerEvent(QTimerEvent* event)
{
    if(event->timerId() == p->checkpointTimer.timerId()) {
        p->checkpointEvent();
        return;
    }
    QObject::timerEvent(event);
}

void PlaybackHistoryServicePrivate::recoverOpenEvents()
{
    executor
        .submit([](const DbConnectionProvider& provider) {
            PlaybackHistoryDatabase database;
            database.initialise(provider);
            for(PlaybackEvent event : database.openEvents()) {
                event.endedAt          = event.lastCheckpointAt > 0 ? event.lastCheckpointAt : event.startedAt;
                event.lastCheckpointAt = *event.endedAt;
                if(!database.finaliseEvent(event)) {
                    qCWarning(HISTORY_SERVICE) << "Unable to recover listening history event:" << event.id;
                }
            }
        })
        .onFailed([] { qCWarning(HISTORY_SERVICE) << "Unable to recover listening history"; });
}

void PlaybackHistoryServicePrivate::finishHistoryClear(bool cleared)
{
    const auto request = std::exchange(clearRequest, {});
    if(!request || !cleared) {
        return;
    }

    if(request->session) {
        request->session->mainRevision = request->reset->revision + 1;
        if(session == request->session && currentEvent) {
            currentEvent = resetEvent(std::move(*currentEvent), *request->reset);

            const auto beforeMs = request->reset->before.listeningTimeMs;
            if(currentSpan && currentSpan->startedOffsetMs >= beforeMs) {
                currentSpan->startedOffsetMs -= beforeMs;
            }
            else {
                currentSpan = request->span;
                if(currentSpan) {
                    currentSpan->startedOffsetMs = 0;
                }
            }
            if(currentSpan) {
                currentSpan->eventId = currentEvent->id;
            }
        }
    }
    if(!shutdown) {
        Q_EMIT self->historyCleared();
    }
}

void PlaybackHistoryServicePrivate::notifyHistoryWrite(QFuture<PlaybackEvent> result)
{
    result.then(self, [this, target = session, revision = generation](const PlaybackEvent& event) {
        QMetaObject::invokeMethod(
            self,
            [this, target, revision, event]() {
                if(shutdown || revision != generation) {
                    return;
                }
                if(event.id == -1) {
                    qCWarning(HISTORY_SERVICE) << "Unable to store listening history event";
                    if(target == session) {
                        currentSpan.reset();
                    }
                    return;
                }
                if(target == session && currentEvent) {
                    currentEvent->id       = event.id;
                    currentEvent->sourceId = event.sourceId;
                }
                Q_EMIT self->historyChanged(event.id);
            },
            Qt::QueuedConnection);
    });
}

void PlaybackHistoryServicePrivate::startEvent(uint64_t itemId, const Track& track)
{
    if(shutdown || trackingMode == ListeningHistoryMode::Off || !track.isValid()) {
        return;
    }

    const qint64 now{currentTimeMs()};
    if(trackingMode == ListeningHistoryMode::TotalsOnly) {
        PlaybackEvent event;
        // Keep a distinct live identity without writing a source or playback event
        event.id               = --totalsSessionId;
        event.startedAt        = now;
        event.lastCheckpointAt = now;
        event.filepath         = track.filepath();
        currentEvent           = std::move(event);
        session                = std::make_shared<Session>(Session{.mode = trackingMode});
        currentItemId          = itemId;
        checkpointTimer.start(CheckpointIntervalMs, self);
        Q_EMIT self->historyChanged(currentEvent->id);
        return;
    }

    const auto listeningSession = playerController->listeningTracker()->currentSession();
    if(!listeningSession) {
        return;
    }

    const auto event = eventForTrack(track, now);
    currentEvent     = event;
    session          = std::make_shared<Session>(Session{.mode = trackingMode, .source = listeningSession->source});
    currentItemId    = itemId;
    checkpointTimer.start(CheckpointIntervalMs, self);

    notifyHistoryWrite(write(session, event, Write::Start));

    if(track.isRemote()) {
        updateStreamMetadata(track);
    }
}

void PlaybackHistoryServicePrivate::finaliseEvent()
{
    if(!currentEvent) {
        return;
    }

    checkpointTimer.stop();

    currentEvent->endedAt          = currentTimeMs();
    currentEvent->lastCheckpointAt = *currentEvent->endedAt;

    notifyHistoryWrite(write(session, *currentEvent, PlaybackHistoryServicePrivate::Write::Finalise));

    currentEvent.reset();
    currentSpan.reset();
    session.reset();
    currentItemId = 0;
}

void PlaybackHistoryServicePrivate::checkpointEvent()
{
    if(!currentEvent) {
        return;
    }

    updateCheckpointTime();

    notifyHistoryWrite(write(session, *currentEvent, PlaybackHistoryServicePrivate::Write::Checkpoint));
}

void PlaybackHistoryServicePrivate::updateCheckpointTime()
{
    if(currentEvent) {
        currentEvent->lastCheckpointAt = currentTimeMs();
    }
}

void PlaybackHistoryServicePrivate::updateStreamMetadata(const Track& track, bool allowTitleOnly)
{
    if(trackingMode != ListeningHistoryMode::FullHistory || !currentEvent || !track.isRemote()) {
        return;
    }

    StreamMetadataSpan span;
    span.eventId        = currentEvent->id;
    span.rawStreamTitle = rawStreamTitle(track);
    span.title          = track.title();
    span.artists        = track.artists();
    span.album          = track.album();

    if(span.rawStreamTitle.isEmpty() && span.artists.isEmpty() && span.album.isEmpty() && !allowTitleOnly) {
        return;
    }
    if(currentSpan && currentSpan->rawStreamTitle == span.rawStreamTitle && currentSpan->title == span.title
       && currentSpan->artists == span.artists && currentSpan->album == span.album) {
        return;
    }

    updateCheckpointTime();
    span.startedOffsetMs = currentEvent->listeningTimeMs;
    currentSpan          = span;
    notifyHistoryWrite(write(session, *currentEvent, Write::Metadata, std::move(span)));
}

void PlaybackHistoryServicePrivate::handlePlayState(Player::PlayState state)
{
    if(state == Player::PlayState::Playing) {
        if(!currentEvent && playerController->currentTrack().isValid()) {
            startEvent(playerController->currentPlaybackItemId(), playerController->currentTrack());
        }
        return;
    }

    if(state == Player::PlayState::Paused) {
        checkpointEvent();
    }
    if(state == Player::PlayState::Stopped) {
        finaliseEvent();
    }
}

QFuture<PlaybackEvent> PlaybackHistoryServicePrivate::write(const std::shared_ptr<Session>& target, PlaybackEvent event,
                                                            Write kind, std::optional<StreamMetadataSpan> span)
{
    return executor
        .submit([target, revision = target->mainRevision, event = std::move(event), kind,
                 span = std::move(span)](const DbConnectionProvider& provider) mutable -> PlaybackEvent {
            PlaybackHistoryDatabase database;
            database.initialise(provider);

            const bool reset = target->reset && revision == target->reset->revision;
            if(kind == Write::ResumeAfterClear && !reset) {
                if(target->mode == ListeningHistoryMode::TotalsOnly) {
                    event.listeningTimeMs = target->checkpointMs;
                }
                else {
                    event.id       = target->eventId;
                    event.sourceId = target->sourceId;
                }
                return event;
            }

            if(reset) {
                event = resetEvent(std::move(event), *target->reset);
                if(span) {
                    span->startedOffsetMs -= std::min(span->startedOffsetMs, target->reset->before.listeningTimeMs);
                }
            }
            if(kind == Write::ResumeAfterClear) {
                kind = span ? Write::Metadata : Write::Start;
            }

            if(target->mode == ListeningHistoryMode::TotalsOnly) {
                const auto delta      = event.listeningTimeMs - std::min(event.listeningTimeMs, target->checkpointMs);
                const auto sourceKind = Track::isRemotePath(event.filepath) ? PlaybackSourceKind::RemoteStream
                                                                            : PlaybackSourceKind::LocalTrack;
                if(!database.addListeningTime(sourceKind, event.lastCheckpointAt, delta)) {
                    return {};
                }
                target->checkpointMs = std::max(target->checkpointMs, event.listeningTimeMs);
                target->finalised    = kind == Write::Finalise;
                return event;
            }

            DbTransaction transaction{provider.db()};
            if(!transaction) {
                return {};
            }

            event.sourceId = target->sourceId;
            event.id       = target->eventId;
            if(event.id < 0) {
                event.sourceId = database.upsertSource(target->source);
                if(event.sourceId < 0) {
                    return {};
                }

                auto initial{event};
                initial.endedAt.reset();
                initial.playedAt.reset();
                initial.listeningTimeMs  = 0;
                initial.lastCheckpointAt = initial.startedAt;
                event.id                 = database.insertEvent(initial);
                if(event.id < 0) {
                    return {};
                }
            }

            qint64 spanId = target->spanId;
            if(kind == Write::Finalise) {
                if(!database.finaliseEvent(event)) {
                    return {};
                }
                spanId = -1;
            }
            else if(kind != Write::Start) {
                if(!database.checkpointEvent(event)) {
                    return {};
                }
                if(kind == Write::Metadata) {
                    if(spanId >= 0 && !database.closeMetadataSpan(spanId, event.listeningTimeMs)) {
                        return {};
                    }
                    spanId = -1;
                }
                if(span) {
                    span->eventId = event.id;
                    spanId        = database.insertMetadataSpan(*span);
                    if(spanId < 0) {
                        return {};
                    }
                }
            }

            if(!transaction.commit()) {
                return {};
            }
            target->eventId   = event.id;
            target->sourceId  = event.sourceId;
            target->spanId    = spanId;
            target->finalised = kind == Write::Finalise;
            return event;
        })
        .onFailed([] {
            qCWarning(HISTORY_SERVICE) << "Unable to store listening history";
            return PlaybackEvent{};
        });
}

std::shared_ptr<PlaybackHistoryServicePrivate::Session>
PlaybackHistoryServicePrivate::liveSession(const std::optional<PlaybackEvent>& live,
                                           const std::optional<PlaybackEvent>& current) const
{
    return live && current && live->id == current->id && live->startedAt == current->startedAt ? session : nullptr;
}

std::optional<PlaybackEvent> PlaybackHistoryServicePrivate::liveSnapshot(std::optional<PlaybackEvent> live,
                                                                         const std::shared_ptr<Session>& target,
                                                                         uint64_t revision)
{
    if(!live || (target && target->finalised)) {
        return {};
    }

    if(target && target->reset && target->reset->revision == revision) {
        live = resetEvent(std::move(*live), *target->reset);
        if(target->mode == ListeningHistoryMode::FullHistory) {
            live->id       = target->eventId;
            live->sourceId = target->sourceId;
        }
    }
    if(live->id < -1) {
        if(!target) {
            return {};
        }
        live->listeningTimeMs -= std::min(live->listeningTimeMs, target->checkpointMs);
    }

    return live;
}

PlaybackEvent PlaybackHistoryServicePrivate::resetEvent(PlaybackEvent event, const Reset& reset)
{
    auto after{reset.after};
    after.listeningTimeMs  = event.listeningTimeMs - std::min(event.listeningTimeMs, reset.before.listeningTimeMs);
    after.lastCheckpointAt = std::max(event.lastCheckpointAt, after.startedAt);
    after.endedAt          = event.endedAt;
    if(event.playedAt && (!reset.before.playedAt || *event.playedAt != *reset.before.playedAt)) {
        after.playedAt = event.playedAt;
    }
    return after;
}
} // namespace Fooyin
