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

#include <QSqlDatabase>
#include <QSqlError>

namespace Fooyin {
//! SQL transaction scope. Nested scopes must finish in reverse construction order.
class FYUTILS_EXPORT DbTransaction
{
public:
    enum class Mode : uint8_t
    {
        //!< Use a savepoint, allowing nested scopes.
        Deferred = 0,
        //!< Reserve SQLite write access. Only valid for the outermost scope.
        Immediate,
    };

    explicit DbTransaction(const QSqlDatabase& database);
    DbTransaction(const QSqlDatabase& database, Mode mode);
    ~DbTransaction();

    DbTransaction(DbTransaction&& other) noexcept;

    DbTransaction(const DbTransaction& other)            = delete;
    DbTransaction& operator=(const DbTransaction& other) = delete;
    DbTransaction& operator=(DbTransaction&& other)      = delete;

    explicit operator bool() const;
    [[nodiscard]] QSqlError lastError() const;

    bool commit();
    bool rollback();

private:
    bool execute(const QString& statement);
    bool checkActive();

    QSqlDatabase m_database;
    QString m_savepoint;
    QSqlError m_lastError;
    bool m_isActive;
};
} // namespace Fooyin
