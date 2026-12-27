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

TagEditorFieldItem::TagEditorFieldItem()
    : TagEditorFieldItem{{}, nullptr}
{ }

TagEditorFieldItem::TagEditorFieldItem(TagEditorField field, TagEditorFieldItem* parent)
    : TreeStatusItem{parent}
    , m_field{std::move(field)}
{ }

TagEditorField TagEditorFieldItem::field() const
{
    return m_field;
}

bool TagEditorFieldItem::isEmptyDraft() const
{
    return status() == Added && m_field.isEnabled && !m_field.multiline && !m_field.multivalue
        && m_field.name.trimmed().isEmpty() && m_field.scriptField.trimmed().isEmpty();
}

void TagEditorFieldItem::changeField(const TagEditorField& field)
{
    m_field = field;
}

TagEditorFieldsModel::TagEditorFieldsModel(TagEditorFieldRegistry* registry, QObject* parent)
    : ExtendableTableModel{parent}
    , m_fieldRegistry{registry}
{ }

void TagEditorFieldsModel::populate()
{
    beginResetModel();
    m_root = {};
    m_nodes.clear();

    const auto fields = m_fieldRegistry->items();

    for(const auto& field : fields) {
        auto* child = m_nodes.emplace_back(std::make_unique<TagEditorFieldItem>(field, &m_root)).get();
        m_root.appendChild(child);
    }

    endResetModel();
}

ExtendableTableModel::ValidationError TagEditorFieldsModel::firstError() const
{
    for(const auto& node : m_nodes) {
        if(node->status() == TagEditorFieldItem::Removed || node->status() == TagEditorFieldItem::None
           || node->isEmptyDraft()) {
            continue;
        }

        const auto field = node->field();
        if(field.name.trimmed().isEmpty()) {
            return {.index   = index(node->row(), 2, {}),
                    .message = tr("Enter a name for the field in row %1.").arg(node->row() + 1)};
        }
        if(field.scriptField.trimmed().isEmpty()) {
            return {.index = index(node->row(), 3, {}), .message = tr("Enter a field for ‘%1’.").arg(field.name)};
        }
        if(std::ranges::any_of(m_nodes, [&](const auto& other) {
               return other != node && other->status() != TagEditorFieldItem::Removed
                   && other->field().scriptField.compare(field.scriptField, Qt::CaseInsensitive) == 0;
           })) {
            return {.index   = index(node->row(), 3, {}),
                    .message = tr("The field ‘%1’ is already in use.").arg(field.scriptField)};
        }
    }
    return {};
}

void TagEditorFieldsModel::processQueue()
{
    std::vector<TagEditorField> fields;
    for(const auto& node : m_nodes) {
        if(node->status() == TagEditorFieldItem::Removed || node->isEmptyDraft()) {
            continue;
        }

        auto field = node->field();
        if(node->status() != TagEditorFieldItem::None) {
            normaliseMultiValueField(field);
        }
        fields.push_back(std::move(field));
    }

    m_fieldRegistry->applyItems(std::move(fields));
    populate();
}

