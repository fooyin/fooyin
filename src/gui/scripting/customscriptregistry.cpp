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

#include "customscriptregistry.h"

using namespace Qt::StringLiterals;

namespace Fooyin {
CustomScriptRegistry::Fields::Fields(SettingsManager* settings)
    : ItemRegistry{u"Scripting/CustomFields"_s, settings, u"Scripting/CustomFieldOverrides"_s}
{
    loadItems();
}

void CustomScriptRegistry::Fields::loadDefaults()
{
    addDefaultItem({.id = 0, .name = u"album_label"_s, .pattern = u"[%albumartist% — ]%album%[ \"(\"%year%\")\"]"_s});
    addDefaultItem({.id = 1, .name = u"decade"_s, .pattern = u"[$left(%year%,3)0s]"_s});
    addDefaultItem({.id      = 2,
                    .name    = u"track_number"_s,
                    .pattern = u"$if(%track%,$ifgreater(%totaldiscs%,1,[%disc%.],)$num(%track%,2))"_s});
}

CustomScriptRegistry::Functions::Functions(SettingsManager* settings)
    : ItemRegistry{u"Scripting/CustomFunctions"_s, settings, u"Scripting/CustomFunctionOverrides"_s}
{
    loadItems();
}

void CustomScriptRegistry::Functions::loadDefaults()
{
    addDefaultItem(
        {{.id = 0, .name = u"initial"_s, .pattern = u"$upper($left($stripprefix($arg(text)),1))"_s}, u"text"_s});
    addDefaultItem({{.id      = 1,
                     .name    = u"plural"_s,
                     .pattern = u"$arg(count) $ifequal($arg(count),1,$arg(singular),$arg(plural))"_s},
                    u"count, singular, plural"_s});
    addDefaultItem({{.id = 2, .name = u"clamp"_s, .pattern = u"$min($max($arg(value),$arg(min)),$arg(max))"_s},
                    u"value, min, max"_s});
}

CustomScriptRegistry::CustomScriptRegistry(SettingsManager* settings)
    : fields{settings}
    , functions{settings}
{ }

CustomScripts::Definitions CustomScriptRegistry::definitions(const Fields::ItemList& fieldItems,
                                                             const Functions::ItemList& functionItems)
{
    CustomScripts::Definitions scripts;
    for(const auto& item : fieldItems) {
        if(item.isEnabled) {
            scripts.push_back({.name = item.name, .script = item.pattern});
        }
    }
    for(const auto& item : functionItems) {
        if(item.isEnabled) {
            scripts.push_back({.name = item.name, .script = item.pattern, .arguments = item.arguments});
        }
    }
    return scripts;
}

CustomScripts::Definitions CustomScriptRegistry::definitions() const
{
    return definitions(fields.items(), functions.items());
}

void CustomScriptRegistry::registerScripts() const
{
    if(const auto error = CustomScripts::install(ScriptRegistry::instance(), definitions()); !error.message.isEmpty()) {
        qWarning() << "Failed to register custom scripts:" << error.message;
    }
}
} // namespace Fooyin
