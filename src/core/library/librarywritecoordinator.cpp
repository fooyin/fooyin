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

#include "librarywritecoordinator.h"

#include "core/fileaccesscoordinator.h"
#include "core/internalcoresettings.h"
#include "core/metadataoverrides.h"
#include "trackdatabasemanager.h"

#include <core/coresettings.h>
#include <core/engine/audioloader.h>
#include <core/engine/input/ratingtagpolicy.h>
#include <core/library/librarysourceregistry.h>
#include <utils/settings/settingsmanager.h>

#include <QFutureWatcher>
#include <QLoggingCategory>
#include <QPromise>
#include <QTimerEvent>

#include <algorithm>
#include <array>
#include <cmath>
#include <ranges>

using namespace std::chrono_literals;

Q_LOGGING_CATEGORY(LIB_WRITES, "fy.librarywrites")

#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
constexpr auto StatsUpdateInterval = 100ms;
#else
constexpr auto StatsUpdateInterval = 100;
#endif

constexpr std::array SourceStatFields{Fooyin::Track::Stat::Loved, Fooyin::Track::Stat::Rating,
                                      Fooyin::Track::Stat::Playcount};

namespace {
Fooyin::WriteRequest completedWriteRequest(QObject* context, int succeeded, int failed = 0)
{
    auto promise = std::make_shared<QPromise<Fooyin::WriteResult>>();
    promise->start();

    Fooyin::WriteRequest request;
    request.finished = promise->future();

    QMetaObject::invokeMethod(
        context,
        [promise = std::move(promise), succeeded, failed] {
            promise->addResult(Fooyin::WriteResult{.succeeded = succeeded, .failed = failed});
            promise->finish();
        },
        Qt::QueuedConnection);

    return request;
}
} // namespace

