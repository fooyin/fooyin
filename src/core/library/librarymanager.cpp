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

#include "database/librarydatabase.h"
#include "database/trackdatabase.h"

#include <utils/database/dbexecutor.h>
#include <utils/database/dbtransaction.h>
#include <utils/fileutils.h>
#include <utils/helpers.h>

#include <QCoreApplication>
#include <QLoggingCategory>
#include <QPromise>
#include <QThread>

#include <deque>
#include <functional>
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
    if(path.isEmpty()) {
        return false;
    }

    return std::ranges::all_of(std::as_const(libraries), [libraryId, path](const auto& info) {
        return (info.second.id != libraryId && !Utils::File::isSamePath(info.second.path, path)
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
    Exclusions
};

struct LibraryResult
{
    bool success{false};
    LibraryChange change{LibraryChange::None};
    LibraryInfo library{};
    LibraryInfoMap libraries{};
    std::set<int> tracksRemoved{};
    std::optional<LibraryExclusions> exclusions{};
};

struct LibraryState
{
    LibraryDatabase database;
    LibraryInfoMap libraries{};
    bool loaded{false};

    bool load()
    {
        loaded = false;

        LibraryInfoMap next;
        if(!database.getAllLibraries(next)) {
            qCWarning(LIBRARY_MANAGER) << "Could not load libraries";
            return false;
        }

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

    LibraryResult remove(int id, const DbConnectionProvider& provider)
    {
        if(!ensureLoaded() || !libraries.contains(id)) {
            return {};
        }

        DbTransaction transaction{provider.db()};
        if(!transaction) {
            return {};
        }

        TrackDatabase tracks;
        tracks.initialise(provider);
        auto removed = tracks.deleteLibraryTracksChecked(id);
        if(!removed || !database.removeLibrary(id) || !transaction.commit()) {
            return {};
        }

        auto info = libraries.at(id);
        libraries.erase(id);
        return {.success       = true,
                .change        = LibraryChange::Removed,
                .library       = std::move(info),
                .tracksRemoved = std::move(*removed)};
    }

    LibraryResult rename(int id, const QString& name)
    {
        if(!ensureLoaded() || !libraries.contains(id)) {
            return {};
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
    explicit LibraryManagerPrivate(LibraryManager* self, DbConnectionPoolPtr dbPool)
        : m_self{self}
        , m_executor{std::move(dbPool)}
        , m_state{std::make_shared<LibraryState>()}
    { }

    std::shared_ptr<LibraryRequest>
    dispatch(std::function<LibraryResult(LibraryState&, const DbConnectionProvider&)> task)
    {
        auto request  = std::make_shared<LibraryRequest>();
        request->work = m_executor
                            .submit([state = m_state, task = std::move(task)](const DbConnectionProvider& provider) {
                                state->database.initialise(provider);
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

    void applyReady()
    {
        while(!m_pending.empty() && m_pending.front()->work.isFinished()) {
            const auto request = m_pending.front();
            m_pending.pop_front();

            auto result = request->work.result();
            if(result.success) {
                switch(result.change) {
                    case LibraryChange::Reset:
                        m_libraries = result.libraries;
                        Q_EMIT m_self->librariesChanged();
                        break;
                    case LibraryChange::Added:
                        result.library.status = LibraryInfo::Status::Initialised;
                        m_libraries.emplace(result.library.id, result.library);
                        Q_EMIT m_self->libraryAdded(result.library);
                        Q_EMIT m_self->librariesChanged();
                        break;
                    case LibraryChange::Removed:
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
                    case LibraryChange::None:
                        break;
                }
            }
            request->promise.addResult(std::move(result));
            request->promise.finish();
        }
    }

    LibraryManager* m_self;
    DbExecutor m_executor;
    std::shared_ptr<LibraryState> m_state;
    std::deque<std::shared_ptr<LibraryRequest>> m_pending;
    LibraryInfoMap m_libraries;
};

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
        return LibraryResult{.success = true, .change = LibraryChange::Reset, .libraries = state.libraries};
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

QFuture<bool> LibraryManager::removeLibrary(int id)
{
    assertMainThread();

    p->applyReady();
    const auto info = libraryInfo(id);
    if(info) {
        Q_EMIT libraryAboutToBeRemoved(*info);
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
