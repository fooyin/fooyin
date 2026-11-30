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

#include "wavebarcache.h"

#include "wavebardatabase.h"

#include <QLoggingCategory>
#include <QThread>

Q_DECLARE_LOGGING_CATEGORY(WAVEBAR)

namespace Fooyin::WaveBar {
namespace {
template <typename Func>
auto databaseTask(Func task)
{
    return [task = std::move(task)](const DbConnectionProvider& provider) {
        WaveBarDatabase database;
        database.initialise(provider);
        return task(database);
    };
}
} // namespace

WaveBarCache::WaveBarCache(DbConnectionPoolPtr dbPool)
    : m_generation{0}
    , m_dbExecutor{std::move(dbPool)}
{
    m_dbExecutor.submit(databaseTask([](const WaveBarDatabase& database) { database.initialiseDatabase(); }))
        .onFailed([] { qCWarning(WAVEBAR) << "Unable to initialise waveform cache"; });
}

WaveBarCache::~WaveBarCache()
{
    m_dbExecutor.shutdown();
}

uint64_t WaveBarCache::generation() const
{
    Q_ASSERT(QThread::currentThread() == thread());
    return m_generation.load(std::memory_order_acquire);
}

QFuture<bool> WaveBarCache::existsInCache(QString key, uint64_t generation)
{
    return m_dbExecutor
        .submit(databaseTask([this, key = std::move(key), generation](const WaveBarDatabase& database) {
            return generation == m_generation.load(std::memory_order_acquire) && database.existsInCache(key);
        }))
        .onFailed([] {
            qCWarning(WAVEBAR) << "Unable to query waveform cache";
            return false;
        });
}

QFuture<QByteArray> WaveBarCache::loadCachedData(QString key, uint64_t generation)
{
    return m_dbExecutor
        .submit(databaseTask([this, key = std::move(key), generation](const WaveBarDatabase& database) {
            return generation == m_generation.load(std::memory_order_acquire) ? database.loadCachedData(key)
                                                                              : QByteArray{};
        }))
        .onFailed([] {
            qCWarning(WAVEBAR) << "Unable to read waveform cache";
            return QByteArray{};
        });
}

QFuture<bool> WaveBarCache::storeInCache(QString key, QByteArray data, uint64_t generation)
{
    return m_dbExecutor
        .submit(databaseTask(
            [this, key = std::move(key), data = std::move(data), generation](const WaveBarDatabase& database) {
                return generation != m_generation.load(std::memory_order_acquire) || database.storeInCache(key, data);
            }))
        .onFailed([] {
            qCWarning(WAVEBAR) << "Unable to store waveform data";
            return false;
        });
}

QFuture<bool> WaveBarCache::removeFromCache(QString key, uint64_t generation)
{
    return m_dbExecutor
        .submit(databaseTask([this, key = std::move(key), generation](const WaveBarDatabase& database) {
            return generation != m_generation.load(std::memory_order_acquire) || database.removeFromCache(key);
        }))
        .onFailed([] {
            qCWarning(WAVEBAR) << "Unable to remove waveform data";
            return false;
        });
}

QFuture<bool> WaveBarCache::removeFromCache(QStringList keys)
{
    return m_dbExecutor
        .submit(databaseTask(
            [keys = std::move(keys)](const WaveBarDatabase& database) { return database.removeFromCache(keys); }))
        .onFailed([] {
            qCWarning(WAVEBAR) << "Unable to remove waveform data";
            return false;
        });
}

QFuture<bool> WaveBarCache::clearCache()
{
    Q_ASSERT(QThread::currentThread() == thread());
    m_generation.fetch_add(1, std::memory_order_acq_rel);
    return m_dbExecutor.submit(databaseTask([](const WaveBarDatabase& database) { return database.clearCache(); }))
        .onFailed([] {
            qCWarning(WAVEBAR) << "Unable to clear waveform cache";
            return false;
        });
}
} // namespace Fooyin::WaveBar
