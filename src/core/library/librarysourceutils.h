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

#include <QCoreApplication>
#include <QFuture>
#include <QThread>

#include <chrono>
#include <condition_variable>
#include <expected>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>

namespace Fooyin {
class LibrarySourceCancellation
{
public:
    LibrarySourceCancellation(std::stop_token worker, std::stop_token source)
        : m_worker{worker, Stop{m_stop}}
        , m_source{source, Stop{m_stop}}
    { }

    [[nodiscard]] std::stop_token token() const
    {
        return m_stop.get_token();
    }

    void cancel()
    {
        m_stop.request_stop();
    }

private:
    struct Stop
    {
        std::stop_source source;

        void operator()()
        {
            source.request_stop();
        }
    };

    std::stop_source m_stop;
    std::stop_callback<Stop> m_worker;
    std::stop_callback<Stop> m_source;
};

//! Worker-only bridge. A cancelled/timed-out operation never requires event delivery on this thread.
template <typename T>
std::expected<T, QString> waitForLibrarySource(QFuture<T> future, std::stop_token token,
                                               std::chrono::milliseconds timeout = std::chrono::seconds{30})
{
    if(const auto* app = QCoreApplication::instance();
       app && app->thread() == QThread::currentThread() && !future.isFinished()) {
        future.cancel();
        return std::unexpected(QCoreApplication::translate("LibrarySource", "The operation requires a worker thread."));
    }

    struct State
    {
        std::mutex mutex;
        std::condition_variable_any ready;
        std::optional<T> result;
        bool finished{false};
    };
    auto state = std::make_shared<State>();

    const auto finish = [state]() {
        {
            const std::scoped_lock lock{state->mutex};
            state->finished = true;
        }
        state->ready.notify_all();
    };

    future
        .then(QtFuture::Launch::Sync,
              [state, finish](const T& result) {
                  {
                      const std::scoped_lock lock{state->mutex};
                      state->result = result;
                  }
                  finish();
              })
        .onCanceled(finish)
        .onFailed(finish);

    std::unique_lock lock{state->mutex};
    if(!state->ready.wait_until(lock, token, std::chrono::steady_clock::now() + timeout,
                                [&state] { return state->finished; })) {
        lock.unlock();
        future.cancel();
        return std::unexpected(
            QCoreApplication::translate("LibrarySource", "Library source operation was cancelled or timed out."));
    }
    if(!state->result) {
        return std::unexpected(QCoreApplication::translate("LibrarySource", "Library source operation failed."));
    }
    return std::move(*state->result);
}
} // namespace Fooyin
