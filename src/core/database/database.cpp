/*
 * Fooyin
 * Copyright © 2023, Luke Taylor <luket@pm.me>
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

#include "database.h"

#include "dbschema.h"

#include <utils/fypaths.h>

#include <QLoggingCategory>

Q_LOGGING_CATEGORY(DATABASE, "fy.db")

using namespace Qt::StringLiterals;

constexpr auto CurrentSchemaVersion = 25;

namespace {
Fooyin::DbConnection::DbParams dbConnectionParams()
{
    Fooyin::DbConnection::DbParams params;
    params.type           = u"QSQLITE"_s;
    params.connectOptions = u"QSQLITE_OPEN_URI"_s;
    params.filePath       = Fooyin::Utils::sharePath() + u"/fooyin.db"_s;

    return params;
}
} // namespace

namespace Fooyin {
Database::Database(QObject* parent)
    : Database{DbConnectionPool::create(dbConnectionParams(), u"fooyin"_s), parent}
{ }

Database::Database(DbConnectionPoolPtr dbPool, QObject* parent)
    : QObject{parent}
    , m_dbPool{std::move(dbPool)}
    , m_executor{m_dbPool}
    , m_status{Status::Ok}
    , m_previousRevision{0}
    , m_currentRevision{0}
{
    initSchema();
}

DbConnectionPoolPtr Database::connectionPool() const
{
    return m_dbPool;
}

DbExecutor& Database::executor()
{
    return m_executor;
}

Database::Status Database::status() const
{
    return m_status;
}

int Database::currentRevision() const
{
    return m_currentRevision;
}

int Database::previousRevision() const
{
    return m_previousRevision;
}

bool Database::initSchema()
{
    struct SchemaState
    {
        Status status{Status::ConnectionError};
        int previousRevision{0};
        int currentRevision{0};
    };

    const auto state = m_executor
                           .submit([](const DbConnectionProvider& provider) {
                               SchemaState result;
                               if(!provider.db().isOpen()) {
                                   qCWarning(DATABASE) << "Unable to initialise the database on its worker";
                                   return result;
                               }
                               DbSchema schema{provider};
                               result.previousRevision = schema.currentVersion();

                               switch(schema.upgradeDatabase(CurrentSchemaVersion, u"://dbschema.xml"_s)) {
                                   case DbSchema::UpgradeResult::Success:
                                   case DbSchema::UpgradeResult::IsCurrent:
                                   case DbSchema::UpgradeResult::BackwardsCompatible:
                                       result.status = Status::Ok;
                                       break;
                                   case DbSchema::UpgradeResult::Error:
                                       result.status = Status::SchemaError;
                                       break;
                                   case DbSchema::UpgradeResult::Failed:
                                       result.status = Status::DbError;
                                       break;
                                   case DbSchema::UpgradeResult::Incompatible:
                                       result.status = Status::Incompatible;
                                       break;
                               }
                               result.currentRevision = schema.currentVersion();
                               return result;
                           })
                           .onFailed([] {
                               qCWarning(DATABASE) << "Unable to initialise the database on its worker";
                               return SchemaState{};
                           })
                           .result();

    m_previousRevision = state.previousRevision;
    m_currentRevision  = state.currentRevision;
    changeStatus(state.status);
    return state.status == Status::Ok;
}

void Database::changeStatus(Status status)
{
    m_status = status;
    Q_EMIT statusChanged(status);
}
} // namespace Fooyin
