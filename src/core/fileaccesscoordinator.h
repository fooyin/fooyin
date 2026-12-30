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

#include <QObject>

#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <stop_token>

namespace Fooyin {
class FYCORE_EXPORT FileAccessCoordinator : public QObject
{
    Q_OBJECT

public:
    enum class Access : uint8_t
    {
        Read = 0,
        Playback,
        Write,
    };

    class FYCORE_EXPORT Lock
    {
    public:
        Lock(FileAccessCoordinator* coordinator, QString key, Access access);
        ~Lock();

        Lock(const Lock&)            = delete;
        Lock(Lock&&)                 = delete;
        Lock& operator=(const Lock&) = delete;
        Lock& operator=(Lock&&)      = delete;

    private:
        FileAccessCoordinator* m_coordinator;
        QString m_key;
        Access m_access;
    };

    std::unique_ptr<Lock> acquire(const QString& key, Access access, std::stop_token token = {});

    [[nodiscard]] bool hasPlaybackHandle(const QString& key) const;
    [[nodiscard]] bool canSuspendPlayback() const;
    void requestWrite(const QString& key);
    void playbackSuspended();
    void finishWrite();
    void playbackReleased();

Q_SIGNALS:
    void playbackFileClosed();
    void suspendRequested(const QString& key);
    void resumeRequested();
    void writeGranted();
    void writeReleased();

private:
    enum class Phase : uint8_t
    {
        Idle = 0,
        Waiting,
        Suspending,
        Granted,
        Resuming,
    };

    struct File
    {
        int readers{0};
        int playback{0};
        int waiting{0};
        int writersWaiting{0};
        bool writing{false};
    };

    void release(const QString& key, Access access);
    void prune(const QString& key, const File& file);
    bool startSuspension(const QString& key, const File& file);

    mutable std::mutex m_mutex;
    std::condition_variable_any m_changed;
    std::map<QString, File> m_files;
    QString m_requested;
    QThread* m_worker{nullptr};
    Phase m_phase{Phase::Idle};
};
} // namespace Fooyin
