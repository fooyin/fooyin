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

#include "librarymanager.h"

#include "accountstorage.h"
#include "database/librarydatabase.h"
#include "database/trackdatabase.h"

#include <core/library/librarysource.h>
#include <core/library/librarysourceregistry.h>
#include <utils/async.h>
#include <utils/database/dbexecutor.h>
#include <utils/database/dbtransaction.h>
#include <utils/fileutils.h>
#include <utils/helpers.h>
#include <utils/scopeguard.h>

#include <QCoreApplication>
#include <QLoggingCategory>
#include <QPointer>
#include <QPromise>
#include <QThread>
#include <QUuid>

#include <deque>
#include <functional>
#include <ranges>
#include <utility>

Q_LOGGING_CATEGORY(LIBRARY_MANAGER, "fy.librarymanager")

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
void assertMainThread()
{
    Q_ASSERT(!QCoreApplication::instance() || QThread::currentThread() == QCoreApplication::instance()->thread());
}

bool checkNewPath(const QString& path, const LibraryInfoMap& libraries, int libraryId = -1)
{
    if(path.isEmpty() || isLibrarySourceUrl(QUrl{path})) {
        return false;
    }

    return std::ranges::all_of(std::as_const(libraries), [libraryId, path](const auto& info) {
        return isLibrarySourceUrl(QUrl{info.second.path})
            || (info.second.id != libraryId && !Utils::File::isSamePath(info.second.path, path)
                && !Utils::File::isSubdir(path, info.second.path));
    });
}

enum class LibraryChange : uint8_t
{
    None = 0,
    Reset,
    Added,
    Removed,
    Renamed,
    Exclusions,
    Source,
    PlaylistSelection,
};

struct StoredConnection : LibraryDatabase::Connection
{
    AccountStore::Values credentials{};

    [[nodiscard]] QString account() const
    {
        return u"LibrarySource/"_s + uuid + (alternateCredentials ? u"/alternate"_s : QString{});
    }
};

struct LibraryResult
{
    bool success{false};
    LibraryChange change{LibraryChange::None};
    LibraryInfo library{};
    LibraryInfoMap libraries{};
    std::map<int, LibrarySourceInfo> sources{};
    std::map<QString, StoredConnection> connections{};
    std::vector<int> saved{};
    std::set<int> tracksRemoved{};
    std::optional<LibraryExclusions> exclusions{};
};

struct LibraryState
{
    LibraryDatabase database;
    AccountStorage accounts;
    LibraryInfoMap libraries{};
    std::map<int, LibrarySourceInfo> sources{};
    std::map<QString, StoredConnection> connections{};
    bool loaded{false};

    void clearCredentials(const StoredConnection& source) const
    {
        if(!accounts.save(source.account(), {})) {
            qCWarning(LIBRARY_MANAGER) << "Could not remove obsolete library credentials";
        }
    }

    bool load()
    {
        loaded = false;

        LibraryInfoMap next;
        if(!database.getAllLibraries(next)) {
            qCWarning(LIBRARY_MANAGER) << "Could not load libraries";
            return false;
        }

        std::map<QString, LibraryDatabase::Connection> nextConnections;
        std::map<int, LibrarySourceInfo> nextSources;
        if(!database.getConnections(nextConnections) || !database.getSources(nextSources)) {
            return false;
        }

        connections.clear();

        for(auto& [uuid, info] : nextConnections) {
            StoredConnection connection{std::move(info)};
            if(auto values = accounts.load(connection.account(), {})) {
                connection.credentials = std::move(*values);
            }
            else {
                connection.configurationVersion = 0;
            }
            connections.emplace(uuid, std::move(connection));
        }
        for(auto& [id, source] : nextSources) {
            source.connection = connections.at(source.connection.uuid);
            source.library    = next.at(id);
        }

        sources   = std::move(nextSources);
        libraries = std::move(next);
        loaded    = true;
        return true;
    }

