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

#include "customscripts.h"

#include "scriptregistry_p.h"
#include "scriptruntime.h"

#include <QRegularExpression>

#include <unordered_map>
#include <unordered_set>

using namespace Qt::StringLiterals;

constexpr auto FieldPrefix    = "CF_"_L1;
constexpr auto FunctionPrefix = "cf_"_L1;

namespace Fooyin {
namespace {
struct ScriptDefinition
{
    ParsedScript script;
    QStringList parameters;
    std::vector<QString> references;
};

using Scripts = std::unordered_map<QString, ScriptDefinition>;

// Use the parser's canonical spelling so a function and field can share a name
QString scriptKey(const CustomScripts::Definition& definition)
{
    if(definition.arguments) {
        return FunctionPrefix + definition.name.toLower();
    }
    return FieldPrefix + definition.name.toUpper();
}

QString displayName(const QString& key)
{
    return key.startsWith(FunctionPrefix) ? u"$%1()"_s.arg(key) : u"%%1%"_s.arg(key.toLower());
}

bool reserved(const ScriptRegistry& registry, const QString& key)
{
    if(CustomScripts::find(registry, key)) {
        return false;
    }
    return key.startsWith(FunctionPrefix) ? registry.resolveFunctionId(key) != InvalidScriptFunctionId
                                          : registry.isVariable(key);
}

bool validName(const QString& name)
{
    static const QRegularExpression pattern{u"\\A[a-zA-Z0-9_]+\\z"_s};
    return pattern.match(name).hasMatch();
}

QString checkArgument(const FuncValue& func, const QStringList& parameters)
{
    if(func.args.size() == 1) {
        const auto& parts = std::get<ExpressionList>(func.args.front().value);
        if(parts.size() == 1 && parts.front().type == Expr::Literal) {
            const auto name = std::get<QString>(parts.front().value).trimmed();
            if(parameters.contains(name.toLower())) {
                return {};
            }
            return QObject::tr("Unknown argument ‘%1’.").arg(name);
        }
    }
    return QObject::tr("Use $arg(name) with a single argument name.");
}

QString collectReferences(const ScriptRegistry& registry, const Scripts& scripts, const ExpressionList& expressions,
                          ScriptDefinition& current)
{
    for(const auto& expr : expressions) {
        if(expr.type == Expr::Variable || expr.type == Expr::VariableList) {
            const auto& name = std::get<QString>(expr.value);
            if(name.startsWith(FieldPrefix) && !reserved(registry, name)) {
                if(!scripts.contains(name)) {
                    return QObject::tr("Unknown field ‘%1’.").arg(displayName(name));
                }
                current.references.push_back(name);
            }
            continue;
        }

        const auto* args = std::get_if<ExpressionList>(&expr.value);
        if(const auto* func = std::get_if<FuncValue>(&expr.value)) {
            if(func->name == "arg"_L1) {
                if(auto error = checkArgument(*func, current.parameters); !error.isEmpty()) {
                    return error;
                }
                continue;
            }
            if(const auto it = scripts.find(func->name); it != scripts.end()) {
                if(!std::cmp_equal(it->second.parameters.size(), func->args.size())) {
                    return QObject::tr("Wrong number of arguments for ‘%1’.").arg(func->name);
                }
                current.references.push_back(func->name);
            }
            else if(registry.resolveFunctionId(func->name) == InvalidScriptFunctionId
                    || CustomScripts::find(registry, func->name)) {
                return QObject::tr("Unknown function ‘%1’.").arg(func->name);
            }
            args = &func->args;
        }
        if(args) {
            if(auto error = collectReferences(registry, scripts, *args, current); !error.isEmpty()) {
                return error;
            }
        }
    }
    return {};
}

CustomScripts::Error parseScripts(ScriptRegistry& registry, const CustomScripts::Definitions& definitions,
                                  Scripts& scripts, std::vector<QString>& order)
{
    // Resolve calls against the whole pending set, including functions added or renamed in this edit
    ScriptRuntime parser{&registry, true};
    for(const auto& definition : definitions) {
        const bool function = definition.arguments.has_value();
        const auto key      = scriptKey(definition);

        if(!validName(definition.name)) {
            return {.message     = QObject::tr("Enter a name using letters A–Z, digits or underscores."),
                    .name        = definition.name,
                    .function    = function,
                    .invalidName = true};
        }
        if(reserved(registry, key) || scripts.contains(key)) {
            return {.message     = QObject::tr("‘%1’ already exists.").arg(displayName(key)),
                    .name        = definition.name,
                    .function    = function,
                    .invalidName = true};
        }

        auto& entry = scripts[key];
        if(function && !definition.arguments->trimmed().isEmpty()) {
            for(const auto& argument : definition.arguments->split(u',')) {
                const auto name = argument.trimmed().toLower();
                if(!validName(name) || entry.parameters.contains(name)) {
                    return {.message          = QObject::tr("Enter unique argument names separated by commas."),
                            .name             = definition.name,
                            .function         = true,
                            .invalidArguments = true};
                }
                entry.parameters.push_back(name);
            }
        }

        entry.script = parser.parse(definition.script);
        if(!entry.script.isValid()) {
            const auto& errors = entry.script.errors;
            return {.message  = QObject::tr("Invalid script for ‘%1’ — %2")
                                    .arg(displayName(key),
                                         errors.empty() ? QObject::tr("Enter a script.") : errors.front().message),
                    .name     = definition.name,
                    .function = function};
        }
    }

    // Bind dependencies first so their descriptors already contain all nested sources
    QStringList path;
    std::unordered_set<QString> visited;
    const auto visit = [&](auto&& self, const QString& key) -> QString {
        if(visited.contains(key)) {
            return {};
        }

        if(const auto start = path.indexOf(key); start >= 0) {
            auto cycle = path.mid(start);
            cycle.push_back(key);
            std::ranges::transform(cycle, cycle.begin(), displayName);
            return QObject::tr("Circular reference — %1").arg(cycle.join(u" → "_s));
        }

        path.push_back(key);

        auto& current = scripts.at(key);
        if(const auto error = collectReferences(registry, scripts, current.script.expressions, current);
           !error.isEmpty()) {
            return QObject::tr("Invalid script for ‘%1’ — %2").arg(displayName(key), error);
        }

        for(const auto& reference : current.references) {
            if(auto error = self(self, reference); !error.isEmpty()) {
                return error;
            }
        }

        path.pop_back();
        visited.insert(key);
        order.push_back(key);
        return {};
    };

    for(const auto& definition : definitions) {
        if(const auto error = visit(visit, scriptKey(definition)); !error.isEmpty()) {
            const auto& failed = path.back();
            return {.message  = error,
                    .name     = failed.sliced(FieldPrefix.size()),
                    .function = failed.startsWith(FunctionPrefix)};
        }
    }

    return {};
}
} // namespace

CustomScripts::Error CustomScripts::validate(const Definitions& definitions)
{
    Scripts scripts;
    std::vector<QString> order;
    return parseScripts(ScriptRegistry::instance(), definitions, scripts, order);
}

CustomScripts::Error CustomScripts::install(ScriptRegistry& registry, const Definitions& definitions)
{
    if(registry.isFinalised()) {
        return {.message = QObject::tr("Script registration has finished.")};
    }

    Scripts scripts;
    std::vector<QString> order;
    if(auto error = parseScripts(registry, definitions, scripts, order); !error.message.isEmpty()) {
        return error;
    }

    for(const auto& key : order) {
        const auto& entry = scripts.at(key);
        auto bound        = bindScript(entry.script, &registry, true, entry.parameters);
        if(key.startsWith(FunctionPrefix)) {
            registry.p->registerFunction(
                {.name         = key,
                 .signature    = u"$%1(%2)"_s.arg(key, entry.parameters.join(u',')),
                 .category     = QString::fromUtf8(QT_TRANSLATE_NOOP("Fooyin", "Custom functions")),
                 .description  = bound.input,
                 .dependencies = bound.dependencies});
        }
        else {
            registry.p->registerVariable({.name     = key,
                                          .category = QString::fromUtf8(QT_TRANSLATE_NOOP("Fooyin", "Custom fields")),
                                          .description  = bound.input,
                                          .dependencies = bound.dependencies});
        }
        registry.p->customScripts.emplace(key, std::move(bound));
    }
    return {};
}

const BoundScript* CustomScripts::find(const ScriptRegistry& registry, const QString& name)
{
    const auto& scripts = registry.p->customScripts;
    const auto it       = scripts.find(name);
    return it == scripts.end() ? nullptr : &it->second;
}
} // namespace Fooyin