namespace Fooyin {
LibraryWriteCoordinator::LibraryWriteCoordinator(MusicLibrary* library, std::unique_ptr<TrackDatabaseManager> database,
                                                 std::shared_ptr<LibrarySourceRegistry> registry,
                                                 std::shared_ptr<AudioLoader> loader, SettingsManager* settings)
    : m_library{library}
    , m_settings{settings}
    , m_sourceRegistry{std::move(registry)}
    , m_audioLoader{std::move(loader)}
    , m_trackDatabaseManager{std::move(database)}
{
    m_trackDatabaseManager->moveToThread(&m_databaseThread);

    const auto* coordinator = m_audioLoader->fileAccessCoordinator();
    QObject::connect(
        coordinator, &FileAccessCoordinator::playbackFileClosed, this,
        [this] {
            if(m_requestedSource.isEmpty()) {
                flushWritableSources();
            }
        },
        Qt::QueuedConnection);
    QObject::connect(coordinator, &FileAccessCoordinator::writeGranted, this,
                     &LibraryWriteCoordinator::fileWriteGranted);
    QObject::connect(coordinator, &FileAccessCoordinator::writeReleased, this,
                     &LibraryWriteCoordinator::fileWriteReleased);

    QObject::connect(m_trackDatabaseManager.get(), &TrackDatabaseManager::gotTracks, this,
                     &LibraryWriteCoordinator::gotTracks);
    QObject::connect(m_trackDatabaseManager.get(), &TrackDatabaseManager::updatedTracks, this,
                     &LibraryWriteCoordinator::tracksUpdated);
    QObject::connect(m_trackDatabaseManager.get(), &TrackDatabaseManager::updatedTracksFileProperties, this,
                     &LibraryWriteCoordinator::tracksFilePropertiesUpdated);
    QObject::connect(m_trackDatabaseManager.get(), &TrackDatabaseManager::availabilityChecked, this,
                     &LibraryWriteCoordinator::tracksAvailabilityUpdated);
    QObject::connect(m_trackDatabaseManager.get(), &TrackDatabaseManager::sourceStatsSaveFailed, this, [this] {
        Q_EMIT m_library->sourceWriteFailed(
            tr("Could not save source statistics locally. Rescan the library to refresh them."));
    });
    QObject::connect(m_trackDatabaseManager.get(), &TrackDatabaseManager::updatedTracksStats, this,
                     &LibraryWriteCoordinator::tracksStatsUpdated);
    QObject::connect(m_trackDatabaseManager.get(), &TrackDatabaseManager::removedTracks, this,
                     &LibraryWriteCoordinator::tracksRemoved);

    const auto finished = [this](int operationId, const TrackList& tracks, int failed, bool cancelled) {
        finishWriteOperation(operationId, static_cast<int>(tracks.size()), failed, cancelled);
    };
    QObject::connect(m_trackDatabaseManager.get(), &TrackDatabaseManager::trackWriteCompleted, this, finished);
    QObject::connect(m_trackDatabaseManager.get(), &TrackDatabaseManager::trackCoverWriteCompleted, this, finished);
    QObject::connect(m_trackDatabaseManager.get(), &TrackDatabaseManager::unavailableTracksRemoved, this, finished);
    QObject::connect(m_trackDatabaseManager.get(), &TrackDatabaseManager::tracksDeleted, this, finished);

    const auto setDatabaseOnly = [this](const QVariant& value) {
        m_audioLoader->setDatabaseOnlyMetadataEdits(value.toBool());
    };
    setDatabaseOnly(m_settings->value(MetadataOverrides::DatabaseOnlyKey));
    m_settings->subscribe(MetadataOverrides::DatabaseOnlyKey, this, setDatabaseOnly);

    m_databaseThread.start();
    postDatabaseTask([this] { m_trackDatabaseManager->initialiseThread(); });
}

LibraryWriteCoordinator::~LibraryWriteCoordinator()
{
    cancelWriteOperations();
    m_trackDatabaseManager->closeThread();

    m_databaseThread.quit();
    m_databaseThread.wait();
}

bool LibraryWriteCoordinator::isIdle() const
{
    return m_writeOperations.empty();
}

void LibraryWriteCoordinator::getAllTracks()
{
    postDatabaseTask(
        [this, token = m_trackDatabaseManager->prepareWork()] { m_trackDatabaseManager->getAllTracks(token); });
}

void LibraryWriteCoordinator::saveUpdatedTracks(const TrackList& tracks)
{
    postDatabaseTask([this, tracks, workerToken = m_trackDatabaseManager->prepareWork()] {
        m_trackDatabaseManager->updateTracks(tracks, false, workerToken);
    });
}

WriteRequest LibraryWriteCoordinator::writeUpdatedTracks(std::vector<MetadataWrite> writes)
{
    TrackList activeTracks;
    std::vector<MetadataWrite> inactiveTracks;
    std::map<int, MetadataOverrides::LocalEdit> localEdits;
    inactiveTracks.reserve(writes.size());

    int rejected{0};
    for(auto& edit : writes) {
        const auto& track   = edit.track;
        const auto previous = track.isInDatabase() ? m_library->trackForId(track.id()) : Track{};
        auto destination    = edit.destination ? m_audioLoader->metadataEditDestination(track, *edit.destination)
                                               : m_audioLoader->metadataEditDestination(track);
        // Restoring the last override may have already removed its marker from the edited copy
        if(destination != MetadataEditDestination::Unavailable && MetadataOverrides::hasOverrides(previous)) {
            destination = MetadataEditDestination::Database;
        }
        if(destination == MetadataEditDestination::Unavailable
           || (edit.destination && *edit.destination != MetadataEditDestination::Automatic
               && *edit.destination != destination)) {
            ++rejected;
            continue;
        }
        edit.destination = destination;
        if(destination == MetadataEditDestination::Database) {
            localEdits.emplace(track.id(), MetadataOverrides::LocalEdit{
                                               .previous = previous, .changedFields = std::move(edit.changedFields)});
        }
        else if(m_pending.isActiveSource(track)) {
            activeTracks.push_back(track);
            m_pending.queueMetadata(std::move(edit));
            continue;
        }
        inactiveTracks.push_back(std::move(edit));
    }

    if(!activeTracks.empty()) {
        postDatabaseTask([this, activeTracks, workerToken = m_trackDatabaseManager->prepareWork()] {
            m_trackDatabaseManager->updateTracks(activeTracks, false, workerToken);
        });
    }

    if(inactiveTracks.empty()) {
        if(!activeTracks.empty()) {
            requestActiveWrite();
        }
        return completedWriteRequest(this, static_cast<int>(activeTracks.size()), rejected);
    }

    const auto operation = addWriteOperation(static_cast<int>(activeTracks.size()), rejected);

    postDatabaseTask([this, inactiveTracks = std::move(inactiveTracks), localEdits = std::move(localEdits),
                      operationId = operation.id, stopToken = operation.stopToken,
                      workerToken = m_trackDatabaseManager->prepareWork()] {
        m_trackDatabaseManager->updateTracks(inactiveTracks, true, operationId, stopToken, workerToken, {}, false,
                                             localEdits);
    });
    if(!activeTracks.empty()) {
        requestActiveWrite();
    }

    return operation.request;
}

WriteRequest LibraryWriteCoordinator::writeTrackCovers(const TrackCoverData& tracks)
{
    TrackCoverData inactiveWrites;
    inactiveWrites.coverData = tracks.coverData;

    int accepted{0};
    for(const auto& track : tracks.tracks) {
        if(m_pending.isActiveSource(track)) {
            m_pending.queueCovers(track, tracks.coverData);
            ++accepted;
        }
        else {
            inactiveWrites.tracks.push_back(track);
        }
    }
    if(inactiveWrites.tracks.empty()) {
        if(accepted > 0) {
            requestActiveWrite();
        }
        return completedWriteRequest(this, accepted);
    }

    const auto operation = addWriteOperation(accepted);

    postDatabaseTask([this, inactiveWrites, operationId = operation.id, stopToken = operation.stopToken,
                      workerToken = m_trackDatabaseManager->prepareWork()] {
        m_trackDatabaseManager->writeCovers(inactiveWrites, operationId, stopToken, workerToken);
    });
    if(accepted > 0) {
        requestActiveWrite();
    }

    return operation.request;
}

PendingTrackCoverProvider* LibraryWriteCoordinator::pendingTrackCoverProvider()
{
    return &m_pending;
}

void LibraryWriteCoordinator::editTrackStats(const TrackList& tracks, Track::Stats stats)
{
    for(auto track : tracks) {
        auto fields{stats};
        if(const auto item = m_sourceRegistry->item(track)) {
            const auto capabilities = item->source->statistics();
            fields &= capabilities.editable();

            const auto outgoing = fields & capabilities.synchronised;
            if(outgoing.testFlag(Track::Stat::Rating) && track.rating() > 0) {
                const auto steps = static_cast<float>(capabilities.ratingSteps);
                track.setRating(std::max(1.0F, std::round(track.rating() * steps)) / steps);
            }
            for(const auto field : SourceStatFields) {
                if(outgoing.testFlag(field)) {
                    sendSourceEdit(*item, track, field);
                }
            }
        }
        else if(isLibrarySourcePath(track.filepath())) {
            fields &= Track::Stat::Playcount;
        }

        if(fields) {
            queueTrackStats(track, fields);
        }
    }
    if(!m_pendingTrackStats.empty()) {
        m_statsTimer.start(StatsUpdateInterval, this);
    }
}

void LibraryWriteCoordinator::applySourceStatsChanges(const TrackList& tracks, Track::Stats stats)
{
    TrackList changes;

    for(const auto& track : tracks) {
        const auto item = m_sourceRegistry->item(track);
        if(!item) {
            continue;
        }

        const auto pending      = m_pendingTrackStats.find(QString::number(track.id()));
        const auto capabilities = item->source->statistics();
        if((pending != m_pendingTrackStats.end() && (pending->second.stats & stats))
           || (stats & capabilities.readable & capabilities.synchronised) != stats
           || (item->source->pendingStatistics(item->id) & stats)) {
            continue;
        }

        const auto outstanding = [&](Track::Stat field) {
            const auto edit = m_sourceEdits.find({track.filepath(), field});
            return stats.testFlag(field) && edit != m_sourceEdits.end()
                && edit->second.cancellation == item->cancellation;
        };
        if(std::ranges::any_of(SourceStatFields, outstanding)) {
            continue;
        }

        const Track current = m_library->trackForId(track.id());
        if(current.isValid() && current.filepath() == track.filepath()
           && current.statisticsRevision() == track.statisticsRevision()) {
            changes.push_back(track);
        }
    }

    if(!changes.empty()) {
        saveUpdatedTrackStats(changes, stats);
    }
}

Track::Stats LibraryWriteCoordinator::configuredFileTagStats() const
{
    Track::Stats stats;
    if(m_settings->value<Settings::Core::SavePlaycountToMetadata>()) {
        stats |= Track::Stat::Playcount;
    }
    if(managedRatingsEnabled() && m_settings->value<Settings::Core::SaveRatingToMetadata>()) {
        stats |= Track::Stat::Rating;
    }
    return stats;
}

QFuture<LibraryWriteCoordinator::StatisticsUpdate>
LibraryWriteCoordinator::manageStatistics(const PlaybackStatisticsRequest& request,
                                          std::shared_ptr<QPromise<PlaybackStatisticsResult>> progress)
{
    const auto promise = std::make_shared<QPromise<StatisticsUpdate>>();
    promise->start();
    const auto future = promise->future();

    m_statsTimer.stop();
    flushTrackStatsUpdates();
    m_statsMaintenance  = true;
    m_statsFileTagStats = request.fileTagStats;
    if(m_statsFileTagStats && !managedRatingsEnabled()) {
        m_statsFileTagStats->setFlag(Track::Stat::Rating, false);
    }

    QMetaObject::invokeMethod(m_trackDatabaseManager.get(), [this, request, promise, progress,
                                                             activeSourceKey = m_pending.activeSourceKey(),
                                                             workerToken     = m_trackDatabaseManager->prepareWork()] {
        promise->addResult(
            m_trackDatabaseManager->manageStatistics(request, activeSourceKey, workerToken, progress.get()));
        promise->finish();
    });

    return future;
}

void LibraryWriteCoordinator::finishStatisticsOperation(const StatisticsUpdate& update)
{
    m_pending.refreshStatistics(*m_library);

    for(const auto& track : update.tracks) {
        const auto fields = update.fileTagChanges.find(track.id());
        if(fields != update.fileTagChanges.end() && m_pending.isActiveSource(track)) {
            m_pending.queueStats(track, fields->second, m_statsFileTagStats);
        }
    }

    m_statsMaintenance = false;
    auto deferred      = std::move(m_deferredDatabaseTasks);
    m_deferredDatabaseTasks.clear();

    for(auto& task : deferred) {
        postDatabaseTask(std::move(task));
    }

    // Include statistics queued just before maintenance started
    flushTrackStatsUpdates();
    requestActiveWrite();
}

void LibraryWriteCoordinator::setActivePlaybackTrack(const Track& track)
{
    if(m_pending.setActiveSource(track) && m_requestedSource.isEmpty()) {
        flushWritableSources();
    }
}

void LibraryWriteCoordinator::flushPendingWrites()
{
    setActivePlaybackTrack({});
}

void LibraryWriteCoordinator::fileWriteGranted()
{
    if(m_statsMaintenance) {
        m_requestAgain = true;
    }
    else if(m_requestedSource == m_pending.activeSourceKey()) {
        m_requestAgain = false;
        flushWritableSources(m_requestedSource);
    }
    // The decoder must also be released after a failed or cancelled write
    QMetaObject::invokeMethod(m_trackDatabaseManager.get(),
                              [this] { m_audioLoader->fileAccessCoordinator()->finishWrite(); });
}

void LibraryWriteCoordinator::fileWriteReleased()
{
    // A track change can make a waiting edit writable without interrupting playback
    m_requestedSource.clear();
    flushWritableSources();
    if(std::exchange(m_requestAgain, false)) {
        requestActiveWrite();
    }
}

void LibraryWriteCoordinator::saveUpdatedTrackStats(const TrackList& tracks, Track::Stats stats)
{
    for(const Track& track : tracks) {
        queueTrackStats(track, stats);
    }

    m_statsTimer.start(StatsUpdateInterval, this);
}

void LibraryWriteCoordinator::checkTrackAvailability(const TrackList& tracks)
{
    postDatabaseTask([this, tracks, workerToken = m_trackDatabaseManager->prepareWork()] {
        m_trackDatabaseManager->checkTrackAvailability(tracks, workerToken);
    });
}

WriteRequest LibraryWriteCoordinator::removeUnavailableTracks(const TrackList& tracks)
{
    const auto operation = addWriteOperation();

    postDatabaseTask([this, tracks, operationId = operation.id, stopToken = operation.stopToken,
                      workerToken = m_trackDatabaseManager->prepareWork()] {
        m_trackDatabaseManager->removeUnavailbleTracks(tracks, operationId, stopToken, workerToken);
    });

    return operation.request;
}

WriteRequest LibraryWriteCoordinator::deleteTracks(const TrackList& tracks)
{
    const auto operation = addWriteOperation();

    postDatabaseTask([this, tracks, operationId = operation.id, stopToken = operation.stopToken,
                      workerToken = m_trackDatabaseManager->prepareWork()] {
        m_trackDatabaseManager->deleteTracks(tracks, operationId, stopToken, workerToken);
    });

    return operation.request;
}

void LibraryWriteCoordinator::finishDatabaseWork()
{
    if(!m_databaseThread.isRunning()) {
        return;
    }

    flushTrackStatsUpdates();
    if(!m_requestedSource.isEmpty()) {
        m_requestedSource.clear();
        postDatabaseTask([this] { m_audioLoader->fileAccessCoordinator()->playbackReleased(); });
    }
    m_pending.setActiveSource({});
    flushWritableSources();
    // Run cleanup after the last queued writes while plugin tag readers are still available
    QMetaObject::invokeMethod(
        m_trackDatabaseManager.get(),
        [this, token = m_trackDatabaseManager->prepareWork()] {
            m_trackDatabaseManager->cleanupTracks(token);
            m_databaseThread.quit();
        },
        Qt::QueuedConnection);
    m_databaseThread.wait();
}

void LibraryWriteCoordinator::timerEvent(QTimerEvent* event)
{
    if(event->timerId() == m_statsTimer.timerId()) {
        m_statsTimer.stop();
        if(flushTrackStatsUpdates()) {
            requestActiveWrite();
        }
        return;
    }
    QObject::timerEvent(event);
}

LibraryWriteCoordinator::WriteOperationToken LibraryWriteCoordinator::addWriteOperation(int accepted, int rejected)
{
    const auto promise = std::make_shared<QPromise<WriteResult>>();
    promise->start();

    std::stop_source stopSource;

    const int id                       = m_nextWriteOperationId++;
    const auto [operationIt, inserted] = m_writeOperations.emplace(
        id, WriteOperation{
                .stopSource = std::move(stopSource), .promise = promise, .accepted = accepted, .rejected = rejected});

    const auto& operation = operationIt->second;

    WriteRequest request;
    request.cancel = [stopSource = operation.stopSource] mutable {
        stopSource.request_stop();
    };
    request.finished = promise->future();

    return {.id = id, .stopToken = operation.stopSource.get_token(), .request = std::move(request)};
}

void LibraryWriteCoordinator::finishWriteOperation(int operationId, int succeeded, int failed, bool cancelled)
{
    const auto operationIt = m_writeOperations.find(operationId);
    if(operationIt == m_writeOperations.cend()) {
        return;
    }

    const int accepted = operationIt->second.accepted;
    failed += operationIt->second.rejected;
    const auto promise = std::move(operationIt->second.promise);
    m_writeOperations.erase(operationIt);

    if(!promise) {
        return;
    }

    promise->addResult(WriteResult{
        .state     = cancelled ? WriteState::Cancelled : WriteState::Completed,
        .succeeded = accepted + succeeded,
        .failed    = failed,
    });
    promise->finish();
    if(isIdle()) {
        Q_EMIT writesFinished();
    }
}

void LibraryWriteCoordinator::cancelWriteOperations()
{
    for(auto& operation : m_writeOperations | std::views::values) {
        operation.stopSource.request_stop();
        if(operation.promise) {
            operation.promise->addResult(WriteResult{.state = WriteState::Cancelled});
            operation.promise->finish();
        }
    }

    m_writeOperations.clear();
}

void LibraryWriteCoordinator::queueTrackStats(const Track& track, Track::Stats stats)
{
    const QString key   = track.id() >= 0 ? QString::number(track.id()) : track.uniqueFilepath();
    auto [pendingIt, _] = m_pendingTrackStats.try_emplace(key);
    auto& pendingUpdate = pendingIt->second;

    Track mergedTrack{track};
    if(pendingUpdate.track.isValid()) {
        mergeTrackStats(mergedTrack, pendingUpdate.track, pendingUpdate.stats & ~stats);
    }
    pendingUpdate.track = mergedTrack;
    pendingUpdate.stats |= stats;

    qCDebug(LIB_WRITES) << "Queued track stats update:" << "key=" << key << "id=" << track.id()
                        << "path=" << track.uniqueFilepath() << "rating=" << track.rating()
                        << "playCount=" << track.playCount() << "firstPlayed=" << track.firstPlayed()
                        << "lastPlayed=" << track.lastPlayed() << "stats=" << stats.toInt();
}

void LibraryWriteCoordinator::sendSourceEdit(const LibrarySourceItem& item, const Track& track, Track::Stat field)
{
    const auto key = std::pair{track.filepath(), field};
    auto& edit     = m_sourceEdits[key];
    if(!edit.revision || edit.cancellation != item.cancellation) {
        edit = {.confirmed         = m_library->trackForId(track.id()),
                .cancellation      = item.cancellation,
                .confirmedRevision = m_nextSourceEdit};
    }
    const auto revision = edit.revision = ++m_nextSourceEdit;

    using Result = LibrarySourceWriteResult;

    auto* watcher = new QFutureWatcher<Result>(this);
    QObject::connect(watcher, &QFutureWatcher<Result>::progressTextChanged, this,
                     [this, key, revision](const QString& text) {
                         const auto it = m_sourceEdits.find(key);
                         if(!text.isEmpty() && it != m_sourceEdits.end() && it->second.revision == revision
                            && !it->second.cancellation.stop_requested()) {
                             Q_EMIT m_library->sourceWriteFailed(text);
                         }
                     });
    QObject::connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher, key, revision, track] {
        watcher->deleteLater();

        const auto it = m_sourceEdits.find(key);
        if(it == m_sourceEdits.end()) {
            return;
        }

        auto& pending     = it->second;
        const bool latest = pending.revision == revision;
        if(pending.cancellation.stop_requested() || watcher->isCanceled()) {
            if(latest) {
                m_sourceEdits.erase(it);
            }
            return;
        }

        const auto result
            = watcher->future().resultCount() ? watcher->result() : Result{.status = Result::Status::Rejected};
        if(result.status == Result::Status::Success) {
            // The next edit may be rejected before this value reaches the db
            if(latest && revision <= m_flushedSourceEdit) {
                m_sourceEdits.erase(it);
            }
            else if(pending.confirmedRevision < revision) {
                pending.confirmed         = track;
                pending.confirmedRevision = revision;
            }
            return;
        }

        if(!latest) {
            return;
        }

        const Track confirmed = pending.confirmed;
        m_sourceEdits.erase(it);

        const auto current = m_library->trackForId(track.id());
        if(!current.isValid() || current.filepath() != key.first) {
            return;
        }

        if((result.status == Result::Status::Rejected || result.status == Result::Status::NotFound)
           && (confirmed.isValid() && confirmed.filepath() == key.first)) {
            saveUpdatedTrackStats({confirmed}, key.second);
        }

        Q_EMIT m_library->sourceWriteFailed(result.error.isEmpty() ? tr("Could not synchronise track statistics.")
                                                                   : result.error);
    });

    watcher->setFuture(item.source->writeStatistics(item.id, track, field));
}

