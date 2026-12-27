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

#pragma once

#include "registrytableview.h"

#include <utils/treestatusitem.h>

#include <algorithm>
#include <vector>

namespace Fooyin {
template <typename Item>
class RegistryTableModel : public ReorderableTableModel
{
public:
    using ReorderableTableModel::ReorderableTableModel;

    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex& index) const override
    {
        auto flags = ReorderableTableModel::flags(index);
        if(index.column() == 0) {
            flags |= Qt::ItemIsUserCheckable;
        }
        else if(index.column() >= 2) {
            flags |= Qt::ItemIsEditable;
        }
        return flags;
    }

    [[nodiscard]] int rowCount(const QModelIndex& parent) const override
    {
        return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
    }

    bool removeRows(int row, int count, const QModelIndex& parent) override
    {
        if(parent.isValid() || row < 0 || count <= 0 || row > rowCount({}) - count) {
            return false;
        }

        for(int i{row + count - 1}; i >= row; --i) {
            if(m_rows[i].status() == Row::Added) {
                beginRemoveRows({}, i, i);
                m_rows.erase(m_rows.begin() + i);
                endRemoveRows();
            }
            else {
                if constexpr(requires { m_rows[i].value.isDefault; }) {
                    if(m_rows[i].value.isDefault) {
                        continue;
                    }
                }
                m_rows[i].setStatus(Row::Removed);
            }
        }

        invalidateData();
        return true;
    }

    void addPendingRow() override
    {
        appendDraft({});
    }

    void removePendingRow() override
    {
        for(int row{rowCount({}) - 1}; row >= 0; --row) {
            if(isEmptyDraft(m_rows[row])) {
                removeRow(row);
                return;
            }
        }
    }

protected:
    void rotateRows(int first, int middle, int last) override
    {
        std::rotate(m_rows.begin() + first, m_rows.begin() + middle, m_rows.begin() + last);
    }

    struct Row : TreeStatusItem<Row>
    {
        explicit Row(Item item)
            : TreeStatusItem<Row>{nullptr}
            , value{std::move(item)}
        { }

        Item value;
    };

    [[nodiscard]] virtual bool isEmptyDraft(const Row& row) const = 0;

    void appendDraft(Item item)
    {
        const int row = rowCount({});
        beginInsertRows({}, row, row);
        m_rows.emplace_back(std::move(item)).setStatus(Row::Added);
        endInsertRows();
    }

    void setItems(std::vector<Item> items)
    {
        beginResetModel();
        m_rows.clear();
        for(auto& item : items) {
            m_rows.emplace_back(std::move(item));
        }
        endResetModel();
    }

    [[nodiscard]] bool shouldKeep(const Row& row) const
    {
        return row.status() != Row::Removed && !isEmptyDraft(row);
    }

    [[nodiscard]] std::vector<Item> pendingItems() const
    {
        std::vector<Item> items;
        for(const auto& row : m_rows) {
            if(shouldKeep(row)) {
                items.push_back(row.value);
            }
        }
        return items;
    }

    std::vector<Row> m_rows;
};
} // namespace Fooyin
