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

#include <utils/database/dbexecutor.h>

#include <utils/database/dbconnectionhandler.h>

#include <QObject>
#include <QThread>

#include <mutex>

namespace Fooyin {
namespace {
class DbExecutorWorker : public QObject
{
public:
    explicit DbExecutorWorker(DbConnectionPoolPtr dbPool)
        : m_dbPool{std::move(dbPool)}
        , m_provider{m_dbPool}
    { }

    ~DbExecutorWorker() override
    {
        Q_ASSERT(QThread::currentThread() == thread());
    }

    void initialise()
    {
        m_connection = std::make_unique<DbConnectionHandler>(m_dbPool);
    }

    void execute(MoveOnlyFunction<void(const DbConnectionProvider&)> task)
    {
        task(m_provider);
    }

private:
    DbConnectionPoolPtr m_dbPool;
    DbConnectionProvider m_provider;
    std::unique_ptr<DbConnectionHandler> m_connection;
};
} // namespace

class DbExecutorPrivate
{
public:
    explicit DbExecutorPrivate(DbConnectionPoolPtr dbPool)
        : m_dbPool{std::move(dbPool)}
        , m_worker{new DbExecutorWorker(m_dbPool)}
    {
        m_worker->moveToThread(&m_thread);
        QObject::connect(&m_thread, &QThread::started, m_worker, &DbExecutorWorker::initialise);
        QObject::connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
        m_thread.start();
    }

    DbConnectionPoolPtr m_dbPool;
    QThread m_thread;
    DbExecutorWorker* m_worker;
    std::mutex m_mutex;
    bool m_stopping{false};
};

DbExecutor::DbExecutor(DbConnectionPoolPtr dbPool)
    : p{std::make_unique<DbExecutorPrivate>(std::move(dbPool))}
{ }

DbExecutor::~DbExecutor()
{
    shutdown();
}

void DbExecutor::shutdown()
{
    Q_ASSERT(QThread::currentThread() == p->m_thread.thread());

    {
        const std::scoped_lock lock{p->m_mutex};
        if(!p->m_stopping) {
            p->m_stopping = true;
            QMetaObject::invokeMethod(p->m_worker, [] { QThread::currentThread()->quit(); }, Qt::QueuedConnection);
        }
    }
    p->m_thread.wait();
}

void DbExecutor::enqueue(MoveOnlyFunction<void(const DbConnectionProvider&)> task)
{
    const std::scoped_lock lock{p->m_mutex};
    if(p->m_stopping) {
        return;
    }
    QMetaObject::invokeMethod(
        p->m_worker, [worker = p->m_worker, task = std::move(task)]() mutable { worker->execute(std::move(task)); },
        Qt::QueuedConnection);
}
} // namespace Fooyin
