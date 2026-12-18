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

#include <utils/database/dbquery.h>

#include <QLoggingCategory>
#include <QRegularExpression>
#include <QSqlError>

Q_LOGGING_CATEGORY(DB_QRY, "fy.db")

using namespace Qt::StringLiterals;

namespace {
bool prepareQuery(QSqlQuery& query, const QString& statement)
{
    if(query.isActive()) {
        return false;
    }

    query.setForwardOnly(true);

    return query.prepare(statement);
}

QString lastExecutedQuery(const QSqlQuery& query)
{
    QString sql            = query.executedQuery();
    const auto boundValues = query.boundValues();

    static const QRegularExpression placeholderPattern{u"(:\\w+)"_s};
    QRegularExpressionMatchIterator it = placeholderPattern.globalMatch(sql);

    int valueIndex{0};
    while(it.hasNext() && valueIndex < boundValues.size()) {
        const QRegularExpressionMatch match = it.next();
        const QString placeholder           = match.captured(1);
        const QString value                 = boundValues.at(valueIndex).toString();

        if(!value.isEmpty()) {
            const QRegularExpression exactPlaceholderPattern{QRegularExpression::escape(placeholder) + "\\b"_L1};
            sql.replace(exactPlaceholderPattern, value);
        }

        ++valueIndex;
    }

    return sql;
}
} // namespace

namespace Fooyin {
DbQuery::DbQuery()
    : m_status{Status::None}
{ }

DbQuery::DbQuery(const QSqlDatabase& database, const QString& statement)
    : m_query{database}
    , m_status{Status::None}
{
    if(prepareQuery(m_query, statement)) {
        m_status = Status::Prepared;
    }
    else if(lastError().isValid() && lastError().type() != QSqlError::NoError) {
        if(lastError().databaseText().startsWith(u"duplicate column name: "_s)) {
            // Re-applying previous migration
            m_status = Status::Ignored;
        }
        else {
            qCWarning(DB_QRY) << "Failed to prepare" << statement << ":" << lastError();
            m_status = Status::Error;
        }
    }
}

DbQuery::Status DbQuery::status() const
{
    return m_status;
}

QSqlError DbQuery::lastError() const
{
    return m_query.lastError();
}

void DbQuery::bindValue(const QString& placeholder, const QVariant& value)
{
    m_query.bindValue(placeholder, value);
}

bool DbQuery::exec()
{
    return execImpl(false);
}

bool DbQuery::execSensitive()
{
    return execImpl(true);
}

bool DbQuery::execImpl(bool sensitive)
{
    if(m_query.exec()) {
        m_status = Status::Success;
        return true;
    }

    if(sensitive) {
        qCWarning(DB_QRY) << "Failed to execute" << m_query.lastQuery()
                          << "error code:" << lastError().nativeErrorCode();
    }
    else {
        qCWarning(DB_QRY) << "Failed to execute" << lastExecutedQuery(m_query) << ":" << lastError();
    }

    m_status = Status::Error;
    return false;
}

QString DbQuery::executedQuery() const
{
    return m_query.executedQuery();
}

int DbQuery::numRowsAffected() const
{
    return m_query.numRowsAffected();
}

QVariant DbQuery::lastInsertId() const
{
    return m_query.lastInsertId();
}

bool DbQuery::next()
{
    return m_query.next();
}

QVariant DbQuery::value(int index) const
{
    return m_query.value(index);
}
} // namespace Fooyin
