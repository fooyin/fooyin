/*
 * Fooyin
 * Copyright © 2024, Luke Taylor <luket@pm.me>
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

#include "fyutils_export.h"

#include "dbconnectionprovider.h"

#include <utils/compatutils.h>

#include <QFuture>
#include <QPromise>

#include <exception>
#include <memory>
#include <type_traits>

namespace Fooyin {
class DbExecutorPrivate;

// Runs accepted tasks in submission order on one thread with a persistent connection.
// Tasks must capture snapshots, and must not return database handles or queries.
// Tasks report database failures through their return values.
class FYUTILS_EXPORT DbExecutor
{
public:
    explicit DbExecutor(DbConnectionPoolPtr dbPool);
    ~DbExecutor();

    DbExecutor(const DbExecutor&)            = delete;
    DbExecutor& operator=(const DbExecutor&) = delete;

    // Submission is thread-safe. Cancelling a future doesn't discard an accepted task.
    // Submissions after shutdown return a cancelled future.
    template <typename Func>
    auto submit(Func&& task)
    {
        using Result = std::invoke_result_t<std::decay_t<Func>&, const DbConnectionProvider&>;

        QPromise<Result> promise;
        promise.start();
        auto future = promise.future();

        enqueue([task    = std::forward<Func>(task),
                 promise = std::move(promise)](const DbConnectionProvider& provider) mutable {
            try {
                if constexpr(std::is_void_v<Result>) {
                    task(provider);
                }
                else {
                    promise.addResult(task(provider));
                }
            }
            catch(...) {
                promise.setException(std::current_exception());
            }
            promise.finish();
        });

        return future;
    }

    // Call on the constructing thread. Drains accepted work without main thread callbacks.
    void shutdown();

private:
    void enqueue(MoveOnlyFunction<void(const DbConnectionProvider&)> task);

    std::unique_ptr<DbExecutorPrivate> p;
};
} // namespace Fooyin
