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

#pragma once

#include "fycore_export.h"

#include <core/library/libraryfilter.h>
#include <core/library/libraryinfo.h>
#include <core/library/playbackstatistics.h>
#include <core/track.h>

#include <QFuture>
#include <QObject>

#include <optional>
#include <set>
#include <vector>

namespace Fooyin {
enum class MetadataEditDestination : uint8_t;
class LibrarySourceRegistry;
class MusicLibraryPrivate;
class PendingTrackCoverProvider;
class TrackMetadataStore;

/*!
 * Represents a queued or in-progress library scan operation.
 *
 * Request completion is reported by scanFinished(). Some request types may emit
 * intermediate results before completion:
 * - Files: emits tracksScanned() for discovered standalone tracks and playlist-backed tracks.
 * - Tracks: emits tracksUpdated() via the library update path.
 * - Library: emits tracksAdded(), tracksUpdated(), and tracksDeleted() as changes are applied.
 * - Playlist: emits tracksScanned() with the resolved playlist entries.
 *
 * In-progress requests can be cancelled early using cancel().
 */
struct ScanRequest
{
    enum Type : uint8_t
    {
        Files = 0,
        Tracks,
        Library,
        Playlist,
    };

    Type type;
    int id{-1};
    std::function<void()> cancel;
};

/*!
 * Describes the current state of a scan request.
 *
 * @note total may be 0 when the amount of work is not yet known. In that case
 * percentage() returns 0 and callers should decide how to present indeterminate
 * progress.
 */
struct ScanProgress
{
    enum class Phase : uint8_t
    {
        Enumerating = 0,
        ReadingMetadata,
        WritingDatabase,
        Finalising,
        Finished,
    };

    ScanRequest::Type type;
    LibraryInfo info;
    int id{-1};
    int total{0};
    int current{0};
    int discovered{0};
    bool onlyModified{true};
    Phase phase{Phase::ReadingMetadata};
    QString file;

    /** Returns a clamped percentage in the range 0-100 when total is known. */
    [[nodiscard]] int percentage() const
    {
        if(id < 0) {
            return 100;
        }
        if(total <= 0) {
            return 0;
        }
        return std::clamp(static_cast<int>((static_cast<double>(current) / total) * 100), 0, 100);
    }
};

enum class WriteState : uint8_t
{
    Completed = 0,
    Cancelled,
};

struct WriteResult
{
    WriteState state{WriteState::Completed};
    int succeeded{0};
    int failed{0};
};

struct MetadataWrite
{
    Track track;
    //! An unset destination uses the library preference.
    std::optional<MetadataEditDestination> destination{};
    //! Canonical tag names, including removals. Unset for whole-track edits.
    std::optional<std::set<QString>> changedFields{};
};

struct WriteRequest
{
    std::function<void()> cancel;
    QFuture<WriteResult> finished;
};

struct ScanSummaryCounts
{
    int added{0};
    int updated{0};
    int removed{0};
};

/*!
 * Represents a music library containing Track objects.
 * Acts as a unified library view for all tracks in all libraries,
 * and also holds unmanaged tracks (not associated with a library).
 */
class FYCORE_EXPORT MusicLibrary : public QObject
{
    Q_OBJECT

public:
    explicit MusicLibrary(QObject* parent = nullptr);
    ~MusicLibrary() override;

    /** Returns @c true if there are no tracks */
    [[nodiscard]] virtual bool isEmpty() const = 0;
    /** Returns @c true if a library has been added by the user */
    [[nodiscard]] virtual bool hasLibrary() const = 0;
    /** Returns the library info with the id @p id if it exists */
    [[nodiscard]] virtual std::optional<LibraryInfo> libraryInfo(int id) const = 0;
    /** Returns the library info of the library which contains the path @p path */
    [[nodiscard]] virtual std::optional<LibraryInfo> libraryForPath(const QString& path) const = 0;

    /** Loads all tracks from the database */
    virtual void loadAllTracks() = 0;

    /** Rescans modified tracks in all libraries */
    virtual void refreshAll() = 0;
    /** Rescans all tracks in all libraries */
    virtual void rescanAll() = 0;
    /** Rescans the modified tracks in @p library */
    virtual ScanRequest refresh(const LibraryInfo& library) = 0;
    /** Rescans the tracks in @p library */
    virtual ScanRequest rescan(const LibraryInfo& library) = 0;
    /** Cancels the in-progress or queued scan request with id @p id. */
    virtual void cancelScan(int id) = 0;

