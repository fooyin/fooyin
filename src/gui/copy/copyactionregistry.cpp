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

#include "copyactionregistry.h"

using namespace Qt::StringLiterals;

namespace Fooyin {
CopyActionRegistry::CopyActionRegistry(SettingsManager* settings, QObject* parent)
    : ItemRegistry{u"Copying/Actions"_s, settings, u"Copying/ActionOverrides"_s, parent}
{
    loadItems();
}

void CopyActionRegistry::loadDefaults()
{
    addDefaultItem({.id = 0, .name = tr("Artist – Title"), .pattern = u"[%artist% – ]%title%"_s});
    addDefaultItem({.id = 1, .name = tr("Album – Title"), .pattern = u"[%album% – ]%title%"_s});
    addDefaultItem({.id = 2, .name = tr("Track listing"), .pattern = u"[%track%. ]%title%"_s});
    addDefaultItem({.id = 3, .name = tr("Now playing"), .pattern = u"♫ [%artist% – ]%title%[ (%album%)]"_s});
    addDefaultItem({.id = 4, .name = tr("File path"), .pattern = u"%pretty_path%"_s});
    addDefaultItem({.id = 5, .name = tr("Directory path"), .pattern = u"%directory_path%"_s, .removeDuplicates = true});
}
} // namespace Fooyin

#include "moc_copyactionregistry.cpp"
