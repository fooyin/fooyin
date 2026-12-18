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

#include "unifiedmusiclibrary.h"

#include "internalcoresettings.h"
#include "library/librarymanager.h"
#include "libraryscancoordinator.h"
#include "libraryscanner.h"
#include "libraryscanutils.h"
#include "librarywritecoordinator.h"
#include "statisticsutils.h"
#include "trackdatabasemanager.h"

#include <core/coresettings.h>
#include <core/engine/input/ratingtagpolicy.h>
#include <core/library/libraryinfo.h>
#include <core/library/librarysourceregistry.h>
#include <core/library/tracksort.h>
#include <core/network/remoteioservice.h>
#include <core/trackmetadatastore.h>
#include <utils/async.h>
#include <utils/fileutils.h>
#include <utils/settings/settingsmanager.h>

#include <QCoro/QCoroFuture>
#include <QCoro/QCoroTask>

#include <QDateTime>
#include <QFuture>
#include <QLoggingCategory>
#include <QPointer>
#include <QPromise>

#include <cmath>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <unordered_map>
#include <unordered_set>

using namespace std::chrono_literals;
using namespace Qt::StringLiterals;

Q_LOGGING_CATEGORY(LIBRARY, "fy.library")

namespace Fooyin {
namespace {
enum class LibraryTrackUpdateType : uint8_t
{
    Availability = 0,
    Stats,
    FileProperties,
};

int updatedTrackCount(const TrackList& tracks)
{
    return static_cast<int>(
        std::ranges::count_if(tracks, [](const Track& track) { return track.isEnabled() && track.isInLibrary(); }));
}

int removedTrackCount(const TrackList& tracks)
{
    return static_cast<int>(
        std::ranges::count_if(tracks, [](const Track& track) { return !track.isEnabled() || !track.isInLibrary(); }));
}

std::optional<std::pair<int, QString>> monitoredTrackPath(const Track& track)
{
    if(track.libraryId() < 0 || track.hasCue()) {
        return {};
    }

    return std::pair{track.libraryId(), physicalTrackPath(track)};
}

void logScanSummary(int id, const ScanRequest::Type type, const ScanSummaryCounts& summary)
{
    if(type != ScanRequest::Library || id < 0) {
        return;
    }

    qCInfo(LIBRARY) << "Library scan finished:" << "id=" << id << "added=" << summary.added
                    << "updated=" << summary.updated << "removed=" << summary.removed;
}

Track mergeTrackUpdate(const Track& currentTrack, const Track& updatedTrack, LibraryTrackUpdateType updateType,
                       Track::Stats updatedStats)
{
    Track mergedTrack{currentTrack};

    switch(updateType) {
        case LibraryTrackUpdateType::FileProperties:
            mergedTrack.setModifiedTime(updatedTrack.modifiedTime());
            break;
        case LibraryTrackUpdateType::Availability:
            mergedTrack.setIsEnabled(updatedTrack.isEnabled());
            break;
        case LibraryTrackUpdateType::Stats:
            mergedTrack.setStatisticsKey(updatedTrack.statisticsKey());
            mergedTrack.setStatisticsRevision(updatedTrack.statisticsRevision());
            mergedTrack.setAddedTime(updatedTrack.addedTime());
            mergeTrackStats(mergedTrack, updatedTrack, Track::Stat::All);
            mergedTrack.setModifiedTime(updatedTrack.modifiedTime());
            if(updatedStats.testFlag(Track::Stat::Rating)) {
                const QString writeTag = ratingTagPolicy().effectiveWriteTag();
                for(const auto& tag : {u"RATING"_s, u"FMPS_RATING"_s, u"POPM"_s, writeTag}) {
                    if(!tag.isEmpty()) {
                        mergedTrack.setRawRatingTag(tag, updatedTrack.rawRatingTag(tag));
                        if(mergedTrack.hasExtraTag(tag)) {
                            mergedTrack.replaceExtraTag(tag, updatedTrack.extraTag(tag));
                        }
                    }
                }
            }
            break;
    }

    return mergedTrack;
}

struct TrackPathKey
{
    QString filepath;
    int subsong;

    bool operator==(const TrackPathKey& other) const = default;
};

struct TrackPathKeyHash
{
    size_t operator()(const TrackPathKey& key) const
    {
        return qHashMulti(0, key.filepath, key.subsong);
    }
};

TrackPathKey trackPathKey(const Track& track)
{
    return {.filepath = track.uniqueFilepath(), .subsong = track.subsong()};
}

class TrackLookup
{
public:
    enum Type
    {
        Id   = 1 << 0,
        Path = 1 << 1,
        All  = Id | Path
    };

    explicit TrackLookup(const TrackList& tracks, Type types = All)
    {
        if(types & Id) {
            m_byId.reserve(tracks.size());
        }
        if(types & Path) {
            m_byPath.reserve(tracks.size());
            m_byPathWithoutId.reserve(tracks.size());
        }

        for(size_t i{0}; i < tracks.size(); ++i) {
            add(tracks.at(i), i, types);
        }
    }

    void add(const Track& track, size_t index, Type types)
    {
        if(types & Id) {
            m_byId.emplace(track.id(), index);
        }

        if(types & Path) {
            if(track.id() < 0) {
                m_byPathWithoutId.emplace(trackPathKey(track), index);
            }
            m_byPath.emplace(trackPathKey(track), index);
        }
    }

    std::optional<size_t> findForAdd(const Track& track) const
    {
        if(track.id() >= 0) {
            if(const auto it = m_byId.find(track.id()); it != m_byId.cend()) {
                return it->second;
            }
            if(const auto it = m_byPathWithoutId.find(trackPathKey(track)); it != m_byPathWithoutId.cend()) {
                return it->second;
            }
            return {};
        }

        if(const auto it = m_byPath.find(trackPathKey(track)); it != m_byPath.cend()) {
            return it->second;
        }

        return {};
    }

    std::optional<size_t> findById(int id) const
    {
        const auto it = m_byId.find(id);
        return it != m_byId.cend() ? std::optional{it->second} : std::nullopt;
    }

    std::optional<size_t> findById(const Track& track) const
    {
        return findById(track.id());
    }

private:
    std::unordered_map<int, size_t> m_byId;
    std::unordered_map<TrackPathKey, size_t, TrackPathKeyHash> m_byPath;
    std::unordered_map<TrackPathKey, size_t, TrackPathKeyHash> m_byPathWithoutId;
};

} // namespace

class UnifiedMusicLibraryPrivate
{
public:
    using CommitOperation = std::function<QCoro::Task<>()>;

