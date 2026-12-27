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

#include <QDataStream>
#include <QString>

namespace Fooyin {
struct CopyAction
{
    static constexpr qint32 Magic   = -0x43414354;
    static constexpr qint32 Version = 1;

    int id{-1};
    int index{-1};
    bool isDefault{false};
    QString name;
    QString pattern;
    bool isEnabled{true};
    QString separator{QStringLiteral("\n")};
    bool removeDuplicates{false};

    bool operator==(const CopyAction& other) const = default;

    friend QDataStream& operator<<(QDataStream& stream, const CopyAction& item)
    {
        stream << Magic;
        stream << Version;
        stream << item.id;
        stream << item.index;
        stream << item.name;
        stream << item.pattern;
        stream << item.isEnabled << item.separator << item.removeDuplicates;
        return stream;
    }

    friend QDataStream& operator>>(QDataStream& stream, CopyAction& item)
    {
        qint32 magic{0};
        qint32 version{0};
        stream >> magic;
        stream >> version;
        if(magic != Magic || version != Version) {
            stream.setStatus(QDataStream::ReadCorruptData);
            return stream;
        }

        stream >> item.id;
        stream >> item.index;
        stream >> item.name;
        stream >> item.pattern;
        stream >> item.isEnabled >> item.separator >> item.removeDuplicates;
        return stream;
    }
};
} // namespace Fooyin