    bool ensureLoaded()
    {
        return loaded || load();
    }

    [[nodiscard]] QString uniqueName(const QString& name) const
    {
        const QString candidate{name.isEmpty() ? u"New Library"_s : name};
        return Utils::findUniqueString(candidate, libraries, [](const auto& item) { return item.second.name; });
    }

    LibraryResult add(const QString& path, const QString& name)
    {
        if(!ensureLoaded() || !checkNewPath(path, libraries)) {
            return {};
        }

        const QString libraryName = uniqueName(name);
        const int id              = database.insertLibrary(path, libraryName);
        if(id <= 0) {
            return {};
        }

        LibraryInfo info{.name = libraryName, .path = path, .id = id};
        libraries.emplace(id, info);
        return {.success = true, .change = LibraryChange::Added, .library = std::move(info)};
    }

    LibraryResult saveSources(LibraryConnectionInfo info, const std::vector<LibrarySourceSelection>& selections,
                              const AccountStore::Values& credentials, const DbConnectionProvider& provider)
    {
        if(!ensureLoaded() || selections.empty() || info.uuid.isEmpty() || info.name.trimmed().isEmpty()) {
            return {};
        }

        const auto previous = connections.find(info.uuid);
        const bool creating = previous == connections.end();
        if(!creating && previous->second.providerId != info.providerId) {
            return {};
        }

        std::set<QString> ids;
        for(const auto& source : sources | std::views::values) {
            if(source.connection.uuid == info.uuid) {
                ids.insert(source.remoteId);
            }
        }

        std::set<int> edited;
        for(const auto& selection : selections) {
            if(selection.name.trimmed().isEmpty()) {
                return {};
            }

            if(selection.libraryId < 0) {
                if(!ids.insert(selection.remoteId).second) {
                    return {};
                }
            }
            else {
                if(const auto it = sources.find(selection.libraryId);
                   it == sources.end() || it->second.connection.uuid != info.uuid
                   || it->second.remoteId != selection.remoteId || !edited.insert(selection.libraryId).second) {
                    return {};
                }
            }
        }
        if(ids.size() > 1 && ids.contains(QString{})) {
            return {};
        }

        const bool replace = creating || previous->second.credentials != credentials;
        StoredConnection next{{info}, credentials};
        // Write changed credentials to the inactive slot until the db transaction commits
        next.alternateCredentials = !creating && (previous->second.alternateCredentials != replace);
        if(replace && !accounts.save(next.account(), credentials)) {
            return {};
        }

        bool committed{false};
        const auto rollback = scopeGuard([&] {
            if(replace && !committed) {
                clearCredentials(next);
            }
        });
        DbTransaction transaction{provider.db()};
        if(!transaction || !database.saveConnection(next)) {
            return {};
        }

        LibraryResult result{.change = LibraryChange::Source, .libraries = libraries, .sources = sources};
        for(const auto& selection : selections) {
            LibrarySourceInfo source;
            if(selection.libraryId >= 0) {
                source         = sources.at(selection.libraryId);
                source.library = libraries.at(selection.libraryId);
            }
            else {
                source.uuid
                    = QUuid::createUuidV5(QUuid{info.uuid}, selection.remoteId.toUtf8()).toString(QUuid::WithoutBraces);
                source.library.path = librarySourceUrl(info.providerId, source.uuid).toString(QUrl::FullyEncoded);
            }
            source.connection    = info;
            source.remoteId      = selection.remoteId;
            source.configuration = selection.configuration;

            auto& library = source.library;
            if(library.name != selection.name) {
                library.name = Utils::findUniqueString(selection.name, result.libraries,
                                                       [](const auto& item) { return item.second.name; });
                if(library.id >= 0 && !database.renameLibrary(library.id, library.name)) {
                    return {};
                }
            }
            if(library.id < 0) {
                library.id = database.insertLibrary(library.path, library.name);
            }
            if(library.id <= 0 || !database.saveSource(source)) {
                return {};
            }
            result.saved.push_back(library.id);
            result.libraries.insert_or_assign(library.id, library);
            result.sources.insert_or_assign(library.id, source);
        }

        if(!transaction.commit()) {
            return {};
        }

        committed = true;
        if(replace && !creating) {
            clearCredentials(previous->second);
        }
        // A connection rename also affects libraries outside the edited selection
        for(auto& [id, source] : result.sources) {
            if(source.connection.uuid == info.uuid) {
                auto& library          = result.libraries.at(id);
                library.providerId     = info.providerId;
                library.connectionName = info.name;
                source.connection      = info;
                source.library         = library;
            }
        }

        connections.insert_or_assign(info.uuid, std::move(next));
        result.connections = connections;
        libraries          = result.libraries;
        sources            = result.sources;
        result.success     = true;
        return result;
    }

