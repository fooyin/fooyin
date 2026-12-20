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

#include "fycore_export.h"

#include <core/library/libraryinfo.h>
#include <core/plugins/remotetrackprovider.h>
#include <core/track.h>

#include <QFuture>
#include <QJsonObject>
#include <QUrl>

#include <chrono>
#include <expected>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <vector>

namespace Fooyin {
struct LibraryConnectionInfo
{
    QString uuid;
    QString providerId;
    QString name;
    QJsonObject configuration;
    int configurationVersion{1};

    bool operator==(const LibraryConnectionInfo&) const = default;
};

struct LibrarySourceSelection
{
    QString name;
    //! Stable provider identifier. Empty means a single combined catalogue.
    QString remoteId;
    QJsonObject configuration;
    int libraryId{-1};
};

struct FYCORE_EXPORT LibraryPlaylistSelection
{
    // When enabled, ids lists exclusions, otherwise the selected playlists
    bool includeByDefault{false};
    std::set<QString> ids;

    [[nodiscard]] bool includes(const QString& id) const;
    static LibraryPlaylistSelection read(const QJsonObject& configuration);
    void write(QJsonObject& configuration) const;
};

struct LibrarySourceInfo
{
    LibraryInfo library;
    QString uuid;
    LibraryConnectionInfo connection;
    QString remoteId;
    QJsonObject configuration;
};

struct LibrarySourceDescriptor
{
    //! Stable lower-case URL scheme, e.g. subsonic.
    QString id;
    QString name;
    //! Keys excluded from the public library configuration, even when credentials are empty.
    std::vector<QString> credentialKeys{};
};

//! One observation of a committed playback item. Times and positions are in milliseconds.
struct LibrarySourcePlaybackEvent
{
    enum class Type : uint8_t
    {
        Started = 0,
        Paused,
        Resumed,
        Seeked,
        Progress,
        Stopped,
        Finished,
    };

    Type type;
    //! Unique within the application session, including restarts of the same player item.
    uint64_t occurrenceId{0};
    //! Player item ID, independent of the server’s track ID.
    uint64_t itemId{0};
    uint64_t positionMs{0};
    uint64_t listeningTimeMs{0};
    //! Start time in milliseconds since the Unix epoch.
    qint64 startedAt{0};
};

struct LibrarySourceStatistics
{
    Track::Stats readable;
    Track::Stats writable;
    //! Only these fields are owned by the server. Other statistics remain local.
    Track::Stats synchronised;
    //! Number of evenly spaced non-zero ratings.
    int ratingSteps{0};

    [[nodiscard]] Track::Stats editable() const
    {
        auto result = Track::Stats{Track::Stat::All} & (~synchronised | writable);
        if(synchronised.testFlag(Track::Stat::Rating) && ratingSteps <= 0) {
            result.setFlag(Track::Stat::Rating, false);
        }
        return result;
    }
};

//! Playlist and track IDs are scoped to the connection across all its libraries.
struct LibraryPlaylist
{
    QString id;
    QString name;
    QString changed;
    int trackCount{-1};
};
using LibraryPlaylistResult  = std::expected<std::vector<LibraryPlaylist>, QString>;
using LibraryPlaylistEntries = std::expected<std::vector<QString>, QString>;

struct LibrarySourceWriteResult
{
    enum class Status : uint8_t
    {
        Success = 0,
        TemporaryFailure,
        Rejected,
        NotFound,
        AuthenticationRequired,
    };

    Status status{Status::Success};
    QString error{};
};

struct LibrarySourceEntry
{
    QString id;
    Track track;
    //! Absent when the server supplies no authoritative loved state.
    std::optional<bool> loved{};
    //! Normalised rating, -1 for unrated, or absent when no authoritative rating is supplied.
    std::optional<float> rating{};
};

struct LibrarySourcePage
{
    std::vector<LibrarySourceEntry> entries{};
    QString error{};
    //! A distinct continuation marker is required for every unfinished page, including empty pages.
    QString continuation{};
    bool finished{false};
    //! Only a complete authoritative enumeration permits reconciling absent items.
    bool authoritative{false};
};

/*!
 * A single enumeration. nextPage() is called serially on the library worker, after the previous
 * page has been processed. Implementations must honour cancellation and complete every future,
 * including on failure. Network operations belong on their network manager's thread.
 */
class FYCORE_EXPORT LibrarySourceScan
{
public:
    virtual ~LibrarySourceScan();

