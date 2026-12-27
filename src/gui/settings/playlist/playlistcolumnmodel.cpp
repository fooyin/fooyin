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

#include "playlistcolumnmodel.h"

#include "playlist/playlistcolumn.h"
#include "playlist/playlistcolumnregistry.h"

#include <QApplication>

using namespace Qt::StringLiterals;

namespace {
QString normaliseWriteField(QString field)
{
    field = field.trimmed();

    if(field.isEmpty()) {
        return {};
    }

    if(field.size() >= 2 && field.startsWith(u'%') && field.endsWith(u'%')) {
        field = field.sliced(1, field.size() - 2).trimmed();
    }

    return field;
}
} // namespace

namespace Fooyin {
PlaylistColumnModel::PlaylistColumnModel(PlaylistColumnRegistry* columnsRegistry, QObject* parent)
    : RegistryTableModel{parent}
    , m_columnsRegistry{columnsRegistry}
{ }

void PlaylistColumnModel::populate()
{
    setItems(m_columnsRegistry->items());
}

ExtendableTableModel::ValidationError PlaylistColumnModel::firstError() const
{
    for(int i{0}; i < rowCount({}); ++i) {
        const auto& node = m_rows[i];
        if(node.status() == Row::Removed || node.status() == Row::None || isEmptyDraft(node)) {
            continue;
        }

        const auto& column = node.value;
        if(column.name.trimmed().isEmpty()) {
            return {.index = index(i, 2, {}), .message = tr("Enter a name for the column in row %1.").arg(i + 1)};
        }
        if(column.field.trimmed().isEmpty()) {
            return {.index = index(i, 3, {}), .message = tr("Enter a display script for ‘%1’.").arg(column.name)};
        }
    }
    return {};
}

void PlaylistColumnModel::processQueue()
{
    m_columnsRegistry->applyItems(pendingItems());
    populate();
}

QVariant PlaylistColumnModel::headerData(int section, Qt::Orientation orientation, int role) const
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
            return tr("Display Script");
        case 4:
            return tr("Sort Script");
        case 5:
            return tr("Write Field");
        default:
            break;
    }

    return {};
}

QVariant PlaylistColumnModel::data(const QModelIndex& index, int role) const
{
    if(!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return {};
    }

    const auto& item = m_rows[index.row()];

    if(role == Qt::FontRole) {
        return item.font();
    }

    if(role == Qt::TextAlignmentRole && index.column() == 0) {
        return Qt::AlignCenter;
    }

    if(role == Qt::UserRole) {
        return QVariant::fromValue(item.value);
    }

    const PlaylistColumn& columnData = item.value;
    const int column                 = index.column();
    const QString& sortField         = columnData.sortField;
    const QString& writeField        = columnData.writeField;

    if(column == 0 && role == Qt::CheckStateRole) {
        return columnData.isEnabled ? Qt::Checked : Qt::Unchecked;
    }

    if((column == 4 && role == Qt::ForegroundRole && sortField.isEmpty())
       || (column == 5 && role == Qt::ForegroundRole && writeField.isEmpty())) {
        return QApplication::palette().color(QPalette::PlaceholderText);
    }

    if(role == Qt::EditRole) {
        switch(column) {
            case 1:
                return index.row();
            case 2:
                return columnData.name;
            case 3:
                return columnData.field;
            case 4:
                return sortField;
            case 5:
                return writeField;
            default:
                break;
        }
    }

    if(role == Qt::DisplayRole) {
        switch(column) {
            case 1: {
                return index.row();
            }
            case 2: {
                const QString& name = columnData.name;
                return !name.isEmpty() ? name : u"<enter name here>"_s;
            }
            case 3: {
                const QString& field = columnData.field;
                return !field.isEmpty() ? field : u"<enter field here>"_s;
            }
            case 4: {
                return !sortField.isEmpty() ? sortField : tr("Use display script");
            }
            case 5: {
                return !writeField.isEmpty() ? writeField : tr("No write field");
            }
            default:
                break;
        }
    }

    return {};
}

bool PlaylistColumnModel::setData(const QModelIndex& index, const QVariant& value, int role)
{
    if(role != Qt::EditRole && role != Qt::CheckStateRole) {
        return false;
    }

    auto& item            = m_rows[index.row()];
    PlaylistColumn column = item.value;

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
                    if(isEmptyDraft(item)) {
                        Q_EMIT pendingRowCancelled();
                    }
                    return false;
                }
                column.name = value.toString();
                break;
            }
            case 3: {
                if(column.field == value.toString()) {
                    return false;
                }
                column.field = value.toString();
                break;
            }
            case 4: {
                const QString sortField = value.toString();
                if(column.sortField == sortField || sortField == tr("Use display script")) {
                    return false;
                }
                column.sortField = sortField;
                break;
            }
            case 5: {
                const QString writeField = normaliseWriteField(value.toString());
                if(column.writeField == writeField || writeField == tr("No write field")) {
                    return false;
                }
                column.writeField = writeField;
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

    item.value = std::move(column);
    Q_EMIT dataChanged(index, index, {Qt::FontRole, Qt::DisplayRole, Qt::CheckStateRole, Qt::UserRole});

    return true;
}

int PlaylistColumnModel::columnCount(const QModelIndex& /*parent*/) const
{
    return 6;
}

bool PlaylistColumnModel::isEmptyDraft(const Row& row) const
{
    return row.status() == Row::Added && row.value.isEnabled && row.value.name.trimmed().isEmpty()
        && row.value.field.trimmed().isEmpty() && row.value.sortField.trimmed().isEmpty()
        && row.value.writeField.trimmed().isEmpty();
}
} // namespace Fooyin
