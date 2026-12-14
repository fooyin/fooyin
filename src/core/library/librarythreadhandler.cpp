/*
 * Fooyin
 * Copyright © 2023, Luke Taylor <luket@pm.me>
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

#include "librarythreadhandler.h"

#include "internalcoresettings.h"
#include "librarymonitor.h"
#include "libraryscanner.h"
#include "libraryscanutils.h"
#include "trackdatabasemanager.h"

#include <core/coresettings.h>
#include <core/engine/audioinput.h>
#include <core/library/libraryutils.h>
#include <core/library/musiclibrary.h>
#include <core/trackmetadatastore.h>
#include <utils/settings/settingsmanager.h>

#include <QBasicTimer>
#include <QFuture>
#include <QLoggingCategory>
#include <QPromise>
#include <QThread>
#include <QTimerEvent>
#include <QUrl>

#include <deque>
#include <mutex>
#include <optional>
#include <ranges>
#include <set>
#include <stop_token>
#include <unordered_map>

#ifdef __GLIBC__
#include <malloc.h>
#endif

using namespace std::chrono_literals;
using namespace Qt::StringLiterals;

Q_LOGGING_CATEGORY(LIB_THREAD, "fy.librarythreadhandler")

#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
constexpr auto StatsUpdateInterval = 100ms;
#else
constexpr auto StatsUpdateInterval = 100;
#endif

constexpr auto ProgressUpdateInterval = 100;

namespace {
int nextRequestId()
{
    static int requestId{0};
    return requestId++;
}

Fooyin::WriteRequest completedWriteRequest(QObject* context, int succeeded)
{
    auto promise = std::make_shared<QPromise<Fooyin::WriteResult>>();
    promise->start();

    Fooyin::WriteRequest request;
    request.finished = promise->future();

    QMetaObject::invokeMethod(
        context,
        [promise = std::move(promise), succeeded]() {
            promise->addResult(Fooyin::WriteResult{.succeeded = succeeded});
            promise->finish();
        },
        Qt::QueuedConnection);

    return request;
}
} // namespace

namespace Fooyin {
namespace {
Track::Stats configuredFileTagStats(const SettingsManager& settings)
{
    Track::Stats stats;
    if(settings.value<Settings::Core::SavePlaycountToMetadata>()) {
        stats |= Track::Stat::Playcount;
    }
    if(settings.value<Settings::Core::SaveRatingToMetadata>()) {
        stats |= Track::Stat::Rating;
    }
    return stats;
}

LibraryScanConfig currentScanConfig(SettingsManager* settings)
{
    using namespace Settings::Core::Internal;

    return {
        .libraryRestrictExt = normaliseExtensions(settings->fileValue(LibraryRestrictTypes).toStringList()),
        .libraryExcludeExt
        = normaliseExtensions(settings->fileValue(LibraryExcludeTypes, QStringList{u"cue"_s}).toStringList()),
        .externalRestrictExt        = normaliseExtensions(settings->fileValue(ExternalRestrictTypes).toStringList()),
        .externalExcludeExt         = normaliseExtensions(settings->fileValue(ExternalExcludeTypes).toStringList()),
        .playlistSkipMissing        = settings->value<Settings::Core::PlaylistSkipMissing>(),
        .addFoldersIgnorePlaylists  = settings->value<Settings::Core::AddFoldersIgnorePlaylists>(),
        .overwriteRatingOnReload    = settings->value<Settings::Core::OverwriteRatingOnReload>(),
        .overwritePlaycountOnReload = settings->value<Settings::Core::OverwritePlaycountOnReload>(),
        .parallelReaders            = settings->fileValue(LibraryScanReaders, DefaultLibraryScanReaders).toInt(),
        .pendingFiles = settings->fileValue(LibraryScanPendingFiles, DefaultLibraryScanPendingFiles).toInt(),
    };
}

struct LibraryScanRequest
{
    int id;
    ScanRequest::Type type;
    LibraryInfo library;
    QStringList dirs;
    QList<QUrl> files;
    TrackList libraryTracks;
    TrackList tracks;
    bool onlyModified{true};
    bool scannerFinished{false};
    int pendingLibraryCompletions{0};
    bool cancelled{false};
    QString error;
};
} // namespace

class LibraryThreadHandlerPrivate
{
public:
    struct PendingWatcherSetup
    {
        LibraryInfoMap libraries;
        TrackList tracks;
        bool monitorDirectories{false};
        bool monitorTrackFiles{false};
    };

    struct PendingTrackStatsUpdate
    {
        Track track;
        Track::Stats stats;
    };

    struct PendingStatWrite
    {
        Track track;
        Track::Stats stats;
        Track::Stats fileTagOverrides;
        Track::Stats fileTagStats;
    };

    struct PendingCoverWrite
    {
        Track track;
        TrackCovers covers;
        uint64_t revision{0};
    };

    struct WriteOperation
    {
        std::stop_source stopSource;
        std::shared_ptr<QPromise<WriteResult>> promise;
        int accepted{0};
    };

    struct WriteOperationToken
    {
        int id{-1};
        std::stop_token stopToken;
        WriteRequest request;
    };

    LibraryThreadHandlerPrivate(LibraryThreadHandler* self, DbConnectionPoolPtr dbPool, MusicLibrary* library,
                                std::shared_ptr<PlaylistLoader> playlistLoader,
                                std::shared_ptr<TrackMetadataStore> metadataStore,
                                const std::shared_ptr<AudioLoader>& audioLoader,
                                std::shared_ptr<RemoteIoService> remoteIo, SettingsManager* settings);

    void scanLibrary(const LibraryScanRequest& request);
    void scanTracks(const LibraryScanRequest& request);
    void scanFiles(const LibraryScanRequest& request);
    void scanDirectory(const LibraryScanRequest& request);
    void scanPlaylist(const LibraryScanRequest& request);

    ScanRequest addLibraryScanRequest(const LibraryInfo& libraryInfo, bool onlyModified);
    ScanRequest addTracksScanRequest(const TrackList& tracks, bool onlyModified);
    ScanRequest addFilesScanRequest(const QList<QUrl>& files);
    ScanRequest addDirectoryScanRequest(const LibraryInfo& libraryInfo, const QStringList& dirs);
    ScanRequest addChangedTrackFilesScanRequest(const LibraryInfo& libraryInfo, const QStringList& files);
    ScanRequest addPlaylistRequest(const QList<QUrl>& files);

    [[nodiscard]] LibraryScanRequest* request(int id);
    [[nodiscard]] LibraryScanRequest* currentRequest();
    void execNextRequest();
    void setupWatchers(const LibraryInfoMap& libraries, bool monitorDirectories, bool monitorTrackFiles);
    void startWatcherSetup(PendingWatcherSetup setup);
    void applyPendingWatcherSetup();

    void updateProgress(const ScanProgress& progress);
    void flushPendingProgress();
    void finishScanRequest(int id);
    void maybeCompleteScanRequest(int id);
    void completeScanRequest(int id);
    void cancelScanRequest(int id);
    void incrementPendingLibraryCompletions(int id);
    void acknowledgePendingLibraryCompletion(int id);

    WriteOperationToken addWriteOperation();
    void finishWriteOperation(int operationId, int succeeded, int failed, bool cancelled);
    void cancelWriteOperations();

    void postDatabaseTask(std::function<void()> task);
    void startStatisticsOperation();
    void queueTrackStatsUpdates(const TrackList& tracks, Track::Stats stats);
    [[nodiscard]] Track applyTrackStatsUpdate(const PendingTrackStatsUpdate& pendingUpdate) const;
    void flushTrackStatsUpdates();
    [[nodiscard]] bool isActiveSource(const Track& track) const;
    void queuePendingStatWrite(const Track& track, Track::Stats stats, std::optional<Track::Stats> fileTagStats = {});
    void queuePendingMetadataWrite(const Track& track);
    void queuePendingCoverWrite(const Track& track, const TrackCovers& covers);
    void flushPendingWritesForInactiveSources();
    [[nodiscard]] TrackCoverData activeCoverWrites(const TrackCoverData& tracks) const;
    [[nodiscard]] TrackCoverData inactiveCoverWrites(const TrackCoverData& tracks) const;

    LibraryThreadHandler* m_self;

    DbConnectionPoolPtr m_dbPool;
    MusicLibrary* m_library;
    SettingsManager* m_settings;

    QThread m_thread;
    QThread m_databaseThread;
    QThread m_monitorThread;
    LibraryMonitor m_monitor;
    LibraryScanner m_scanner;
    TrackDatabaseManager m_trackDatabaseManager;

    QBasicTimer m_progressTimer;
    QBasicTimer m_statsTimer;
    QBasicTimer m_statsOperationTimer;
    bool m_statsMaintenance{false};
    std::optional<PlaybackStatisticsRequest> m_statsRequest;
    Track::Stats m_statsFileTagStats;
    std::shared_ptr<QPromise<LibraryThreadHandler::StatisticsUpdate>> m_statsPromise;
    std::shared_ptr<QPromise<PlaybackStatisticsResult>> m_statsProgress;
    std::vector<std::function<void()>> m_deferredDatabaseTasks;
    std::optional<ScanProgress> m_pendingProgress;
    std::unordered_map<QString, PendingTrackStatsUpdate> m_pendingTrackStats;

    QString m_activeSourceKey;
    mutable std::mutex m_deferredWritesMutex;
    std::unordered_map<QString, Track> m_deferredMetadataWrites;
    std::unordered_map<QString, PendingStatWrite> m_deferredStatWrites;
    std::unordered_map<QString, PendingCoverWrite> m_deferredCoverWrites;
    std::unordered_map<QString, PendingCoverWrite> m_flushingCoverWriteData;
    std::set<QString> m_flushingCoverWrites;
    uint64_t m_nextPendingCoverRevision{0};

    std::deque<LibraryScanRequest> m_scanRequests;
    bool m_heapTrimPending{false};
    int m_nextWriteOperationId{0};
    std::unordered_map<int, WriteOperation> m_writeOperations;
    int m_currentRequestId{-1};
    std::optional<PendingWatcherSetup> m_pendingWatcherSetup;
    bool m_watcherSetupRunning{false};
};

LibraryThreadHandlerPrivate::LibraryThreadHandlerPrivate(LibraryThreadHandler* self, DbConnectionPoolPtr dbPool,
                                                         MusicLibrary* library,
                                                         std::shared_ptr<PlaylistLoader> playlistLoader,
                                                         std::shared_ptr<TrackMetadataStore> metadataStore,
                                                         const std::shared_ptr<AudioLoader>& audioLoader,
                                                         std::shared_ptr<RemoteIoService> remoteIo,
                                                         SettingsManager* settings)
    : m_self{self}
    , m_dbPool{std::move(dbPool)}
    , m_library{library}
    , m_settings{settings}
    , m_scanner{m_dbPool, std::move(playlistLoader), metadataStore, audioLoader, std::move(remoteIo)}
    , m_trackDatabaseManager{m_dbPool, audioLoader, m_settings, std::move(metadataStore)}
{
    m_monitor.moveToThread(&m_monitorThread);
    m_scanner.moveToThread(&m_thread);
    m_trackDatabaseManager.moveToThread(&m_databaseThread);

    QObject::connect(&m_monitorThread, &QThread::finished, &m_monitor, &LibraryMonitor::shutdown, Qt::DirectConnection);

    m_thread.start();
    m_databaseThread.start();
    m_monitorThread.start();
}

void LibraryThreadHandlerPrivate::scanLibrary(const LibraryScanRequest& request)
{
    const LibraryScanConfig config = currentScanConfig(m_settings);
    QMetaObject::invokeMethod(&m_scanner, [this, request, config, token = m_scanner.prepareWork()]() {
        m_scanner.scanLibrary(request.library, request.libraryTracks, request.onlyModified, config, token, request.id);
    });
}

void LibraryThreadHandlerPrivate::scanTracks(const LibraryScanRequest& request)
{
    const LibraryScanConfig config = currentScanConfig(m_settings);
    QMetaObject::invokeMethod(&m_scanner, [this, request, config, token = m_scanner.prepareWork()]() {
        m_scanner.scanTracks(request.tracks, request.onlyModified, config, token, request.id);
    });
}

void LibraryThreadHandlerPrivate::scanFiles(const LibraryScanRequest& request)
{
    const LibraryScanConfig config = currentScanConfig(m_settings);
    QMetaObject::invokeMethod(&m_scanner, [this, request, config, token = m_scanner.prepareWork()]() {
        m_scanner.scanFiles(request.libraryTracks, request.files, config, token, request.id);
    });
}

void LibraryThreadHandlerPrivate::scanDirectory(const LibraryScanRequest& request)
{
    const LibraryScanConfig config = currentScanConfig(m_settings);
    QMetaObject::invokeMethod(&m_scanner, [this, request, config, token = m_scanner.prepareWork()]() {
        m_scanner.scanLibraryDirectoies(request.library, request.dirs, request.libraryTracks, config, token,
                                        request.id);
    });
}

void LibraryThreadHandlerPrivate::scanPlaylist(const LibraryScanRequest& request)
{
    const LibraryScanConfig config = currentScanConfig(m_settings);
    QMetaObject::invokeMethod(&m_scanner, [this, request, config, token = m_scanner.prepareWork()]() {
        m_scanner.scanPlaylist(request.libraryTracks, request.files, config, token, request.id);
    });
}

ScanRequest LibraryThreadHandlerPrivate::addLibraryScanRequest(const LibraryInfo& libraryInfo, bool onlyModified)
{
    const int id = nextRequestId();

    ScanRequest request{.type = ScanRequest::Library, .id = id, .cancel = [this, id]() { cancelScanRequest(id); }};

    LibraryScanRequest libraryRequest;
    libraryRequest.id           = id;
    libraryRequest.type         = ScanRequest::Library;
    libraryRequest.library      = libraryInfo;
    libraryRequest.onlyModified = onlyModified;

    m_scanRequests.emplace_back(libraryRequest);

    if(m_scanRequests.size() == 1) {
        execNextRequest();
    }

    return request;
}

ScanRequest LibraryThreadHandlerPrivate::addTracksScanRequest(const TrackList& tracks, bool onlyModified)
{
    const int id = nextRequestId();

    ScanRequest request{.type = ScanRequest::Tracks, .id = id, .cancel = [this, id]() { cancelScanRequest(id); }};

    LibraryScanRequest libraryRequest;
    libraryRequest.id           = id;
    libraryRequest.type         = ScanRequest::Tracks;
    libraryRequest.tracks       = tracks;
    libraryRequest.onlyModified = onlyModified;

    m_scanRequests.emplace_front(libraryRequest);

    // Track scans take precedence over library scans
    const auto* currRequest = currentRequest();
    if(currRequest && currRequest->type == ScanRequest::Library) {
        m_scanner.pauseThread();
        execNextRequest();
    }
    else if(m_scanRequests.size() == 1) {
        execNextRequest();
    }

    return request;
}

ScanRequest LibraryThreadHandlerPrivate::addFilesScanRequest(const QList<QUrl>& files)
{
    const int id = nextRequestId();

    ScanRequest request{.type = ScanRequest::Files, .id = id, .cancel = [this, id]() { cancelScanRequest(id); }};

    LibraryScanRequest libraryRequest;
    libraryRequest.id    = id;
    libraryRequest.type  = ScanRequest::Files;
    libraryRequest.files = files;

    m_scanRequests.emplace_front(libraryRequest);

    // File scans take precedence over library and track scans
    const auto* currRequest = currentRequest();
    if(currRequest && (currRequest->type == ScanRequest::Library || currRequest->type == ScanRequest::Tracks)) {
        m_scanner.pauseThread();
        execNextRequest();
    }
    else if(m_scanRequests.size() == 1) {
        execNextRequest();
    }

    return request;
}

ScanRequest LibraryThreadHandlerPrivate::addDirectoryScanRequest(const LibraryInfo& libraryInfo,
                                                                 const QStringList& dirs)
{
    const int id = nextRequestId();

    ScanRequest request{.type = ScanRequest::Library, .id = id, .cancel = [this, id]() { cancelScanRequest(id); }};

    LibraryScanRequest libraryRequest;
    libraryRequest.id      = id;
    libraryRequest.type    = ScanRequest::Library;
    libraryRequest.library = libraryInfo;
    libraryRequest.dirs    = dirs;

    m_scanRequests.emplace_back(libraryRequest);

    if(m_scanRequests.size() == 1) {
        execNextRequest();
    }

    return request;
}

ScanRequest LibraryThreadHandlerPrivate::addChangedTrackFilesScanRequest(const LibraryInfo& libraryInfo,
                                                                         const QStringList& files)
{
    std::set<QString> changedPaths;
    for(const QString& file : files) {
        const QString path = normalisePath(file);
        if(!path.isEmpty()) {
            changedPaths.emplace(path);
        }
    }

    const TrackList libraryTracks = m_library->libraryTracks();

    TrackList tracks;
    tracks.reserve(libraryTracks.size());

    for(const Track& track : libraryTracks) {
        if(track.libraryId() == libraryInfo.id && !track.hasCue() && changedPaths.contains(physicalTrackPath(track))) {
            tracks.emplace_back(track);
        }
    }

    if(tracks.empty()) {
        return {.type = ScanRequest::Tracks, .id = -1, .cancel = {}};
    }

    return addTracksScanRequest(tracks, false);
}

ScanRequest LibraryThreadHandlerPrivate::addPlaylistRequest(const QList<QUrl>& files)
{
    const int id = nextRequestId();

    ScanRequest request{.type = ScanRequest::Playlist, .id = id, .cancel = [this, id]() { cancelScanRequest(id); }};

    LibraryScanRequest libraryRequest;
    libraryRequest.id    = id;
    libraryRequest.type  = ScanRequest::Playlist;
    libraryRequest.files = files;

    m_scanRequests.emplace_front(libraryRequest);

    // Playlist scans take precedence over library and track scans
    const auto* currRequest = currentRequest();
    if(currRequest && (currRequest->type == ScanRequest::Library || currRequest->type == ScanRequest::Tracks)) {
        m_scanner.pauseThread();
        execNextRequest();
    }
    else if(m_scanRequests.size() == 1) {
        execNextRequest();
    }

    return request;
}

LibraryScanRequest* LibraryThreadHandlerPrivate::request(const int id)
{
    const auto requestIt = std::ranges::find_if(m_scanRequests, [id](const auto& request) { return request.id == id; });
    return requestIt != m_scanRequests.end() ? &(*requestIt) : nullptr;
}

LibraryScanRequest* LibraryThreadHandlerPrivate::currentRequest()
{
    return request(m_currentRequestId);
}

void LibraryThreadHandlerPrivate::execNextRequest()
{
    if(m_statsMaintenance) {
        return;
    }

    const auto requestIt
        = std::ranges::find_if(m_scanRequests, [](const auto& request) { return !request.scannerFinished; });
    if(requestIt == m_scanRequests.end()) {
        m_currentRequestId = -1;
        applyPendingWatcherSetup();
        return;
    }

    LibraryScanRequest requestToRun = *requestIt;
    requestToRun.libraryTracks      = m_library->tracks();

    m_currentRequestId = requestToRun.id;

    switch(requestToRun.type) {
        case ScanRequest::Files:
            scanFiles(requestToRun);
            break;
        case ScanRequest::Tracks:
            scanTracks(requestToRun);
            break;
        case ScanRequest::Library:
            if(requestToRun.dirs.isEmpty()) {
                scanLibrary(requestToRun);
            }
            else {
                scanDirectory(requestToRun);
            }
            break;
        case ScanRequest::Playlist:
            scanPlaylist(requestToRun);
            break;
    }
}

void LibraryThreadHandlerPrivate::setupWatchers(const LibraryInfoMap& libraries, bool monitorDirectories,
                                                bool monitorTrackFiles)
{
    PendingWatcherSetup setup{.libraries          = libraries,
                              .tracks             = m_library->libraryTracks(),
                              .monitorDirectories = monitorDirectories,
                              .monitorTrackFiles  = monitorTrackFiles};

    if((monitorDirectories && (!m_scanRequests.empty() || m_currentRequestId >= 0)) || m_watcherSetupRunning) {
        m_pendingWatcherSetup = std::move(setup);
        if(m_watcherSetupRunning) {
            m_monitor.cancelSetup();
        }
        return;
    }

    m_pendingWatcherSetup.reset();
    startWatcherSetup(std::move(setup));
}

void LibraryThreadHandlerPrivate::startWatcherSetup(PendingWatcherSetup setup)
{
    m_watcherSetupRunning = true;
    const auto stopToken  = m_monitor.prepareSetup();
    QMetaObject::invokeMethod(&m_monitor, [this, setup = std::move(setup), stopToken]() {
        m_monitor.setupWatchers(setup.libraries, setup.tracks, setup.monitorDirectories, setup.monitorTrackFiles,
                                stopToken);
    });
}

void LibraryThreadHandlerPrivate::applyPendingWatcherSetup()
{
    if(!m_pendingWatcherSetup || m_watcherSetupRunning || !m_scanRequests.empty() || m_currentRequestId >= 0) {
        return;
    }

    const auto pendingSetup = std::move(*m_pendingWatcherSetup);
    m_pendingWatcherSetup.reset();

    startWatcherSetup(pendingSetup);
}

void LibraryThreadHandlerPrivate::updateProgress(const ScanProgress& scannerProgress)
{
    if(scannerProgress.id != m_currentRequestId) {
        return;
    }

    ScanProgress progress{scannerProgress};
    if(const auto* request = this->request(progress.id)) {
        progress.type = request->type;
        progress.info = request->library;
    }

    if(progress.phase == ScanProgress::Phase::Finished) {
        m_pendingProgress.reset();
        m_progressTimer.stop();
        Q_EMIT m_self->progressChanged(progress);
        return;
    }

    m_pendingProgress = std::move(progress);
    if(!m_progressTimer.isActive()) {
        m_progressTimer.start(ProgressUpdateInterval, m_self);
    }
}

void LibraryThreadHandlerPrivate::flushPendingProgress()
{
    if(!m_pendingProgress.has_value()) {
        m_progressTimer.stop();
        return;
    }

    Q_EMIT m_self->progressChanged(*m_pendingProgress);
    m_pendingProgress.reset();
    m_progressTimer.stop();
}

void LibraryThreadHandlerPrivate::finishScanRequest(int id)
{
    if(id != m_currentRequestId) {
        // A higher priority request can become current while the previous scan is returning from a failed write
        if(auto* previousRequest = request(id); previousRequest && !previousRequest->error.isEmpty()) {
            previousRequest->scannerFinished = true;
            maybeCompleteScanRequest(id);
        }
        return;
    }

    auto* request = currentRequest();
    if(!request) {
        m_currentRequestId = -1;
        execNextRequest();
        return;
    }

    const int requestId      = request->id;
    request->scannerFinished = true;
    m_currentRequestId       = -1;

    maybeCompleteScanRequest(requestId);
    if(m_currentRequestId < 0) {
        execNextRequest();
    }
}

void LibraryThreadHandlerPrivate::maybeCompleteScanRequest(const int id)
{
    const auto* request = this->request(id);
    if(!request || !request->scannerFinished || request->pendingLibraryCompletions > 0) {
        return;
    }

    completeScanRequest(id);
}

void LibraryThreadHandlerPrivate::completeScanRequest(const int id)
{
    const auto requestIt = std::ranges::find_if(m_scanRequests, [id](const auto& request) { return request.id == id; });
    if(requestIt == m_scanRequests.end()) {
        return;
    }

    const bool wasCurrent = m_currentRequestId == id;
    auto completedRequest = std::move(*requestIt);
    m_scanRequests.erase(requestIt);
    if(wasCurrent) {
        m_currentRequestId = -1;
    }

    if(!completedRequest.error.isEmpty()) {
        Q_EMIT m_self->scanFailed(completedRequest.id, completedRequest.type, completedRequest.error);
    }
    Q_EMIT m_self->scanFinished(completedRequest.id, completedRequest.type, completedRequest.cancelled);

    if(m_currentRequestId < 0) {
        execNextRequest();
    }

#ifdef __GLIBC__
    m_heapTrimPending |= completedRequest.type == ScanRequest::Library && !completedRequest.onlyModified;
    if(m_heapTrimPending && m_scanRequests.empty()) {
        QMetaObject::invokeMethod(
            m_self,
            [this]() {
                if(!m_heapTrimPending || !m_scanRequests.empty()) {
                    return;
                }
                m_heapTrimPending = false;
                QMetaObject::invokeMethod(&m_scanner, []() { malloc_trim(0); }, Qt::QueuedConnection);
            },
            Qt::QueuedConnection);
    }
#endif
}

void LibraryThreadHandlerPrivate::cancelScanRequest(int id)
{
    auto* request = this->request(id);
    if(!request) {
        return;
    }

    request->cancelled = true;

    if(m_currentRequestId == id) {
        m_scanner.stopThread();
        return;
    }

    request->scannerFinished = true;
    maybeCompleteScanRequest(id);
}

void LibraryThreadHandlerPrivate::incrementPendingLibraryCompletions(const int id)
{
    if(auto* request = this->request(id)) {
        ++request->pendingLibraryCompletions;
    }
}

void LibraryThreadHandlerPrivate::acknowledgePendingLibraryCompletion(const int id)
{
    auto* request = this->request(id);
    if(!request) {
        return;
    }

    if(request->pendingLibraryCompletions > 0) {
        --request->pendingLibraryCompletions;
    }

    maybeCompleteScanRequest(id);
}

LibraryThreadHandlerPrivate::WriteOperationToken LibraryThreadHandlerPrivate::addWriteOperation()
{
    auto promise = std::make_shared<QPromise<WriteResult>>();
    promise->start();

    std::stop_source stopSource;

    const int id = m_nextWriteOperationId++;
    const auto [operationIt, inserted]
        = m_writeOperations.emplace(id, WriteOperation{.stopSource = std::move(stopSource), .promise = promise});

    auto& operation = operationIt->second;

    WriteRequest request;
    request.cancel = [stopSource = operation.stopSource]() mutable {
        stopSource.request_stop();
    };
    request.finished = promise->future();

    return {.id = id, .stopToken = operation.stopSource.get_token(), .request = std::move(request)};
}

void LibraryThreadHandlerPrivate::finishWriteOperation(int operationId, int succeeded, int failed, bool cancelled)
{
    const auto operationIt = m_writeOperations.find(operationId);
    if(operationIt == m_writeOperations.cend()) {
        return;
    }

    const int accepted = operationIt->second.accepted;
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
}

void LibraryThreadHandlerPrivate::cancelWriteOperations()
{
    for(auto& [id, operation] : m_writeOperations) {
        operation.stopSource.request_stop();
        if(operation.promise) {
            operation.promise->addResult(WriteResult{.state = WriteState::Cancelled});
            operation.promise->finish();
        }
    }

    m_writeOperations.clear();
}

void LibraryThreadHandlerPrivate::postDatabaseTask(std::function<void()> task)
{
    if(m_statsMaintenance) {
        m_deferredDatabaseTasks.push_back(std::move(task));
    }
    else {
        QMetaObject::invokeMethod(&m_trackDatabaseManager, std::move(task));
    }
}

void LibraryThreadHandlerPrivate::startStatisticsOperation()
{
    if(!m_statsRequest || !m_scanRequests.empty() || !m_writeOperations.empty()) {
        return;
    }

    m_statsOperationTimer.stop();
    m_statsTimer.stop();
    flushTrackStatsUpdates();
    m_statsMaintenance = true;

    const auto request{*m_statsRequest};
    const auto promise{m_statsPromise};
    const auto progress{m_statsProgress};
    m_statsRequest.reset();

    QMetaObject::invokeMethod(&m_trackDatabaseManager, [this, request, promise, progress,
                                                        activeSourceKey = m_activeSourceKey,
                                                        workerToken     = m_trackDatabaseManager.prepareWork()]() {
        auto result = m_trackDatabaseManager.manageStatistics(request, activeSourceKey, workerToken, progress.get());
        promise->addResult(std::move(result));
        promise->finish();
    });
}

void LibraryThreadHandlerPrivate::queueTrackStatsUpdates(const TrackList& tracks, Track::Stats stats)
{
    for(const Track& track : tracks) {
        const QString key   = track.id() >= 0 ? QString::number(track.id()) : track.uniqueFilepath();
        auto [pendingIt, _] = m_pendingTrackStats.try_emplace(key);
        auto& pendingUpdate = pendingIt->second;

        Track mergedTrack{track};
        if(pendingUpdate.track.isValid()) {
            mergeTrackStats(mergedTrack, pendingUpdate.track, pendingUpdate.stats & ~stats);
        }
        pendingUpdate.track = mergedTrack;
        pendingUpdate.stats |= stats;

        qCDebug(LIB_THREAD) << "Queued track stats update:" << "key=" << key << "id=" << track.id()
                            << "path=" << track.uniqueFilepath() << "rating=" << track.rating()
                            << "playCount=" << track.playCount() << "firstPlayed=" << track.firstPlayed()
                            << "lastPlayed=" << track.lastPlayed() << "stats=" << stats.toInt();
    }

    m_statsTimer.start(StatsUpdateInterval, m_self);
}

Track LibraryThreadHandlerPrivate::applyTrackStatsUpdate(const PendingTrackStatsUpdate& pendingUpdate) const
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

void LibraryThreadHandlerPrivate::flushTrackStatsUpdates()
{
    if(m_statsMaintenance) {
        return;
    }
    if(m_pendingTrackStats.empty()) {
        return;
    }

    qCDebug(LIB_THREAD) << "Flushing pending track stats updates:" << m_pendingTrackStats.size();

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

    for(const auto& pendingUpdate : m_pendingTrackStats | std::views::values) {
        const Track track = applyTrackStatsUpdate(pendingUpdate);

        qCDebug(LIB_THREAD) << "Resolved track stats update:" << "id=" << track.id()
                            << "path=" << track.uniqueFilepath() << "rating=" << track.rating()
                            << "playCount=" << track.playCount() << "firstPlayed=" << track.firstPlayed()
                            << "lastPlayed=" << track.lastPlayed() << "stats=" << pendingUpdate.stats.toInt();

        if(isActiveSource(track)) {
            queuePendingStatWrite(track, pendingUpdate.stats);
            addToBatch(track, pendingUpdate.stats, false);
        }
        else {
            addToBatch(track, pendingUpdate.stats, true);
        }
    }

    m_pendingTrackStats.clear();

    postDatabaseTask([this, batches = std::move(batches), workerToken = m_trackDatabaseManager.prepareWork()]() {
        m_trackDatabaseManager.updateTrackStats(batches, workerToken);
    });
}

bool LibraryThreadHandlerPrivate::isActiveSource(const Track& track) const
{
    const auto sourceKey = Utils::physicalSourceKey(track);
    return sourceKey.has_value() && *sourceKey == m_activeSourceKey;
}

void LibraryThreadHandlerPrivate::queuePendingStatWrite(const Track& track, Track::Stats stats,
                                                        std::optional<Track::Stats> fileTagStats)
{
    const auto sourceKey = Utils::physicalSourceKey(track);
    if(!sourceKey.has_value() || stats == Track::Stats{}) {
        return;
    }

    const std::scoped_lock lock{m_deferredWritesMutex};
    auto& pending = m_deferredStatWrites[*sourceKey];
    Track mergedTrack{track};

    if(pending.track.isValid()) {
        mergeTrackStats(mergedTrack, pending.track, pending.stats & ~stats);
    }

    pending.track = mergedTrack;
    pending.stats |= stats;
    // A later ordinary update restores the configured write policy for its fields
    pending.fileTagOverrides = (pending.fileTagOverrides & ~stats) | (fileTagStats ? stats : Track::Stats{});
    pending.fileTagStats     = (pending.fileTagStats & ~stats) | (fileTagStats.value_or(Track::Stats{}) & stats);
}

void LibraryThreadHandlerPrivate::queuePendingMetadataWrite(const Track& track)
{
    const auto sourceKey = Utils::physicalSourceKey(track);
    if(!sourceKey.has_value()) {
        return;
    }

    const std::scoped_lock lock{m_deferredWritesMutex};
    m_deferredMetadataWrites[*sourceKey] = track;
}

void LibraryThreadHandlerPrivate::queuePendingCoverWrite(const Track& track, const TrackCovers& covers)
{
    const auto sourceKey = Utils::physicalSourceKey(track);
    if(!sourceKey.has_value() || covers.empty()) {
        return;
    }

    const std::scoped_lock lock{m_deferredWritesMutex};
    auto& pending = m_deferredCoverWrites[*sourceKey];
    pending.track = track;
    for(const auto& [type, cover] : covers) {
        pending.covers[type] = cover;
    }
    pending.revision = ++m_nextPendingCoverRevision;
}

void LibraryThreadHandlerPrivate::flushPendingWritesForInactiveSources()
{
    struct PendingFlush
    {
        QString sourceKey;
        std::optional<Track> metadataTrack;
        std::optional<Track> statsTrack;
        std::optional<Track> coverTrack;
        Track::Stats stats;
        std::optional<Track::Stats> fileTagStats;
        TrackCovers covers;

        [[nodiscard]] Track writeTrack() const
        {
            Track track;
            if(metadataTrack.has_value()) {
                track = *metadataTrack;
            }
            else if(statsTrack.has_value()) {
                track = *statsTrack;
            }
            else if(coverTrack.has_value()) {
                track = *coverTrack;
            }

            if(statsTrack.has_value()) {
                mergeTrackStats(track, *statsTrack, stats);
            }

            return track;
        }
    };

    std::vector<PendingFlush> pendingFlushes;

    {
        const std::scoped_lock lock{m_deferredWritesMutex};

        std::set<QString> sourceKeys;
        for(const auto& key : m_deferredStatWrites | std::views::keys) {
            sourceKeys.emplace(key);
        }
        for(const auto& key : m_deferredMetadataWrites | std::views::keys) {
            sourceKeys.emplace(key);
        }
        for(const auto& key : m_deferredCoverWrites | std::views::keys) {
            sourceKeys.emplace(key);
        }

        for(const QString& sourceKey : sourceKeys) {
            if(!m_activeSourceKey.isEmpty() && sourceKey == m_activeSourceKey) {
                continue;
            }
            if(m_flushingCoverWrites.contains(sourceKey)) {
                continue;
            }

            PendingFlush pendingFlush;
            pendingFlush.sourceKey = sourceKey;

            if(const auto it = m_deferredMetadataWrites.find(sourceKey); it != m_deferredMetadataWrites.end()) {
                pendingFlush.metadataTrack = it->second;
            }
            if(const auto it = m_deferredStatWrites.find(sourceKey); it != m_deferredStatWrites.end()) {
                pendingFlush.statsTrack = it->second.track;
                pendingFlush.stats      = it->second.stats;
                if(it->second.fileTagOverrides != Track::Stat::None) {
                    pendingFlush.fileTagStats = (configuredFileTagStats(*m_settings) & ~it->second.fileTagOverrides)
                                              | it->second.fileTagStats;
                }
            }
            if(const auto it = m_deferredCoverWrites.find(sourceKey); it != m_deferredCoverWrites.end()) {
                pendingFlush.coverTrack = it->second.track;
                pendingFlush.covers     = it->second.covers;
            }

            m_deferredMetadataWrites.erase(sourceKey);
            m_deferredStatWrites.erase(sourceKey);

            if(!pendingFlush.covers.empty()) {
                const auto pendingIt                = m_deferredCoverWrites.find(sourceKey);
                m_flushingCoverWriteData[sourceKey] = {.track    = pendingFlush.writeTrack(),
                                                       .covers   = pendingFlush.covers,
                                                       .revision = pendingIt->second.revision};
                m_flushingCoverWrites.emplace(sourceKey);
                m_deferredCoverWrites.erase(sourceKey);
            }
            else {
                m_deferredCoverWrites.erase(sourceKey);
            }

            pendingFlushes.emplace_back(std::move(pendingFlush));
        }
    }

    for(const PendingFlush& pendingFlush : pendingFlushes) {
        const Track writeTrack = pendingFlush.writeTrack();
        if(writeTrack.isValid()) {
            postDatabaseTask([this, pendingFlush, writeTrack, workerToken = m_trackDatabaseManager.prepareWork()]() {
                if(pendingFlush.metadataTrack.has_value()) {
                    m_trackDatabaseManager.updateTracks({writeTrack}, true, -1, {}, workerToken,
                                                        pendingFlush.fileTagStats, true);
                }
                if(pendingFlush.stats != Track::Stats{}) {
                    m_trackDatabaseManager.updateTrackStats(
                        {{.tracks              = {writeTrack},
                          .stats               = pendingFlush.stats,
                          .writeToFiles        = true,
                          .fileTagStats        = pendingFlush.fileTagStats,
                          .statisticsCommitted = pendingFlush.metadataTrack.has_value()}},
                        workerToken);
                }
                if(!pendingFlush.covers.empty()) {
                    m_trackDatabaseManager.writeCovers(
                        TrackCoverData{.tracks = {writeTrack}, .coverData = pendingFlush.covers}, workerToken);
                    QMetaObject::invokeMethod(m_self, [this, sourceKey = pendingFlush.sourceKey]() {
                        {
                            const std::scoped_lock lock{m_deferredWritesMutex};
                            m_flushingCoverWriteData.erase(sourceKey);
                            m_flushingCoverWrites.erase(sourceKey);
                        }
                        flushPendingWritesForInactiveSources();
                    });
                }
            });
        }
    }
}

LibraryThreadHandler::LibraryThreadHandler(DbConnectionPoolPtr dbPool, MusicLibrary* library,
                                           std::shared_ptr<PlaylistLoader> playlistLoader,
                                           std::shared_ptr<TrackMetadataStore> metadataStore,
                                           std::shared_ptr<AudioLoader> audioLoader,
                                           std::shared_ptr<RemoteIoService> remoteIo, SettingsManager* settings,
                                           QObject* parent)
    : QObject{parent}
    , p{std::make_unique<LibraryThreadHandlerPrivate>(this, std::move(dbPool), library, std::move(playlistLoader),
                                                      std::move(metadataStore), std::move(audioLoader),
                                                      std::move(remoteIo), settings)}
{
    QObject::connect(&p->m_trackDatabaseManager, &TrackDatabaseManager::gotTracks, this,
                     &LibraryThreadHandler::gotTracks);
    QObject::connect(&p->m_trackDatabaseManager, &TrackDatabaseManager::updatedTracks, this,
                     &LibraryThreadHandler::tracksUpdated);
    QObject::connect(&p->m_trackDatabaseManager, &TrackDatabaseManager::updatedTracksFileProperties, this,
                     &LibraryThreadHandler::tracksFilePropertiesUpdated);
    QObject::connect(&p->m_trackDatabaseManager, &TrackDatabaseManager::availabilityChecked, this,
                     &LibraryThreadHandler::tracksAvailabilityUpdated);
    QObject::connect(&p->m_trackDatabaseManager, &TrackDatabaseManager::updatedTracksStats, this,
                     &LibraryThreadHandler::tracksStatsUpdated);
    QObject::connect(&p->m_trackDatabaseManager, &TrackDatabaseManager::removedTracks, this,
                     &LibraryThreadHandler::tracksRemoved);
    QObject::connect(&p->m_trackDatabaseManager, &TrackDatabaseManager::trackWriteCompleted, this,
                     [this](int operationId, const TrackList& tracks, int failed, bool cancelled) {
                         p->finishWriteOperation(operationId, static_cast<int>(tracks.size()), failed, cancelled);
                     });
    QObject::connect(&p->m_trackDatabaseManager, &TrackDatabaseManager::trackCoverWriteCompleted, this,
                     [this](int operationId, const TrackList& tracks, int failed, bool cancelled) {
                         p->finishWriteOperation(operationId, static_cast<int>(tracks.size()), failed, cancelled);
                     });
    QObject::connect(&p->m_trackDatabaseManager, &TrackDatabaseManager::unavailableTracksRemoved, this,
                     [this](int operationId, const TrackList& tracks, int failed, bool cancelled) {
                         p->finishWriteOperation(operationId, static_cast<int>(tracks.size()), failed, cancelled);
                     });
    QObject::connect(&p->m_trackDatabaseManager, &TrackDatabaseManager::tracksDeleted, this,
                     [this](int operationId, const TrackList& tracks, int failed, bool cancelled) {
                         p->finishWriteOperation(operationId, static_cast<int>(tracks.size()), failed, cancelled);
                     });
    QObject::connect(&p->m_scanner, &LibraryScanner::scanFailed, this, [this](int id, const QString& error) {
        if(auto* request = p->request(id); request && request->error.isEmpty()) {
            request->error = error;
        }
    });
    QObject::connect(&p->m_scanner, &LibraryScanner::scanFinished, this, [this](int id) { p->finishScanRequest(id); });
    QObject::connect(&p->m_scanner, &LibraryScanner::progressChanged, this,
                     [this](const ScanProgress& progress) { p->updateProgress(progress); });
    QObject::connect(&p->m_scanner, &LibraryScanner::scannedTracks, this, [this](int id, const TrackList& tracks) {
        p->incrementPendingLibraryCompletions(id);
        Q_EMIT scannedTracks(id, tracks);
    });
    QObject::connect(&p->m_scanner, &LibraryScanner::playlistLoaded, this, [this](int id, const TrackList& tracks) {
        p->incrementPendingLibraryCompletions(id);
        Q_EMIT playlistLoaded(id, tracks);
    });
    QObject::connect(&p->m_scanner, &LibraryScanner::statusChanged, this, &LibraryThreadHandler::statusChanged);
    QObject::connect(&p->m_scanner, &LibraryScanner::scanUpdate, this, [this](int id, const ScanResult& result) {
        const auto request = p->request(id);
        const auto type    = request ? request->type : ScanRequest::Library;
        p->incrementPendingLibraryCompletions(id);
        Q_EMIT scanUpdate(id, type, result);
    });
    QObject::connect(&p->m_monitor, &LibraryMonitor::statusChanged, this, &LibraryThreadHandler::statusChanged);
    QObject::connect(&p->m_monitor, &LibraryMonitor::setupFinished, this, [this]() {
        p->m_watcherSetupRunning = false;
        p->applyPendingWatcherSetup();
    });
    QObject::connect(&p->m_monitor, &LibraryMonitor::directoriesChanged, this,
                     [this](const LibraryInfo& libraryInfo, const QStringList& dirs) {
                         p->addDirectoryScanRequest(libraryInfo, dirs);
                     });
    QObject::connect(&p->m_monitor, &LibraryMonitor::trackFilesChanged, this,
                     [this](const LibraryInfo& libraryInfo, const QStringList& files) {
                         p->addChangedTrackFilesScanRequest(libraryInfo, files);
                     });

    QMetaObject::invokeMethod(&p->m_scanner, &Worker::initialiseThread);
    p->postDatabaseTask([this]() { p->m_trackDatabaseManager.initialiseThread(); });
}

LibraryThreadHandler::~LibraryThreadHandler()
{
    p->m_monitor.cancelSetup();
    p->cancelWriteOperations();

    p->m_scanner.closeThread();
    p->m_trackDatabaseManager.closeThread();

    p->m_thread.quit();
    p->m_databaseThread.quit();
    p->m_monitorThread.quit();
    p->m_thread.wait();
    p->m_databaseThread.wait();
    p->m_monitorThread.wait();
}

TrackCoverData LibraryThreadHandlerPrivate::activeCoverWrites(const TrackCoverData& tracks) const
{
    TrackCoverData result;
    result.coverData = tracks.coverData;
    std::ranges::copy_if(tracks.tracks, std::back_inserter(result.tracks),
                         [this](const Track& track) { return isActiveSource(track); });
    return result;
}

TrackCoverData LibraryThreadHandlerPrivate::inactiveCoverWrites(const TrackCoverData& tracks) const
{
    TrackCoverData result;
    result.coverData = tracks.coverData;
    std::ranges::copy_if(tracks.tracks, std::back_inserter(result.tracks),
                         [this](const Track& track) { return !isActiveSource(track); });
    return result;
}

void LibraryThreadHandler::getAllTracks()
{
    p->postDatabaseTask(
        [this, token = p->m_trackDatabaseManager.prepareWork()] { p->m_trackDatabaseManager.getAllTracks(token); });
}

void LibraryThreadHandler::setupWatchers(const LibraryInfoMap& libraries, bool monitorDirectories,
                                         bool monitorTrackFiles)
{
    p->setupWatchers(libraries, monitorDirectories, monitorTrackFiles);
}

bool LibraryThreadHandler::hasPendingLibraryScan(const int libraryId) const
{
    return std::ranges::any_of(p->m_scanRequests, [libraryId](const LibraryScanRequest& request) {
        return request.type == ScanRequest::Library && request.library.id == libraryId;
    });
}

ScanRequest LibraryThreadHandler::refreshLibrary(const LibraryInfo& library)
{
    return p->addLibraryScanRequest(library, true);
}

ScanRequest LibraryThreadHandler::refreshDirectory(const LibraryInfo& library, const QString& directory)
{
    return p->addDirectoryScanRequest(library, {directory});
}

ScanRequest LibraryThreadHandler::scanLibrary(const LibraryInfo& library)
{
    return p->addLibraryScanRequest(library, false);
}

void LibraryThreadHandler::cancelScan(int id)
{
    p->cancelScanRequest(id);
}

ScanRequest LibraryThreadHandler::scanTracks(const TrackList& tracks, bool onlyModified)
{
    return p->addTracksScanRequest(tracks, onlyModified);
}

ScanRequest LibraryThreadHandler::scanFiles(const QList<QUrl>& files)
{
    return p->addFilesScanRequest(files);
}

ScanRequest LibraryThreadHandler::loadPlaylist(const QList<QUrl>& files)
{
    return p->addPlaylistRequest(files);
}

void LibraryThreadHandler::acknowledgeScanResultApplied(const int id)
{
    p->acknowledgePendingLibraryCompletion(id);
}

void LibraryThreadHandler::acknowledgeTracksScanned(const int id)
{
    p->acknowledgePendingLibraryCompletion(id);
}

void LibraryThreadHandler::saveUpdatedTracks(const TrackList& tracks)
{
    p->postDatabaseTask([this, tracks, workerToken = p->m_trackDatabaseManager.prepareWork()]() {
        p->m_trackDatabaseManager.updateTracks(tracks, false, workerToken);
    });
}

WriteRequest LibraryThreadHandler::writeUpdatedTracks(const TrackList& tracks)
{
    TrackList activeTracks;
    TrackList inactiveTracks;
    activeTracks.reserve(tracks.size());
    inactiveTracks.reserve(tracks.size());

    for(const Track& track : tracks) {
        if(p->isActiveSource(track)) {
            p->queuePendingMetadataWrite(track);
            activeTracks.push_back(track);
        }
        else {
            inactiveTracks.push_back(track);
        }
    }

    if(!activeTracks.empty()) {
        p->postDatabaseTask([this, activeTracks, workerToken = p->m_trackDatabaseManager.prepareWork()]() {
            p->m_trackDatabaseManager.updateTracks(activeTracks, false, workerToken);
        });
    }

    if(inactiveTracks.empty()) {
        return completedWriteRequest(this, static_cast<int>(activeTracks.size()));
    }

    const auto operation = p->addWriteOperation();
    if(const auto operationIt = p->m_writeOperations.find(operation.id); operationIt != p->m_writeOperations.end()) {
        operationIt->second.accepted = static_cast<int>(activeTracks.size());
    }

    p->postDatabaseTask([this, inactiveTracks, operationId = operation.id, stopToken = operation.stopToken,
                         workerToken = p->m_trackDatabaseManager.prepareWork()]() {
        p->m_trackDatabaseManager.updateTracks(inactiveTracks, true, operationId, stopToken, workerToken);
    });

    return operation.request;
}

WriteRequest LibraryThreadHandler::writeTrackCovers(const TrackCoverData& tracks)
{
    const TrackCoverData activeWrites = p->activeCoverWrites(tracks);
    for(const Track& track : activeWrites.tracks) {
        p->queuePendingCoverWrite(track, activeWrites.coverData);
    }

    const TrackCoverData inactiveWrites = p->inactiveCoverWrites(tracks);
    if(inactiveWrites.tracks.empty()) {
        return completedWriteRequest(this, static_cast<int>(activeWrites.tracks.size()));
    }

    const auto operation = p->addWriteOperation();
    if(const auto operationIt = p->m_writeOperations.find(operation.id); operationIt != p->m_writeOperations.end()) {
        operationIt->second.accepted = static_cast<int>(activeWrites.tracks.size());
    }

    p->postDatabaseTask([this, inactiveWrites, operationId = operation.id, stopToken = operation.stopToken,
                         workerToken = p->m_trackDatabaseManager.prepareWork()]() {
        p->m_trackDatabaseManager.writeCovers(inactiveWrites, operationId, stopToken, workerToken);
    });

    return operation.request;
}

std::optional<PendingTrackCover> LibraryThreadHandler::pendingTrackCover(const Track& track, Track::Cover type) const
{
    const std::scoped_lock lock{p->m_deferredWritesMutex};
    if(p->m_deferredCoverWrites.empty() && p->m_flushingCoverWriteData.empty()) {
        return {};
    }

    const auto sourceKey = Utils::physicalSourceKey(track);
    if(!sourceKey.has_value()) {
        return {};
    }

    const auto pendingIt = p->m_deferredCoverWrites.find(*sourceKey);
    if(pendingIt != p->m_deferredCoverWrites.end()) {
        const auto coverIt = pendingIt->second.covers.find(type);
        if(coverIt == pendingIt->second.covers.end()) {
            return {};
        }
        return PendingTrackCover{.image = coverIt->second, .revision = pendingIt->second.revision};
    }

    const auto flushingIt = p->m_flushingCoverWriteData.find(*sourceKey);
    if(flushingIt == p->m_flushingCoverWriteData.end()) {
        return {};
    }

    const auto coverIt = flushingIt->second.covers.find(type);
    return coverIt == flushingIt->second.covers.end()
             ? std::optional<PendingTrackCover>{}
             : std::optional{PendingTrackCover{.image = coverIt->second, .revision = flushingIt->second.revision}};
}

QFuture<LibraryThreadHandler::StatisticsUpdate>
LibraryThreadHandler::manageStatistics(const PlaybackStatisticsRequest& request,
                                       std::shared_ptr<QPromise<PlaybackStatisticsResult>> progress)
{
    auto promise = std::make_shared<QPromise<StatisticsUpdate>>();
    promise->start();
    const auto future = promise->future();

    if(p->m_statsPromise) {
        PlaybackStatisticsResult result;
        result.error = tr("Another statistics operation is in progress.");
        promise->addResult(StatisticsUpdate{result, {}, {}});
        promise->finish();
        return future;
    }

    p->m_statsPromise  = std::move(promise);
    p->m_statsProgress = std::move(progress);
    p->m_statsRequest  = request;
    if(!p->m_statsRequest->fileTagStats) {
        p->m_statsRequest->fileTagStats = configuredFileTagStats(*p->m_settings);
    }
    p->m_statsFileTagStats = *p->m_statsRequest->fileTagStats;
    p->m_statsOperationTimer.start(20, this);
    p->startStatisticsOperation();

    return future;
}

void LibraryThreadHandler::finishStatisticsOperation(const StatisticsUpdate& update)
{
    {
        const std::scoped_lock lock{p->m_deferredWritesMutex};

        const auto refresh = [this](Track& track) {
            const Track current = p->m_library->trackForId(track.id());
            if(current.isValid()) {
                track.replaceStatistics(current, Track::Stat::All);
                track.setStatisticsKey(current.statisticsKey());
                track.setStatisticsRevision(current.statisticsRevision());
            }
        };

        for(auto& pending : p->m_deferredStatWrites | std::views::values) {
            refresh(pending.track);
        }
        for(auto& pending : p->m_deferredMetadataWrites | std::views::values) {
            refresh(pending);
        }
    }

    for(const auto& track : update.tracks) {
        const auto fields = update.fileTagChanges.find(track.id());
        if(fields != update.fileTagChanges.end() && p->isActiveSource(track)) {
            p->queuePendingStatWrite(track, fields->second, p->m_statsFileTagStats);
        }
    }

    p->m_statsMaintenance = false;
    p->m_statsPromise.reset();
    p->m_statsProgress.reset();

    auto deferred = std::move(p->m_deferredDatabaseTasks);
    p->m_deferredDatabaseTasks.clear();

    for(auto& task : deferred) {
        p->postDatabaseTask(std::move(task));
    }

    p->flushTrackStatsUpdates();

    if(!p->m_scanRequests.empty()) {
        p->execNextRequest();
    }
}

void LibraryThreadHandler::setActivePlaybackTrack(const Track& track)
{
    const QString previousSourceKey = p->m_activeSourceKey;
    const auto sourceKey            = Utils::physicalSourceKey(track);
    p->m_activeSourceKey            = sourceKey.value_or(QString{});

    if(previousSourceKey != p->m_activeSourceKey) {
        p->flushPendingWritesForInactiveSources();
    }
}

void LibraryThreadHandler::flushPendingWrites()
{
    p->m_activeSourceKey.clear();
    p->flushPendingWritesForInactiveSources();
}

void LibraryThreadHandler::saveUpdatedTrackStats(const TrackList& tracks, Track::Stats stats)
{
    p->queueTrackStatsUpdates(tracks, stats);
}

void LibraryThreadHandler::checkTrackAvailability(const TrackList& tracks)
{
    p->postDatabaseTask([this, tracks, workerToken = p->m_trackDatabaseManager.prepareWork()]() {
        p->m_trackDatabaseManager.checkTrackAvailability(tracks, workerToken);
    });
}

WriteRequest LibraryThreadHandler::removeUnavailbleTracks(const TrackList& tracks)
{
    const auto operation = p->addWriteOperation();

    p->postDatabaseTask([this, tracks, operationId = operation.id, stopToken = operation.stopToken,
                         workerToken = p->m_trackDatabaseManager.prepareWork()]() {
        p->m_trackDatabaseManager.removeUnavailbleTracks(tracks, operationId, stopToken, workerToken);
    });

    return operation.request;
}

WriteRequest LibraryThreadHandler::deleteTracks(const TrackList& tracks)
{
    const auto operation = p->addWriteOperation();

    p->postDatabaseTask([this, tracks, operationId = operation.id, stopToken = operation.stopToken,
                         workerToken = p->m_trackDatabaseManager.prepareWork()]() {
        p->m_trackDatabaseManager.deleteTracks(tracks, operationId, stopToken, workerToken);
    });

    return operation.request;
}

void LibraryThreadHandler::cleanupTracks()
{
    p->postDatabaseTask(
        [this, token = p->m_trackDatabaseManager.prepareWork()] { p->m_trackDatabaseManager.cleanupTracks(token); });
}

void LibraryThreadHandler::libraryRemoved(int id)
{
    if(p->m_scanRequests.empty()) {
        return;
    }

    const auto request = p->currentRequest();
    if(request && request->type == ScanRequest::Library && request->library.id == id) {
        p->m_scanner.stopThread();
    }
    else {
        std::erase_if(p->m_scanRequests, [id](const auto& pendingRequest) { return pendingRequest.library.id == id; });
    }
}

void LibraryThreadHandler::timerEvent(QTimerEvent* event)
{
    if(event->timerId() == p->m_statsOperationTimer.timerId()) {
        p->startStatisticsOperation();
    }
    else if(event->timerId() == p->m_progressTimer.timerId()) {
        p->flushPendingProgress();
    }
    else if(event->timerId() == p->m_statsTimer.timerId()) {
        p->m_statsTimer.stop();
        p->flushTrackStatsUpdates();
    }

    QObject::timerEvent(event);
}
} // namespace Fooyin

#include "moc_librarythreadhandler.cpp"
