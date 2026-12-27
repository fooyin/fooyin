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

#include "selectioninfofieldsmodel.h"

#include "selectioninfofieldregistry.h"

#include <utils/helpers.h>

using namespace Qt::StringLiterals;

namespace Fooyin {
SelectionInfoFieldItem::SelectionInfoFieldItem()
    : SelectionInfoFieldItem{{}, nullptr}
{ }

SelectionInfoFieldItem::SelectionInfoFieldItem(SelectionInfoField field, SelectionInfoFieldItem* parent)
    : TreeStatusItem{parent}
    , m_field{std::move(field)}
{ }

bool SelectionInfoFieldItem::isEmptyDraft() const
{
    return status() == Added && m_field.isEnabled && m_field.name.trimmed().isEmpty()
        && m_field.scriptField.trimmed().isEmpty();
}

SelectionInfoFieldsModel::SelectionInfoFieldsModel(SelectionInfoFieldRegistry* registry, QObject* parent)
    : ExtendableTableModel{parent}
    , m_registry{registry}
{ }

void SelectionInfoFieldsModel::populate()
{
    beginResetModel();
    m_root = {};
    m_nodes.clear();

    for(const auto& field : m_registry->items()) {
        auto* child = m_nodes.emplace_back(std::make_unique<SelectionInfoFieldItem>(field, &m_root)).get();
        m_root.appendChild(child);
    }

    endResetModel();
}

ExtendableTableModel::ValidationError SelectionInfoFieldsModel::firstError() const
{
    for(const auto& node : m_nodes) {
        if(node->status() == SelectionInfoFieldItem::Removed || node->status() == SelectionInfoFieldItem::None
           || node->isEmptyDraft()) {
            continue;
        }

        const auto& field = node->m_field;
        if(field.name.trimmed().isEmpty()) {
            return {.index   = index(node->row(), 2, {}),
                    .message = tr("Enter a name for the field in row %1.").arg(node->row() + 1)};
        }
        if(field.scriptField.trimmed().isEmpty()) {
            return {.index = index(node->row(), 3, {}), .message = tr("Enter a field for ‘%1’.").arg(field.name)};
        }
        if(std::ranges::any_of(m_nodes, [&](const auto& other) {
               return other != node && other->status() != SelectionInfoFieldItem::Removed
                   && other->m_field.scriptField.compare(field.scriptField, Qt::CaseInsensitive) == 0;
           })) {
            return {.index   = index(node->row(), 3, {}),
                    .message = tr("The field ‘%1’ is already in use.").arg(field.scriptField)};
        }
    }
    return {};
}

void SelectionInfoFieldsModel::processQueue()
{
    std::vector<SelectionInfoField> fields;
    for(const auto& node : m_nodes) {
        if(node->status() == SelectionInfoFieldItem::Removed || node->isEmptyDraft()) {
            continue;
        }

        fields.push_back(node->m_field);
    }

    m_registry->applyItems(std::move(fields));
    populate();
}

Qt::ItemFlags SelectionInfoFieldsModel::flags(const QModelIndex& index) const
{
    if(!index.isValid()) {
        return Qt::NoItemFlags;
    }

    auto flags = ExtendableTableModel::flags(index);
    flags |= Qt::ItemIsEditable;
    if(index.column() == 1) {
        flags |= Qt::ItemIsUserCheckable;
    }
    return flags;
}

QVariant SelectionInfoFieldsModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if(role == Qt::TextAlignmentRole) {
        return Qt::AlignCenter;
    }
    if(role != Qt::DisplayRole || orientation == Qt::Vertical) {
        return {};
    }

    switch(section) {
        case 0:
            return tr("Index");
        case 1:
            return tr("Enabled");
        case 2:
            return tr("Name");
        case 3:
            return tr("Field");
        default:
            return {};
    }
}

QVariant SelectionInfoFieldsModel::data(const QModelIndex& index, int role) const
{
    if(!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return {};
    }

    const auto* item  = static_cast<SelectionInfoFieldItem*>(index.internalPointer());
    const int column  = index.column();
    const auto& field = item->m_field;

    if(role == Qt::TextAlignmentRole) {
        return column < 2 ? QVariant{Qt::AlignCenter} : QVariant{Qt::AlignVCenter | Qt::AlignLeft};
    }
    if(role == Qt::FontRole) {
        return item->font();
    }
    if(role == Qt::UserRole) {
        return QVariant::fromValue(field);
    }
    if(role == Qt::CheckStateRole && column == 1) {
        return field.isEnabled ? Qt::Checked : Qt::Unchecked;
    }
    if(role == Qt::DisplayRole || role == Qt::EditRole) {
        switch(column) {
            case 0:
                return index.row();
            case 2:
                return role == Qt::DisplayRole && field.name.isEmpty() ? u"<enter name here>"_s : field.name;
            case 3:
                return role == Qt::DisplayRole && field.scriptField.isEmpty() ? u"<enter field here>"_s
                                                                              : field.scriptField;
            default:
                break;
        }
    }
    return {};
}

