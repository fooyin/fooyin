/*
 * Fooyin
 * Copyright © 2022, Luke Taylor <luket@pm.me>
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

#include "libraryexclusions.h"

#include <core/accountstore.h>
#include <core/library/libraryinfo.h>
#include <core/library/librarysource.h>
#include <utils/database/dbconnectionpool.h>

#include <QFuture>
#include <QObject>

#include <functional>
#include <set>

namespace Fooyin {
class LibraryManagerPrivate;
class SettingsManager;
class LibrarySourceRegistry;

// Owned by the main thread
class FYCORE_EXPORT LibraryManager : public QObject
{
    Q_OBJECT

public:
    LibraryManager(DbConnectionPoolPtr dbPool, SettingsManager* settings, QObject* parent = nullptr);
    ~LibraryManager() override;

    /** Reloads the cached libraries synchronously using the database worker. */
    void reset();
    /** Waits for queued database operations and publishes their results. */
    void finishPendingUpdates();

    [[nodiscard]] const LibraryInfoMap& allLibraries() const;

    /**
     * Database operation futures finish after cache updates and signals are published on the owning thread.
     * Completion requires processing events on that thread.
     */
    QFuture<int> addLibrary(const QString& path, const QString& name);
    QFuture<std::vector<int>> saveSources(const LibraryConnectionInfo& connection,
                                          const std::vector<LibrarySourceSelection>& libraries,
                                          const AccountStore::Values& credentials);
    QFuture<bool> stopPlaylistSync(const QString& uuid, const QString& playlistId);
    void setSourceScanCanceller(std::function<QFuture<void>(int)> cancel);
    QFuture<bool> removeLibrary(int id, bool removeUnusedConnection = true);
    QFuture<bool> renameLibrary(int id, const QString& name);
    void updateLibraryStatus(const LibraryInfo& library);

    [[nodiscard]] bool hasLibrary() const;
    [[nodiscard]] bool hasLibrary(int id) const;

    [[nodiscard]] std::vector<LibraryConnectionInfo> connections(const QString& providerId) const;
    [[nodiscard]] AccountStore::Values connectionCredentials(const QString& uuid) const;
    [[nodiscard]] std::optional<LibrarySourceInfo> sourceInfo(int id) const;
    [[nodiscard]] std::shared_ptr<LibrarySourceRegistry> sourceRegistry() const;

    [[nodiscard]] std::optional<LibraryInfo> findLibraryByPath(const QString& path) const;
    [[nodiscard]] std::optional<LibraryInfo> libraryInfo(int id) const;

    [[nodiscard]] QFuture<std::optional<LibraryExclusions>> exclusions(int id) const;
    QFuture<bool> setExclusions(int id, const LibraryExclusions& exclusions);
    QFuture<bool> addExclusions(int id, const LibraryExclusions& exclusions);

Q_SIGNALS:
    void librariesChanged();
    void libraryAdded(const Fooyin::LibraryInfo& library);
    void libraryAboutToBeRemoved(const Fooyin::LibraryInfo& library);
    void libraryRemoved(const Fooyin::LibraryInfo& library, const std::set<int>& tracksRemoved);
    void libraryRenamed(const Fooyin::LibraryInfo& library);
    void libraryStatusChanged(const Fooyin::LibraryInfo& info);
    void libraryExclusionsChanged(const Fooyin::LibraryInfo& library);
    void sourceChangeStarted(const QString& uuid);
    void sourceChangeFinished(const QString& uuid);
    void librarySourceChanged(const Fooyin::LibraryInfo& library);

private:
    std::unique_ptr<LibraryManagerPrivate> p;
};
} // namespace Fooyin
