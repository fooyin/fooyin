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

#include "searchactionsmodel.h"

#include "search/searchactionregistry.h"

#include <algorithm>

namespace Fooyin {
SearchActionsModel::SearchActionsModel(SearchActionRegistry* registry, QObject* parent)
    : ExtendableTableModel{parent}
    , m_registry{registry}
{ }

void SearchActionsModel::populate()
{
    beginResetModel();
    m_items = m_registry->items();
    endResetModel();
}

void SearchActionsModel::apply()
{
    const auto items = m_registry->items();
    for(const auto& item : items) {
        if(!item.isDefault && std::ranges::none_of(m_items, [&item](const auto& row) { return row.id == item.id; })) {
            m_registry->removeById(item.id);
        }
    }

    for(const auto& item : m_items) {
        if(item.name.trimmed().isEmpty() || item.pattern.trimmed().isEmpty()) {
            continue;
        }
        if(item.id < 0) {
            m_registry->addItem(item);
        }
        else {
            m_registry->changeItem(item);
        }
    }

    populate();
}

int SearchActionsModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_items.size());
}

int SearchActionsModel::columnCount(const QModelIndex& /*parent*/) const
{
    return 3;
}

Qt::ItemFlags SearchActionsModel::flags(const QModelIndex& index) const
{
    auto flags = ExtendableTableModel::flags(index);
    if(!index.isValid()) {
        return flags;
    }

    flags |= Qt::ItemIsEditable;
    if(index.column() == 0) {
        flags |= Qt::ItemIsUserCheckable;
    }
    return flags;
}

QVariant SearchActionsModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if(role == Qt::TextAlignmentRole) {
        return Qt::AlignCenter;
    }

    if(role != Qt::DisplayRole || orientation == Qt::Orientation::Vertical) {
        return {};
    }

    switch(section) {
        case 0:
            return tr("Enabled");
        case 1:
            return tr("Name");
        case 2:
            return tr("Pattern");
        default:
            return {};
    }
}

QVariant SearchActionsModel::data(const QModelIndex& index, int role) const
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
                return item.name;
            }
            if(index.column() == 2) {
                return item.pattern;
            }
        default:
            break;
    }

    return {};
}

bool SearchActionsModel::setData(const QModelIndex& index, const QVariant& value, int role)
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
            QString newValue = value.toString();
            if(newValue.trimmed().isEmpty() && item.id < 0) {
                Q_EMIT pendingRowCancelled();
                return false;
            }
            item.name = std::move(newValue);
        }
        else if(index.column() == 2) {
            item.pattern = value.toString();
        }
    }
    else {
        return false;
    }

    Q_EMIT dataChanged(index, index);
    return true;
}

bool SearchActionsModel::removeRows(int row, int count, const QModelIndex& parent)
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

void SearchActionsModel::addPendingRow()
{
    const int row = rowCount({});
    beginInsertRows({}, row, row);
    m_items.emplace_back();
    endInsertRows();
}

void SearchActionsModel::removePendingRow()
{
    if(!m_items.empty() && m_items.back().id < 0) {
        removeRows(rowCount({}) - 1, 1, {});
    }
}
} // namespace Fooyin

#include "moc_searchactionsmodel.cpp"
