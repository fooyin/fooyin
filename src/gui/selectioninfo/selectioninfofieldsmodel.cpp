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
SelectionInfoFieldsModel::SelectionInfoFieldsModel(SelectionInfoFieldRegistry* registry, QObject* parent)
    : RegistryTableModel{parent}
    , m_registry{registry}
{ }

void SelectionInfoFieldsModel::populate()
{
    setItems(m_registry->items());
}

ExtendableTableModel::ValidationError SelectionInfoFieldsModel::firstError() const
{
    for(int i{0}; i < rowCount({}); ++i) {
        const auto& node = m_rows[i];
        if(node.status() == Row::Removed || node.status() == Row::None || isEmptyDraft(node)) {
            continue;
        }

        const auto& field = node.value;
        if(field.name.trimmed().isEmpty()) {
            return {.index = index(i, 2, {}), .message = tr("Enter a name for the field in row %1.").arg(i + 1)};
        }
        if(field.scriptField.trimmed().isEmpty()) {
            return {.index = index(i, 3, {}), .message = tr("Enter a field for ‘%1’.").arg(field.name)};
        }
        if(std::ranges::any_of(m_rows, [&](const auto& other) {
               return &other != &node && other.status() != Row::Removed
                   && other.value.scriptField.compare(field.scriptField, Qt::CaseInsensitive) == 0;
           })) {
            return {.index   = index(i, 3, {}),
                    .message = tr("The field ‘%1’ is already in use.").arg(field.scriptField)};
        }
    }
    return {};
}

void SelectionInfoFieldsModel::processQueue()
{
    m_registry->applyItems(pendingItems());
    populate();
}

Qt::ItemFlags SelectionInfoFieldsModel::flags(const QModelIndex& index) const
{
    if(!index.isValid()) {
        return Qt::NoItemFlags;
    }

    auto flags = RegistryTableModel::flags(index);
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

    const auto& item  = m_rows[index.row()];
    const int column  = index.column();
    const auto& field = item.value;

    if(role == Qt::TextAlignmentRole) {
        return column < 2 ? QVariant{Qt::AlignCenter} : QVariant{Qt::AlignVCenter | Qt::AlignLeft};
    }
    if(role == Qt::FontRole) {
        return item.font();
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
    if(!checkIndex(index, CheckIndexOption::IndexIsValid) || (role != Qt::EditRole && role != Qt::CheckStateRole)) {
        return false;
    }

    auto& item = m_rows[index.row()];
    SelectionInfoField field{item.value};

    if(role == Qt::CheckStateRole && index.column() == 1) {
        field.isEnabled = value.value<Qt::CheckState>() == Qt::Checked;
    }
    else if(index.column() == 2) {
        const QString name = value.toString().trimmed();
        if(name == u"<enter name here>"_s || field.name == name) {
            if(isEmptyDraft(item)) {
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
        field.scriptField = std::move(scriptField);
    }
    else {
        return false;
    }

    if(item.status() == Row::None) {
        item.setStatus(Row::Changed);
    }

    item.value = std::move(field);

    Q_EMIT dataChanged(index.siblingAtColumn(0), index.siblingAtColumn(columnCount({}) - 1),
                       {Qt::FontRole, Qt::DisplayRole, Qt::CheckStateRole});

    return true;
}

int SelectionInfoFieldsModel::columnCount(const QModelIndex& /*parent*/) const
{
    return 4;
}

bool SelectionInfoFieldsModel::isEmptyDraft(const Row& row) const
{
    return row.status() == Row::Added && row.value.isEnabled && row.value.name.trimmed().isEmpty()
        && row.value.scriptField.trimmed().isEmpty();
}
} // namespace Fooyin
