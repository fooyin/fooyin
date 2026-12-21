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

#include <QObject>
#include <QThread>

#include <memory>
#include <utility>

namespace Fooyin::Utils {
inline void deleteOnOwningThread(QObject* object)
{
    if(QThread::currentThread() == object->thread()) {
        delete object;
    }
    else {
        object->deleteLater();
    }
}

// The shared pointer must be the sole owner, so the object must remain parentless.
template <typename T, typename... Args>
std::shared_ptr<T> makeSharedQObject(Args&&... args)
{
    return std::shared_ptr<T>{new T(std::forward<Args>(args)...), deleteOnOwningThread};
}
} // namespace Fooyin::Utils
