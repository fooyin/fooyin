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

#include <core/library/musiclibrary.h>

#include <memory>

namespace Fooyin {
class LibraryScanner;
class LibrarySourceRegistry;
class LibraryScanCoordinatorPrivate;
class SettingsManager;
struct ScanResult;

class LibraryScanCoordinator : public QObject
{
    Q_OBJECT

public:
    LibraryScanCoordinator(MusicLibrary* library, std::unique_ptr<LibraryScanner> scanner,
                           std::shared_ptr<LibrarySourceRegistry> registry, SettingsManager* settings);
    ~LibraryScanCoordinator() override;

    void shutdownSources();

    [[nodiscard]] bool isIdle() const;
    [[nodiscard]] bool hasPendingLibraryScan(int libraryId) const;

    void setSuspended(bool suspended);
    void setupWatchers(const LibraryInfoMap& libraries, bool monitorDirectories, bool monitorTrackFiles);

    ScanRequest refreshLibrary(const LibraryInfo& library);
    ScanRequest refreshDirectory(const LibraryInfo& library, const QString& directory);

    ScanRequest scanLibrary(const LibraryInfo& library);
    ScanRequest scanTracks(const TrackList& tracks, bool onlyModified);
    ScanRequest scanFiles(const QList<QUrl>& files);

    void cancelScan(int id);
    QFuture<void> cancelLibraryScans(int id);

    ScanRequest loadPlaylist(const QList<QUrl>& files);
    void acknowledgeBatch(int id);

Q_SIGNALS:
    void progressChanged(const Fooyin::ScanProgress& progress);
    void scannedTracks(int id, const Fooyin::TrackList& tracks);
    void playlistLoaded(int id, const Fooyin::TrackList& tracks);
    void scanFinished(int id, Fooyin::ScanRequest::Type type, bool cancelled);
    void scanFailed(int id, Fooyin::ScanRequest::Type type, const QString& error);
    void statusChanged(const Fooyin::LibraryInfo& library);
    void scanUpdate(int id, Fooyin::ScanRequest::Type type, const Fooyin::ScanResult& result);
    void sourceStatsChanged(const Fooyin::TrackList& tracks, Fooyin::Track::Stats stats);

protected:
    void timerEvent(QTimerEvent* event) override;

private:
    std::unique_ptr<LibraryScanCoordinatorPrivate> p;
};
} // namespace Fooyin
