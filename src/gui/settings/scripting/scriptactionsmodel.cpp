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

#include "scriptactionsmodel.h"

#include "copy/copyactionregistry.h"
#include "scripting/customscriptregistry.h"
#include "search/searchactionregistry.h"

#include <algorithm>

using namespace Qt::StringLiterals;

constexpr auto ScriptPrefix = "cf_"_L1;

namespace Fooyin {
namespace {
template <typename Registry>
constexpr bool IsFunction = std::same_as<Registry, CustomScriptRegistry::Functions>;
template <typename Registry>
constexpr bool IsCustomScript = std::same_as<Registry, CustomScriptRegistry::Fields> || IsFunction<Registry>;
template <typename Registry>
constexpr int PatternColumn = IsFunction<Registry> ? 3 : 2;
} // namespace

template <typename Registry>
ScriptActionsModel<Registry>::ScriptActionsModel(Registry* registry, QObject* parent)
    : ReorderableTableModel{parent}
    , m_registry{registry}
{ }

template <typename Registry>
void ScriptActionsModel<Registry>::populate()
{
    beginResetModel();
    m_items = m_registry->items();
    endResetModel();
}

template <typename Registry>
auto ScriptActionsModel<Registry>::pendingItems() const -> std::vector<Item>
{
    auto items{m_items};
    std::erase_if(items, isEmptyDraft);
    return items;
}

template <typename Registry>
ExtendableTableModel::ValidationError ScriptActionsModel<Registry>::firstError() const
{
    for(int row{0}; row < rowCount({}); ++row) {
        const auto& item = m_items.at(row);
        if(isEmptyDraft(item)) {
            continue;
        }
        if(item.name.trimmed().isEmpty()) {
            if constexpr(IsFunction<Registry>) {
                return {.index = index(row, 1), .message = tr("Enter a name for the function in row %1.").arg(row + 1)};
            }
            if constexpr(std::same_as<Registry, CustomScriptRegistry::Fields>) {
                return {.index = index(row, 1), .message = tr("Enter a name for the field in row %1.").arg(row + 1)};
            }
            return {.index = index(row, 1), .message = tr("Enter a name for the action in row %1.").arg(row + 1)};
        }
        if constexpr(IsCustomScript<Registry>) {
            for(int previous{0}; previous < row; ++previous) {
                if(m_items.at(previous).name.compare(item.name, Qt::CaseInsensitive) == 0) {
                    return {.index = index(row, 1), .message = tr("The name ‘%1’ is already in use.").arg(item.name)};
                }
            }
        }
        if(item.pattern.trimmed().isEmpty()) {
            return {.index   = index(row, PatternColumn<Registry>),
                    .message = tr("Enter a script for ‘%1’.").arg(item.name)};
        }
    }
    return {};
}

template <typename Registry>
void ScriptActionsModel<Registry>::apply()
{
    if(m_registry->items() == m_items) {
        return;
    }

    m_registry->applyItems(pendingItems());
    if constexpr(requires { m_registry->actionsChanged(); }) {
        Q_EMIT m_registry->actionsChanged();
    }
    populate();
}

template <typename Registry>
void ScriptActionsModel<Registry>::reset()
{
    m_registry->reset();
    if constexpr(requires { m_registry->actionsChanged(); }) {
        Q_EMIT m_registry->actionsChanged();
    }
}

template <typename Registry>
auto ScriptActionsModel<Registry>::item(int row) -> Item&
{
    return m_items.at(row);
}

template <typename Registry>
int ScriptActionsModel<Registry>::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_items.size());
}

template <typename Registry>
int ScriptActionsModel<Registry>::columnCount(const QModelIndex& /*parent*/) const
{
    return PatternColumn<Registry> + 1;
}

template <typename Registry>
Qt::ItemFlags ScriptActionsModel<Registry>::flags(const QModelIndex& index) const
{
    auto flags = ReorderableTableModel::flags(index);
    if(!index.isValid()) {
        return flags;
    }

    flags |= Qt::ItemIsEditable;
    if(index.column() == 0) {
        flags |= Qt::ItemIsUserCheckable;
    }
    return flags;
}

template <typename Registry>
QVariant ScriptActionsModel<Registry>::headerData(int section, Qt::Orientation orientation, int role) const
{
    if(role == Qt::TextAlignmentRole) {
        return Qt::AlignCenter;
    }

    if(role != Qt::DisplayRole || orientation == Qt::Orientation::Vertical) {
        return {};
    }

    if(section == PatternColumn<Registry>) {
        return tr("Script");
    }

    switch(section) {
        case 0:
            return tr("Enabled");
        case 1:
            return tr("Name");
        case 2:
            return tr("Arguments");
        default:
            return {};
    }
}