bool SelectionInfoFieldsModel::setData(const QModelIndex& index, const QVariant& value, int role)
{
    if(role != Qt::EditRole && role != Qt::CheckStateRole) {
        return false;
    }

    auto* item = static_cast<SelectionInfoFieldItem*>(index.internalPointer());
    SelectionInfoField field{item->m_field};

    if(role == Qt::CheckStateRole && index.column() == 1) {
        field.isEnabled = value.value<Qt::CheckState>() == Qt::Checked;
    }
    else if(index.column() == 2) {
        const QString name = value.toString().trimmed();
        if(name == u"<enter name here>"_s || field.name == name) {
            if(item->isEmptyDraft()) {
                Q_EMIT pendingRowCancelled();
            }
            return false;
        }
        field.name = name;
    }
    else if(index.column() == 3) {
        QString scriptField = value.toString().trimmed();
        scriptField.remove(u'%');
        if(scriptField == u"<enter field here>"_s || field.scriptField == scriptField) {
            return false;
        }
        field.scriptField = scriptField;
    }
    else {
        return false;
    }

    if(item->status() == SelectionInfoFieldItem::None) {
        item->setStatus(SelectionInfoFieldItem::Changed);
    }

    item->m_field = field;

    Q_EMIT dataChanged(index.siblingAtColumn(0), index.siblingAtColumn(columnCount({}) - 1),
                       {Qt::FontRole, Qt::DisplayRole, Qt::CheckStateRole});

    return true;
}

QModelIndex SelectionInfoFieldsModel::index(int row, int column, const QModelIndex& parent) const
{
    if(!hasIndex(row, column, parent)) {
        return {};
    }
    return createIndex(row, column, m_root.child(row));
}

int SelectionInfoFieldsModel::rowCount(const QModelIndex& /*parent*/) const
{
    return m_root.childCount();
}

int SelectionInfoFieldsModel::columnCount(const QModelIndex& /*parent*/) const
{
    return 4;
}

bool SelectionInfoFieldsModel::removeRows(int row, int count, const QModelIndex& /*parent*/)
{
    for(int i{row}; i < row + count; ++i) {
        auto* item = m_root.child(i);
        if(!item) {
            return false;
        }
        if(item->status() == SelectionInfoFieldItem::Added) {
            beginRemoveRows({}, i, i);
            m_root.removeChild(i);
            m_nodes.erase(m_nodes.begin() + i);
            endRemoveRows();
        }
        else {
            item->setStatus(SelectionInfoFieldItem::Removed);
        }
    }
    invalidateData();
    return true;
}

void SelectionInfoFieldsModel::addPendingRow()
{
    const SelectionInfoField field;
    auto* item = m_nodes.emplace_back(std::make_unique<SelectionInfoFieldItem>(field, &m_root)).get();
    item->setStatus(SelectionInfoFieldItem::Added);

    const int row = m_root.childCount();
    beginInsertRows({}, row, row);
    m_root.appendChild(item);
    endInsertRows();
}

void SelectionInfoFieldsModel::removePendingRow()
{
    for(const auto& node : m_nodes) {
        if(node->isEmptyDraft()) {
            removeRow(node->row());
            return;
        }
    }
}

void SelectionInfoFieldsModel::moveRowsUp(const QModelIndexList& indexes)
{
    const int destination = indexes.front().row() - 1;
    if(destination < 0) {
        return;
    }

    const int first = indexes.front().row();
    const int last  = indexes.back().row();
    beginMoveRows({}, first, last, {}, destination);

    int current = destination;
    for(const auto& index : indexes) {
        auto* item = static_cast<SelectionInfoFieldItem*>(index.internalPointer());
        item->resetRow();
        const int oldRow = item->row();
        m_root.moveChild(oldRow, current);
        Utils::move(m_nodes, oldRow, current);
        ++current;
    }

    m_root.resetChildren();
    endMoveRows();
}

void SelectionInfoFieldsModel::moveRowsDown(const QModelIndexList& indexes)
{
    const int destination = indexes.back().row() + 2;
    if(destination > rowCount({})) {
        return;
    }

    const int first = indexes.front().row();
    const int last  = indexes.back().row();
    beginMoveRows({}, first, last, {}, destination);

    for(const auto& index : indexes) {
        auto* item = static_cast<SelectionInfoFieldItem*>(index.internalPointer());
        item->resetRow();
        const int oldRow = item->row();
        m_root.moveChild(oldRow, destination);
        Utils::move(m_nodes, oldRow, destination - 1);
    }

    m_root.resetChildren();
    endMoveRows();
}
} // namespace Fooyin
