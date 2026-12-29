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

#include <core/scripting/expression.h>
#include <core/scripting/scriptparser.h>

namespace Fooyin {
class ScriptRegistry;
struct ScriptVariableDescriptor;

struct BoundScript;
struct BoundExpression;
using BoundExpressionList = std::vector<BoundExpression>;

struct BoundFunctionValue
{
    QString name;
    FunctionKind kind{FunctionKind::Generic};
    ScriptFunctionId functionId{InvalidScriptFunctionId};
    BoundExpressionList args;
    qsizetype argumentIndex{-1};
};

using BoundExpressionValue = std::variant<QString, BoundFunctionValue, BoundExpressionList>;

struct BoundExpression
{
    Expr::Type type{Expr::Null};
    VariableKind variableKind{VariableKind::Generic};
    bool resolveVariableByName{false};
    const ScriptVariableDescriptor* variableDescriptor{nullptr};
    BoundExpressionValue value{QString{}};
    const BoundScript* customScript{nullptr};
};

struct BoundScript
{
    QString input;
    BoundExpressionList expressions;
    ErrorList errors;
    qsizetype argumentCount{0};
    ScriptDependencies dependencies{.unclassified = false};

    [[nodiscard]] bool isValid() const
    {
        return errors.empty() && !expressions.empty();
    }
};

BoundScript bindScript(const ParsedScript& script, const ScriptRegistry* registry, bool combineLiterals = false,
                       const QStringList& parameters = {});
} // namespace Fooyin