    LibraryResult remove(int id, const DbConnectionProvider& provider, bool removeUnusedConnection = true)
    {
        if(!ensureLoaded() || !libraries.contains(id)) {
            return {};
        }

        DbTransaction transaction{provider.db(), DbTransaction::Mode::Immediate};
        if(!transaction) {
            return {};
        }

        TrackDatabase tracks;
        tracks.initialise(provider);
        auto removed = tracks.deleteLibraryTracksChecked(id);
        if(!removed || !database.removeLibrary(id)) {
            return {};
        }

        QString unused;
        if(removeUnusedConnection && sources.contains(id)) {
            const auto uuid = sources.at(id).connection.uuid;
            if(std::ranges::none_of(sources, [&](const auto& item) {
                   return item.first != id && item.second.connection.uuid == uuid;
               })) {
                unused = uuid;
                if(!database.removeConnection(uuid)) {
                    return {};
                }
            }
        }
        if(!transaction.commit()) {
            return {};
        }
        if(!unused.isEmpty()) {
            clearCredentials(connections.at(unused));
            connections.erase(unused);
        }

        auto info = libraries.at(id);
        libraries.erase(id);
        sources.erase(id);
        return {.success       = true,
                .change        = LibraryChange::Removed,
                .library       = std::move(info),
                .sources       = sources,
                .connections   = connections,
                .tracksRemoved = std::move(*removed)};
    }

    LibraryResult rename(int id, const QString& name)
    {
        if(!ensureLoaded() || !libraries.contains(id)) {
            return {};
        }

        if(libraries.at(id).name == name) {
            return {.success = true, .library = libraries.at(id)};
        }

        const QString libraryName = uniqueName(name);
        if(!database.renameLibrary(id, libraryName)) {
            return {};
        }

        libraries.at(id).name = libraryName;
        return {.success = true, .change = LibraryChange::Renamed, .library = libraries.at(id)};
    }

    LibraryResult exclusions(int id)
    {
        if(!ensureLoaded() || !libraries.contains(id)) {
            return {};
        }

        auto exclusions = database.exclusions(id);
        return {.success = exclusions.has_value(), .exclusions = std::move(exclusions)};
    }

    LibraryResult setExclusions(int id, const LibraryExclusions& exclusions)
    {
        if(!ensureLoaded() || !libraries.contains(id) || !database.setExclusions(id, exclusions)) {
            return {};
        }
        return {.success = true, .change = LibraryChange::Exclusions, .library = libraries.at(id)};
    }
};

struct LibraryRequest
{
    LibraryRequest()
    {
        promise.start();
    }

    QFuture<LibraryResult> work;
    QPromise<LibraryResult> promise;
};
} // namespace

class LibraryManagerPrivate
{
public:
    explicit LibraryManagerPrivate(LibraryManager* self, DbConnectionPoolPtr dbPool);

    std::shared_ptr<LibraryRequest>
    dispatch(std::function<LibraryResult(LibraryState&, const DbConnectionProvider&)> task);
    QFuture<LibraryResult> changeSources(const std::set<int>& ids,
                                         std::function<LibraryResult(LibraryState&, const DbConnectionProvider&)> task);
    void applyReady();

