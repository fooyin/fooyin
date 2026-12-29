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

#include "scriptaction.h"

#include <core/scripting/customscripts.h>
#include <utils/itemregistry.h>

namespace Fooyin {
struct CustomFunction : ScriptAction
{
    QString arguments;

    bool operator==(const CustomFunction&) const = default;

    friend QDataStream& operator<<(QDataStream& stream, const CustomFunction& item)
    {
        return stream << static_cast<const ScriptAction&>(item) << item.arguments;
    }

    friend QDataStream& operator>>(QDataStream& stream, CustomFunction& item)
    {
        return stream >> static_cast<ScriptAction&>(item) >> item.arguments;
    }
};

class CustomScriptRegistry
{
public:
    class Variables : public ItemRegistry<ScriptAction>
    {
    public:
        explicit Variables(SettingsManager* settings);

        static ItemList defaults();

    protected:
        void loadDefaults() override;
    };

    class Functions : public ItemRegistry<CustomFunction>
    {
    public:
        explicit Functions(SettingsManager* settings);

        static ItemList defaults();

    protected:
        void loadDefaults() override;
    };

    explicit CustomScriptRegistry(SettingsManager* settings);

    static CustomScripts::Definitions definitions(const Variables::ItemList& variables,
                                                  const Functions::ItemList& functions);
    [[nodiscard]] CustomScripts::Definitions definitions() const;
    void registerScripts() const;

    Variables variables;
    Functions functions;
};
} // namespace Fooyin
