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

#include "sortingmodel.h"

#include "core/library/sortingregistry.h"

using namespace Qt::StringLiterals;

namespace Fooyin {
SortingModel::SortingModel(SortingRegistry* sortRegistry, QObject* parent)
    : RegistryTableModel{parent}
    , m_sortRegistry{sortRegistry}
{ }

void SortingModel::populate()
{
    setItems(m_sortRegistry->items());
}

ExtendableTableModel::ValidationError SortingModel::firstError() const
{
    for(int i{0}; i < rowCount({}); ++i) {
        const auto& node = m_rows[i];
        if(node.status() == Row::Removed || node.status() == Row::None || isEmptyDraft(node)) {
            continue;
        }

        const auto& sortScript = node.value;
        if(sortScript.name.trimmed().isEmpty()) {
            return {.index = index(i, 2, {}), .message = tr("Enter a name for the sort order in row %1.").arg(i + 1)};
        }
        if(sortScript.script.trimmed().isEmpty()) {
            return {.index = index(i, 3, {}), .message = tr("Enter a sort script for ‘%1’.").arg(sortScript.name)};
        }
    }
    return {};
}

void SortingModel::processQueue()
{
    m_sortRegistry->applyItems(pendingItems());
    populate();
}

QVariant SortingModel::headerData(int section, Qt::Orientation orientation, int role) const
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
            return tr("Sort Script");
        default:
            break;
    }

    return {};
}

QVariant SortingModel::data(const QModelIndex& index, int role) const
{
    if(!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return {};
    }

    const auto& item = m_rows[index.row()];

    if(role == Qt::FontRole) {
        return item.font();
    }

    if(role == Qt::UserRole) {
        return QVariant::fromValue(item.value);
    }

    if(index.column() == 0 && role == Qt::TextAlignmentRole) {
        return Qt::AlignCenter;
    }

    if(index.column() == 0 && role == Qt::CheckStateRole) {
        return item.value.isEnabled ? Qt::Checked : Qt::Unchecked;
    }

    if(role == Qt::DisplayRole || role == Qt::EditRole) {
        switch(index.column()) {
            case 1:
                return index.row();
            case 2: {
                const QString& name = item.value.name;
                return role == Qt::EditRole || !name.isEmpty() ? name : u"<enter name here>"_s;
            }
            case 3: {
                const QString& field = item.value.script;
                return role == Qt::EditRole || !field.isEmpty() ? field : u"<enter sort script here>"_s;
            }
            default:
                break;
        }
    }

    return {};
}

bool SortingModel::setData(const QModelIndex& index, const QVariant& value, int role)
{
    if(!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return false;
    }

    if(role != Qt::EditRole && role != Qt::CheckStateRole) {
        return false;
    }

    auto& item            = m_rows[index.row()];
    SortScript sortScript = item.value;

    if(index.column() == 0 && role == Qt::CheckStateRole) {
        const bool enabled = value.value<Qt::CheckState>() == Qt::Checked;
        if(sortScript.isEnabled == enabled) {
            return false;
        }
        sortScript.isEnabled = enabled;
    }
    else if(role == Qt::EditRole) {
        switch(index.column()) {
            case 2: {
                if(value.toString() == u"<enter name here>"_s || sortScript.name == value.toString()) {
                    if(isEmptyDraft(item)) {
                        Q_EMIT pendingRowCancelled();
                    }
                    return false;
                }
                sortScript.name = value.toString();
                break;
            }
            case 3: {
                if(sortScript.script == value.toString()) {
                    return false;
                }
                sortScript.script = value.toString();
                break;
            }
            default:
                return false;
        }
    }
    else {
        return false;
    }

    if(item.status() == Row::None) {
        item.setStatus(Row::Changed);
    }

    item.value = std::move(sortScript);
    Q_EMIT dataChanged(index, index.siblingAtColumn(columnCount({}) - 1),
                       {Qt::DisplayRole, Qt::FontRole, Qt::CheckStateRole, Qt::UserRole});

    return true;
}

int SortingModel::columnCount(const QModelIndex& /*parent*/) const
{
    return 4;
}

bool SortingModel::isEmptyDraft(const Row& row) const
{
    return row.status() == Row::Added && row.value.isEnabled && row.value.name.trimmed().isEmpty()
        && row.value.script.trimmed().isEmpty();
}
} // namespace Fooyin