    LibraryManager* m_self;
    DbExecutor m_executor;
    std::shared_ptr<LibraryState> m_state;
    std::deque<std::shared_ptr<LibraryRequest>> m_pending;
    LibraryInfoMap m_libraries;
    std::map<int, LibrarySourceInfo> m_sources;
    std::map<QString, StoredConnection> m_connections;
    std::shared_ptr<LibrarySourceRegistry> m_sourcesRegistry;
    std::function<QFuture<void>(int)> m_cancelScans;
    std::set<int> m_changingSources;
};

LibraryManagerPrivate::LibraryManagerPrivate(LibraryManager* self, DbConnectionPoolPtr dbPool)
    : m_self{self}
    , m_executor{std::move(dbPool)}
    , m_state{std::make_shared<LibraryState>()}
    , m_sourcesRegistry{std::make_shared<LibrarySourceRegistry>(self)}
{ }

std::shared_ptr<LibraryRequest>
LibraryManagerPrivate::dispatch(std::function<LibraryResult(LibraryState&, const DbConnectionProvider&)> task)
{
    auto request  = std::make_shared<LibraryRequest>();
    request->work = m_executor
                        .submit([state = m_state, task = std::move(task)](const DbConnectionProvider& provider) {
                            state->database.initialise(provider);
                            state->accounts.initialise(provider);
                            return task(*state, provider);
                        })
                        .onFailed([] {
                            qCWarning(LIBRARY_MANAGER) << "Unable to complete library database operation";
                            return LibraryResult{};
                        });
    m_pending.push_back(request);
    request->work.then(QtFuture::Launch::Sync, [this](const LibraryResult&) {
        // Always queue publication
        QMetaObject::invokeMethod(m_self, [this] { applyReady(); }, Qt::QueuedConnection);
    });
    return request;
}

QFuture<LibraryResult>
LibraryManagerPrivate::changeSources(const std::set<int>& ids,
                                     std::function<LibraryResult(LibraryState&, const DbConnectionProvider&)> task)
{
    if(std::ranges::any_of(ids, [this](int id) { return !m_sources.contains(id) || m_changingSources.contains(id); })) {
        return Utils::makeReadyFuture(LibraryResult{});
    }

    std::map<int, QString> changed;
    std::vector<QFuture<void>> scans;
    for(int id : ids) {
        m_changingSources.insert(id);
        changed.emplace(id, m_sources.at(id).uuid);
    }

    for(const auto& [id, uuid] : changed) {
        Q_EMIT m_self->sourceChangeStarted(uuid);
        if(m_cancelScans) {
            scans.push_back(m_cancelScans(id));
        }
    }

    const auto submit = [this, owner = QPointer{m_self}, changed, task = std::move(task)] {
        if(!owner) {
            return Utils::makeReadyFuture(LibraryResult{});
        }
        return dispatch(task)->promise.future().then([this, changed](const LibraryResult& result) {
            for(const auto& [id, uuid] : changed) {
                m_changingSources.erase(id);
                Q_EMIT m_self->sourceChangeFinished(uuid);
            }
            return result;
        });
    };

    QFuture<void> drained{QtFuture::whenAll(scans.begin(), scans.end())};
    return drained.then(QtFuture::Launch::Sync, std::move(submit)).unwrap();
}