    /*!
     * Rescans the @p tracks, replacing existing metadata.
     * @returns a ScanRequest representing a queued scan operation.
     */
    virtual ScanRequest scanTracks(const TrackList& tracks) = 0;
    /*!
     * Rescans the @p tracks, replacing existing metadata if modified.
     * @returns a ScanRequest representing a queued scan operation.
     */
    virtual ScanRequest scanModifiedTracks(const TrackList& tracks) = 0;
    /*!
     * Scans the @p files for tracks and adds to library.
     * @returns a ScanRequest representing a queued scan operation.
     */
    virtual ScanRequest scanFiles(const QList<QUrl>& files) = 0;
    /*!
     * Loads the playlists and adds tracks to library.
     * @returns a ScanRequest representing a queued scan operation.
     */
    virtual ScanRequest loadPlaylist(const QList<QUrl>& files) = 0;

    /** Returns all tracks, including non-library tracks loaded from playlists or external files. */
    [[nodiscard]] virtual TrackList tracks() const = 0;
    /** Returns all tracks that belong to a music library. */
    [[nodiscard]] virtual TrackList libraryTracks() const = 0;
    //! Capture information for the libraries referenced by @p tracks.
    [[nodiscard]] LibraryInfoMap libraryInfoForTracks(const TrackList& tracks) const;
    /** Returns library tracks matching the active library selection and global filters. */
    [[nodiscard]] TrackList visibleLibraryTracks() const;
    /** Returns @c true if a library selection or global filter restricts the visible tracks. */
    [[nodiscard]] bool hasActiveLibraryRestrictions() const;
    /** Returns @c true if one or more global library filters are active. */
    [[nodiscard]] bool hasActiveLibraryFilters() const;
    /** Returns the active global library filters, which are combined using AND. */
    [[nodiscard]] LibraryFilterList activeLibraryFilters() const;
    /** Sets the active global library filters, which are combined using AND. */
    void setActiveLibraryFilters(LibraryFilterList filters);
    /** Clears all active global library filters. */
    void clearActiveLibraryFilters();
    /** Returns @c true if an explicit library ID selection is active. */
    [[nodiscard]] bool hasActiveLibrarySelection() const;
    /** Returns the explicitly selected library IDs. */
    [[nodiscard]] LibraryIdList activeLibrarySelection() const;
    /** Sets the library IDs to display. */
    void setActiveLibrarySelection(LibraryIdList libraryIds);
    /** Clears the explicit library ID selection. */
    void clearActiveLibrarySelection();
    /** Returns the track with an id of @p id, or an invalid track if not found.  */
    [[nodiscard]] virtual Track trackForId(int id) const = 0;
    /** Returns a TrackList containing each track (if) found with an id from @p ids  */
    [[nodiscard]] virtual TrackList tracksForIds(const TrackIds& ids) const = 0;
    /** Returns the metadata store used by resident library tracks. */
    [[nodiscard]] virtual std::shared_ptr<TrackMetadataStore> metadataStore() const = 0;

    //! Returns the number of editable rating steps, or zero for a read-only rating.
    [[nodiscard]] int ratingSteps(const Track& track) const;
    //! Returns the finest rating granularity shared by the selection.
    [[nodiscard]] int ratingSteps(const TrackList& tracks) const;
    //! Returns the statistics that may be edited locally or sent to the source.
    [[nodiscard]] Track::Stats writableStats(const Track& track) const;

    /** Updates the track @p track in the library.  */
    virtual void updateTrack(const Track& track) = 0;
    /** Updates the tracks @p tracks in the library.  */
    virtual void updateTracks(const TrackList& tracks) = 0;