void LibraryWriteCoordinator::postDatabaseTask(std::function<void()> task)
{
    if(m_statsMaintenance) {
        m_deferredDatabaseTasks.push_back(std::move(task));
    }
    else {
        QMetaObject::invokeMethod(m_trackDatabaseManager.get(), std::move(task));
    }
}

Track LibraryWriteCoordinator::applyTrackStatsUpdate(const PendingTrackStatsUpdate& pendingUpdate) const
{
    Track track{pendingUpdate.track};

    if(track.id() >= 0) {
        if(const Track currentTrack = m_library->trackForId(track.id()); currentTrack.isValid()) {
            track = currentTrack;
        }
    }

    mergeTrackStats(track, pendingUpdate.track, pendingUpdate.stats);

    return track;
}

bool LibraryWriteCoordinator::flushTrackStatsUpdates()
{
    if(m_statsMaintenance || m_pendingTrackStats.empty()) {
        return false;
    }

    qCDebug(LIB_WRITES) << "Flushing pending track stats updates:" << m_pendingTrackStats.size();

    std::vector<TrackDatabaseManager::TrackStatsBatch> batches;

    const auto addToBatch = [&batches](const Track& track, Track::Stats stats, bool writeToFiles) {
        const auto batch = std::ranges::find_if(
            batches, [stats, writeToFiles](const TrackDatabaseManager::TrackStatsBatch& candidate) {
                return candidate.stats == stats && candidate.writeToFiles == writeToFiles;
            });
        if(batch != batches.end()) {
            batch->tracks.push_back(track);
        }
        else {
            batches.emplace_back(TrackList{track}, stats, writeToFiles);
        }
    };

    bool activeStats{false};
    for(const auto& pendingUpdate : m_pendingTrackStats | std::views::values) {
        const Track track = applyTrackStatsUpdate(pendingUpdate);

        qCDebug(LIB_WRITES) << "Resolved track stats update:" << "id=" << track.id()
                            << "path=" << track.uniqueFilepath() << "rating=" << track.rating()
                            << "playCount=" << track.playCount() << "firstPlayed=" << track.firstPlayed()
                            << "lastPlayed=" << track.lastPlayed() << "stats=" << pendingUpdate.stats.toInt();

        if(m_pending.isActiveSource(track)) {
            m_pending.queueStats(track, pendingUpdate.stats);
            activeStats = true;
            addToBatch(track, pendingUpdate.stats, false);
        }
        else {
            addToBatch(track, pendingUpdate.stats, true);
        }
    }

    m_pendingTrackStats.clear();

    postDatabaseTask([this, batches = std::move(batches), revision = m_nextSourceEdit,
                      workerToken = m_trackDatabaseManager->prepareWork()] {
        m_trackDatabaseManager->updateTrackStats(batches, workerToken);
        QMetaObject::invokeMethod(this, [this, revision] {
            if(revision <= m_flushedSourceEdit) {
                return;
            }
            m_flushedSourceEdit = revision;
            std::erase_if(m_sourceEdits, [revision](const auto& entry) {
                const auto& edit = entry.second;
                return edit.revision <= revision && edit.confirmedRevision == edit.revision;
            });
        });
    });

    return activeStats;
}

