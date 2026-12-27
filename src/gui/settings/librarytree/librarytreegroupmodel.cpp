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

#include <QApplication>
#include <QPalette>

using namespace Qt::StringLiterals;

namespace Fooyin {
LibraryTreeGroupModel::LibraryTreeGroupModel(LibraryTreeGroupRegistry* groupsRegistry, QObject* parent)
    : RegistryTableModel{parent}
    , m_groupsRegistry{groupsRegistry}
{ }

void LibraryTreeGroupModel::populate()
{
    setItems(m_groupsRegistry->items());
}

ExtendableTableModel::ValidationError LibraryTreeGroupModel::firstError() const
{
    for(int i{0}; i < rowCount({}); ++i) {
        const auto& node = m_rows[i];
        if(node.status() == Row::Removed || node.status() == Row::None || isEmptyDraft(node)) {
            continue;
        }

        const auto& group = node.value;
        if(group.name.trimmed().isEmpty()) {
            return {.index = index(i, 2, {}), .message = tr("Enter a name for the group in row %1.").arg(i + 1)};
        }
        if(group.script.trimmed().isEmpty()) {
            return {.index = index(i, 4, {}), .message = tr("Enter a display script for ‘%1’.").arg(group.name)};
        }
    }
    return {};
}

int LibraryTreeGroupModel::processQueue(int currentRow)
{
    int selectedRow{0};
    for(int i{0}; i < currentRow; ++i) {
        if(shouldKeep(m_rows[i])) {
            ++selectedRow;
        }
    }

    m_groupsRegistry->applyItems(pendingItems());
    populate();
    return std::min(selectedRow, rowCount({}) - 1);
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

    const LibraryTreeGrouping& group = item.value;

    if(role == Qt::ForegroundRole
       && ((index.column() == 3 && group.groupingScript.isEmpty())
           || (index.column() == 5 && group.sortScript.isEmpty()))) {
        return QApplication::palette().color(QPalette::PlaceholderText);
    }

    if(role == Qt::EditRole) {
        switch(index.column()) {
            case 1:
                return index.row();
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
                return index.row();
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

    auto& item = m_rows[index.row()];
    auto group = item.value;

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
                    if(isEmptyDraft(item)) {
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

    if(item.status() == Row::None) {
        item.setStatus(Row::Changed);
    }

    item.value = std::move(group);
    Q_EMIT dataChanged(index, index.siblingAtColumn(columnCount({}) - 1),
                       {Qt::FontRole, Qt::DisplayRole, Qt::CheckStateRole, Qt::UserRole});

    return true;
}

int LibraryTreeGroupModel::columnCount(const QModelIndex& /*parent*/) const
{
    return 6;
}

void LibraryTreeGroupModel::addPendingRow()
{
    LibraryTreeGrouping group;
    group.name = tr("New grouping");
    appendDraft(std::move(group));
}

bool LibraryTreeGroupModel::isEmptyDraft(const Row& row) const
{
    return row.status() == Row::Added && row.value.isEnabled && row.value.name.trimmed().isEmpty()
        && row.value.script.trimmed().isEmpty() && row.value.groupingScript.trimmed().isEmpty()
        && row.value.sortScript.trimmed().isEmpty();
}
} // namespace Fooyin