    /** Updates the metadata in the database for @p tracks.  */
    virtual void updateTrackMetadata(const TrackList& tracks) = 0;
    /** Updates the metadata in the database for @p tracks and writes metadata to files.  */
    virtual WriteRequest writeTrackMetadata(const TrackList& tracks) = 0;
    //! Submits per-track metadata edits. Libraries without MetadataWriteProvider reject explicit requests.
    WriteRequest writeMetadata(std::vector<MetadataWrite> writes);
    /*!
     * Writes the covers specified in @p coverData to all files in @p tracks.
     * @note if a cover's data is empty/null, it will be removed from the file.
     * @returns a WriteRequest which can be used to cancel the operation.
     */
    virtual WriteRequest writeTrackCovers(const TrackCoverData& coverData) = 0;
    /*!
     * Returns the overlay used by artwork readers to see embedded cover writes that have been accepted by the
     * library but deferred because the backing file is currently being played.
     */
    [[nodiscard]] virtual PendingTrackCoverProvider* pendingTrackCoverProvider() const = 0;

    /** Updates the specified @p stats in the database for @p tracks. */
    virtual void updateTrackStats(const TrackList& tracks, Track::Stats stats) = 0;
    /** Updates the specified @p stats in the database for @p track. */
    virtual void updateTrackStats(const Track& track, Track::Stats stats) = 0;

    //! Optional statistics maintenance. Unsupported library implementations return an error.
    // TODO (1.0): Make this a normal virtual method and remove PlaybackStatisticsProvider
    QFuture<PlaybackStatisticsResult> managePlaybackStatistics(const PlaybackStatisticsRequest& request);

    /** Remove unavailable tracks from the library and database. */
    virtual WriteRequest removeUnavailbleTracks() = 0;
    /** Delete @p tracks from the library and database. */
    virtual WriteRequest deleteTracks(const TrackList& tracks) = 0;

Q_SIGNALS:
    /** Emitted whenever the progress state for a scan request changes. */
    void scanProgress(const Fooyin::ScanProgress& progress);
    /**
     * Emitted when a file or playlist scan has produced track results.
     * scanFinished() for the same request is emitted afterwards.
     */
    void tracksScanned(int id, const Fooyin::TrackList& tracks);
    /** Internal acknowledgement emitted after a scan update batch has been committed into tracks(). */
    void scanApplyCompleted(int id);
    /** Emitted when a scan request has applied its added, updated, and removed track changes. */
    void scanSummary(int id, Fooyin::ScanRequest::Type type, Fooyin::ScanSummaryCounts summary);
    /** Emitted exactly once when a scan request completes, fails, or is cancelled. */
    void scanFinished(int id, Fooyin::ScanRequest::Type type, bool cancelled);

    void tracksLoaded(const Fooyin::TrackList& tracks);
    void tracksAdded(const Fooyin::TrackList& tracks);
    void tracksMetadataChanged(const Fooyin::TrackList& tracks);
    void tracksUpdated(const Fooyin::TrackList& tracks);
    /** Emitted after changed playback statistics have been committed to the database and library. */
    void tracksStatsChanged(const Fooyin::TrackList& tracks, Fooyin::Track::Stats stats);
    void sourceWriteFailed(const QString& message);
    void tracksDeleted(const Fooyin::TrackList& tracks);
    void tracksSorted(const Fooyin::TrackList& tracks);

    void activeLibraryFiltersChanged();
    void activeLibrarySelectionChanged();
    void visibleLibraryTracksChanged();

    /** Emitted before scanFinished() when a scan fails; previously committed batches remain applied. */
    void scanFailed(int id, Fooyin::ScanRequest::Type type, const QString& error);

    /**
     * Emitted before tracksDeleted() when original tracks are replaced by other records.
     * The lists have equal lengths, with each original matched to the replacement at the same index.
     */
    void tracksReplaced(const Fooyin::TrackList& originals, const Fooyin::TrackList& replacements);

protected:
    // TODO (1.0): Make ratingSteps(const Track&) virtual, move the registry lookup to UnifiedMusicLibrary
    // and remove this constructor.
    MusicLibrary(std::shared_ptr<LibrarySourceRegistry> sources, QObject* parent);

private:
    std::unique_ptr<MusicLibraryPrivate> p;
};

class FYCORE_EXPORT MetadataWriteProvider
{
public:
    virtual ~MetadataWriteProvider()                                             = default;
    virtual WriteRequest handleMetadataWrites(std::vector<MetadataWrite> writes) = 0;
};
} // namespace Fooyin

Q_DECLARE_METATYPE(Fooyin::ScanProgress)
Q_DECLARE_METATYPE(Fooyin::ScanSummaryCounts)