void LibraryManagerPrivate::applyReady()
{
    while(!m_pending.empty() && m_pending.front()->work.isFinished()) {
        const auto request = m_pending.front();
        m_pending.pop_front();

        auto result = request->work.result();
        if(result.success) {
            switch(result.change) {
                case LibraryChange::Reset:
                    m_libraries   = result.libraries;
                    m_sources     = result.sources;
                    m_connections = result.connections;
                    Q_EMIT m_self->librariesChanged();
                    break;
                case LibraryChange::Added:
                    if(!result.sources.empty()) {
                        m_sources = result.sources;
                    }
                    result.library.status = LibraryInfo::Status::Initialised;
                    m_libraries.emplace(result.library.id, result.library);
                    Q_EMIT m_self->libraryAdded(result.library);
                    Q_EMIT m_self->librariesChanged();
                    break;
                case LibraryChange::Removed:
                    m_sources     = result.sources;
                    m_connections = result.connections;
                    if(const auto it = m_libraries.find(result.library.id); it != m_libraries.end()) {
                        result.library = it->second;
                        m_libraries.erase(it);
                    }
                    Q_EMIT m_self->libraryRemoved(result.library, result.tracksRemoved);
                    Q_EMIT m_self->librariesChanged();
                    break;
                case LibraryChange::Renamed:
                    if(const auto it = m_libraries.find(result.library.id); it != m_libraries.end()) {
                        it->second.name = result.library.name;
                        result.library  = it->second;
                    }
                    Q_EMIT m_self->libraryRenamed(result.library);
                    Q_EMIT m_self->librariesChanged();
                    break;
                case LibraryChange::Exclusions:
                    if(const auto it = m_libraries.find(result.library.id); it != m_libraries.end()) {
                        const auto info = it->second;
                        Q_EMIT m_self->libraryExclusionsChanged(info);
                    }
                    break;
                case LibraryChange::Source: {
                    std::vector<int> added;
                    std::vector<int> updated;
                    std::vector<int> renamed;
                    for(const auto& [id, source] : result.sources) {
                        if(!m_sources.contains(id)) {
                            added.push_back(id);
                            m_libraries.emplace(id, result.libraries.at(id));
                            m_libraries.at(id).status = LibraryInfo::Status::Initialised;
                        }
                        else {
                            if(m_changingSources.contains(id)
                               && (std::ranges::find(result.saved, id) != result.saved.end()
                                   || m_sources.at(id).connection != source.connection
                                   || m_connections.at(source.connection.uuid).credentials
                                          != result.connections.at(source.connection.uuid).credentials)) {
                                updated.push_back(id);
                            }

                            auto& library          = m_libraries.at(id);
                            library.connectionName = source.connection.name;
                            if(library.name != result.libraries.at(id).name) {
                                library.name = result.libraries.at(id).name;
                                renamed.push_back(id);
                            }
                        }
                    }

                    m_sources     = result.sources;
                    m_connections = result.connections;

                    for(const int id : renamed) {
                        Q_EMIT m_self->libraryRenamed(m_libraries.at(id));
                    }
                    for(const int id : updated) {
                        Q_EMIT m_self->librarySourceChanged(m_libraries.at(id));
                    }
                    for(const int id : added) {
                        Q_EMIT m_self->libraryAdded(m_libraries.at(id));
                    }
                    Q_EMIT m_self->librariesChanged();
                    break;
                }
                case LibraryChange::PlaylistSelection:
                    m_connections = result.connections;
                    m_sources     = result.sources;
                    break;
                case LibraryChange::None:
                    break;
            }
        }

        request->promise.addResult(std::move(result));
        request->promise.finish();
    }
}

LibraryManager::LibraryManager(DbConnectionPoolPtr dbPool, SettingsManager* /*settings*/, QObject* parent)
    : QObject{parent}
    , p{std::make_unique<LibraryManagerPrivate>(this, std::move(dbPool))}
{
    reset();
}

LibraryManager::~LibraryManager()
{
    p->m_executor.shutdown();
}

void LibraryManager::reset()
{
    assertMainThread();

    p->dispatch([](LibraryState& state, const DbConnectionProvider&) {
        if(!state.load()) {
            return LibraryResult{};
        }
        return LibraryResult{.success     = true,
                             .change      = LibraryChange::Reset,
                             .libraries   = state.libraries,
                             .sources     = state.sources,
                             .connections = state.connections};
    });
    finishPendingUpdates();
}

