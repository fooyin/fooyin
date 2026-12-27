/*
 * Fooyin
 * Copyright © 2023, Luke Taylor <luket@pm.me>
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

#include "librarytreegroupmodel.h"

#include "librarytree/librarytreegroupregistry.h"

#include <utils/treestatusitem.h>

#include <QApplication>
#include <QPalette>

#include <ranges>

using namespace Qt::StringLiterals;

namespace Fooyin {
LibraryTreeGroupItem::LibraryTreeGroupItem()
    : LibraryTreeGroupItem{{}, nullptr}
{ }

LibraryTreeGroupItem::LibraryTreeGroupItem(LibraryTreeGrouping group, LibraryTreeGroupItem* parent)
    : TreeStatusItem{parent}
    , m_group{std::move(group)}
{ }

LibraryTreeGrouping LibraryTreeGroupItem::group() const
{
    return m_group;
}

bool LibraryTreeGroupItem::isEmptyDraft() const
{
    return status() == Added && m_group.isEnabled && m_group.name.trimmed().isEmpty()
        && m_group.script.trimmed().isEmpty() && m_group.groupingScript.trimmed().isEmpty()
        && m_group.sortScript.trimmed().isEmpty();
}

void LibraryTreeGroupItem::changeGroup(const LibraryTreeGrouping& group)
{
    m_group = group;
}

LibraryTreeGroupModel::LibraryTreeGroupModel(LibraryTreeGroupRegistry* groupsRegistry, QObject* parent)
    : ExtendableTableModel{parent}
    , m_groupsRegistry{groupsRegistry}
{ }

void LibraryTreeGroupModel::populate()
{
    beginResetModel();
    m_root = {};
    m_nodes.clear();

    const auto& groups = m_groupsRegistry->items();

    for(const auto& group : groups) {
        if(!group.isValid()) {
            continue;
        }
        LibraryTreeGroupItem* child = &m_nodes.emplace(group.index, LibraryTreeGroupItem{group, &m_root}).first->second;
        m_root.appendChild(child);
    }

    endResetModel();
}

ExtendableTableModel::ValidationError LibraryTreeGroupModel::firstError() const
{
    for(const auto& node : m_nodes | std::views::values) {
        if(node.status() == LibraryTreeGroupItem::Removed || node.status() == LibraryTreeGroupItem::None
           || node.isEmptyDraft()) {
            continue;
        }

        const auto& group = node.group();
        if(group.name.trimmed().isEmpty()) {
            return {.index   = index(node.row(), 2, {}),
                    .message = tr("Enter a name for the group in row %1.").arg(node.row() + 1)};
        }
        if(group.script.trimmed().isEmpty()) {
            return {.index   = index(node.row(), 4, {}),
                    .message = tr("Enter a display script for ‘%1’.").arg(group.name)};
        }
    }
    return {};
}

void LibraryTreeGroupModel::processQueue()
{
    for(auto& node : m_nodes | std::views::values) {
        auto group = node.group();

        switch(node.status()) {
            case LibraryTreeGroupItem::Added:
                if(!node.isEmptyDraft()) {
                    node.changeGroup(m_groupsRegistry->addItem(group));
                }
                break;
            case LibraryTreeGroupItem::Removed:
                m_groupsRegistry->removeById(group.id);
                break;
            case LibraryTreeGroupItem::Changed:
                group.index = -1;
                m_groupsRegistry->changeItem(group);
                break;
            case LibraryTreeGroupItem::None:
                break;
        }
    }
}

Qt::ItemFlags LibraryTreeGroupModel::flags(const QModelIndex& index) const
{
    if(!index.isValid()) {
        return Qt::NoItemFlags;
    }

    auto flags = ExtendableTableModel::flags(index);
    if(index.column() == 0) {
        flags |= Qt::ItemIsUserCheckable;
    }
    else if(index.column() >= 2) {
        flags |= Qt::ItemIsEditable;
    }

    return flags;
}

QVariant LibraryTreeGroupModel::headerData(int section, Qt::Orientation orientation, int role) const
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
            return tr("Index");
        case 2:
            return tr("Name");
        case 3:
            return tr("Grouping");
        case 4:
            return tr("Display");
        case 5:
            return tr("Sort");
        default:
            break;
    }

    return {};
}

QVariant LibraryTreeGroupModel::data(const QModelIndex& index, int role) const
{
    if(!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return {};
    }

    auto* item = static_cast<LibraryTreeGroupItem*>(index.internalPointer());

    if(role == Qt::FontRole) {
        return item->font();
    }

    if(role == Qt::UserRole) {
        return QVariant::fromValue(item->group());
    }

    if(index.column() == 0 && role == Qt::TextAlignmentRole) {
        return Qt::AlignCenter;
    }

    if(index.column() == 0 && role == Qt::CheckStateRole) {
        return item->group().isEnabled ? Qt::Checked : Qt::Unchecked;
    }

    const LibraryTreeGrouping& group = item->group();

    if(role == Qt::ForegroundRole
       && ((index.column() == 3 && group.groupingScript.isEmpty())
           || (index.column() == 5 && group.sortScript.isEmpty()))) {
        return QApplication::palette().color(QPalette::PlaceholderText);
    }

    if(role == Qt::EditRole) {
        switch(index.column()) {
            case 1:
                return group.index;
            case 2:
                return group.name;
            case 3:
                return group.groupingScript;
            case 4:
                return group.script;
            case 5:
                return group.sortScript;
            default:
                break;
        }
    }

    if(role == Qt::DisplayRole) {
        switch(index.column()) {
            case 1:
                return group.index;
            case 2: {
                const QString& name = group.name;
                return !name.isEmpty() ? name : u"<enter name here>"_s;
            }
            case 3: {
                return group.groupingScript.isEmpty() ? tr("Use display script") : group.groupingScript;
            }
            case 4: {
                const QString& field = group.script;
                return !field.isEmpty() ? field : tr("Enter display script");
            }
            case 5: {
                const QString& field = group.sortScript;
                return !field.isEmpty() ? field : tr("Use grouping script");
            }
            default:
                break;
        }
    }

    return {};
}

bool LibraryTreeGroupModel::setData(const QModelIndex& index, const QVariant& value, int role)
{
    if(!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return false;
    }

    if(role != Qt::EditRole && role != Qt::CheckStateRole) {
        return false;
    }

    auto* item = static_cast<LibraryTreeGroupItem*>(index.internalPointer());
    auto group = item->group();

    if(index.column() == 0 && role == Qt::CheckStateRole) {
        const bool enabled = value.value<Qt::CheckState>() == Qt::Checked;
        if(group.isEnabled == enabled) {
            return false;
        }
        group.isEnabled = enabled;
    }
    else if(role == Qt::EditRole) {
        switch(index.column()) {
            case 2: {
                if(value.toString() == u"<enter name here>"_s || group.name == value.toString()) {
                    if(item->isEmptyDraft()) {
                        Q_EMIT pendingRowCancelled();
                    }
                    return false;
                }
                group.name = value.toString();
                break;
            }
            case 3: {
                if(group.groupingScript == value.toString()) {
                    return false;
                }
                group.groupingScript = value.toString();
                break;
            }
            case 4: {
                if(group.script == value.toString()) {
                    return false;
                }
                group.script = value.toString();
                break;
            }
            case 5: {
                const QString sortScript = value.toString();
                if(group.sortScript == sortScript) {
                    return false;
                }
                group.sortScript = sortScript;
                break;
            }
            default:
                return false;
        }
    }
    else {
        return false;
    }

    if(item->status() == LibraryTreeGroupItem::None) {
        item->setStatus(LibraryTreeGroupItem::Changed);
    }

    item->changeGroup(group);
    Q_EMIT dataChanged(index, index.siblingAtColumn(columnCount({}) - 1),
                       {Qt::FontRole, Qt::DisplayRole, Qt::CheckStateRole, Qt::UserRole});

    return true;
}

QModelIndex LibraryTreeGroupModel::index(int row, int column, const QModelIndex& parent) const
{
    if(!hasIndex(row, column, parent)) {
        return {};
    }

    const LibraryTreeGroupItem* item = m_root.child(row);
    return createIndex(row, column, item);
}

int LibraryTreeGroupModel::rowCount(const QModelIndex& /*parent*/) const
{
    return m_root.childCount();
}