    UnifiedMusicLibraryPrivate(UnifiedMusicLibrary* self, LibraryManager* libraryManager, DbConnectionPoolPtr dbPool,
                               std::shared_ptr<PlaylistLoader> playlistLoader, std::shared_ptr<AudioLoader> audioLoader,
                               std::shared_ptr<RemoteIoService> remoteIo, SettingsManager* settings);
    ~UnifiedMusicLibraryPrivate();

    [[nodiscard]] QString librarySortScript() const;
    [[nodiscard]] QString externalSortScript() const;

    QCoro::Task<TrackList> sortTracks(QString sort, TrackList tracks);
    QFuture<TrackList> sortTracksFuture(const QString& sort, TrackList tracks);
    void attachMetadataStore(TrackList& tracks) const;
    void expandSharedStatistics(TrackList& tracks) const;
    void setTracks(TrackList tracks);
    QCoro::Task<> resortLibraryTracks(TrackList tracks);

    void enqueueCommit(CommitOperation operation);
    void processNextCommit();

    void handleTracksLoaded();
    void loadTracks(TrackList tracksToLoad);
    void changeSort(const QString& sort);
    void setupLibraryWatchers();

    void tryStartStatistics();
    QCoro::Task<> commitStatisticsUpdate(LibraryWriteCoordinator::StatisticsUpdate update,
                                         std::shared_ptr<QPromise<PlaybackStatisticsResult>> promise);
    QCoro::Task<> commitLoadTracks(TrackList tracksToLoad);
    QCoro::Task<> commitChangeSort(QString sort);
    QCoro::Task<> commitAddTracks(TrackList newTracks);
    [[nodiscard]] TrackList updatedLibraryTracks(const TrackList& updatedTracks) const;
    [[nodiscard]] TrackList updatedLibraryTracks(const TrackList& updatedTracks, const TrackLookup& lookup) const;
    void updateTracksMetadata(TrackList tracksToUpdate);
    void updateTracksAvailability(TrackList tracksToUpdate);
    void updateTracksStats(TrackList tracksToUpdate, Track::Stats stats);
    void updateTracks(TrackList tracksToUpdate);
    QCoro::Task<> commitUpdateTracksMetadata(TrackList tracksToUpdate);
    QCoro::Task<> commitUpdateTracksAvailability(TrackList tracksToUpdate);
    QCoro::Task<> commitUpdateTracksStats(TrackList tracksToUpdate, Track::Stats stats);
    QCoro::Task<> commitUpdateTracks(TrackList tracksToUpdate);
    QCoro::Task<> commitRemoveTracks(TrackList tracksToRemove);
    void removeTracks(const TrackList& tracksToRemove);

    void handleScanResult(int id, ScanRequest::Type type, const ScanResult& result);
    void handleScanFinished(int id, ScanRequest::Type type, bool cancelled);

    QCoro::Task<> commitApplyScanResult(int id, ScanResult result);
    QCoro::Task<> commitPublishScannedTracks(int id, TrackList tracks);
    QCoro::Task<> commitPublishPlaylistTracks(int id, TrackList tracks);
    void scannedTracks(int id, TrackList tracks);
    void playlistLoaded(int id, TrackList tracks);
    [[nodiscard]] TrackList mergeTrackUpdates(const TrackList& tracksToUpdate, LibraryTrackUpdateType updateType,
                                              Track::Stats updatedStats = Track::Stat::None) const;

    QCoro::Task<> commitRemoveLibrary(LibraryInfo library, std::set<int> tracksRemoved);
    void removeLibrary(const LibraryInfo& library, const std::set<int>& tracksRemoved);
    void libraryStatusChanged(const LibraryInfo& library) const;

    UnifiedMusicLibrary* m_self;

    QPointer<LibraryManager> m_libraryManager;
    SettingsManager* m_settings;
    std::shared_ptr<TrackMetadataStore> m_metadataStore;

    LibraryWriteCoordinator m_writes;
    LibraryScanCoordinator m_scans;
    QFuture<TrackList> m_sortFuture;

