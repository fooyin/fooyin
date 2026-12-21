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

#include "subsonicclient.h"
#include <core/library/librarysource.h>

namespace Fooyin::Subsonic {
struct SubsonicScanContext;

class SubsonicSource : public QObject,
                       public LibrarySource
{
    Q_OBJECT

public:
    SubsonicSource(LibrarySourceInfo info, const AccountStore::Values& credentials,
                   std::shared_ptr<SubsonicClient> client);
    ~SubsonicSource() override;

    void shutdown() override;

    std::unique_ptr<LibrarySourceScan> createScan() override;
    QFuture<LibrarySourcePage> readTracks(const std::vector<QString>& ids, std::stop_token token) override;
    QFuture<RemoteMedia> resolveMedia(const QString& id, std::stop_token token) override;
    QFuture<RemoteMedia> resolveArtwork(const QString& id, std::stop_token token) override;

    void playbackEvent(const QString& id, const LibrarySourcePlaybackEvent& event) override;
    [[nodiscard]] std::chrono::milliseconds playbackProgressInterval() const override;
    void scrobble(const QString& id, qint64 startedAtMs) override;

    [[nodiscard]] LibrarySourceStatistics statistics() const override;
    [[nodiscard]] Track::Stats pendingStatistics(const QString& id) const override;
    QFuture<LibrarySourceWriteResult> writeStatistics(const QString& id, const Track& track,
                                                      Track::Stats fields) override;

    [[nodiscard]] bool supportsPlaylists() const override;
    QFuture<LibraryPlaylistResult> playlists(std::stop_token token) override;
    QFuture<LibraryPlaylistEntries> playlistEntries(const QString& id, std::stop_token token) override;

    [[nodiscard]] QString artworkCacheKey(const QString& id) const override;

protected:
    void timerEvent(QTimerEvent* event) override;

private:
    using ChangeKey = std::pair<QString, Track::Stat>;

    struct Change
    {
        int value{0};
        std::shared_ptr<QPromise<LibrarySourceWriteResult>> promise{};
    };

    [[nodiscard]] SubsonicScanContext scanContext() const;
    QFuture<Response> request(const QString& method, QUrlQuery query, std::stop_token token);
    QFuture<LibrarySourceWriteResult> queueChange(const ChangeKey& key, int value);
    void sendNextChange();
    void saveChanges() const;

    LibrarySourceInfo m_info;
    QString m_changeCache;
    QString m_artworkPrefix;
    std::shared_ptr<SubsonicClient> m_client;
    QBasicTimer m_retryTimer;
    std::map<ChangeKey, Change> m_pending;
    std::map<ChangeKey, Change> m_failed;
    bool m_authRequired;
    bool m_sending;
    std::stop_source m_stop;
};
} // namespace Fooyin::Subsonic
