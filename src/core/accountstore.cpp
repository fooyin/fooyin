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

#include <core/accountstore.h>

#include "accountstorage.h"

#include <utils/database/dbexecutor.h>

#include <QLoggingCategory>

Q_LOGGING_CATEGORY(ACCOUNT_STORE, "fy.accounts")

namespace Fooyin {
class AccountStorePrivate
{
public:
    explicit AccountStorePrivate(DbConnectionPoolPtr pool)
        : executor{std::move(pool)}
    { }

    DbExecutor executor;
};

AccountStore::AccountStore(DbConnectionPoolPtr pool)
    : p{std::make_unique<AccountStorePrivate>(std::move(pool))}
{ }

AccountStore::~AccountStore() = default;

std::optional<AccountStore::Values> AccountStore::load(const QString& account, const std::vector<QString>& fields) const
{
    return loadAsync(account, fields).result();
}

bool AccountStore::save(const QString& account, const Values& values) const
{
    return saveAsync(account, values).result();
}

bool AccountStore::remove(const QString& account, const std::vector<QString>& fields) const
{
    return removeAsync(account, fields).result();
}

QFuture<std::optional<AccountStore::Values>> AccountStore::loadAsync(const QString& account,
                                                                     const std::vector<QString>& fields) const
{
    return p->executor
        .submit([account, fields](const DbConnectionProvider& provider) {
            AccountStorage storage;
            storage.initialise(provider);
            return storage.load(account, fields);
        })
        .onFailed([account] {
            qCWarning(ACCOUNT_STORE) << "Unable to access database account:" << account;
            return std::optional<Values>{};
        });
}

QFuture<bool> AccountStore::saveAsync(const QString& account, const Values& values) const
{
    return p->executor
        .submit([account, values](const DbConnectionProvider& provider) {
            AccountStorage storage;
            storage.initialise(provider);
            return storage.save(account, values);
        })
        .onFailed([account] {
            qCWarning(ACCOUNT_STORE) << "Unable to save database account:" << account;
            return false;
        });
}

QFuture<bool> AccountStore::removeAsync(const QString& account, const std::vector<QString>& fields) const
{
    // Retain an empty account so leftover config credentials can't be imported again
    Values values;
    for(const auto& field : fields) {
        values.emplace(field, QString{});
    }
    return saveAsync(account, values);
}
} // namespace Fooyin