    TrackList m_tracks;
    std::unordered_map<int, size_t> m_trackIndices;
    bool m_statisticsMaintenance{false};
    std::function<void()> m_pendingStatistics;
    std::vector<std::pair<int, uint64_t>> m_deferredPlays;
    std::deque<CommitOperation> m_commitQueue;
    std::optional<QCoro::Task<>> m_activeCommitTask;
    std::unordered_map<int, ScanSummaryCounts> m_scanSummaries;
    std::unordered_set<int> m_failedScans;
};

UnifiedMusicLibraryPrivate::UnifiedMusicLibraryPrivate(UnifiedMusicLibrary* self, LibraryManager* libraryManager,
                                                       DbConnectionPoolPtr dbPool,
                                                       std::shared_ptr<PlaylistLoader> playlistLoader,
                                                       std::shared_ptr<AudioLoader> audioLoader,
                                                       std::shared_ptr<RemoteIoService> remoteIo,
                                                       SettingsManager* settings)
    : m_self{self}
    , m_libraryManager{libraryManager}
    , m_settings{settings}
    , m_metadataStore{std::make_shared<TrackMetadataStore>()}
    , m_writes{self, std::make_unique<TrackDatabaseManager>(dbPool, audioLoader, settings, m_metadataStore),
               libraryManager->sourceRegistry(), settings}
    , m_scans{self,
              std::make_unique<LibraryScanner>(std::move(dbPool), std::move(playlistLoader), m_metadataStore,
                                               std::move(audioLoader), std::move(remoteIo)),
              libraryManager->sourceRegistry(), settings}
{
    m_libraryManager->setSourceScanCanceller([this](int id) { return m_scans.cancelLibraryScans(id); });

    QObject::connect(&m_scans, &LibraryScanCoordinator::sourceStatsChanged, &m_writes,
                     &LibraryWriteCoordinator::applySourceStatsChanges);
    QObject::connect(&m_scans, &LibraryScanCoordinator::scanFinished, self, [this] { tryStartStatistics(); });
    QObject::connect(&m_writes, &LibraryWriteCoordinator::writesFinished, self, [this] { tryStartStatistics(); });
    QObject::connect(m_libraryManager, &LibraryManager::librariesChanged, m_self,
                     [this]() { changeSort(librarySortScript()); });

    m_settings->subscribe<Settings::Core::LibrarySortScript>(m_self, [this](const QString& sort) { changeSort(sort); });
    m_settings->subscribe<Settings::Core::Internal::MonitorLibraryDirectories>(m_self,
                                                                               [this]() { setupLibraryWatchers(); });
    m_settings->subscribe<Settings::Core::Internal::MonitorTrackFiles>(m_self, [this]() { setupLibraryWatchers(); });
}

UnifiedMusicLibraryPrivate::~UnifiedMusicLibraryPrivate()
{
    m_sortFuture.waitForFinished();
}

QString UnifiedMusicLibraryPrivate::librarySortScript() const
{
    return m_settings->value<Settings::Core::LibrarySortScript>();
}

QString UnifiedMusicLibraryPrivate::externalSortScript() const
{
    return m_settings->value<Settings::Core::ExternalSortScript>();
}

QCoro::Task<TrackList> UnifiedMusicLibraryPrivate::sortTracks(QString sort, TrackList tracks)
{
    const QPointer lifetime{m_self};

    TrackList sortedTracks = co_await sortTracksFuture(sort, std::move(tracks));

    if(lifetime) {
        m_sortFuture = {};
    }

    co_return sortedTracks;
}

QFuture<TrackList> UnifiedMusicLibraryPrivate::sortTracksFuture(const QString& sort, TrackList tracks)
{
    m_sortFuture
        = Utils::asyncExec([libraries = m_libraryManager->allLibraries(), sort, tracks = std::move(tracks)]() mutable {
              TrackSorter sorter{std::move(libraries)};
              return sorter.calcSortTracks(sort, std::move(tracks));
          });
    return m_sortFuture;
}

void UnifiedMusicLibraryPrivate::attachMetadataStore(TrackList& tracks) const
{
    for(auto& track : tracks) {
        track.setMetadataStore(m_metadataStore);
    }
}

void UnifiedMusicLibraryPrivate::expandSharedStatistics(TrackList& tracks) const
{
    std::map<QString, Track> groups;
    std::set<int> ids;
    for(const auto& track : tracks) {
        groups.insert_or_assign(track.statisticsKey(), track);
        ids.insert(track.id());
    }

    for(const auto& existing : m_tracks) {
        const auto group = groups.find(existing.statisticsKey());
        if(group == groups.end() || ids.contains(existing.id())) {
            continue;
        }

        Track shared{existing};
        shared.replaceStatistics(group->second, Track::Stat::All);
        shared.setAddedTime(group->second.addedTime());
        shared.setStatisticsRevision(group->second.statisticsRevision());

        if(!shared.sameDataAs(existing)) {
            tracks.push_back(std::move(shared));
        }
    }
}

void UnifiedMusicLibraryPrivate::setTracks(TrackList tracks)
{
    m_tracks = std::move(tracks);

    m_trackIndices.clear();
    m_trackIndices.reserve(m_tracks.size());
    for(size_t i{0}; i < m_tracks.size(); ++i) {
        m_trackIndices.emplace(m_tracks.at(i).id(), i);
    }
}

QCoro::Task<> UnifiedMusicLibraryPrivate::resortLibraryTracks(TrackList tracks)
{
    const QPointer lifetime{m_self};

    auto sortedTracks = co_await sortTracks(librarySortScript(), std::move(tracks));

    if(lifetime) {
        setTracks(std::move(sortedTracks));
    }
}

void UnifiedMusicLibraryPrivate::enqueueCommit(CommitOperation operation)
{
    m_commitQueue.push_back(std::move(operation));
    processNextCommit();
}

void UnifiedMusicLibraryPrivate::setupLibraryWatchers()
{
    const bool monitorDirs       = m_settings->value<Settings::Core::Internal::MonitorLibraryDirectories>();
    const bool monitorTrackFiles = monitorDirs && m_settings->value<Settings::Core::Internal::MonitorTrackFiles>();

    m_scans.setupWatchers(m_libraryManager->allLibraries(), monitorDirs, monitorTrackFiles);
}

void UnifiedMusicLibraryPrivate::processNextCommit()
{
    if(m_activeCommitTask || m_commitQueue.empty()) {
        return;
    }

    auto operation = std::move(m_commitQueue.front());
    m_commitQueue.pop_front();

    m_activeCommitTask = operation().then([this, lifetime = QPointer{m_self}]() {
        if(!lifetime) {
            return;
        }
        QMetaObject::invokeMethod(
            m_self,
            [this]() {
                m_activeCommitTask.reset();
                processNextCommit();
            },
            Qt::QueuedConnection);
    });
}

void UnifiedMusicLibraryPrivate::handleTracksLoaded()
{
    const bool autoRefresh = m_settings->value<Settings::Core::AutoRefresh>();

    if(autoRefresh) {
        m_self->refreshAll();
    }

    setupLibraryWatchers();

    if(m_settings->fileValue(Settings::Core::Internal::MarkUnavailableStartup, false).toBool() && !m_tracks.empty()) {
        if(autoRefresh) {
            // The library scan will take care of any library-backed tracks
            TrackList unmanagedTracks;
            unmanagedTracks.reserve(m_tracks.size());

            for(const auto& track : m_tracks) {
                if(!track.isInLibrary()) {
                    unmanagedTracks.push_back(track);
                }
            }

            if(!unmanagedTracks.empty()) {
                m_writes.checkTrackAvailability(unmanagedTracks);
            }
        }
        else {
            m_writes.checkTrackAvailability(m_tracks);
        }
    }
}

void UnifiedMusicLibraryPrivate::loadTracks(TrackList tracksToLoad)
{
    enqueueCommit(
        [this, tracksToLoad = std::move(tracksToLoad)]() mutable { return commitLoadTracks(std::move(tracksToLoad)); });
}

void UnifiedMusicLibraryPrivate::changeSort(const QString& sort)
{
    enqueueCommit([this, sort]() mutable { return commitChangeSort(sort); });
}

void UnifiedMusicLibraryPrivate::tryStartStatistics()
{
    if(m_pendingStatistics && m_scans.isIdle() && m_writes.isIdle()) {
        m_scans.setSuspended(true);
        std::exchange(m_pendingStatistics, {})();
    }
}

QCoro::Task<>
UnifiedMusicLibraryPrivate::commitStatisticsUpdate(LibraryWriteCoordinator::StatisticsUpdate update,
                                                   std::shared_ptr<QPromise<PlaybackStatisticsResult>> promise)
{
    const QPointer lifetime{m_self};

    StatisticsProgress progress{promise.get()};
    progress.start(UnifiedMusicLibrary::tr("Finalising…"));

    if(update.result.error.isEmpty() && !update.tracks.empty()) {
        co_await commitUpdateTracksStats(update.tracks, Track::Stat::All);
    }

    if(!lifetime) {
        co_return;
    }

    m_writes.finishStatisticsOperation(update);
    m_scans.setSuspended(false);
    m_statisticsMaintenance = false;
    const auto plays        = std::move(m_deferredPlays);
    m_deferredPlays.clear();

    struct DeferredHistory
    {
        int count{0};
        uint64_t first{0};
        uint64_t last{0};
    };
    std::map<QString, DeferredHistory> counts;

    for(const auto& [id, time] : plays) {
        const auto current = m_self->trackForId(id);
        if(current.isValid()) {
            auto& [count, first, last] = counts[current.statisticsKey()];
            ++count;
            first = first == 0 ? time : std::min(first, time);
            last  = std::max(last, time);
        }
    }

    TrackList playedTracks;
    for(const auto& track : m_tracks) {
        const auto count = counts.find(track.statisticsKey());
        if(count != counts.end()) {
            Track played{track};
            played.setPlayCount(track.playCount() + count->second.count);
            played.setFirstPlayed(count->second.first);
            played.setLastPlayed(count->second.last);
            playedTracks.push_back(played);
        }
    }

    if(!playedTracks.empty()) {
        m_writes.saveUpdatedTrackStats(playedTracks, Track::Stat::Playcount);
    }

    promise->addResult(update.result);
    promise->finish();
}

QCoro::Task<> UnifiedMusicLibraryPrivate::commitLoadTracks(TrackList tracksToLoad)
{
    const QPointer lifetime{m_self};

    if(tracksToLoad.empty()) {
        setTracks({});
        Q_EMIT m_self->tracksLoaded({});
        co_return;
    }

    attachMetadataStore(tracksToLoad);
    auto tracks = co_await sortTracks(librarySortScript(), std::move(tracksToLoad));

    if(!lifetime) {
        co_return;
    }

    setTracks(std::move(tracks));
    Q_EMIT m_self->tracksLoaded(m_tracks);
}

QCoro::Task<> UnifiedMusicLibraryPrivate::commitChangeSort(QString sort)
{
    const QPointer lifetime{m_self};

    auto tracks = co_await sortTracks(std::move(sort), m_tracks);

    if(!lifetime) {
        co_return;
    }

    setTracks(std::move(tracks));
    Q_EMIT m_self->tracksSorted(m_tracks);
}

QCoro::Task<> UnifiedMusicLibraryPrivate::commitAddTracks(TrackList newTracks)
{
    const QPointer lifetime{m_self};

    expandSharedStatistics(newTracks);
    attachMetadataStore(newTracks);

    const TrackList sortedTracks = co_await sortTracks(librarySortScript(), std::move(newTracks));

    if(!lifetime) {
        co_return;
    }

    TrackLookup lookup{m_tracks};
    TrackList tracks{m_tracks};

    TrackList addedTracks;
    addedTracks.reserve(sortedTracks.size());
    TrackList updatedTracks;
    updatedTracks.reserve(sortedTracks.size());

    for(const Track& track : sortedTracks) {
        if(const auto index = lookup.findForAdd(track)) {
            tracks.at(*index) = track;
            tracks.at(*index).clearWasModified();
            updatedTracks.emplace_back(track);
        }
        else {
            addedTracks.push_back(track);
            lookup.add(track, tracks.size(), TrackLookup::Type::All);
            tracks.push_back(track);
        }
    }

    co_await resortLibraryTracks(std::move(tracks));

    if(!lifetime) {
        co_return;
    }

    if(!updatedTracks.empty()) {
        Q_EMIT m_self->tracksMetadataChanged(updatedTracks);
    }
    if(!addedTracks.empty()) {
        Q_EMIT m_self->tracksAdded(addedTracks);
    }

    setupLibraryWatchers();
}

TrackList UnifiedMusicLibraryPrivate::updatedLibraryTracks(const TrackList& updatedTracks) const
{
    const TrackLookup lookup{m_tracks, TrackLookup::Id};
    return updatedLibraryTracks(updatedTracks, lookup);
}

TrackList UnifiedMusicLibraryPrivate::updatedLibraryTracks(const TrackList& updatedTracks,
                                                           const TrackLookup& lookup) const
{
    TrackList tracks{m_tracks};
    for(const auto& track : updatedTracks) {
        if(const auto index = lookup.findById(track)) {
            tracks.at(*index) = track;
            tracks.at(*index).clearWasModified();
        }
    }
    return tracks;
}

void UnifiedMusicLibraryPrivate::updateTracksMetadata(TrackList tracksToUpdate)
{
    enqueueCommit([this, tracksToUpdate = std::move(tracksToUpdate)]() mutable {
        return commitUpdateTracksMetadata(std::move(tracksToUpdate));
    });
}

void UnifiedMusicLibraryPrivate::updateTracksAvailability(TrackList tracksToUpdate)
{
    enqueueCommit([this, tracksToUpdate = std::move(tracksToUpdate)]() mutable {
        return commitUpdateTracksAvailability(std::move(tracksToUpdate));
    });
}

void UnifiedMusicLibraryPrivate::updateTracksStats(TrackList tracksToUpdate, Track::Stats stats)
{
    enqueueCommit([this, tracksToUpdate = std::move(tracksToUpdate), stats]() mutable {
        return commitUpdateTracksStats(std::move(tracksToUpdate), stats);
    });
}

void UnifiedMusicLibraryPrivate::updateTracks(TrackList tracksToUpdate)
{
    enqueueCommit([this, tracksToUpdate = std::move(tracksToUpdate)]() mutable {
        return commitUpdateTracks(std::move(tracksToUpdate));
    });
}

QCoro::Task<> UnifiedMusicLibraryPrivate::commitUpdateTracksMetadata(TrackList tracksToUpdate)
{
    const QPointer lifetime{m_self};

    if(tracksToUpdate.empty()) {
        Q_EMIT m_self->tracksMetadataChanged({});
        co_return;
    }

    expandSharedStatistics(tracksToUpdate);
    attachMetadataStore(tracksToUpdate);

    const TrackList sortedTracks = co_await sortTracks(librarySortScript(), std::move(tracksToUpdate));

    if(!lifetime) {
        co_return;
    }

    bool monitoredPathsChanged{false};
    const TrackLookup lookup{m_tracks, TrackLookup::Id};
    for(const Track& track : sortedTracks) {
        if(const auto index = lookup.findById(track);
           index && monitoredTrackPath(m_tracks.at(*index)) != monitoredTrackPath(track)) {
            monitoredPathsChanged = true;
            break;
        }
    }

    auto updatedTracks = updatedLibraryTracks(sortedTracks, lookup);
    co_await resortLibraryTracks(std::move(updatedTracks));
    if(!lifetime) {
        co_return;
    }

    Q_EMIT m_self->tracksMetadataChanged(sortedTracks);

    if(monitoredPathsChanged) {
        setupLibraryWatchers();
    }
}

TrackList UnifiedMusicLibraryPrivate::mergeTrackUpdates(const TrackList& tracksToUpdate,
                                                        LibraryTrackUpdateType updateType,
                                                        Track::Stats updatedStats) const
{
    TrackList mergedTracks;
    mergedTracks.reserve(tracksToUpdate.size());

    const TrackLookup lookup{m_tracks};

    for(const auto& track : tracksToUpdate) {
        if(const auto index = lookup.findById(track)) {
            mergedTracks.emplace_back(mergeTrackUpdate(m_tracks.at(*index), track, updateType, updatedStats));
        }
        else {
            mergedTracks.emplace_back(track);
        }
    }

    return mergedTracks;
}

QCoro::Task<> UnifiedMusicLibraryPrivate::commitUpdateTracksAvailability(TrackList tracksToUpdate)
{
    const QPointer lifetime{m_self};

    attachMetadataStore(tracksToUpdate);
    TrackList mergedTracks = mergeTrackUpdates(tracksToUpdate, LibraryTrackUpdateType::Availability);

    const TrackList sortedTracks = co_await sortTracks(librarySortScript(), std::move(mergedTracks));

    if(!lifetime) {
        co_return;
    }

    co_await resortLibraryTracks(updatedLibraryTracks(sortedTracks));

    if(!lifetime) {
        co_return;
    }

    Q_EMIT m_self->tracksUpdated(sortedTracks);
}

QCoro::Task<> UnifiedMusicLibraryPrivate::commitUpdateTracksStats(TrackList tracksToUpdate, Track::Stats stats)
{
    const QPointer lifetime{m_self};

    attachMetadataStore(tracksToUpdate);
    TrackList mergedTracks = mergeTrackUpdates(tracksToUpdate, LibraryTrackUpdateType::Stats, stats);

    const TrackList sortedTracks = co_await sortTracks(librarySortScript(), std::move(mergedTracks));

    if(!lifetime) {
        co_return;
    }

    TrackList ratingsChanged;
    TrackList playcountsChanged;
    TrackList lovedChanged;

    const TrackLookup lookup{m_tracks};

    for(const Track& track : sortedTracks) {
        const auto index          = lookup.findById(track);
        const Track* currentTrack = index ? &m_tracks.at(*index) : nullptr;

        if(stats.testFlag(Track::Stat::Rating) && (!currentTrack || currentTrack->rating() != track.rating())) {
            ratingsChanged.push_back(track);
        }
        if(stats.testFlag(Track::Stat::Playcount)
           && (!currentTrack || currentTrack->playCount() != track.playCount()
               || currentTrack->firstPlayed() != track.firstPlayed()
               || currentTrack->lastPlayed() != track.lastPlayed())) {
            playcountsChanged.push_back(track);
        }
        if(stats.testFlag(Track::Stat::Loved) && (!currentTrack || currentTrack->isLoved() != track.isLoved())) {
            lovedChanged.push_back(track);
        }
    }

    auto updatedTracks = updatedLibraryTracks(sortedTracks);
    co_await resortLibraryTracks(std::move(updatedTracks));

    if(!lifetime) {
        co_return;
    }

    Q_EMIT m_self->tracksUpdated(sortedTracks);
    if(!ratingsChanged.empty()) {
        Q_EMIT m_self->tracksStatsChanged(ratingsChanged, Track::Stat::Rating);
    }
    if(!playcountsChanged.empty()) {
        Q_EMIT m_self->tracksStatsChanged(playcountsChanged, Track::Stat::Playcount);
    }
    if(!lovedChanged.empty()) {
        Q_EMIT m_self->tracksStatsChanged(lovedChanged, Track::Stat::Loved);
    }
}

QCoro::Task<> UnifiedMusicLibraryPrivate::commitUpdateTracks(TrackList tracksToUpdate)
{
    const QPointer lifetime{m_self};

    attachMetadataStore(tracksToUpdate);

    const TrackList sortedTracks = co_await sortTracks(librarySortScript(), std::move(tracksToUpdate));

    if(!lifetime) {
        co_return;
    }

    co_await resortLibraryTracks(updatedLibraryTracks(sortedTracks));

    if(!lifetime) {
        co_return;
    }

    Q_EMIT m_self->tracksUpdated(sortedTracks);
    setupLibraryWatchers();
}

QCoro::Task<> UnifiedMusicLibraryPrivate::commitRemoveTracks(TrackList tracksToRemove)
{
    const std::unordered_set<Track, Track::TrackHash> toRemove(tracksToRemove.begin(), tracksToRemove.end());

    TrackList remainingTracks;
    remainingTracks.reserve(m_tracks.size());

    for(const auto& track : m_tracks) {
        if(!toRemove.contains(track)) {
            remainingTracks.push_back(track);
        }
    }

    setTracks(std::move(remainingTracks));

    Q_EMIT m_self->tracksDeleted(tracksToRemove);
    setupLibraryWatchers();
    co_return;
}

void UnifiedMusicLibraryPrivate::removeTracks(const TrackList& tracksToRemove)
{
    enqueueCommit([this, tracksToRemove]() { return commitRemoveTracks(tracksToRemove); });
}

void UnifiedMusicLibraryPrivate::handleScanResult(int id, const ScanRequest::Type type, const ScanResult& result)
{
    if(id < 0 || (type != ScanRequest::Library && type != ScanRequest::Tracks && type != ScanRequest::Files)) {
        return;
    }

    auto& summary = m_scanSummaries[id];
    summary.added += static_cast<int>(result.addedTracks.size());
    summary.updated += updatedTrackCount(result.updatedTracks);
    summary.removed += removedTrackCount(result.updatedTracks);

    enqueueCommit([this, id, result]() mutable { return commitApplyScanResult(id, std::move(result)); });
}

QCoro::Task<> UnifiedMusicLibraryPrivate::commitApplyScanResult(int id, ScanResult result)
{
    const QPointer lifetime{m_self};

    if(!result.replacedTracks.empty()) {
        std::set<int> replacedIds;
        TrackList originals;
        TrackList replacements;
        for(const auto& [original, replacement] : result.replacedTracks) {
            replacedIds.emplace(original.id());
            originals.push_back(original);
            replacements.push_back(replacement);
        }

        TrackList tracks{m_tracks};
        std::erase_if(tracks, [&replacedIds](const Track& track) { return replacedIds.contains(track.id()); });
        setTracks(std::move(tracks));

        Q_EMIT m_self->tracksReplaced(originals, replacements);
        if(!lifetime) {
            co_return;
        }
        Q_EMIT m_self->tracksDeleted(originals);
        if(!lifetime) {
            co_return;
        }
    }

    if(!result.addedTracks.empty()) {
        co_await commitAddTracks(std::move(result.addedTracks));
        if(!lifetime) {
            co_return;
        }
    }
    if(!result.updatedTracks.empty()) {
        co_await commitUpdateTracksMetadata(std::move(result.updatedTracks));
        if(!lifetime) {
            co_return;
        }
    }

    Q_EMIT m_self->scanApplyCompleted(id);
    if(lifetime) {
        m_scans.acknowledgeBatch(id);
    }
}

QCoro::Task<> UnifiedMusicLibraryPrivate::commitPublishScannedTracks(int id, TrackList tracks)
{
    const QPointer lifetime{m_self};

    TrackList scannedTracks{tracks};

    co_await commitAddTracks(std::move(tracks));

    if(!lifetime) {
        co_return;
    }

    const TrackList sortedScannedTracks = co_await sortTracks(externalSortScript(), std::move(scannedTracks));

    if(!lifetime) {
        co_return;
    }

    Q_EMIT m_self->tracksScanned(id, sortedScannedTracks);
    m_scans.acknowledgeBatch(id);
}

QCoro::Task<> UnifiedMusicLibraryPrivate::commitPublishPlaylistTracks(int id, TrackList tracks)
{
    const QPointer lifetime{m_self};

    const TrackList playlistTracks{tracks};

    co_await commitAddTracks(std::move(tracks));

    if(!lifetime) {
        co_return;
    }

    Q_EMIT m_self->tracksScanned(id, playlistTracks);
    m_scans.acknowledgeBatch(id);
}

void UnifiedMusicLibraryPrivate::handleScanFinished(int id, const ScanRequest::Type type, const bool cancelled)
{
    const auto summary = m_scanSummaries.contains(id) ? m_scanSummaries.at(id) : ScanSummaryCounts{};
    m_scanSummaries.erase(id);
    const bool failed = m_failedScans.erase(id) > 0;

    if(!cancelled && !failed) {
        logScanSummary(id, type, summary);
        Q_EMIT m_self->scanSummary(id, type, summary);
    }
    Q_EMIT m_self->scanFinished(id, type, cancelled);
}

void UnifiedMusicLibraryPrivate::scannedTracks(int id, TrackList tracks)
{
    enqueueCommit(
        [this, id, tracks = std::move(tracks)]() mutable { return commitPublishScannedTracks(id, std::move(tracks)); });
}

void UnifiedMusicLibraryPrivate::playlistLoaded(int id, TrackList tracks)
{
    enqueueCommit([this, id, tracks = std::move(tracks)]() mutable {
        return commitPublishPlaylistTracks(id, std::move(tracks));
    });
}

QCoro::Task<> UnifiedMusicLibraryPrivate::commitRemoveLibrary(LibraryInfo library, std::set<int> tracksRemoved)
{
    if(library.id < 0) {
        co_return;
    }

    TrackList removedTracks;
    TrackList updatedTracks;
    TrackList remainingTracks;

    remainingTracks.reserve(m_tracks.size());
    removedTracks.reserve(tracksRemoved.size());

    for(auto& track : m_tracks) {
        const bool isInRemovedLibrary = track.libraryId() == library.id;

        if(isInRemovedLibrary && tracksRemoved.contains(track.id())) {
            removedTracks.push_back(track);
            continue;
        }

        if(isInRemovedLibrary) {
            track.setLibraryId(-1);
            updatedTracks.push_back(track);
        }

        remainingTracks.push_back(track);
    }

    setTracks(std::move(remainingTracks));

    if(!removedTracks.empty()) {
        Q_EMIT m_self->tracksDeleted(removedTracks);
    }
    if(!updatedTracks.empty()) {
        Q_EMIT m_self->tracksMetadataChanged(updatedTracks);
    }

    setupLibraryWatchers();
    co_return;
}

void UnifiedMusicLibraryPrivate::removeLibrary(const LibraryInfo& library, const std::set<int>& tracksRemoved)
{
    enqueueCommit([this, library, tracksRemoved]() mutable {
        return commitRemoveLibrary(std::move(library), std::move(tracksRemoved));
    });
}

void UnifiedMusicLibraryPrivate::libraryStatusChanged(const LibraryInfo& library) const
{
    m_libraryManager->updateLibraryStatus(library);
}

UnifiedMusicLibrary::UnifiedMusicLibrary(LibraryManager* libraryManager, DbConnectionPoolPtr dbPool,
                                         std::shared_ptr<PlaylistLoader> playlistLoader,
                                         std::shared_ptr<AudioLoader> audioLoader,
                                         std::shared_ptr<RemoteIoService> remoteIo, SettingsManager* settings,
                                         QObject* parent)
    : MusicLibrary{libraryManager->sourceRegistry(), parent}
    , p{std::make_unique<UnifiedMusicLibraryPrivate>(this, libraryManager, std::move(dbPool), std::move(playlistLoader),
                                                     std::move(audioLoader), std::move(remoteIo), settings)}
{
    QObject::connect(p->m_libraryManager, &LibraryManager::librarySourceChanged, this, &MusicLibrary::rescan);
    QObject::connect(p->m_libraryManager, &LibraryManager::libraryAdded, this, &MusicLibrary::rescan);
    QObject::connect(p->m_libraryManager, &LibraryManager::libraryExclusionsChanged, this, &MusicLibrary::refresh);
    QObject::connect(p->m_libraryManager, &LibraryManager::libraryAboutToBeRemoved, this,
                     [this](const LibraryInfo& library) {
                         if(!p->m_libraryManager->sourceInfo(library.id)) {
                             p->m_scans.cancelLibraryScans(library.id);
                         }
                     });
    QObject::connect(p->m_libraryManager, &LibraryManager::libraryRemoved, this,
                     [this](const LibraryInfo& library, const std::set<int>& tracksRemoved) {
                         p->removeLibrary(library, tracksRemoved);
                     });

    QObject::connect(&p->m_scans, &LibraryScanCoordinator::progressChanged, this, &UnifiedMusicLibrary::scanProgress);
    QObject::connect(&p->m_scans, &LibraryScanCoordinator::scanFailed, this,
                     [this](int id, ScanRequest::Type type, const QString& error) {
                         p->m_failedScans.emplace(id);
                         Q_EMIT scanFailed(id, type, error);
                     });
    QObject::connect(
        &p->m_scans, &LibraryScanCoordinator::scanFinished, this,
        [this](int id, const ScanRequest::Type type, bool cancelled) { p->handleScanFinished(id, type, cancelled); });

    QObject::connect(&p->m_scans, &LibraryScanCoordinator::statusChanged, this,
                     [this](const LibraryInfo& library) { p->libraryStatusChanged(library); });
    QObject::connect(&p->m_scans, &LibraryScanCoordinator::scanUpdate, this,
                     [this](int id, const ScanRequest::Type type, const ScanResult& result) {
                         p->handleScanResult(id, type, result);
                     });
    QObject::connect(&p->m_scans, &LibraryScanCoordinator::scannedTracks, this,
                     [this](int id, TrackList tracks) { p->scannedTracks(id, std::move(tracks)); });
    QObject::connect(&p->m_scans, &LibraryScanCoordinator::playlistLoaded, this,
                     [this](int id, TrackList tracks) { p->playlistLoaded(id, std::move(tracks)); });
    QObject::connect(&p->m_writes, &LibraryWriteCoordinator::tracksUpdated, this,
                     [this](const TrackList& tracks) { p->updateTracksMetadata(tracks); });
    QObject::connect(&p->m_writes, &LibraryWriteCoordinator::tracksFilePropertiesUpdated, this,
                     [this](const TrackList& tracks) {
                         p->enqueueCommit([this, tracks]() {
                             return p->commitUpdateTracksMetadata(
                                 p->mergeTrackUpdates(tracks, LibraryTrackUpdateType::FileProperties));
                         });
                     });
    QObject::connect(&p->m_writes, &LibraryWriteCoordinator::tracksAvailabilityUpdated, this,
                     [this](const TrackList& tracks) { p->updateTracksAvailability(tracks); });
    QObject::connect(&p->m_writes, &LibraryWriteCoordinator::tracksStatsUpdated, this,
                     [this](const TrackList& tracks, Track::Stats stats) { p->updateTracksStats(tracks, stats); });
    QObject::connect(&p->m_writes, &LibraryWriteCoordinator::tracksRemoved, this,
                     [this](const TrackList& tracks) { p->removeTracks(tracks); });
    QObject::connect(&p->m_writes, &LibraryWriteCoordinator::gotTracks, this,
                     [this](TrackList tracks) { p->loadTracks(std::move(tracks)); });

    QObject::connect(this, &MusicLibrary::tracksLoaded, this, [this]() { p->handleTracksLoaded(); });
}

UnifiedMusicLibrary::~UnifiedMusicLibrary()
{
    if(p->m_libraryManager) {
        p->m_libraryManager->setSourceScanCanceller({});
    }
}

void UnifiedMusicLibrary::shutdownSources()
{
    p->m_scans.shutdownSources();
}

bool UnifiedMusicLibrary::hasLibrary() const
{
    return p->m_libraryManager->hasLibrary();
}

std::optional<LibraryInfo> UnifiedMusicLibrary::libraryInfo(int id) const
{
    return p->m_libraryManager->libraryInfo(id);
}

std::optional<LibraryInfo> UnifiedMusicLibrary::libraryForPath(const QString& path) const
{
    const LibraryInfoMap& libraries = p->m_libraryManager->allLibraries();
    for(const auto& library : libraries | std::views::values) {
        const QUrl root{library.path};
        if(isLibrarySourceUrl(root)) {
            const QUrl url{path};
            if(isLibrarySourceUrl(url) && url.scheme() == root.scheme() && url.host() == root.host()) {
                return library;
            }
            continue;
        }
        if(Utils::File::isSamePath(path, library.path) || Utils::File::isSubdir(path, library.path)) {
            return library;
        }
    }
    return {};
}

void UnifiedMusicLibrary::loadAllTracks()
{
    p->m_writes.getAllTracks();
}

bool UnifiedMusicLibrary::isEmpty() const
{
    return p->m_tracks.empty();
}

void UnifiedMusicLibrary::refreshAll()
{
    const LibraryInfoMap& libraries = p->m_libraryManager->allLibraries();
    for(const auto& library : libraries | std::views::values) {
        if(!p->m_scans.hasPendingLibraryScan(library.id)) {
            refresh(library);
        }
    }
}

void UnifiedMusicLibrary::rescanAll()
{
    const LibraryInfoMap& libraries = p->m_libraryManager->allLibraries();
    for(const auto& library : libraries | std::views::values) {
        rescan(library);
    }
}

ScanRequest UnifiedMusicLibrary::refresh(const LibraryInfo& library)
{
    return p->m_scans.refreshLibrary(library);
}

ScanRequest UnifiedMusicLibrary::refreshDirectory(const LibraryInfo& library, const QString& directory)
{
    return p->m_scans.refreshDirectory(library, directory);
}

ScanRequest UnifiedMusicLibrary::rescan(const LibraryInfo& library)
{
    return p->m_scans.scanLibrary(library);
}

void UnifiedMusicLibrary::cancelScan(int id)
{
    p->m_scans.cancelScan(id);
}

ScanRequest UnifiedMusicLibrary::scanTracks(const TrackList& tracks)
{
    return p->m_scans.scanTracks(tracks, false);
}

ScanRequest UnifiedMusicLibrary::scanModifiedTracks(const TrackList& tracks)
{
    return p->m_scans.scanTracks(tracks, true);
}

ScanRequest UnifiedMusicLibrary::scanFiles(const QList<QUrl>& files)
{
    return p->m_scans.scanFiles(files);
}

ScanRequest UnifiedMusicLibrary::loadPlaylist(const QList<QUrl>& files)
{
    return p->m_scans.loadPlaylist(files);
}

TrackList UnifiedMusicLibrary::tracks() const
{
    return p->m_tracks;
}

TrackList UnifiedMusicLibrary::libraryTracks() const
{
    TrackList tracks;
    tracks.reserve(p->m_tracks.size());

    for(const Track& track : p->m_tracks) {
        if(track.isInLibrary()) {
            tracks.emplace_back(track);
        }
    }

    return tracks;
}

Track UnifiedMusicLibrary::trackForId(int id) const
{
    if(const auto it = p->m_trackIndices.find(id); it != p->m_trackIndices.cend()) {
        return p->m_tracks.at(it->second);
    }
    return {};
}

TrackList UnifiedMusicLibrary::tracksForIds(const TrackIds& ids) const
{
    TrackList tracks;
    tracks.reserve(ids.size());

    for(const int id : ids) {
        if(const auto it = p->m_trackIndices.find(id); it != p->m_trackIndices.cend()) {
            tracks.push_back(p->m_tracks.at(it->second));
        }
    }

    return tracks;
}

std::shared_ptr<TrackMetadataStore> UnifiedMusicLibrary::metadataStore() const
{
    return p->m_metadataStore;
}

void UnifiedMusicLibrary::updateTrack(const Track& track)
{
    updateTracks({track});
}

void UnifiedMusicLibrary::updateTracks(const TrackList& tracks)
{
    p->updateTracks(tracks);
}

void UnifiedMusicLibrary::updateTrackMetadata(const TrackList& tracks)
{
    p->m_writes.saveUpdatedTracks(tracks);
}

WriteRequest UnifiedMusicLibrary::writeTrackMetadata(const TrackList& tracks)
{
    return p->m_writes.writeUpdatedTracks(tracks);
}

WriteRequest UnifiedMusicLibrary::writeTrackCovers(const TrackCoverData& tracks)
{
    return p->m_writes.writeTrackCovers(tracks);
}

PendingTrackCoverProvider* UnifiedMusicLibrary::pendingTrackCoverProvider() const
{
    return p->m_writes.pendingTrackCoverProvider();
}

void UnifiedMusicLibrary::updateTrackStats(const TrackList& tracks, Track::Stats stats)
{
    if(!(stats & (Track::Stat::Loved | Track::Stat::Rating))) {
        p->m_writes.saveUpdatedTrackStats(tracks, stats);
        return;
    }

    const auto registry = p->m_libraryManager->sourceRegistry();

    TrackList updates;
    updates.reserve(tracks.size());
    for(auto track : tracks) {
        if(const auto item = registry->item(track)) {
            if(stats.testFlag(Track::Stat::Loved) && item->source->syncLoved()) {
                item->source->setLoved(item->id, track.isLoved());
            }
            if(stats.testFlag(Track::Stat::Rating) && item->source->syncRatings()) {
                const auto [steps, writable] = item->source->ratingCapabilities();
                if(steps > 0 && !writable) {
                    if(const auto other = stats & ~Track::Stats{Track::Stat::Rating}) {
                        p->m_writes.saveUpdatedTrackStats({track}, other);
                    }
                    continue;
                }
                if(steps > 0) {
                    if(track.rating() > 0) {
                        const auto ratingSteps = static_cast<float>(steps);
                        track.setRating(std::max(1.0F, std::round(track.rating() * ratingSteps)) / ratingSteps);
                    }
                    item->source->setRating(item->id, track.rating());
                }
            }
        }
        updates.push_back(std::move(track));
    }
    if(!updates.empty()) {
        p->m_writes.saveUpdatedTrackStats(updates, stats);
    }
}

void UnifiedMusicLibrary::updateTrackStats(const Track& track, Track::Stats stats)
{
    updateTrackStats(TrackList{track}, stats);
}

void UnifiedMusicLibrary::trackWasPlayed(const Track& track)
{
    if(p->m_statisticsMaintenance) {
        p->m_deferredPlays.emplace_back(track.id(), QDateTime::currentMSecsSinceEpoch());
        return;
    }

    const Track current = trackForId(track.id());
    const Track& played = current.isValid() ? current : track;
    const QString hash  = played.statisticsKey();
    const auto currTime = QDateTime::currentMSecsSinceEpoch();
    const int playCount = played.playCount() + 1;

    qCDebug(LIBRARY) << "Track played event received:" << "id=" << track.id() << "path=" << track.uniqueFilepath()
                     << "hash=" << hash << "currentPlayCount=" << track.playCount() << "nextPlayCount=" << playCount;

    TrackList tracksToUpdate;
    for(const auto& libraryTrack : p->m_tracks) {
        if(libraryTrack.statisticsKey() == hash) {
            Track sameHashTrack{libraryTrack};
            sameHashTrack.setFirstPlayed(currTime);
            sameHashTrack.setLastPlayed(currTime);
            sameHashTrack.setPlayCount(playCount);

            qCDebug(LIBRARY) << "Queueing playcount update:" << "id=" << sameHashTrack.id()
                             << "path=" << sameHashTrack.uniqueFilepath()
                             << "libraryPlayCount=" << libraryTrack.playCount()
                             << "queuedPlayCount=" << sameHashTrack.playCount();

            tracksToUpdate.emplace_back(sameHashTrack);
        }
    }

    p->m_writes.saveUpdatedTrackStats(tracksToUpdate, Track::Stat::Playcount);
}

void UnifiedMusicLibrary::setActivePlaybackTrack(const Track& track)
{
    p->m_writes.setActivePlaybackTrack(track);
}

void UnifiedMusicLibrary::flushPendingWrites()
{
    p->m_writes.flushPendingWrites();
}

void UnifiedMusicLibrary::finishDatabaseWork()
{
    p->m_writes.finishDatabaseWork();
}

WriteRequest UnifiedMusicLibrary::removeUnavailbleTracks()
{
    return p->m_writes.removeUnavailableTracks(p->m_tracks);
}

WriteRequest UnifiedMusicLibrary::deleteTracks(const TrackList& tracks)
{
    return p->m_writes.deleteTracks(tracks);
}

QFuture<PlaybackStatisticsResult>
UnifiedMusicLibrary::handlePlaybackStatistics(const PlaybackStatisticsRequest& request)
{
    auto promise = std::make_shared<QPromise<PlaybackStatisticsResult>>();
    promise->start();

    const auto future = promise->future();
    if(p->m_statisticsMaintenance) {
        PlaybackStatisticsResult result;
        result.error = tr("Another statistics operation is in progress.");
        promise->addResult(result);
        promise->finish();
        return future;
    }

    p->m_statisticsMaintenance = true;
    StatisticsProgress progress{promise.get()};
    progress.start(tr("Waiting for current operations…"));

    auto operation{request};
    if(!operation.fileTagStats) {
        operation.fileTagStats = p->m_writes.configuredFileTagStats();
    }

    p->m_pendingStatistics = [this, request = std::move(operation), promise] {
        p->m_writes.manageStatistics(request, promise)
            .then(this, [this, promise](LibraryWriteCoordinator::StatisticsUpdate update) {
                p->enqueueCommit([this, promise, update = std::move(update)]() mutable {
                    return p->commitStatisticsUpdate(std::move(update), promise);
                });
            });
    };
    p->tryStartStatistics();
    return future;
}
} // namespace Fooyin

#include "moc_unifiedmusiclibrary.cpp"