void LibraryManager::finishPendingUpdates()
{
    assertMainThread();

    while(!p->m_pending.empty()) {
        p->m_pending.back()->work.waitForFinished();
        p->applyReady();
    }
}

const LibraryInfoMap& LibraryManager::allLibraries() const
{
    assertMainThread();

    return p->m_libraries;
}

QFuture<int> LibraryManager::addLibrary(const QString& path, const QString& name)
{
    assertMainThread();

    return p->dispatch([path, name](LibraryState& state, const DbConnectionProvider&) { return state.add(path, name); })
        ->promise.future()
        .then([](const LibraryResult& result) { return result.success ? result.library.id : -1; });
}

QFuture<std::vector<int>> LibraryManager::saveSources(const LibraryConnectionInfo& connection,
                                                      const std::vector<LibrarySourceSelection>& libraries,
                                                      const AccountStore::Values& credentials)
{
    assertMainThread();

    std::set<int> ids;
    for(const auto& library : libraries) {
        if(library.libraryId >= 0) {
            ids.insert(library.libraryId);
        }
    }

    if(const auto existing = p->m_connections.find(connection.uuid);
       existing != p->m_connections.end()
       && (existing->second != connection || existing->second.credentials != credentials)) {
        for(const auto& [id, source] : p->m_sources) {
            if(source.connection.uuid == connection.uuid) {
                ids.insert(id);
            }
        }
    }
    return p
        ->changeSources(ids,
                        [=](LibraryState& state, const DbConnectionProvider& provider) {
                            return state.saveSources(connection, libraries, credentials, provider);
                        })
        .then([](const LibraryResult& result) { return result.saved; });
}

QFuture<bool> LibraryManager::stopPlaylistSync(const QString& uuid, const QString& playlistId)
{
    assertMainThread();

    // Update the latest selection on the database worker so bulk removals accumulate
    // without restarting the sources or rescanning the connection’s libraries

    return p
        ->dispatch([uuid, playlistId](LibraryState& state, const DbConnectionProvider&) -> LibraryResult {
            if(!state.ensureLoaded() || !state.connections.contains(uuid)) {
                return {};
            }

            auto connection = state.connections.at(uuid);
            auto selection  = LibraryPlaylistSelection::read(connection.configuration);
            if(selection.includeByDefault) {
                selection.ids.insert(playlistId);
            }
            else {
                selection.ids.erase(playlistId);
            }
            selection.write(connection.configuration);
            if(!state.database.saveConnection(connection)) {
                return {};
            }

            state.connections.at(uuid) = connection;
            for(auto& source : state.sources | std::views::values) {
                if(source.connection.uuid == uuid) {
                    source.connection = connection;
                }
            }
            return {.success     = true,
                    .change      = LibraryChange::PlaylistSelection,
                    .sources     = state.sources,
                    .connections = state.connections};
        })
        ->promise.future()
        .then([](const LibraryResult& result) { return result.success; });
}

void LibraryManager::setSourceScanCanceller(std::function<QFuture<void>(int)> cancel)
{
    p->m_cancelScans = std::move(cancel);
}

QFuture<bool> LibraryManager::removeLibrary(int id, bool removeUnusedConnection)
{
    assertMainThread();

    p->applyReady();
    const auto info = libraryInfo(id);
    if(info) {
        Q_EMIT libraryAboutToBeRemoved(*info);
    }
    if(p->m_sources.contains(id)) {
        return p
            ->changeSources({id},
                            [id, removeUnusedConnection](LibraryState& state, const DbConnectionProvider& provider) {
                                return state.remove(id, provider, removeUnusedConnection);
                            })
            .then([](const LibraryResult& result) { return result.success; });
    }
    return p
        ->dispatch([id, exists = info.has_value()](LibraryState& state, const DbConnectionProvider& provider) {
            return exists ? state.remove(id, provider) : LibraryResult{};
        })
        ->promise.future()
        .then([](const LibraryResult& result) { return result.success; });
}

