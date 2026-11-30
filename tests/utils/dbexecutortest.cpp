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

#include <utils/database/dbexecutor.h>

#include <QCoreApplication>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QThread>

#include <gtest/gtest.h>

#include <atomic>
#include <expected>
#include <memory>
#include <semaphore>
#include <thread>
#include <vector>

using namespace Qt::StringLiterals;

namespace Fooyin::Testing {
namespace {
struct TaskFailure
{ };

std::expected<std::vector<int>, QSqlError> readValues(const DbConnectionProvider& provider)
{
    QSqlQuery query{provider.db()};
    if(!query.exec(u"SELECT Value FROM TestValues ORDER BY Value"_s)) {
        return std::unexpected{query.lastError()};
    }

    std::vector<int> values;
    while(query.next()) {
        values.push_back(query.value(0).toInt());
    }
    if(query.lastError().isValid()) {
        return std::unexpected{query.lastError()};
    }
    return values;
}
} // namespace

class DbExecutorTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(m_tempDir.isValid());
        static std::atomic_int nextPool{0};
        DbConnection::DbParams params;
        params.type     = u"QSQLITE"_s;
        params.filePath = m_tempDir.filePath(u"executor.db"_s);
        m_pool          = DbConnectionPool::create(params, u"fooyin-dbexecutor-test-%1"_s.arg(nextPool.fetch_add(1)));
        m_executor      = std::make_unique<DbExecutor>(m_pool);
        ASSERT_TRUE(m_executor
                        ->submit([](const DbConnectionProvider& provider) {
                            QSqlQuery query{provider.db()};
                            return query.exec(u"CREATE TABLE TestValues (Value INTEGER PRIMARY KEY)"_s);
                        })
                        .result());
    }

    void TearDown() override
    {
        m_executor.reset();
        m_pool.reset();
    }

    QTemporaryDir m_tempDir;
    DbConnectionPoolPtr m_pool;
    std::unique_ptr<DbExecutor> m_executor;
};

TEST_F(DbExecutorTest, TasksUseOneConnectionOffTheOwningThread)
{
    struct Snapshot
    {
        QThread* thread;
        QString connectionName;
        bool open;
    };

    auto snapshot = [](const DbConnectionProvider& provider) {
        const auto database = provider.db();
        return Snapshot{
            .thread = QThread::currentThread(), .connectionName = database.connectionName(), .open = database.isOpen()};
    };

    EXPECT_FALSE(m_pool->hasThreadConnection());
    const auto first  = m_executor->submit(snapshot).result();
    const auto second = m_executor->submit(snapshot).result();
    EXPECT_NE(first.thread, QThread::currentThread());
    EXPECT_EQ(first.thread, second.thread);
    EXPECT_TRUE(first.open);
    EXPECT_TRUE(second.open);
    EXPECT_FALSE(first.connectionName.isEmpty());
    EXPECT_EQ(first.connectionName, second.connectionName);
    EXPECT_FALSE(m_pool->hasThreadConnection());
}

TEST_F(DbExecutorTest, ShutdownDrainsTasksInSubmissionOrder)
{
    std::binary_semaphore allowWrites{0};
    auto blocked = m_executor->submit([&allowWrites](const DbConnectionProvider&) { allowWrites.acquire(); });

    std::vector<QFuture<int>> inserted;
    for(int i{0}; i < 8; ++i) {
        inserted.push_back(m_executor->submit([](const DbConnectionProvider& provider) {
            QSqlQuery query{provider.db()};
            EXPECT_TRUE(query.exec(u"INSERT INTO TestValues DEFAULT VALUES"_s));
            return query.lastInsertId().toInt();
        }));
    }

    auto values = m_executor->submit(readValues);
    allowWrites.release();
    m_executor->shutdown();

    EXPECT_TRUE(blocked.isFinished());
    for(size_t i{0}; i < inserted.size(); ++i) {
        EXPECT_TRUE(inserted.at(i).isFinished());
        EXPECT_EQ(inserted.at(i).result(), static_cast<int>(i) + 1);
    }
    const auto result = values.result();
    ASSERT_TRUE(result);
    EXPECT_EQ(*result, (std::vector{1, 2, 3, 4, 5, 6, 7, 8}));
}

TEST_F(DbExecutorTest, CancellingFutureDoesNotDiscardAcceptedWrites)
{
    std::binary_semaphore allowWrites{0};
    auto blocked = m_executor->submit([&allowWrites](const DbConnectionProvider&) { allowWrites.acquire(); });
    auto write   = m_executor->submit([](const DbConnectionProvider& provider) {
        QSqlQuery query{provider.db()};
        EXPECT_TRUE(query.exec(u"INSERT INTO TestValues VALUES (1)"_s));
    });
    write.cancel();

    auto values = m_executor->submit(readValues);
    allowWrites.release();
    m_executor->shutdown();

    EXPECT_TRUE(blocked.isFinished());
    EXPECT_TRUE(write.isFinished());
    EXPECT_TRUE(write.isCanceled());
    const auto result = values.result();
    ASSERT_TRUE(result);
    EXPECT_EQ(*result, (std::vector{1}));
}

