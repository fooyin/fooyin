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

#include "fileaccesscoordinator.h"

#include <QMetaMethod>
#include <QThread>

#include <chrono>

namespace Fooyin {
FileAccessCoordinator::Lock::Lock(FileAccessCoordinator* coordinator, QString key, Access access)
    : m_coordinator{coordinator}
    , m_key{std::move(key)}
    , m_access{access}
{ }

FileAccessCoordinator::Lock::~Lock()
{
    m_coordinator->release(m_key, m_access);
}

std::unique_ptr<FileAccessCoordinator::Lock> FileAccessCoordinator::acquire(const QString& key, Access access,
                                                                            std::stop_token token)
{
    std::unique_lock lock{m_mutex};

    auto& file       = m_files[key];
    const bool write = access == Access::Write;
    auto* caller     = QThread::currentThread();

    const auto available = [&] {
        if(file.writing) {
            return false;
        }
        const bool reserved = m_requested == key;
        if(access == Access::Playback) {
            return !reserved || m_phase != Phase::Granted;
        }
        if(reserved && (caller != m_worker || m_phase != Phase::Granted)) {
            return false;
        }
        return write ? !file.readers && !file.playback : reserved || !file.writersWaiting;
    };

    const bool canWait = access != Access::Playback && caller != thread() && (m_requested != key || caller != m_worker);
    if(canWait && !available() && !(write && file.playback)) {
        ++file.waiting;
        file.writersWaiting += write;
        m_changed.wait_for(lock, token, std::chrono::seconds{2}, available);
        file.writersWaiting -= write;
        --file.waiting;
        m_changed.notify_all();
    }

    if(token.stop_requested() || !available()) {
        prune(key, file);
        return {};
    }

    file.readers += access == Access::Read;
    file.playback += access == Access::Playback;
    file.writing = write;
    return std::make_unique<Lock>(this, key, access);
}

bool FileAccessCoordinator::hasPlaybackHandle(const QString& key) const
{
    const std::scoped_lock lock{m_mutex};
    const auto it = m_files.find(key);
    return it != m_files.end() && it->second.playback > 0;
}

bool FileAccessCoordinator::canSuspendPlayback() const
{
    return isSignalConnected(QMetaMethod::fromSignal(&FileAccessCoordinator::suspendRequested));
}

void FileAccessCoordinator::requestWrite(const QString& key)
{
    std::unique_lock lock{m_mutex};

    Q_ASSERT(m_phase == Phase::Idle);

    m_phase     = Phase::Waiting;
    m_requested = key;
    m_worker    = QThread::currentThread();

    if(startSuspension(key, m_files[key])) {
        lock.unlock();
        Q_EMIT suspendRequested(key);
    }
}

void FileAccessCoordinator::playbackSuspended()
{
    std::unique_lock lock{m_mutex};

    if(m_phase != Phase::Suspending) {
        return;
    }

    const bool granted = !m_files.at(m_requested).playback;
    m_phase            = granted ? Phase::Granted : Phase::Resuming;

    lock.unlock();
    if(granted) {
        Q_EMIT writeGranted();
    }
    else {
        Q_EMIT resumeRequested();
    }
}

void FileAccessCoordinator::finishWrite()
{
    {
        const std::scoped_lock lock{m_mutex};
        m_phase = Phase::Resuming;
    }
    Q_EMIT resumeRequested();
}

void FileAccessCoordinator::playbackReleased()
{
    {
        const std::scoped_lock lock{m_mutex};
        const auto key = std::exchange(m_requested, {});
        m_worker       = nullptr;
        m_phase        = Phase::Idle;
        if(!key.isEmpty()) {
            prune(key, m_files.at(key));
        }
    }
    m_changed.notify_all();
    Q_EMIT writeReleased();
}

void FileAccessCoordinator::release(const QString& key, Access access)
{
    std::unique_lock lock{m_mutex};

    auto& file = m_files.at(key);
    file.readers -= access == Access::Read;
    file.playback -= access == Access::Playback;
    if(access == Access::Write) {
        file.writing = false;
    }

    const bool playbackClosed = access == Access::Playback && file.playback == 0;
    const bool suspend        = startSuspension(key, file);
    prune(key, file);
    lock.unlock();
    m_changed.notify_all();
    if(playbackClosed) {
        Q_EMIT playbackFileClosed();
    }
    if(suspend) {
        Q_EMIT suspendRequested(key);
    }
}

void FileAccessCoordinator::prune(const QString& key, const File& file)
{
    if(!file.readers && !file.playback && !file.writing && !file.waiting && key != m_requested) {
        m_files.erase(key);
    }
}

bool FileAccessCoordinator::startSuspension(const QString& key, const File& file)
{
    if(key != m_requested || m_phase != Phase::Waiting || file.readers || file.writing) {
        return false;
    }
    m_phase = Phase::Suspending;
    return true;
}
} // namespace Fooyin

#include "moc_fileaccesscoordinator.cpp"
