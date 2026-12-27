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

#include "filterscolumnmodel.h"

#include "filtercolumnregistry.h"

#include <QApplication>
#include <QFont>
#include <QPalette>

#include <ranges>

using namespace Qt::StringLiterals;

namespace Fooyin::Filters {
ColumnItem::ColumnItem()
    : ColumnItem{{}, nullptr}
{ }

ColumnItem::ColumnItem(FilterColumn column, ColumnItem* parent)
    : TreeStatusItem{parent}
    , m_column{std::move(column)}
{ }

FilterColumn ColumnItem::column() const
{
    return m_column;
}

bool ColumnItem::isEmptyDraft() const
{
    return status() == Added && m_column.isEnabled && m_column.name.trimmed().isEmpty()
        && m_column.field.trimmed().isEmpty() && m_column.groupingField.trimmed().isEmpty()
        && m_column.sortField.trimmed().isEmpty();
}

void ColumnItem::changeColumn(const FilterColumn& column)
{
    m_column = column;
}

FiltersColumnModel::FiltersColumnModel(FilterColumnRegistry* columnsRegistry, QObject* parent)
    : ExtendableTableModel{parent}
    , m_columnsRegistry{columnsRegistry}
{ }

void FiltersColumnModel::populate()
{
    beginResetModel();
    m_root = {};
    m_nodes.clear();

    const auto& columns = m_columnsRegistry->items();

    for(const auto& column : columns) {
        if(column.name.isEmpty()) {
            continue;
        }
        ColumnItem* child = &m_nodes.emplace(column.index, ColumnItem{column, &m_root}).first->second;
        m_root.appendChild(child);
    }

    endResetModel();
}

ExtendableTableModel::ValidationError FiltersColumnModel::firstError() const
{
    for(const auto& node : m_nodes | std::views::values) {
        if(node.status() == ColumnItem::Removed || node.status() == ColumnItem::None || node.isEmptyDraft()) {
            continue;
        }

        const auto& column = node.column();
        if(column.name.trimmed().isEmpty()) {
            return {.index   = index(node.row(), 2, {}),
                    .message = tr("Enter a name for the column in row %1.").arg(node.row() + 1)};
        }
        if(column.field.trimmed().isEmpty()) {
            return {.index   = index(node.row(), 4, {}),
                    .message = tr("Enter a display script for ‘%1’.").arg(column.name)};
        }
    }
    return {};
}

void FiltersColumnModel::processQueue()
{
    for(const auto& node : m_nodes | std::views::values) {
        auto column = node.column();

        switch(node.status()) {
            case ColumnItem::Added:
                if(!node.isEmptyDraft()) {
                    m_columnsRegistry->addItem(column);
                }
                break;
            case ColumnItem::Removed:
                m_columnsRegistry->removeById(column.id);
                break;
            case ColumnItem::Changed:
                column.index = -1;
                m_columnsRegistry->changeItem(column);
                break;
            case ColumnItem::None:
                break;
        }
    }

    populate();
}

Qt::ItemFlags FiltersColumnModel::flags(const QModelIndex& index) const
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

QVariant FiltersColumnModel::headerData(int section, Qt::Orientation orientation, int role) const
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
            return tr("Grouping Script");
        case 4:
            return tr("Display Script");
        case 5:
            return tr("Sort Script");
        default:
            break;
    }

    return {};
}

QVariant FiltersColumnModel::data(const QModelIndex& index, int role) const
{
    if(!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return {};
    }

    auto* item = static_cast<ColumnItem*>(index.internalPointer());

    if(role == Qt::FontRole) {
        return item->font();
    }

    if(role == Qt::UserRole) {
        return QVariant::fromValue(item->column());
    }

    if(index.column() == 0 && role == Qt::TextAlignmentRole) {
        return Qt::AlignCenter;
    }

    if(index.column() == 0 && role == Qt::CheckStateRole) {
        return item->column().isEnabled ? Qt::Checked : Qt::Unchecked;
    }

    const FilterColumn& columnData = item->column();

    if(role == Qt::ForegroundRole
       && ((index.column() == 3 && columnData.groupingField.isEmpty())
           || (index.column() == 5 && columnData.sortField.isEmpty()))) {
        return QApplication::palette().color(QPalette::PlaceholderText);
    }

    if(role == Qt::EditRole) {
        switch(index.column()) {
            case 1:
                return columnData.index;
            case 2:
                return columnData.name;
            case 3:
                return columnData.groupingField;
            case 4:
                return columnData.field;
            case 5:
                return columnData.sortField;
            default:
                break;
        }
    }

    if(role == Qt::DisplayRole) {
        switch(index.column()) {
            case 1:
                return columnData.index;
            case 2: {
                const QString& name = columnData.name;
                return !name.isEmpty() ? name : u"<enter name here>"_s;
            }
            case 3: {
                const QString& groupingField = columnData.groupingField;
                return !groupingField.isEmpty() ? groupingField : tr("Use display script");
            }
            case 4: {
                const QString& field = columnData.field;
                return !field.isEmpty() ? field : u"<enter field here>"_s;
            }
            case 5: {
                const QString& sortField = columnData.sortField;
                return !sortField.isEmpty() ? sortField : tr("Use grouping script");
            }
            default:
                break;
        }
    }

    return {};
}