int LibraryTreeGroupModel::columnCount(const QModelIndex& /*parent*/) const
{
    return 6;
}

bool LibraryTreeGroupModel::removeRows(int row, int count, const QModelIndex& /*parent*/)
{
    for(int i{row}; i < row + count; ++i) {
        const QModelIndex& index = this->index(i, 0, {});

        if(!index.isValid()) {
            return false;
        }

        if(auto* item = static_cast<LibraryTreeGroupItem*>(index.internalPointer())) {
            if(item->status() == LibraryTreeGroupItem::Added) {
                beginRemoveRows({}, i, i);
                m_root.removeChild(i);
                endRemoveRows();
                m_nodes.erase(item->group().index);
            }
            else if(!item->group().isDefault) {
                item->setStatus(LibraryTreeGroupItem::Removed);
            }
        }
    }

    invalidateData();

    return true;
}

void LibraryTreeGroupModel::addPendingRow()
{
    const int index = m_nodes.empty() ? 0 : m_nodes.rbegin()->first + 1;

    LibraryTreeGrouping group;
    group.index = index;
    group.name  = tr("New grouping");

    LibraryTreeGroupItem* item = &m_nodes.emplace(index, LibraryTreeGroupItem{group, &m_root}).first->second;

    item->setStatus(LibraryTreeGroupItem::Added);

    const int row = m_root.childCount();
    beginInsertRows({}, row, row);
    m_root.appendChild(item);
    endInsertRows();
}

void LibraryTreeGroupModel::removePendingRow()
{
    const int row = rowCount({}) - 1;
    if(row >= 0 && m_root.child(row)->isEmptyDraft()) {
        removeRow(row);
    }
}
} // namespace Fooyin
