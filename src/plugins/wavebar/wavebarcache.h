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

#include <utils/database/dbexecutor.h>

#include <QByteArray>
#include <QObject>
#include <QStringList>

#include <atomic>
#include <cstdint>

namespace Fooyin::WaveBar {
class WaveBarCache : public QObject
{
public:
    explicit WaveBarCache(DbConnectionPoolPtr dbPool);
    ~WaveBarCache() override;

    // Capture generation tokens on the owning thread when requesting waveform generation.
    [[nodiscard]] uint64_t generation() const;

    QFuture<bool> existsInCache(QString key, uint64_t generation);
    QFuture<QByteArray> loadCachedData(QString key, uint64_t generation);
    QFuture<bool> storeInCache(QString key, QByteArray data, uint64_t generation);
    QFuture<bool> removeFromCache(QString key, uint64_t generation);
    QFuture<bool> removeFromCache(QStringList keys);
    QFuture<bool> clearCache();

private:
    std::atomic_uint64_t m_generation;
    DbExecutor m_dbExecutor;
};
} // namespace Fooyin::WaveBar