    virtual QFuture<LibrarySourcePage> nextPage(std::stop_token token) = 0;
};

/*!
 * A configured catalogue. Methods may be called on worker threads and must return promptly.
 * Instances are immutable: changing config replaces the instance and cancels its operations.
 * Returned URLs are transient addresses, never persistent track identities.
 */
class FYCORE_EXPORT LibrarySource
{
public:
    virtual ~LibrarySource();

    //! Called on the owning thread before replacement or plugin unload; finish outstanding operations.
    virtual void shutdown() = 0;

    virtual std::unique_ptr<LibrarySourceScan> createScan()                                               = 0;
    virtual QFuture<LibrarySourcePage> readTracks(const std::vector<QString>& ids, std::stop_token token) = 0;
    virtual QFuture<RemoteMedia> resolveMedia(const QString& id, std::stop_token token)                   = 0;
    virtual QFuture<RemoteMedia> resolveArtwork(const QString& id, std::stop_token token)                 = 0;

    //! Called on the owning thread. Finished indicates a natural end, Stopped an interruption.
    virtual void playbackEvent(const QString& id, const LibrarySourcePlaybackEvent& event);
    //! Minimum listening time between progress reports. Zero disables periodic reporting.
    [[nodiscard]] virtual std::chrono::milliseconds playbackProgressInterval() const;
    //! Called independently when playback reaches the configured listening threshold.
    virtual void scrobble(const QString& id, qint64 startedAtMs);

    //! Thread-safe, non-blocking capability and configuration snapshot.
    [[nodiscard]] virtual LibrarySourceStatistics statistics() const;
    //! Unconfirmed changes retained by the source, including retries restored after restart.
    [[nodiscard]] virtual Track::Stats pendingStatistics(const QString& id) const;
    //! Queue the requested statistics from track on the owning thread. Core sends one field per call
    //! so each edit can be retried or rolled back independently. Ratings are normalised, with -1 to clear.
    //! Cancel superseded requests and finish outstanding futures on shutdown.
    virtual QFuture<LibrarySourceWriteResult> writeStatistics(const QString& id, const Track& track,
                                                              Track::Stats fields);

    //! The capability check must be thread-safe and non-blocking.
    [[nodiscard]] virtual bool canWriteMetadata(const QString& id) const;
    //! Writes run from a worker and must finish on cancellation or shutdown.
    virtual QFuture<LibrarySourceWriteResult> writeMetadata(const QString& id, const Track& track,
                                                            std::stop_token token);

    //! Thread-safe, non-blocking capability check for connection-wide playlists.
    [[nodiscard]] virtual bool supportsPlaylists() const;
    //! Only return a complete listing on success. Missing playlists are detached locally.
    virtual QFuture<LibraryPlaylistResult> playlists(std::stop_token token);
    //! Return ordered library item IDs, including repeated occurrences.
    virtual QFuture<LibraryPlaylistEntries> playlistEntries(const QString& id, std::stop_token token);

    //! Stable artwork identity within this provider, scoped to the server and account. Return an empty
    //! string to use the source URL. Must be thread-safe, non-blocking and free of credentials.
    [[nodiscard]] virtual QString artworkCacheKey(const QString& id) const;
};

//! An instance lease remains valid until its source is changed, removed, or shut down.
struct LibrarySourceHandle
{
    LibrarySourceInfo info;
    std::shared_ptr<LibrarySource> source;
    std::stop_token cancellation;
};

//! A track’s provider and decoded item ID, with the current source lease.
struct LibrarySourceItem
{
    std::shared_ptr<LibrarySource> source;
    QString id;
    std::stop_token cancellation;
};

FYCORE_EXPORT QUrl librarySourceUrl(const QString& providerId, const QString& uuid, const QString& itemId = {});
FYCORE_EXPORT bool isLibrarySourceUrl(const QUrl& url);
FYCORE_EXPORT bool isLibrarySourcePath(const QString& path);
FYCORE_EXPORT QString librarySourceItemId(const QUrl& url);
} // namespace Fooyin
