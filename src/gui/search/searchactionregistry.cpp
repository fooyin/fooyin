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

#include "searchactionregistry.h"

using namespace Qt::StringLiterals;

namespace Fooyin {
SearchActionRegistry::SearchActionRegistry(SettingsManager* settings, QObject* parent)
    : ItemRegistry{u"Searching/Actions"_s, settings, u"Searching/ActionOverrides"_s, parent}
{
    loadItems();
}

void SearchActionRegistry::loadDefaults()
{
    addDefaultItem({.id = 0, .name = tr("Artist") + u"[ — %artist%]"_s, .pattern = u"%artist%"_s});
    addDefaultItem({.id = 1, .name = tr("Album artist") + u"[ — %albumartist%]"_s, .pattern = u"%albumartist%"_s});
    addDefaultItem({.id = 2, .name = tr("Album") + u"[ — %album%]"_s, .pattern = u"%album%"_s});
    addDefaultItem({.id = 4, .name = tr("Title") + u"[ — %title%]"_s, .pattern = u"%title%"_s});
    addDefaultItem({.id = 5, .name = tr("Directory") + u"[ — %directory%]"_s, .pattern = u"%directory%"_s}, false,
                   false);
    addDefaultItem({.id = 6, .name = tr("Year") + u"[ — %date%]"_s, .pattern = u"%date%"_s}, false, false);
    addDefaultItem({.id = 3, .name = tr("Genre") + u"[ — %genre%]"_s, .pattern = u"%genre%"_s}, false, false);
}
} // namespace Fooyin

#include "moc_searchactionregistry.cpp"