template <typename Registry>
QVariant ScriptActionsModel<Registry>::data(const QModelIndex& index, int role) const
{
    if(!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return {};
    }

    const auto& item = m_items.at(index.row());

    if(index.column() == 0) {
        if(role == Qt::TextAlignmentRole) {
            return Qt::AlignCenter;
        }
        if(role == Qt::CheckStateRole) {
            return item.isEnabled ? Qt::Checked : Qt::Unchecked;
        }
    }

    switch(role) {
        case Qt::UserRole:
            return item.isDefault;
        case Qt::DisplayRole:
        case Qt::EditRole:
            if(index.column() == 1) {
                if constexpr(IsCustomScript<Registry>) {
                    if(role == Qt::DisplayRole && !item.name.isEmpty()) {
                        return QString{ScriptPrefix + item.name};
                    }
                }
                return item.name;
            }
            if(index.column() == PatternColumn<Registry>) {
                return item.pattern;
            }
            if constexpr(IsFunction<Registry>) {
                if(index.column() == 2) {
                    return item.arguments;
                }
            }
            break;
        default:
            break;
    }

    return {};
}

template <typename Registry>
bool ScriptActionsModel<Registry>::setData(const QModelIndex& index, const QVariant& value, int role)
{
    if(!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return false;
    }

    auto& item = m_items.at(index.row());

    if(index.column() == 0 && role == Qt::CheckStateRole) {
        item.isEnabled = value.toInt() == Qt::Checked;
    }
    else if(role == Qt::EditRole) {
        if(index.column() == 1) {
            item.name = value.toString();
            if constexpr(IsCustomScript<Registry>) {
                if(item.name.startsWith(ScriptPrefix, Qt::CaseInsensitive)) {
                    item.name.remove(0, ScriptPrefix.size());
                }
            }
            if(isEmptyDraft(item)) {
                Q_EMIT pendingRowCancelled();
                return false;
            }
        }
        else if(index.column() == PatternColumn<Registry>) {
            item.pattern = value.toString();
        }
        else if constexpr(IsFunction<Registry>) {
            if(index.column() == 2) {
                item.arguments = value.toString();
            }
        }
    }
    else {
        return false;
    }

    Q_EMIT dataChanged(index, index);
    return true;
}

template <typename Registry>
bool ScriptActionsModel<Registry>::removeRows(int row, int count, const QModelIndex& parent)
{
    if(parent.isValid() || row < 0 || count <= 0 || row + count > rowCount({})) {
        return false;
    }

    for(int i{row}; i < row + count; ++i) {
        if(m_items.at(i).isDefault) {
            return false;
        }
    }

    beginRemoveRows({}, row, row + count - 1);
    m_items.erase(m_items.begin() + row, m_items.begin() + row + count);
    endRemoveRows();
    return true;
}

template <typename Registry>
void ScriptActionsModel<Registry>::addPendingRow()
{
    const int row = rowCount({});
    beginInsertRows({}, row, row);
    m_items.emplace_back();
    endInsertRows();
}

template <typename Registry>
void ScriptActionsModel<Registry>::removePendingRow()
{
    const auto pending = std::ranges::find_if(m_items, isEmptyDraft);
    if(pending != m_items.end()) {
        removeRows(static_cast<int>(pending - m_items.begin()), 1, {});
    }
}

template <typename Registry>
void ScriptActionsModel<Registry>::rotateRows(int first, int middle, int last)
{
    std::rotate(m_items.begin() + first, m_items.begin() + middle, m_items.begin() + last);
}

template <typename Registry>
bool ScriptActionsModel<Registry>::isEmptyDraft(const Item& item)
{
    if constexpr(IsFunction<Registry>) {
        if(!item.arguments.trimmed().isEmpty()) {
            return false;
        }
    }
    if constexpr(std::same_as<Registry, CopyActionRegistry>) {
        if(item.removeDuplicates || item.separator != CopyAction{}.separator) {
            return false;
        }
    }
    return item.id < 0 && item.isEnabled && item.name.trimmed().isEmpty() && item.pattern.trimmed().isEmpty();
}

template class ScriptActionsModel<CustomScriptRegistry::Fields>;
template class ScriptActionsModel<CustomScriptRegistry::Functions>;
template class ScriptActionsModel<SearchActionRegistry>;
template class ScriptActionsModel<CopyActionRegistry>;
} // namespace Fooyin
