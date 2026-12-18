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

#include <memory>
#include <optional>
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

struct LibrarySourceRating
{
    //! Number of evenly spaced non-zero ratings. Zero means unsupported.
    int steps{0};
    bool writable{false};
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

    enum class NowPlayingEvent : uint8_t
    {
        Started = 0,
        PositionChanged,
    };

    virtual void nowPlaying(const QString& id, uint64_t positionMs, NowPlayingEvent event);
    virtual void scrobble(const QString& id, qint64 startedAtMs);
    [[nodiscard]] virtual bool hasPendingLovedChange(const QString& id) const;
    virtual void setLoved(const QString& id, bool loved);

    //! When enabled, scan entries supply the server’s loved status. Thread-safe.
    [[nodiscard]] virtual bool syncLoved() const;
    //! Both queries must be thread-safe and non-blocking.
    [[nodiscard]] virtual LibrarySourceRating ratingCapabilities() const;
    [[nodiscard]] virtual bool syncRatings() const;
    [[nodiscard]] virtual bool hasPendingRatingChange(const QString& id) const;
    //! Queue a normalised rating, or -1 to clear it.
    virtual void setRating(const QString& id, float rating);

    //! The capability check must be thread-safe and non-blocking.
    [[nodiscard]] virtual bool canWriteMetadata(const QString& id) const;
    //! Writes run from a worker and must finish on cancellation or shutdown.
    virtual QFuture<bool> writeMetadata(const QString& id, const Track& track, std::stop_token token);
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
