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

#include "libraryscanner.h"

#include "database/librarydatabase.h"
#include "database/trackdatabase.h"
#include "librarycuetrackreloader.h"
#include "libraryscansession.h"
#include "libraryscanutils.h"
#include "libraryscanwriter.h"
#include "librarysourceutils.h"

#include <core/engine/audioloader.h>
#include <core/playlist/playlistloader.h>
#include <core/track.h>
#include <core/trackmetadatastore.h>
#include <utils/database/dbconnectionhandler.h>
#include <utils/database/dbconnectionpool.h>
#include <utils/timer.h>
#include <utils/utils.h>

#include <QBasicTimer>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QLoggingCategory>
#include <QTimerEvent>

#include <algorithm>
#include <iterator>
#include <utility>

Q_LOGGING_CATEGORY(LIB_SCANNER, "fy.scanner")

constexpr auto ProgressUpdateInterval = 100;

namespace Fooyin {
namespace {
struct SourceStats
{
    std::optional<bool> loved;
    std::optional<float> rating;
};

struct SourceStatsChanges
{
    TrackList loved;
    TrackList ratings;

    void add(const Track& track, const SourceStats& stats)
    {
        if(stats.loved && *stats.loved != track.isLoved()) {
            loved.emplace_back(track).setLoved(*stats.loved);
        }
        if(stats.rating && *stats.rating != track.rating()) {
            ratings.emplace_back(track).setRating(*stats.rating);
        }
    }

    void publish(LibraryScanner* scanner, int requestId)
    {
        if(!loved.empty()) {
            Q_EMIT scanner->sourceStatsChanged(requestId, loved, Track::Stat::Loved);
            loved.clear();
        }
        if(!ratings.empty()) {
            Q_EMIT scanner->sourceStatsChanged(requestId, ratings, Track::Stat::Rating);
            ratings.clear();
        }
    }
};
} // namespace

struct LibraryScanner::SourceScan : QObject
{
    SourceScan(LibraryScanner* scanner, LibrarySourceHandle source, std::stop_token worker)
        : handle{std::move(source)}
        , cancellation{worker, handle.cancellation}
        , stopped{cancellation.token(), [scanner, token = cancellation.token()] {
                      QMetaObject::invokeMethod(
                          scanner,
                          [scanner, token] {
                              if(scanner->m_sourceScan && scanner->m_sourceScan->cancellation.token() == token) {
                                  scanner->finishSourceScan();
                              }
                          },
                          Qt::QueuedConnection);
                  }}
    { }

