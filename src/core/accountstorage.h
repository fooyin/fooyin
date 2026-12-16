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

#include "database/accountdatabase.h"

#include <core/accountstore.h>

#include <QFuture>

namespace Fooyin {
enum class CredentialStorage : uint8_t;

class AccountStorage
{
public:
    void initialise(const DbConnectionProvider& provider);

    [[nodiscard]] std::optional<AccountStore::Values> load(const QString& account,
                                                           const std::vector<QString>& fields) const;
    [[nodiscard]] bool save(const QString& account, const AccountStore::Values& values) const;

    static FYCORE_EXPORT CredentialStorage activeMode();
    // Completes once if the system keychain is unavailable
    static FYCORE_EXPORT QFuture<void> keychainUnavailable();

private:
    AccountDatabase m_database;
};
} // namespace Fooyin
