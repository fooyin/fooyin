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

#include "libraryscancoordinator.h"

#include "internalcoresettings.h"
#include "librarymonitor.h"
#include "libraryscanner.h"
#include "libraryscanutils.h"

#include <core/coresettings.h>
#include <core/library/librarysourceregistry.h>
#include <utils/settings/settingsmanager.h>

#include <QBasicTimer>
#include <QFuture>
#include <QPromise>
#include <QThread>
#include <QTimerEvent>
#include <QUrl>

#include <algorithm>
#include <deque>
#include <optional>
#include <set>
#include <utility>

#ifdef __GLIBC__
#include <malloc.h>
#endif

using namespace Qt::StringLiterals;

constexpr auto ProgressUpdateInterval = 100;

namespace {
int nextRequestId()
{
    static int requestId{0};
    return requestId++;
}
} // namespace

namespace Fooyin {
namespace {
LibraryScanConfig currentScanConfig(const SettingsManager& settings)
{
    using namespace Settings::Core::Internal;

    return {
        .libraryRestrictExt = normaliseExtensions(settings.fileValue(LibraryRestrictTypes).toStringList()),
        .libraryExcludeExt
        = normaliseExtensions(settings.fileValue(LibraryExcludeTypes, QStringList{u"cue"_s}).toStringList()),
        .externalRestrictExt        = normaliseExtensions(settings.fileValue(ExternalRestrictTypes).toStringList()),
        .externalExcludeExt         = normaliseExtensions(settings.fileValue(ExternalExcludeTypes).toStringList()),
        .playlistSkipMissing        = settings.value<Settings::Core::PlaylistSkipMissing>(),
        .addFoldersIgnorePlaylists  = settings.value<Settings::Core::AddFoldersIgnorePlaylists>(),
        .overwriteRatingOnReload    = settings.value<Settings::Core::OverwriteRatingOnReload>(),
        .overwritePlaycountOnReload = settings.value<Settings::Core::OverwritePlaycountOnReload>(),
        .parallelReaders            = settings.fileValue(LibraryScanReaders, DefaultLibraryScanReaders).toInt(),
        .pendingFiles = settings.fileValue(LibraryScanPendingFiles, DefaultLibraryScanPendingFiles).toInt(),
    };
}

struct LibraryScanRequest
{
    int id{-1};
    ScanRequest::Type type;
    LibraryInfo library{};
    QStringList dirs{};
    QList<QUrl> files{};
    TrackList tracks{};
    bool onlyModified{true};
    bool scannerFinished{false};
    std::vector<std::shared_ptr<QPromise<void>>> drains{};
    int pendingLibraryCompletions{0};
    bool cancelled{false};
    QString error{};
};
} // namespace

class LibraryScanCoordinatorPrivate
{
public:
    struct PendingWatcherSetup
    {
        LibraryInfoMap libraries;
        TrackList tracks;
        bool monitorDirectories{false};
        bool monitorTrackFiles{false};
    };

    LibraryScanCoordinatorPrivate(LibraryScanCoordinator* self, MusicLibrary* library,
                                  std::unique_ptr<LibraryScanner> scanner,
                                  std::shared_ptr<LibrarySourceRegistry> registry, SettingsManager* settings);

    ScanRequest enqueue(LibraryScanRequest scan);
    ScanRequest addChangedTrackFilesScanRequest(const LibraryInfo& libraryInfo, const QStringList& files);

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

    LibraryScanCoordinator* m_self;

    MusicLibrary* m_library;
    SettingsManager* m_settings;
    const std::shared_ptr<LibrarySourceRegistry> m_sourceRegistry;

