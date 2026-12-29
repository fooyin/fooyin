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

#include "scriptbinder.h"

#include "customscripts.h"

#include <core/constants.h>
#include <core/scripting/scriptregistry.h>

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
BoundExpression bindExpression(const Expression& expr, const ScriptRegistry* registry, ScriptDependencies& dependencies,
                               const QStringList& parameters)
{
    BoundExpression bound;
    bound.type = expr.type;

    if(const auto* value = std::get_if<QString>(&expr.value)) {
        bound.value = *value;

        if(expr.type == Expr::Variable || expr.type == Expr::VariableList) {
            const auto* descriptor = registry ? registry->variableDescriptor(*value) : nullptr;
            bound.variableKind     = descriptor ? descriptor->kind : VariableKind::Generic;
            // Custom scripts can bind before registration finishes and the descriptor vector stops growing
            bound.resolveVariableByName = registry && !registry->isFinalised();
            bound.variableDescriptor    = bound.resolveVariableByName ? nullptr : descriptor;
            if(descriptor && bound.variableKind == VariableKind::Generic) {
                bound.customScript = CustomScripts::find(*registry, *value);
            }
            dependencies.merge(
                descriptor ? descriptor->dependencies
                           : ScriptDependencies{.sources = {ScriptSources::TrackMetadata}, .unclassified = false});
        }
        else if(expr.type == Expr::VariableRaw) {
            dependencies.merge({.sources = {ScriptSources::TrackMetadata}, .unclassified = false});
        }

        return bound;
    }

    if(const auto* func = std::get_if<FuncValue>(&expr.value)) {
        BoundFunctionValue boundFunc;
        boundFunc.name       = func->name;
        boundFunc.functionId = registry ? registry->resolveFunctionId(func->name) : InvalidScriptFunctionId;
        boundFunc.kind       = registry ? registry->functionKind(boundFunc.functionId) : FunctionKind::Generic;

        const auto* descriptor = registry ? registry->functionDescriptor(boundFunc.functionId) : nullptr;
        dependencies.merge(descriptor ? descriptor->dependencies : ScriptDependencies{});

        if(func->name == "arg"_L1 && !parameters.empty()) {
            // Definition validation guarantees a single literal argument name
            const auto& parts       = std::get<ExpressionList>(func->args.front().value);
            boundFunc.argumentIndex = parameters.indexOf(std::get<QString>(parts.front().value).trimmed().toLower());
            bound.value             = std::move(boundFunc);
            return bound;
        }
        if(descriptor && func->name.startsWith(CustomScripts::Prefix)) {
            bound.customScript = CustomScripts::find(*registry, func->name);
        }

        boundFunc.args.reserve(func->args.size());
        for(const auto& arg : func->args) {
            boundFunc.args.emplace_back(bindExpression(arg, registry, dependencies, parameters));
        }

        bound.value = std::move(boundFunc);
        return bound;
    }

    const auto* date     = std::get_if<DateValue>(&expr.value);
    const auto& exprArgs = date ? date->args : std::get<ExpressionList>(expr.value);

    BoundExpressionList args;
    args.reserve(exprArgs.size());

    for(const auto& arg : exprArgs) {
        args.emplace_back(bindExpression(arg, registry, dependencies, parameters));
    }

    bound.value = std::move(args);
    return bound;
}
} // namespace

BoundScript bindScript(const ParsedScript& script, const ScriptRegistry* registry, bool combineLiterals,
                       const QStringList& parameters)
{
    BoundScript bound;
    bound.argumentCount = parameters.size();
    bound.input         = script.input;
    bound.errors        = script.errors;
    bound.expressions.reserve(script.expressions.size());

    for(const auto& expr : script.expressions) {
        if(combineLiterals && expr.type == Expr::Literal && !bound.expressions.empty()
           && bound.expressions.back().type == Expr::Literal) {
            const auto& value = std::get<QString>(expr.value);
            auto& previous    = std::get<QString>(bound.expressions.back().value);
            // A literal containing the list separator must retain its expansion step
            if(!value.contains(QLatin1StringView{Constants::UnitSeparator})
               && !previous.contains(QLatin1StringView{Constants::UnitSeparator})) {
                previous.append(value);
                continue;
            }
        }
        bound.expressions.emplace_back(bindExpression(expr, registry, bound.dependencies, parameters));
    }

    return bound;
}
} // namespace Fooyin