QFuture<bool> LibraryManager::renameLibrary(int id, const QString& name)
{
    assertMainThread();

    return p->dispatch([id, name](LibraryState& state, const DbConnectionProvider&) { return state.rename(id, name); })
        ->promise.future()
        .then([](const LibraryResult& result) { return result.success; });
}

void LibraryManager::updateLibraryStatus(const LibraryInfo& library)
{
    assertMainThread();

    if(!hasLibrary(library.id)) {
        return;
    }
    p->m_libraries.at(library.id).status = library.status;
    const auto updated                   = p->m_libraries.at(library.id);
    Q_EMIT libraryStatusChanged(updated);
}

bool LibraryManager::hasLibrary() const
{
    assertMainThread();

    return !p->m_libraries.empty();
}

bool LibraryManager::hasLibrary(int id) const
{
    assertMainThread();

    return p->m_libraries.contains(id);
}

std::vector<LibraryConnectionInfo> LibraryManager::connections(const QString& providerId) const
{
    assertMainThread();

    std::vector<LibraryConnectionInfo> result;
    for(const auto& connection : p->m_connections | std::views::values) {
        if(connection.providerId == providerId) {
            result.push_back(connection);
        }
    }
    return result;
}

AccountStore::Values LibraryManager::connectionCredentials(const QString& uuid) const
{
    assertMainThread();

    const auto it = p->m_connections.find(uuid);
    return it == p->m_connections.end() ? AccountStore::Values{} : it->second.credentials;
}

std::optional<LibrarySourceInfo> LibraryManager::sourceInfo(int id) const
{
    assertMainThread();

    if(const auto it = p->m_sources.find(id); it != p->m_sources.end()) {
        LibrarySourceInfo source{it->second};
        source.library = p->m_libraries.at(id);
        return source;
    }
    return {};
}

std::shared_ptr<LibrarySourceRegistry> LibraryManager::sourceRegistry() const
{
    return p->m_sourcesRegistry;
}

std::optional<LibraryInfo> LibraryManager::findLibraryByPath(const QString& path) const
{
    assertMainThread();

    const auto it = std::ranges::find_if(std::as_const(p->m_libraries),
                                         [path](const auto& info) { return info.second.path == path; });
    if(it != p->m_libraries.cend()) {
        return it->second;
    }
    return {};
}

std::optional<LibraryInfo> LibraryManager::libraryInfo(int id) const
{
    assertMainThread();

    if(hasLibrary(id)) {
        return p->m_libraries.at(id);
    }
    return {};
}

QFuture<std::optional<LibraryExclusions>> LibraryManager::exclusions(int id) const
{
    assertMainThread();

    return p->dispatch([id](LibraryState& state, const DbConnectionProvider&) { return state.exclusions(id); })
        ->promise.future()
        .then([](const LibraryResult& result) { return result.exclusions; });
}

QFuture<bool> LibraryManager::setExclusions(int id, const LibraryExclusions& exclusions)
{
    assertMainThread();

    return p
        ->dispatch([id, exclusions](LibraryState& state, const DbConnectionProvider&) {
            return state.setExclusions(id, exclusions);
        })
        ->promise.future()
        .then([](const LibraryResult& result) { return result.success; });
}

QFuture<bool> LibraryManager::addExclusions(int id, const LibraryExclusions& exclusions)
{
    assertMainThread();

    return p
        ->dispatch([id, exclusions](LibraryState& state, const DbConnectionProvider&) {
            auto current = state.exclusions(id).exclusions;
            if(!current) {
                return LibraryResult{};
            }
            current->files.insert(exclusions.files.cbegin(), exclusions.files.cend());
            current->folders.insert(exclusions.folders.cbegin(), exclusions.folders.cend());
            return state.setExclusions(id, *current);
        })
        ->promise.future()
        .then([](const LibraryResult& result) { return result.success; });
}
} // namespace Fooyin

#include "moc_librarymanager.cpp"
