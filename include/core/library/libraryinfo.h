/*
 * Fooyin
 * Copyright © 2022, Luke Taylor <luket@pm.me>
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

#include <map>
#include <set>

namespace Fooyin {
struct FYCORE_EXPORT LibraryInfo
{
    Q_GADGET

public:
    enum class Status
    {
        Idle,
        Pending,
        Initialised,
        Scanning,
        Monitoring
    };
    Q_ENUM(Status)

    QString name;
    QString path;
    int id{-1};
    Status status{Status::Idle};
    // Source details are empty for local libraries
    QString providerId{};
    QString connectionName{};
};
using LibraryInfoMap = std::map<int, LibraryInfo>;
using LibraryIdList  = std::set<int>;
} // namespace Fooyin