bool FiltersColumnModel::setData(const QModelIndex& index, const QVariant& value, int role)
{
    if(!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return false;
    }

    if(role != Qt::EditRole && role != Qt::CheckStateRole) {
        return false;
    }

    auto* item          = static_cast<ColumnItem*>(index.internalPointer());
    FilterColumn column = item->column();

    if(index.column() == 0 && role == Qt::CheckStateRole) {
        const bool enabled = value.value<Qt::CheckState>() == Qt::Checked;
        if(column.isEnabled == enabled) {
            return false;
        }
        column.isEnabled = enabled;
    }
    else if(role == Qt::EditRole) {
        switch(index.column()) {
            case 2: {
                if(value.toString() == u"<enter name here>"_s || column.name == value.toString()) {
                    if(item->isEmptyDraft()) {
                        Q_EMIT pendingRowCancelled();
                    }
                    return false;
                }
                column.name = value.toString();
                break;
            }
            case 3: {
                if(column.groupingField == value.toString()) {
                    return false;
                }
                column.groupingField = value.toString();
                break;
            }
            case 4: {
                if(column.field == value.toString()) {
                    return false;
                }
                column.field = value.toString();
                break;
            }
            case 5: {
                if(column.sortField == value.toString()) {
                    return false;
                }
                column.sortField = value.toString();
                break;
            }
            default:
                return false;
        }
    }
    else {
        return false;
    }

    if(item->status() == ColumnItem::None) {
        item->setStatus(ColumnItem::Changed);
    }

    item->changeColumn(column);
    Q_EMIT dataChanged(index, index,
                       {Qt::FontRole, Qt::DisplayRole, Qt::ForegroundRole, Qt::CheckStateRole, Qt::UserRole});

    return true;
}

QModelIndex FiltersColumnModel::index(int row, int column, const QModelIndex& parent) const
{
    if(!hasIndex(row, column, parent)) {
        return {};
    }

    const ColumnItem* item = m_root.child(row);

    return createIndex(row, column, item);
}

int FiltersColumnModel::rowCount(const QModelIndex& /*parent*/) const
{
    return m_root.childCount();
}

int FiltersColumnModel::columnCount(const QModelIndex& /*parent*/) const
{
    return 6;
}

bool FiltersColumnModel::removeRows(int row, int count, const QModelIndex& /*parent*/)
{
    for(int i{row}; i < row + count; ++i) {
        const QModelIndex& index = this->index(i, 0, {});

        if(!index.isValid()) {
            return false;
        }

        auto* item = static_cast<ColumnItem*>(index.internalPointer());
        if(item) {
            if(item->status() == ColumnItem::Added) {
                beginRemoveRows({}, i, i);
                m_root.removeChild(i);
                endRemoveRows();
                m_nodes.erase(item->column().index);
            }
            else if(!item->column().isDefault) {
                item->setStatus(ColumnItem::Removed);
            }
        }
    }

    invalidateData();

    return true;
}

void FiltersColumnModel::addPendingRow()
{
    const int index = m_nodes.empty() ? 0 : m_nodes.rbegin()->first + 1;

    FilterColumn column;
    column.index = index;

    ColumnItem* item = &m_nodes.emplace(index, ColumnItem{column, &m_root}).first->second;

    item->setStatus(ColumnItem::Added);

    const int row = m_root.childCount();
    beginInsertRows({}, row, row);
    m_root.appendChild(item);
    endInsertRows();
}

void FiltersColumnModel::removePendingRow()
{
    const int row = rowCount({}) - 1;
    if(row >= 0 && m_root.child(row)->isEmptyDraft()) {
        removeRow(row);
    }
}
} // namespace Fooyin::Filters
