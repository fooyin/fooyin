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

#include "scriptbinder.h"

#include <core/scripting/scriptregistry.h>

#include <atomic>
#include <cstdint>
#include <unordered_map>

namespace Fooyin {
class ScriptRegistryPrivate
{
public:
    static constexpr std::uint64_t ShutdownFlag = std::uint64_t{1} << 63;

    ScriptRegistryPrivate();

    void addDefaultVariables();
    void addDefaultFunctions();
    bool registerVariable(ScriptVariableDescriptor variable);
    bool registerFunction(ScriptFunctionDescriptor function);

    bool finalised{false};
    std::atomic_uint64_t operationState{0};
    std::vector<QString> dataSources;
    std::unordered_map<QString, BoundScript> customScripts;
    std::vector<ScriptVariableDescriptor> variables;
    std::vector<ScriptFunctionDescriptor> functions;
    std::unordered_map<QString, size_t> variableIds;
    std::unordered_map<QString, ScriptFunctionId> functionIds;
};
} // namespace Fooyin
