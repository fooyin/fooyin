/*
 * Fooyin
 * Copyright © 2024, Luke Taylor <luket@pm.me>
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

#include "tageditorfieldsmodel.h"

#include "settings/tageditorfieldregistry.h"

#include <core/track.h>

using namespace Qt::StringLiterals;

namespace Fooyin::TagEditor {
namespace {
bool canFieldBeMultiValue(const TagEditorField& field)
{
    return !field.scriptField.isEmpty()
        && (Track::isMultiValueTag(field.scriptField) || Track::isExtraTag(field.scriptField));
}

void normaliseMultiValueField(TagEditorField& field)
{
    if(!canFieldBeMultiValue(field)) {
        field.multivalue = false;
    }
}
} // namespace

TagEditorFieldsModel::TagEditorFieldsModel(TagEditorFieldRegistry* registry, QObject* parent)
    : RegistryTableModel{parent}
    , m_fieldRegistry{registry}
{ }

void TagEditorFieldsModel::populate()
{
    setItems(m_fieldRegistry->items());
}

ExtendableTableModel::ValidationError TagEditorFieldsModel::firstError() const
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

void TagEditorFieldsModel::processQueue()
{
    for(auto& row : m_rows) {
        if(row.status() == Row::Changed || row.status() == Row::Added) {
            normaliseMultiValueField(row.value);
        }
    }
    m_fieldRegistry->applyItems(pendingItems());
    populate();
}

Qt::ItemFlags TagEditorFieldsModel::flags(const QModelIndex& index) const
{
    if(!index.isValid()) {
        return Qt::NoItemFlags;
    }

    auto flags = RegistryTableModel::flags(index);
    flags |= Qt::ItemIsEditable;

    if(index.column() == 1 || index.column() == 4) {
        flags |= Qt::ItemIsUserCheckable;
    }
    else if(index.column() == 5) {
        if(canFieldBeMultiValue(m_rows[index.row()].value)) {
            flags |= Qt::ItemIsUserCheckable;
        }
        else {
            flags &= ~(Qt::ItemIsEditable | Qt::ItemIsEnabled);
        }
    }

    return flags;
}

QVariant TagEditorFieldsModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if(role == Qt::TextAlignmentRole) {
        return Qt::AlignCenter;
    }

    if(role != Qt::DisplayRole || orientation == Qt::Orientation::Vertical) {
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
        case 4:
            return tr("Multi-line");
        case 5:
            return tr("Multi-value");
        default:
            break;
    }

    return {};
}

QVariant TagEditorFieldsModel::data(const QModelIndex& index, int role) const
{
    if(!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return {};
    }

    const auto& item = m_rows[index.row()];
    const int column = index.column();

    if(role == Qt::TextAlignmentRole) {
        switch(column) {
            case 0:
            case 1:
                return Qt::AlignCenter;
            case 2:
            case 3:
                return (Qt::AlignVCenter | Qt::AlignLeft).toInt();
            case 4:
            case 5:
                return Qt::AlignCenter;
            default:
                return {};
        }
    }

    if(role == Qt::FontRole) {
        return item.font();
    }

    if(role == Qt::UserRole) {
        return QVariant::fromValue(item.value);
    }

    if(role == Qt::CheckStateRole) {
        if(column == 1) {
            if(item.value.isEnabled) {
                return Qt::Checked;
            }
            return Qt::Unchecked;
        }
        if(column == 4) {
            if(item.value.multiline) {
                return Qt::Checked;
            }
            return Qt::Unchecked;
        }
        if(column == 5) {
            if(canFieldBeMultiValue(item.value) && item.value.multivalue) {
                return Qt::Checked;
            }
            return Qt::Unchecked;
        }
    }

    if(role == Qt::DisplayRole || role == Qt::EditRole) {
        switch(column) {
            case 0:
                return index.row();
            case 2: {
                const QString& name = item.value.name;
                return role == Qt::EditRole || !name.isEmpty() ? name : u"<enter name here>"_s;
            }
            case 3: {
                const QString& field = item.value.scriptField;
                return role == Qt::EditRole || !field.isEmpty() ? field : u"<enter field here>"_s;
            }
            default:
                break;
        }
    }

    return {};
}

bool TagEditorFieldsModel::setData(const QModelIndex& index, const QVariant& value, int role)
{
    if(!checkIndex(index, CheckIndexOption::IndexIsValid) || (role != Qt::EditRole && role != Qt::CheckStateRole)) {
        return false;
    }

    auto& item           = m_rows[index.row()];
    const int column     = index.column();
    TagEditorField field = item.value;

    if(role == Qt::CheckStateRole) {
        const bool checked = value.value<Qt::CheckState>() == Qt::Checked;
        if(column == 1) {
            field.isEnabled = checked;
        }
        if(column == 4) {
            field.multiline = checked;
        }
        else if(column == 5) {
            if(!canFieldBeMultiValue(field)) {
                return false;
            }
            field.multivalue = checked;
        }
    }

    switch(index.column()) {
        case 2: {
            if(value.toString() == u"<enter name here>"_s || field.name == value.toString()) {
                if(isEmptyDraft(item)) {
                    Q_EMIT pendingRowCancelled();
                }
                return false;
            }
            field.name = value.toString();
            break;
        }
        case 3: {
            QString setValue = value.toString().trimmed();
            setValue.remove(u'%');

            if(field.scriptField == setValue) {
                return false;
            }

            field.scriptField = std::move(setValue);
            break;
        }
        default:
            break;
    }

    if(item.status() == Row::None) {
        item.setStatus(Row::Changed);
    }

    item.value = std::move(field);
    Q_EMIT dataChanged(index.siblingAtColumn(0), index.siblingAtColumn(columnCount({}) - 1),
                       {Qt::FontRole, Qt::DisplayRole, Qt::CheckStateRole});

    return true;
}

int TagEditorFieldsModel::columnCount(const QModelIndex& /*parent*/) const
{
    return 6;
}

bool TagEditorFieldsModel::isEmptyDraft(const Row& row) const
{
    return row.status() == Row::Added && row.value.isEnabled && !row.value.multiline && !row.value.multivalue
        && row.value.name.trimmed().isEmpty() && row.value.scriptField.trimmed().isEmpty();
}
} // namespace Fooyin::TagEditor