    LibrarySourceHandle handle;
    LibraryScanConfig config;
    LibrarySourceCancellation cancellation;
    std::stop_callback<std::function<void()>> stopped;
    std::unique_ptr<LibrarySourceScan> scan;
    QFutureWatcher<LibrarySourcePage> watcher;
    QBasicTimer timeout;
    LibrarySourcePage page;
    size_t offset{0};
    std::map<QString, Track> existing;
    std::set<QString> seen;
    std::set<QString> continuations;
    SourceStatsChanges statsChanges;
    int processed{0};
    int previousCount{0};
    bool awaitingCommit{false};
    bool timedOut{false};

protected:
    void timerEvent(QTimerEvent* event) override
    {
        if(event->timerId() == timeout.timerId()) {
            timeout.stop();
            timedOut = true;
            cancellation.cancel();
            watcher.cancel();
        }
    }
};

LibraryScanner::LibraryScanner(DbConnectionPoolPtr dbPool, std::shared_ptr<PlaylistLoader> playlistLoader,
                               std::shared_ptr<TrackMetadataStore> metadataStore,
                               std::shared_ptr<AudioLoader> audioLoader, std::shared_ptr<RemoteIoService> remoteIo,
                               QObject* parent)
    : Worker{parent}
    , m_dbPool{std::move(dbPool)}
    , m_playlistLoader{std::move(playlistLoader)}
    , m_metadataStore{std::move(metadataStore)}
    , m_audioLoader{std::move(audioLoader)}
    , m_remoteIo{std::move(remoteIo)}
    , m_requestId{-1}
    , m_progressOnlyModified{false}
    , m_progressPhase{ScanProgress::Phase::Finished}
{ }

LibraryScanner::~LibraryScanner() = default;

void LibraryScanner::initialiseThread()
{
    Worker::initialiseThread();

    m_dbHandler = std::make_unique<DbConnectionHandler>(m_dbPool);
    m_trackDatabase.initialise(DbConnectionProvider{m_dbPool});
}

bool LibraryScanner::stopRequested() const
{
    return Worker::stopRequested();
}

void LibraryScanner::reportProgress(const int current, const QString& file, const int total, const int phase,
                                    const int discovered)
{
    const auto progressPhase = static_cast<ScanProgress::Phase>(phase);
    if(m_progressTimer.isValid() && progressPhase == m_progressPhase && progressPhase != ScanProgress::Phase::Finished
       && m_progressTimer.elapsed() < ProgressUpdateInterval) {
        return;
    }

    m_progressTimer.start();
    m_progressPhase = progressPhase;
    Q_EMIT progressChanged(makeProgress(current, file, total, progressPhase, discovered));
}

void LibraryScanner::reportScanUpdate(const ScanResult& result)
{
    Q_EMIT scanUpdate(m_requestId, result);
}

void LibraryScanner::acknowledgeSourceBatch(int requestId)
{
    if(!m_sourceScan || requestId != m_requestId || !m_sourceScan->awaitingCommit) {
        return;
    }
    m_sourceScan->awaitingCommit = false;
    processSourceBatch();
}

void LibraryScanner::clearSourceScan()
{
    m_sourceScan.reset();
}

void LibraryScanner::scanSource(const LibraryInfo& library, const TrackList& tracks, const LibrarySourceHandle& handle,
                                bool onlyModified, const LibraryScanConfig& config, std::stop_token token,
                                int requestId)
{
    clearSourceScan();

    m_requestId            = requestId;
    m_currentLibrary       = library;
    m_progressOnlyModified = onlyModified;

    if(!startWork(token)) {
        Q_EMIT scanFinished(requestId);
        return;
    }

    m_sourceScan = std::make_unique<SourceScan>(this, handle, token);
    auto& state  = *m_sourceScan;
    if(!handle.source || state.cancellation.token().stop_requested()) {
        finishSourceScan(tr("The library source provider is unavailable."));
        return;
    }

    auto exclusions = loadExclusions(library.id);
    if(!exclusions) {
        finishSourceScan(tr("Could not load library exclusions."));
        return;
    }

    state.config            = config;
    state.config.exclusions = std::move(*exclusions);
    state.scan              = handle.source->createScan();
    if(!state.scan) {
        finishSourceScan(tr("The library source could not start a scan."));
        return;
    }

    changeLibraryStatus(LibraryInfo::Status::Scanning);
    Q_EMIT progressChanged(makeProgress(0, library.name, 0, ScanProgress::Phase::Enumerating, 0));

    for(const auto& track : tracks) {
        if(state.cancellation.token().stop_requested()) {
            finishSourceScan();
            return;
        }
        if(!track.filepath().contains(QLatin1StringView{"://"})) {
            continue;
        }

        const QUrl url{track.filepath()};
        if(url.scheme() == handle.info.connection.providerId && url.host() == handle.info.uuid) {
            if(auto id = librarySourceItemId(url); !id.isEmpty()) {
                state.existing.emplace(std::move(id), track);
            }
        }
    }

    QObject::connect(
        &state.watcher, &QFutureWatcherBase::canceled, this,
        [this, token = state.cancellation.token()] {
            if(m_sourceScan && token == m_sourceScan->cancellation.token()) {
                finishSourceScan(tr("The library source operation was cancelled or timed out."));
            }
        },
        Qt::QueuedConnection);
    QObject::connect(
        &state.watcher, &QFutureWatcherBase::finished, this,
        [this, token = state.cancellation.token()] {
            if(!m_sourceScan || token != m_sourceScan->cancellation.token() || token.stop_requested()) {
                return;
            }

            auto& current = *m_sourceScan;
            current.timeout.stop();
            if(current.watcher.isCanceled() || !current.watcher.future().resultCount()) {
                finishSourceScan(tr("The library source could not load a catalogue page."));
                return;
            }

            current.page          = current.watcher.result();
            current.offset        = 0;
            current.previousCount = current.processed;
            const auto& page      = current.page;
            if(!page.error.isEmpty()) {
                finishSourceScan(page.error);
                return;
            }
            if(!page.finished
               && (page.continuation.isEmpty() || !current.continuations.insert(page.continuation).second)) {
                finishSourceScan(tr("The library source did not advance its catalogue."));
                return;
            }
            processSourceBatch();
        },
        Qt::QueuedConnection);
    requestSourcePage();
}

void LibraryScanner::scanLibrary(const LibraryInfo& library, const TrackList& tracks, const bool onlyModified,
                                 const LibraryScanConfig& config, std::stop_token token, int requestId)
{
    clearSourceScan();
    m_requestId = requestId;
    if(!startWork(token)) {
        Q_EMIT scanFinished(requestId);
        return;
    }

    const bool isMonitoring = library.status == LibraryInfo::Status::Monitoring;

    m_progressOnlyModified = onlyModified;
    startSession(config, library);
    changeLibraryStatus(LibraryInfo::Status::Scanning);

    const Timer timer;

    if(m_session->error().isEmpty() && m_currentLibrary.id >= 0 && QFileInfo::exists(m_currentLibrary.path)) {
        m_session->scanLibrary(library, tracks, onlyModified);
    }

    if(state() == Paused && m_session->error().isEmpty()) {
        changeLibraryStatus(LibraryInfo::Status::Pending);
    }
    else {
        changeLibraryStatus(isMonitoring ? LibraryInfo::Status::Monitoring : LibraryInfo::Status::Idle);
        finishSession();
        setState(Idle);
        Q_EMIT scanFinished(m_requestId);
    }

    qCInfo(LIB_SCANNER) << "Scan of" << library.name << "took" << timer.elapsedFormatted();

    clearSession();
}

void LibraryScanner::scanLibraryDirectoies(const LibraryInfo& library, const QStringList& dirs, const TrackList& tracks,
                                           const LibraryScanConfig& config, std::stop_token token, int requestId)
{
    clearSourceScan();
    m_requestId = requestId;
    if(!startWork(token)) {
        Q_EMIT scanFinished(requestId);
        return;
    }

    const bool isMonitoring = library.status == LibraryInfo::Status::Monitoring;

    m_progressOnlyModified = true;
    startSession(config, library);
    changeLibraryStatus(LibraryInfo::Status::Scanning);

    if(m_session->error().isEmpty()) {
        m_session->scanDirectories(library, dirs, tracks);
    }

    if(state() == Paused && m_session->error().isEmpty()) {
        changeLibraryStatus(LibraryInfo::Status::Pending);
    }
    else {
        changeLibraryStatus(isMonitoring ? LibraryInfo::Status::Monitoring : LibraryInfo::Status::Idle);
        finishSession();

        setState(Idle);
        Q_EMIT scanFinished(m_requestId);
    }

    clearSession();
}

void LibraryScanner::scanTracks(const TrackList& tracks, const bool onlyModified, const LibraryScanConfig& config,
                                std::stop_token token, int requestId)
{
    clearSourceScan();
    m_requestId = requestId;
    if(!startWork(token)) {
        Q_EMIT scanFinished(requestId);
        return;
    }

    m_progressOnlyModified = onlyModified;

    const auto shouldContinue = [this, token]() {
        return mayRun(token);
    };

    const Timer timer;

    Q_EMIT progressChanged(
        makeProgress(0, {}, static_cast<int>(tracks.size()), ScanProgress::Phase::ReadingMetadata, 0));

    TrackList tracksToAdd;
    TrackList tracksToUpdate;
    SourceStatsChanges statsChanges;
    int processedTracks{0};

    TrackList cueTracksToReload;

    for(const Track& track : tracks) {
        if(!shouldContinue()) {
            Q_EMIT progressChanged(
                makeProgress(processedTracks, {}, processedTracks, ScanProgress::Phase::Finished, 0));
            if(state() != Paused) {
                setState(Idle);
                Q_EMIT scanFinished(m_requestId);
            }
            return;
        }

        if(track.hasCue()) {
            cueTracksToReload.push_back(track);
            continue;
        }

        if(onlyModified && !track.isRemote()) {
            const QFileInfo info{physicalTrackPath(track)};
            const QDateTime lastModifiedTime{info.lastModified()};
            const uint64_t lastModified
                = lastModifiedTime.isValid() ? static_cast<uint64_t>(lastModifiedTime.toMSecsSinceEpoch()) : 0;

            if(track.modifiedTime() >= lastModified) {
                ++processedTracks;
                Q_EMIT progressChanged(makeProgress(processedTracks, track.filepath(), static_cast<int>(tracks.size()),
                                                    ScanProgress::Phase::ReadingMetadata, 0));
                continue;
            }
        }

        const Track input = track.isRemote() ? track : Track{track.filepath(), track.subsong(), track.metadataStore()};
        if(auto metadata = m_audioLoader->loadTrackMetadata(input, token)) {
            auto& [updatedTrack, loved, rating] = *metadata;
            if(track.isInDatabase()) {
                statsChanges.add(track, {loved, rating});
            }
            updatedTrack.setLibraryId(track.libraryId());
            updatedTrack.setAddedTime(track.addedTime());
            updatedTrack.setIsEnabled(track.isEnabled());
            mergeReloadedTrack(updatedTrack, track,
                               {.overwriteRatingOnReload = config.overwriteRatingOnReload,
                                .overwritePlaycountOnReload
                                = config.overwritePlaycountOnReload && !isLibrarySourcePath(track.filepath())});

            const QFileInfo fileInfo{physicalTrackPath(updatedTrack)};
            if(updatedTrack.createdTime() == 0) {
                const QDateTime createdTime = fileInfo.birthTime();
                updatedTrack.setCreatedTime(createdTime.isValid() ? createdTime.toMSecsSinceEpoch() : 0);
            }
            if(updatedTrack.modifiedTime() == 0) {
                const QDateTime modifiedTime = fileInfo.lastModified();
                updatedTrack.setModifiedTime(modifiedTime.isValid() ? modifiedTime.toMSecsSinceEpoch() : 0);
            }
            if(!updatedTrack.isRemote() && updatedTrack.fileSize() == 0) {
                updatedTrack.setFileSize(fileInfo.size());
            }

            updatedTrack.generateHash();

            if(track.isInDatabase()) {
                updatedTrack.setId(track.id());
                tracksToUpdate.push_back(updatedTrack);
            }
            else {
                tracksToAdd.push_back(updatedTrack);
            }
        }
        else if(track.isRemote() && !track.isInDatabase() && shouldContinue()) {
            tracksToAdd.push_back(track);
            tracksToAdd.back().generateHash();
        }

        ++processedTracks;
        Q_EMIT progressChanged(makeProgress(processedTracks, track.filepath(), static_cast<int>(tracks.size()),
                                            ScanProgress::Phase::ReadingMetadata, 0));
    }

    const CueTrackReloader cueReloader{m_audioLoader.get(), m_metadataStore};
    CueTrackReloadResult cueResult = cueReloader.reload(
        cueTracksToReload, onlyModified,
        {.overwriteRatingOnReload    = config.overwriteRatingOnReload,
         .overwritePlaycountOnReload = config.overwritePlaycountOnReload},
        shouldContinue,
        [this, &processedTracks, total = static_cast<int>(tracks.size())](const int count, const QString& source) {
            processedTracks += count;
            Q_EMIT progressChanged(
                makeProgress(processedTracks, source, total, ScanProgress::Phase::ReadingMetadata, 0));
        });

    if(cueResult.cancelled || !shouldContinue()) {
        Q_EMIT progressChanged(makeProgress(processedTracks, {}, processedTracks, ScanProgress::Phase::Finished, 0));
        if(state() != Paused) {
            setState(Idle);
            Q_EMIT scanFinished(m_requestId);
        }
        return;
    }

    tracksToAdd.insert(tracksToAdd.end(), std::make_move_iterator(cueResult.addedTracks.begin()),
                       std::make_move_iterator(cueResult.addedTracks.end()));
    tracksToUpdate.insert(tracksToUpdate.end(), std::make_move_iterator(cueResult.updatedTracks.begin()),
                          std::make_move_iterator(cueResult.updatedTracks.end()));

    QString error;
    if(!tracksToAdd.empty() || !tracksToUpdate.empty()) {
        Q_EMIT progressChanged(makeProgress(processedTracks, {}, static_cast<int>(tracks.size()),
                                            ScanProgress::Phase::WritingDatabase, 0));
        if(auto result = m_trackDatabase.writeScanBatch(tracksToAdd, tracksToUpdate, config.overwritePlaycountOnReload);
           result) {
            if(!tracksToAdd.empty()) {
                Q_EMIT scannedTracks(m_requestId, tracksToAdd);
            }
            if(!tracksToUpdate.empty()) {
                Q_EMIT scanUpdate(m_requestId, {.addedTracks = {}, .updatedTracks = tracksToUpdate});
                statsChanges.publish(this, m_requestId);
            }
        }
        else {
            error = std::move(result.error());
            qCWarning(LIB_SCANNER) << "Scan failed:" << error;
            Q_EMIT scanFailed(m_requestId, error);
        }
    }

    Q_EMIT progressChanged(makeProgress(processedTracks, {}, processedTracks, ScanProgress::Phase::Finished, 0));

    if(state() != Paused || !error.isEmpty()) {
        setState(Idle);
        Q_EMIT scanFinished(m_requestId);
    }

    qCInfo(LIB_SCANNER) << "Scan of" << tracks.size() << "tracks took" << timer.elapsedFormatted();
}

void LibraryScanner::scanFiles(const TrackList& libraryTracks, const QList<QUrl>& urls, const LibraryScanConfig& config,
                               std::stop_token token, int requestId)
{
    clearSourceScan();
    m_requestId = requestId;
    if(!startWork(token)) {
        Q_EMIT scanFinished(requestId);
        return;
    }

    m_progressOnlyModified = false;
    startSession(config);

    const Timer timer;

    LibraryScanFilesResult result;

    bool completed = m_session->scanFiles(libraryTracks, urls, result);

    if(completed && !result.playlistTracksScanned.empty()) {
        Q_EMIT progressChanged(
            makeProgress(static_cast<int>(m_session->progressCount()), {}, static_cast<int>(m_session->progressCount()),
                         ScanProgress::Phase::WritingDatabase, static_cast<int>(m_session->discoveredFiles())));
        completed = storeScannedTracks(result.playlistTracksScanned);
        if(completed) {
            Q_EMIT playlistLoaded(m_requestId, result.playlistTracksScanned);
        }
    }

    if(completed && !result.tracksScanned.empty()) {
        Q_EMIT progressChanged(
            makeProgress(static_cast<int>(m_session->progressCount()), {}, static_cast<int>(m_session->progressCount()),
                         ScanProgress::Phase::WritingDatabase, static_cast<int>(m_session->discoveredFiles())));
        if(storeScannedTracks(result.tracksScanned)) {
            Q_EMIT scannedTracks(m_requestId, result.tracksScanned);
        }
    }

    const int scannedFiles = static_cast<int>(m_session->filesScanned());

    finishSession();
    clearSession();

    setState(Idle);
    Q_EMIT scanFinished(m_requestId);

    qCInfo(LIB_SCANNER) << "Scan of" << scannedFiles << "files took" << timer.elapsedFormatted();
}

void LibraryScanner::scanPlaylist(const TrackList& libraryTracks, const QList<QUrl>& urls,
                                  const LibraryScanConfig& config, std::stop_token token, int requestId)
{
    clearSourceScan();
    m_requestId = requestId;
    if(!startWork(token)) {
        Q_EMIT scanFinished(requestId);
        return;
    }

    m_progressOnlyModified = false;
    startSession(config);

    auto timer = std::make_shared<Timer>();

    const auto finishPlaylistScan = [this, timer, requestId](bool completed, TrackList tracksScanned) {
        if(m_requestId != requestId || !m_session) {
            return;
        }
        if(!completed && !stopRequested() && m_session->error().isEmpty()) {
            m_session->fail(tr("Could not load the playlist."));
        }
        if(completed && !stopRequested() && !tracksScanned.empty()) {
            Q_EMIT progressChanged(makeProgress(
                static_cast<int>(m_session->progressCount()), {}, static_cast<int>(m_session->progressCount()),
                ScanProgress::Phase::WritingDatabase, static_cast<int>(m_session->discoveredFiles())));
            if(storeScannedTracks(tracksScanned)) {
                Q_EMIT playlistLoaded(m_requestId, tracksScanned);
            }
        }

        finishSession();
        clearSession();

        setState(Idle);
        Q_EMIT scanFinished(m_requestId);

        qCInfo(LIB_SCANNER) << "Scan of playlist took" << timer->elapsedFormatted();
    };

    const bool containsRemotePlaylist
        = std::ranges::any_of(urls, [](const QUrl& url) { return Track::isRemotePath(url.toString()); });
    if(!containsRemotePlaylist) {
        TrackList tracksScanned;
        const bool completed = m_session->scanPlaylist(libraryTracks, urls, tracksScanned);
        finishPlaylistScan(completed, std::move(tracksScanned));
        return;
    }

    m_session->scanPlaylistAsync(libraryTracks, urls, this, finishPlaylistScan, token);
}

ScanProgress LibraryScanner::makeProgress(const int current, const QString& file, const int total,
                                          const ScanProgress::Phase phase, const int discovered) const
{
    return {
        .type         = ScanRequest::Library,
        .info         = {},
        .id           = m_requestId,
        .total        = total,
        .current      = current,
        .discovered   = discovered,
        .onlyModified = m_progressOnlyModified,
        .phase        = phase,
        .file         = file,
    };
}

void LibraryScanner::changeLibraryStatus(const LibraryInfo::Status status)
{
    m_currentLibrary.status = status;
    Q_EMIT statusChanged(m_currentLibrary);
}

std::optional<LibraryExclusions> LibraryScanner::loadExclusions(int libraryId) const
{
    LibraryDatabase libraries;
    libraries.initialise(DbConnectionProvider{m_dbPool});
    return libraries.exclusions(libraryId);
}

void LibraryScanner::startSession(const LibraryScanConfig& config, const LibraryInfo& library)
{
    m_progressTimer.invalidate();
    m_currentLibrary = library;
    LibraryScanConfig scanConfig{config};
    scanConfig.readCancellationToken = stopToken();

    std::optional<LibraryExclusions> exclusions;
    if(library.id >= 0) {
        exclusions = loadExclusions(library.id);
        if(exclusions) {
            scanConfig.exclusions = std::move(*exclusions);
        }
    }
    m_session = std::make_unique<LibraryScanSession>(&m_trackDatabase, m_playlistLoader.get(), m_audioLoader.get(),
                                                     m_remoteIo, m_metadataStore, std::move(scanConfig), this);
    if(library.id >= 0 && !exclusions) {
        m_session->fail(tr("Could not load library exclusions."));
    }
}

void LibraryScanner::finishSession()
{
    if(m_session) {
        m_session->finish();
        if(const auto error = m_session->error(); !error.isEmpty()) {
            qCWarning(LIB_SCANNER) << "Scan failed:" << error;
            Q_EMIT scanFailed(m_requestId, error);
        }
    }
}

void LibraryScanner::clearSession()
{
    m_session.reset();
}

bool LibraryScanner::storeScannedTracks(TrackList& tracks)
{
    TrackList updates;
    if(auto result = m_trackDatabase.writeScanBatch(tracks, updates); !result) {
        m_session->fail(std::move(result.error()));
        return false;
    }
    return true;
}

void LibraryScanner::requestSourcePage()
{
    auto& state = *m_sourceScan;
    state.timeout.start(30'000, &state);
    state.watcher.setFuture(state.scan->nextPage(state.cancellation.token()));
}

void LibraryScanner::processSourceBatch()
{
    auto& state = *m_sourceScan;

    const auto readToken = state.cancellation.token();
    if(readToken.stop_requested()) {
        finishSourceScan();
        return;
    }

    state.statsChanges.publish(this, m_requestId);

    const auto& handle   = state.handle;
    const auto statsInfo = handle.source->statistics();
    const auto imported  = statsInfo.readable & statsInfo.synchronised;
    std::map<QString, SourceStats> newStats;
    LibraryScanWriter writer{&m_trackDatabase, [&](const ScanResult& result) {
                                 reportScanUpdate(result);
                                 for(const auto& track : result.addedTracks) {
                                     if(const auto it = newStats.find(track.filepath()); it != newStats.end()) {
                                         state.statsChanges.add(track, it->second);
                                     }
                                 }
                             }};

    const auto removeTrack = [this, &writer](Track& track) {
        if(track.libraryId() == m_currentLibrary.id) {
            track.setLibraryId(-1);
            track.setIsEnabled(false);
            writer.updateTrack(track);
        }
    };

    auto& page = state.page;
    while(state.offset < page.entries.size() && !writer.shouldFlush() && !readToken.stop_requested()) {
        const auto& entry = page.entries[state.offset++];
        if(entry.id.isEmpty()) {
            finishSourceScan(tr("The library source returned a track without an identity."));
            return;
        }
        if(!state.seen.insert(entry.id).second) {
            continue;
        }

        Track track{entry.track};
        track.setFilePath(librarySourceUrl(handle.info.connection.providerId, handle.info.uuid, entry.id)
                              .toString(QUrl::FullyEncoded));
        // A fully filtered page still advances
        ++state.processed;
        const auto it = state.existing.find(entry.id);
        if(!state.config.allowsLibraryExtension(track.extension())
           || state.config.exclusions.containsSourceTrack(track)) {
            if(it != state.existing.end()) {
                removeTrack(it->second);
            }
            continue;
        }
        track.setMetadataStore(m_metadataStore);
        track.setLibraryId(m_currentLibrary.id);
        track.setMetadataWasRead(true);
        track.setIsEnabled(true);
        track.generateHash();

        const SourceStats stats{.loved  = imported.testFlag(Track::Stat::Loved) ? entry.loved : std::nullopt,
                                .rating = imported.testFlag(Track::Stat::Rating) ? entry.rating : std::nullopt};

        if(it != state.existing.end()) {
            track.setId(it->second.id());
            track.setAddedTime(it->second.addedTime());
            state.statsChanges.add(it->second, stats);
            // Ratings and loved state go through the source write coordinator separately
            track.setRating(it->second.rating());
            mergeReloadedTrack(track, it->second, {});
            if(!m_progressOnlyModified || !track.sameDataAs(it->second)) {
                writer.updateTrack(track);
            }
        }
        else {
            if(stats.loved || stats.rating) {
                newStats.emplace(track.filepath(), stats);
            }
            track.setId(-1);
            writer.storeTrack(track);
        }
    }

    if(!page.entries.empty() && state.previousCount == state.processed && !readToken.stop_requested()) {
        finishSourceScan(tr("The library source repeated a catalogue page."));
        return;
    }

    if(page.finished && page.authoritative && state.offset == page.entries.size()) {
        while(!state.existing.empty() && !writer.shouldFlush() && !readToken.stop_requested()) {
            const auto node = state.existing.extract(state.existing.begin());
            if(!state.seen.contains(node.key())) {
                removeTrack(node.mapped());
            }
        }
    }

    if(readToken.stop_requested()) {
        finishSourceScan();
        return;
    }

    if(!writer.empty()) {
        state.awaitingCommit = true;
        if(const auto result = writer.flush(); !result) {
            finishSourceScan(result.error());
        }
        return;
    }

    state.statsChanges.publish(this, m_requestId);
    Q_EMIT progressChanged(
        makeProgress(state.processed, m_currentLibrary.name, 0, ScanProgress::Phase::Enumerating, state.processed));

    if(page.finished) {
        finishSourceScan();
    }
    else {
        requestSourcePage();
    }
}

void LibraryScanner::finishSourceScan(const QString& error)
{
    const int processed = m_sourceScan->processed;
    if(m_sourceScan->timedOut) {
        Q_EMIT scanFailed(m_requestId, tr("The library source timed out while loading a catalogue page."));
    }
    else if(!error.isEmpty() && !m_sourceScan->cancellation.token().stop_requested()) {
        Q_EMIT scanFailed(m_requestId, error);
    }

    clearSourceScan();

    Q_EMIT progressChanged(makeProgress(processed, {}, processed, ScanProgress::Phase::Finished, processed));
    if(state() == Paused) {
        changeLibraryStatus(LibraryInfo::Status::Pending);
    }
    else {
        changeLibraryStatus(LibraryInfo::Status::Idle);
        setState(Idle);
        Q_EMIT scanFinished(m_requestId);
    }
}
} // namespace Fooyin

#include "moc_libraryscanner.cpp"