TEST_F(DbExecutorTest, SqlFailuresAreReturnedWithoutStoppingLaterTasks)
{
    const auto failure = m_executor
                             ->submit([](const DbConnectionProvider& provider) -> std::expected<int, QSqlError> {
                                 QSqlQuery query{provider.db()};
                                 if(!query.exec(u"INSERT INTO MissingValues DEFAULT VALUES"_s)) {
                                     return std::unexpected{query.lastError()};
                                 }
                                 return query.numRowsAffected();
                             })
                             .result();
    ASSERT_FALSE(failure);
    EXPECT_EQ(failure.error().type(), QSqlError::StatementError);

    ASSERT_TRUE(m_executor
                    ->submit([](const DbConnectionProvider& provider) {
                        QSqlQuery query{provider.db()};
                        return query.exec(u"INSERT INTO TestValues VALUES (1)"_s);
                    })
                    .result());
    const auto values = m_executor->submit(readValues).result();
    ASSERT_TRUE(values);
    EXPECT_EQ(*values, (std::vector{1}));
}

TEST_F(DbExecutorTest, ValueTaskExceptionReachesFutureAndLaterTasksStillRun)
{
    auto failed    = m_executor->submit([](const DbConnectionProvider&) -> int { throw TaskFailure{}; });
    auto following = m_executor->submit([](const DbConnectionProvider&) { return 42; });
    EXPECT_THROW(failed.result(), TaskFailure);
    EXPECT_TRUE(failed.isFinished());
    EXPECT_EQ(following.result(), 42);
}

TEST_F(DbExecutorTest, VoidTaskExceptionReachesFutureAndLaterTasksStillRun)
{
    auto failed    = m_executor->submit([](const DbConnectionProvider&) { throw TaskFailure{}; });
    auto following = m_executor->submit([](const DbConnectionProvider&) { return 42; });
    EXPECT_THROW(failed.waitForFinished(), TaskFailure);
    EXPECT_TRUE(failed.isFinished());
    EXPECT_EQ(following.result(), 42);
}

TEST_F(DbExecutorTest, ExceptionRecoveryRunsBeforeDownstreamContinuation)
{
    std::binary_semaphore allowFailure{0};
    auto blocked   = m_executor->submit([&allowFailure](const DbConnectionProvider&) { allowFailure.acquire(); });
    auto failed    = m_executor->submit([](const DbConnectionProvider&) -> int { throw TaskFailure{}; });
    auto recovered = failed.onFailed([] { return -1; }).then([](int value) { return value == -1; });
    allowFailure.release();
    m_executor->shutdown();

    EXPECT_TRUE(blocked.isFinished());
    EXPECT_TRUE(recovered.isFinished());
    EXPECT_TRUE(recovered.result());
}

TEST_F(DbExecutorTest, FinishedVoidTaskCanRecoverWithoutOwnerEventLoop)
{
    auto failed = m_executor->submit([](const DbConnectionProvider&) { throw TaskFailure{}; });
    EXPECT_THROW(failed.waitForFinished(), TaskFailure);
    ASSERT_TRUE(failed.isFinished());
    bool handled{false};
    auto recovered = failed.onFailed([&handled] { handled = true; }).then([&handled] { return handled; });

    EXPECT_TRUE(recovered.result());
}

TEST_F(DbExecutorTest, ShutdownRemovesConnectionAndRejectsFurtherSubmissions)
{
    const auto connectionName
        = m_executor->submit([](const DbConnectionProvider& provider) { return provider.db().connectionName(); })
              .result();
    ASSERT_TRUE(QSqlDatabase::contains(connectionName));
    m_executor->shutdown();
    m_executor->shutdown();

    EXPECT_FALSE(QSqlDatabase::contains(connectionName));
    auto rejected = m_executor->submit([](const DbConnectionProvider&) { return true; });
    EXPECT_TRUE(rejected.isFinished());
    EXPECT_TRUE(rejected.isCanceled());
}

TEST_F(DbExecutorTest, TasksSubmittedFromAnotherThreadUseTheExecutorThread)
{
    const auto workerThread
        = m_executor->submit([](const DbConnectionProvider&) { return std::this_thread::get_id(); }).result();
    QFuture<std::thread::id> submitted;
    std::thread::id submittingThread;
    {
        const std::jthread producer{[&] {
            submittingThread = std::this_thread::get_id();
            submitted = m_executor->submit([](const DbConnectionProvider&) { return std::this_thread::get_id(); });
        }};
    }

    EXPECT_EQ(submitted.result(), workerThread);
    EXPECT_NE(workerThread, submittingThread);
    EXPECT_NE(workerThread, std::this_thread::get_id());
}
} // namespace Fooyin::Testing

int main(int argc, char* argv[])
{
    const QCoreApplication application{argc, argv};
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