void LibraryWriteCoordinator::requestActiveWrite()
{
    if(m_pending.activeSourceKey().isEmpty() || !m_settings->value<Settings::Core::Internal::WriteDuringPlayback>()
       || !m_audioLoader->fileAccessCoordinator()->canSuspendPlayback()
       || !m_pending.hasActiveFileWrite(configuredFileTagStats())) {
        return;
    }
    if(!m_requestedSource.isEmpty()) {
        m_requestAgain = true;
        return;
    }
    m_requestedSource = m_pending.activeSourceKey();
    // Drain earlier db work before consuming any playback reserve
    postDatabaseTask([this, key = m_requestedSource] { m_audioLoader->fileAccessCoordinator()->requestWrite(key); });
}

void LibraryWriteCoordinator::flushWritableSources(const QString& grantedSource)
{
    for(auto& write :
        m_pending.takeWritable(*m_audioLoader->fileAccessCoordinator(), configuredFileTagStats(), grantedSource)) {
        // Active edits were acknowledged when queued
        // Surface any later file failure through the library's async error notification
        const auto operationId = [this, &write](bool needed) {
            if(!needed) {
                return -1;
            }

            auto operation = addWriteOperation();
            operation.request.finished.then(
                this, [this, path = write.edit.track.filepath()](const WriteResult& result) {
                    if(result.failed > 0) {
                        Q_EMIT m_library->sourceWriteFailed(tr("Could not save changes to ‘%1’.").arg(path));
                    }
                });
            return operation.id;
        };

        const int metadataId = operationId(write.edit.destination.has_value());
        const int coverId    = operationId(!write.covers.empty());
        postDatabaseTask([this, write = std::move(write), metadataId, coverId,
                          workerToken = m_trackDatabaseManager->prepareWork()] {
            if(write.edit.destination) {
                m_trackDatabaseManager->updateTracks({write.edit}, true, metadataId, {}, workerToken,
                                                     write.fileTagStats, write.edit.track.isInDatabase());
            }
            if(write.stats != Track::Stats{}) {
                m_trackDatabaseManager->updateTrackStats({{.tracks              = {write.edit.track},
                                                           .stats               = write.stats,
                                                           .writeToFiles        = true,
                                                           .fileTagStats        = write.fileTagStats,
                                                           .statisticsCommitted = write.edit.destination.has_value()}},
                                                         workerToken);
            }
            if(!write.covers.empty()) {
                m_trackDatabaseManager->writeCovers(
                    TrackCoverData{.tracks = {write.edit.track}, .coverData = write.covers}, coverId, {}, workerToken);
                QMetaObject::invokeMethod(this, [this, key = write.sourceKey, revision = write.coverRevision] {
                    m_pending.coversWritten(key, revision);
                });
            }
        });
    }
}
} // namespace Fooyin

#include "moc_librarywritecoordinator.cpp"