Qt::ItemFlags TagEditorFieldsModel::flags(const QModelIndex& index) const
{
    if(!index.isValid()) {
        return Qt::NoItemFlags;
    }

    auto flags = ExtendableTableModel::flags(index);
    flags |= Qt::ItemIsEditable;

    if(index.column() == 1 || index.column() == 4) {
        flags |= Qt::ItemIsUserCheckable;
    }
    else if(index.column() == 5) {
        auto* item = static_cast<TagEditorFieldItem*>(index.internalPointer());
        if(item && canFieldBeMultiValue(item->field())) {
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

    auto* item       = static_cast<TagEditorFieldItem*>(index.internalPointer());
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
        return item->font();
    }

    if(role == Qt::UserRole) {
        return QVariant::fromValue(item->field());
    }

    if(role == Qt::CheckStateRole) {
        if(column == 1) {
            if(item->field().isEnabled) {
                return Qt::Checked;
            }
            return Qt::Unchecked;
        }
        if(column == 4) {
            if(item->field().multiline) {
                return Qt::Checked;
            }
            return Qt::Unchecked;
        }
        if(column == 5) {
            if(canFieldBeMultiValue(item->field()) && item->field().multivalue) {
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
                const QString& name = item->field().name;
                return role == Qt::EditRole || !name.isEmpty() ? name : u"<enter name here>"_s;
            }
            case 3: {
                const QString& field = item->field().scriptField;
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
    if(role != Qt::EditRole && role != Qt::CheckStateRole) {
        return false;
    }

    auto* item           = static_cast<TagEditorFieldItem*>(index.internalPointer());
    const int column     = index.column();
    TagEditorField field = item->field();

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
                if(item->isEmptyDraft()) {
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

    if(item->status() == TagEditorFieldItem::None) {
        item->setStatus(TagEditorFieldItem::Changed);
    }

    item->changeField(field);
    Q_EMIT dataChanged(index.siblingAtColumn(0), index.siblingAtColumn(columnCount({}) - 1),
                       {Qt::FontRole, Qt::DisplayRole, Qt::CheckStateRole});

    return true;
}

QModelIndex TagEditorFieldsModel::index(int row, int column, const QModelIndex& parent) const
{
    if(!hasIndex(row, column, parent)) {
        return {};
    }

    const TagEditorFieldItem* item = m_root.child(row);

    return createIndex(row, column, item);
}

int TagEditorFieldsModel::rowCount(const QModelIndex& /*parent*/) const
{
    return m_root.childCount();
}

int TagEditorFieldsModel::columnCount(const QModelIndex& /*parent*/) const
{
    return 6;
}

bool TagEditorFieldsModel::removeRows(int row, int count, const QModelIndex& /*parent*/)
{
    for(int i{row}; i < row + count; ++i) {
        const QModelIndex& index = this->index(i, 0, {});

        if(!index.isValid()) {
            return false;
        }

        if(auto* item = static_cast<TagEditorFieldItem*>(index.internalPointer())) {
            if(item->status() == TagEditorFieldItem::Added) {
                beginRemoveRows({}, i, i);
                m_root.removeChild(i);
                endRemoveRows();
                m_nodes.erase(m_nodes.begin() + i);
            }
            else if(!item->field().isDefault) {
                item->setStatus(TagEditorFieldItem::Removed);
            }
        }
    }

    invalidateData();

    return true;
}

void TagEditorFieldsModel::addPendingRow()
{
    const TagEditorField field;
    auto* item = m_nodes.emplace_back(std::make_unique<TagEditorFieldItem>(field, &m_root)).get();
    item->setStatus(TagEditorFieldItem::Added);

    const int row = m_root.childCount();
    beginInsertRows({}, row, row);
    m_root.appendChild(item);
    endInsertRows();
}

void TagEditorFieldsModel::removePendingRow()
{
    for(const auto& node : m_nodes) {
        if(node->isEmptyDraft()) {
            removeRow(node->row());
            return;
        }
    }
}

void TagEditorFieldsModel::moveRowsUp(const QModelIndexList& indexes)
{
    const int row = indexes.front().row() - 1;
    if(row < 0) {
        return;
    }

    const auto children = std::views::transform(
        indexes, [](const QModelIndex& index) { return static_cast<TagEditorFieldItem*>(index.internalPointer()); });

    int currRow{row};
    const int firstRow = children.front()->row();
    const int lastRow  = static_cast<int>(firstRow + children.size()) - 1;

    beginMoveRows({}, firstRow, lastRow, {}, row);

    for(auto* childItem : children) {
        childItem->resetRow();
        const int oldRow = childItem->row();
        m_root.moveChild(oldRow, currRow);
        Utils::move(m_nodes, oldRow, currRow);
        ++currRow;
    }

    m_root.resetChildren();
    endMoveRows();
}

void TagEditorFieldsModel::moveRowsDown(const QModelIndexList& indexes)
{
    const int row = indexes.back().row() + 2;
    if(row > rowCount({})) {
        return;
    }

    const auto children = std::views::transform(
        indexes, [](const QModelIndex& index) { return static_cast<TagEditorFieldItem*>(index.internalPointer()); });

    const int firstRow = children.front()->row();
    const int lastRow  = static_cast<int>(firstRow + children.size()) - 1;

    beginMoveRows({}, firstRow, lastRow, {}, row);

    for(auto* childItem : children) {
        childItem->resetRow();
        const int oldRow = childItem->row();
        m_root.moveChild(oldRow, row);
        Utils::move(m_nodes, oldRow, row - 1);
    }

    m_root.resetChildren();
    endMoveRows();
}
} // namespace Fooyin::TagEditor