    QThread m_thread;
    QThread m_monitorThread;
    LibraryMonitor m_monitor;
    std::unique_ptr<LibraryScanner> m_scanner;
    bool m_suspended{false};
    QBasicTimer m_progressTimer;
    std::optional<ScanProgress> m_pendingProgress;
    std::deque<LibraryScanRequest> m_scanRequests;
    bool m_heapTrimPending{false};
    int m_currentRequestId{-1};
    std::optional<PendingWatcherSetup> m_pendingWatcherSetup;
    bool m_watcherSetupRunning{false};
};

LibraryScanCoordinatorPrivate::LibraryScanCoordinatorPrivate(LibraryScanCoordinator* self, MusicLibrary* library,
                                                             std::unique_ptr<LibraryScanner> scanner,
                                                             std::shared_ptr<LibrarySourceRegistry> registry,
                                                             SettingsManager* settings)
    : m_self{self}
    , m_library{library}
    , m_settings{settings}
    , m_sourceRegistry{std::move(registry)}
    , m_scanner{std::move(scanner)}
{
    m_monitor.moveToThread(&m_monitorThread);
    m_scanner->moveToThread(&m_thread);

    QObject::connect(&m_thread, &QThread::finished, m_scanner.get(), &LibraryScanner::clearSourceScan,
                     Qt::DirectConnection);
    QObject::connect(&m_monitorThread, &QThread::finished, &m_monitor, &LibraryMonitor::shutdown, Qt::DirectConnection);

    m_thread.start();
    m_monitorThread.start();
}

ScanRequest LibraryScanCoordinatorPrivate::enqueue(LibraryScanRequest scan)
{
    const auto type = scan.type;
    if(m_scanner->closing()) {
        return {.type = type, .id = -1, .cancel = {}};
    }

    if(type == ScanRequest::Library) {
        const QUrl url{scan.library.path};
        if(isLibrarySourceUrl(url) && m_sourceRegistry->sourceForUrl(url).cancellation.stop_requested()) {
            return {.type = type, .id = -1, .cancel = {}};
        }
    }

    const int id        = nextRequestId();
    scan.id             = id;
    const auto* current = currentRequest();
    // Files and playlists can interrupt track scans
    // All three can interrupt a library scan
    const bool interrupt = current && type != ScanRequest::Library
                        && (current->type == ScanRequest::Library
                            || (current->type == ScanRequest::Tracks && type != ScanRequest::Tracks));
    if(type == ScanRequest::Library) {
        m_scanRequests.emplace_back(std::move(scan));
    }
    else {
        m_scanRequests.emplace_front(std::move(scan));
    }
    if(interrupt) {
        m_scanner->pauseThread();
    }
    if(interrupt || m_scanRequests.size() == 1) {
        execNextRequest();
    }
    return {.type = type, .id = id, .cancel = [this, id]() { cancelScanRequest(id); }};
}

ScanRequest LibraryScanCoordinatorPrivate::addChangedTrackFilesScanRequest(const LibraryInfo& libraryInfo,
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

    return enqueue({.type = ScanRequest::Tracks, .tracks = std::move(tracks), .onlyModified = false});
}

LibraryScanRequest* LibraryScanCoordinatorPrivate::request(const int id)
{
    const auto requestIt = std::ranges::find_if(m_scanRequests, [id](const auto& request) { return request.id == id; });
    return requestIt != m_scanRequests.end() ? &(*requestIt) : nullptr;
}

LibraryScanRequest* LibraryScanCoordinatorPrivate::currentRequest()
{
    return request(m_currentRequestId);
}

void LibraryScanCoordinatorPrivate::execNextRequest()
{
    if(m_suspended) {
        return;
    }

    const auto requestIt
        = std::ranges::find_if(m_scanRequests, [](const auto& request) { return !request.scannerFinished; });
    if(requestIt == m_scanRequests.end()) {
        m_currentRequestId = -1;
        applyPendingWatcherSetup();
        return;
    }

    const auto& scan   = *requestIt;
    m_currentRequestId = scan.id;
    auto* scanner      = m_scanner.get();
    const auto token   = scanner->prepareWork();
    const auto config  = currentScanConfig(*m_settings);
    if(scan.type == ScanRequest::Library && scan.dirs.empty() && isLibrarySourcePath(scan.library.path)) {
        const QUrl url{scan.library.path};
        const auto source = m_sourceRegistry->sourceForUrl(url);
        QMetaObject::invokeMethod(scanner, [scanner, library = scan.library, tracks = m_library->tracks(), source,
                                            onlyModified = scan.onlyModified, config, token, id = scan.id] {
            scanner->scanSource(library, tracks, source, onlyModified, config, token, id);
        });
        m_sourceRegistry->setSourceError(url.host(), {});
        return;
    }

    auto tracks = scan.type == ScanRequest::Tracks ? scan.tracks : m_library->tracks();
    QMetaObject::invokeMethod(scanner, [scanner, type = scan.type, id = scan.id, library = scan.library,
                                        dirs = scan.dirs, files = scan.files, onlyModified = scan.onlyModified,
                                        tracks = std::move(tracks), config, token] {
        switch(type) {
            case ScanRequest::Files:
                scanner->scanFiles(tracks, files, config, token, id);
                break;
            case ScanRequest::Tracks:
                scanner->scanTracks(tracks, onlyModified, config, token, id);
                break;
            case ScanRequest::Library:
                if(dirs.isEmpty()) {
                    scanner->scanLibrary(library, tracks, onlyModified, config, token, id);
                }
                else {
                    scanner->scanLibraryDirectoies(library, dirs, tracks, config, token, id);
                }
                break;
            case ScanRequest::Playlist:
                scanner->scanPlaylist(tracks, files, config, token, id);
                break;
        }
    });
}

void LibraryScanCoordinatorPrivate::setupWatchers(const LibraryInfoMap& libraries, bool monitorDirectories,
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

void LibraryScanCoordinatorPrivate::startWatcherSetup(PendingWatcherSetup setup)
{
    m_watcherSetupRunning = true;
    const auto stopToken  = m_monitor.prepareSetup();
    QMetaObject::invokeMethod(&m_monitor, [this, setup = std::move(setup), stopToken]() {
        m_monitor.setupWatchers(setup.libraries, setup.tracks, setup.monitorDirectories, setup.monitorTrackFiles,
                                stopToken);
    });
}

void LibraryScanCoordinatorPrivate::applyPendingWatcherSetup()
{
    if(!m_pendingWatcherSetup || m_watcherSetupRunning || !m_scanRequests.empty() || m_currentRequestId >= 0) {
        return;
    }

    const auto pendingSetup = std::move(*m_pendingWatcherSetup);
    m_pendingWatcherSetup.reset();

    startWatcherSetup(pendingSetup);
}

void LibraryScanCoordinatorPrivate::updateProgress(const ScanProgress& scannerProgress)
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

void LibraryScanCoordinatorPrivate::flushPendingProgress()
{
    if(!m_pendingProgress.has_value()) {
        m_progressTimer.stop();
        return;
    }

    Q_EMIT m_self->progressChanged(*m_pendingProgress);
    m_pendingProgress.reset();
    m_progressTimer.stop();
}

void LibraryScanCoordinatorPrivate::finishScanRequest(int id)
{
    if(id != m_currentRequestId) {
        // A higher priority request can become current while the previous scan is returning from a failed write
        if(auto* previousRequest = request(id);
           previousRequest && (previousRequest->cancelled || !previousRequest->error.isEmpty())) {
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

void LibraryScanCoordinatorPrivate::maybeCompleteScanRequest(const int id)
{
    const auto* request = this->request(id);
    if(!request || !request->scannerFinished || request->pendingLibraryCompletions > 0) {
        return;
    }

    completeScanRequest(id);
}

void LibraryScanCoordinatorPrivate::completeScanRequest(const int id)
{
    const auto requestIt = std::ranges::find_if(m_scanRequests, [id](const auto& request) { return request.id == id; });
    if(requestIt == m_scanRequests.end()) {
        return;
    }

    const bool wasCurrent       = m_currentRequestId == id;
    const auto completedRequest = std::move(*requestIt);
    m_scanRequests.erase(requestIt);
    if(wasCurrent) {
        m_currentRequestId = -1;
    }

    if(!completedRequest.error.isEmpty()) {
        Q_EMIT m_self->scanFailed(completedRequest.id, completedRequest.type, completedRequest.error);
    }
    Q_EMIT m_self->scanFinished(completedRequest.id, completedRequest.type, completedRequest.cancelled);
    for(const auto& drain : completedRequest.drains) {
        drain->finish();
    }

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
                QMetaObject::invokeMethod(m_scanner.get(), []() { malloc_trim(0); }, Qt::QueuedConnection);
            },
            Qt::QueuedConnection);
    }
#endif
}

void LibraryScanCoordinatorPrivate::cancelScanRequest(int id)
{
    auto* request = this->request(id);
    if(!request) {
        return;
    }

    request->cancelled = true;

    if(m_currentRequestId == id) {
        m_scanner->stopThread();
        return;
    }

    request->scannerFinished = true;
    maybeCompleteScanRequest(id);
}

void LibraryScanCoordinatorPrivate::incrementPendingLibraryCompletions(const int id)
{
    if(auto* request = this->request(id)) {
        ++request->pendingLibraryCompletions;
    }
}

void LibraryScanCoordinatorPrivate::acknowledgePendingLibraryCompletion(const int id)
{
    auto* request = this->request(id);
    if(!request) {
        return;
    }

    if(request->pendingLibraryCompletions > 0) {
        --request->pendingLibraryCompletions;
        if(request->pendingLibraryCompletions == 0 && !request->cancelled
           && isLibrarySourceUrl(QUrl{request->library.path})) {
            QMetaObject::invokeMethod(m_scanner.get(), [this, id] { m_scanner->acknowledgeSourceBatch(id); });
        }
    }

    maybeCompleteScanRequest(id);
}

LibraryScanCoordinator::LibraryScanCoordinator(MusicLibrary* library, std::unique_ptr<LibraryScanner> scanner,
                                               std::shared_ptr<LibrarySourceRegistry> registry,
                                               SettingsManager* settings)
    : p{std::make_unique<LibraryScanCoordinatorPrivate>(this, library, std::move(scanner), std::move(registry),
                                                        settings)}
{
    QObject::connect(p->m_scanner.get(), &LibraryScanner::scanFailed, this, [this](int id, const QString& error) {
        if(auto* request = p->request(id); request && !request->cancelled && request->error.isEmpty()) {
            request->error = error;
            if(const QUrl url{request->library.path}; isLibrarySourceUrl(url)) {
                p->m_sourceRegistry->setSourceError(url.host(), error);
            }
        }
    });
    QObject::connect(p->m_scanner.get(), &LibraryScanner::sourceStatsChanged, this,
                     [this](int id, const TrackList& tracks, Track::Stats stats) {
                         const auto* request = p->request(id);
                         if(!request || request->cancelled) {
                             return;
                         }
                         Q_EMIT sourceStatsChanged(tracks, stats);
                     });
    QObject::connect(p->m_scanner.get(), &LibraryScanner::scanFinished, this,
                     [this](int id) { p->finishScanRequest(id); });
    QObject::connect(p->m_scanner.get(), &LibraryScanner::progressChanged, this,
                     [this](const ScanProgress& progress) { p->updateProgress(progress); });
    QObject::connect(p->m_scanner.get(), &LibraryScanner::scannedTracks, this, [this](int id, const TrackList& tracks) {
        p->incrementPendingLibraryCompletions(id);
        Q_EMIT scannedTracks(id, tracks);
    });
    QObject::connect(p->m_scanner.get(), &LibraryScanner::playlistLoaded, this,
                     [this](int id, const TrackList& tracks) {
                         p->incrementPendingLibraryCompletions(id);
                         Q_EMIT playlistLoaded(id, tracks);
                     });
    QObject::connect(p->m_scanner.get(), &LibraryScanner::statusChanged, this, &LibraryScanCoordinator::statusChanged);
    QObject::connect(p->m_scanner.get(), &LibraryScanner::scanUpdate, this, [this](int id, const ScanResult& result) {
        const auto* request = p->request(id);
        const auto type     = request ? request->type : ScanRequest::Library;
        p->incrementPendingLibraryCompletions(id);
        Q_EMIT scanUpdate(id, type, result);
    });
    QObject::connect(&p->m_monitor, &LibraryMonitor::statusChanged, this, &LibraryScanCoordinator::statusChanged);
    QObject::connect(&p->m_monitor, &LibraryMonitor::setupFinished, this, [this]() {
        p->m_watcherSetupRunning = false;
        p->applyPendingWatcherSetup();
    });
    QObject::connect(&p->m_monitor, &LibraryMonitor::directoriesChanged, this,
                     [this](const LibraryInfo& libraryInfo, const QStringList& dirs) {
                         p->enqueue({.type = ScanRequest::Library, .library = libraryInfo, .dirs = dirs});
                     });
    QObject::connect(&p->m_monitor, &LibraryMonitor::trackFilesChanged, this,
                     [this](const LibraryInfo& libraryInfo, const QStringList& files) {
                         p->addChangedTrackFilesScanRequest(libraryInfo, files);
                     });

    QMetaObject::invokeMethod(p->m_scanner.get(), &Worker::initialiseThread);
}

LibraryScanCoordinator::~LibraryScanCoordinator()
{
    p->m_monitor.cancelSetup();
    shutdownSources();
    p->m_monitorThread.quit();
    p->m_monitorThread.wait();
}

void LibraryScanCoordinator::shutdownSources()
{
    if(p->m_thread.isRunning()) {
        p->m_scanner->closeThread();
        p->m_thread.quit();
        p->m_thread.wait();

        for(const auto& request : p->m_scanRequests) {
            for(const auto& drain : request.drains) {
                drain->finish();
            }
        }
        p->m_scanRequests.clear();
    }
}

bool LibraryScanCoordinator::isIdle() const
{
    return p->m_scanRequests.empty();
}

bool LibraryScanCoordinator::hasPendingLibraryScan(const int libraryId) const
{
    return std::ranges::any_of(p->m_scanRequests, [libraryId](const LibraryScanRequest& request) {
        return request.type == ScanRequest::Library && request.library.id == libraryId;
    });
}

void LibraryScanCoordinator::setSuspended(bool suspended)
{
    if(std::exchange(p->m_suspended, suspended) && !suspended) {
        p->execNextRequest();
    }
}

void LibraryScanCoordinator::setupWatchers(const LibraryInfoMap& libraries, bool monitorDirectories,
                                           bool monitorTrackFiles)
{
    p->setupWatchers(libraries, monitorDirectories, monitorTrackFiles);
}

ScanRequest LibraryScanCoordinator::refreshLibrary(const LibraryInfo& library)
{
    return p->enqueue({.type = ScanRequest::Library, .library = library});
}

ScanRequest LibraryScanCoordinator::refreshDirectory(const LibraryInfo& library, const QString& directory)
{
    return p->enqueue({.type = ScanRequest::Library, .library = library, .dirs = {directory}});
}

ScanRequest LibraryScanCoordinator::scanLibrary(const LibraryInfo& library)
{
    return p->enqueue({.type = ScanRequest::Library, .library = library, .onlyModified = false});
}

ScanRequest LibraryScanCoordinator::scanTracks(const TrackList& tracks, bool onlyModified)
{
    return p->enqueue({.type = ScanRequest::Tracks, .tracks = tracks, .onlyModified = onlyModified});
}

ScanRequest LibraryScanCoordinator::scanFiles(const QList<QUrl>& files)
{
    return p->enqueue({.type = ScanRequest::Files, .files = files});
}

void LibraryScanCoordinator::cancelScan(int id)
{
    p->cancelScanRequest(id);
}

QFuture<void> LibraryScanCoordinator::cancelLibraryScans(int id)
{
    std::vector<int> cancelled;
    std::vector<QFuture<void>> completions;
    for(auto& request : p->m_scanRequests) {
        if(request.library.id == id
           || std::ranges::any_of(request.tracks, [id](const Track& track) { return track.libraryId() == id; })) {
            const auto& drain = request.drains.emplace_back(std::make_shared<QPromise<void>>());
            drain->start();
            completions.push_back(drain->future());
            cancelled.push_back(request.id);
        }
    }
    for(const auto requestId : cancelled) {
        p->cancelScanRequest(requestId);
    }
    return QFuture<void>{QtFuture::whenAll(completions.begin(), completions.end())};
}

ScanRequest LibraryScanCoordinator::loadPlaylist(const QList<QUrl>& files)
{
    return p->enqueue({.type = ScanRequest::Playlist, .files = files});
}

void LibraryScanCoordinator::acknowledgeBatch(const int id)
{
    p->acknowledgePendingLibraryCompletion(id);
}

void LibraryScanCoordinator::timerEvent(QTimerEvent* event)
{
    if(event->timerId() == p->m_progressTimer.timerId()) {
        p->flushPendingProgress();
        return;
    }
    QObject::timerEvent(event);
}
} // namespace Fooyin

#include "moc_libraryscancoordinator.cpp"
