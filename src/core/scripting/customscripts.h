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

#include <core/scripting/scriptregistry.h>

#include <optional>

namespace Fooyin {
struct BoundScript;

class FYCORE_EXPORT CustomScripts
{
public:
    static constexpr QLatin1StringView Prefix{"cs_"};

    struct Definition
    {
        QString name;
        QString script;
        std::optional<QString> arguments{};

        bool operator==(const Definition&) const = default;
    };
    using Definitions = std::vector<Definition>;

    struct Error
    {
        QString message;
        QString name{};
        bool function{false};
        bool invalidName{false};
        bool invalidArguments{false};
    };

    static Error validate(const Definitions& definitions);
    static Error install(ScriptRegistry& registry, const Definitions& definitions);
    static const BoundScript* find(const ScriptRegistry& registry, const QString& name);
};
} // namespace Fooyin
