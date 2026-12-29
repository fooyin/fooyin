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

#include "settings/registrytableview.h"

#include <vector>

namespace Fooyin {
template <typename Registry>
class ScriptActionsModel : public ReorderableTableModel
{
    using Item = Registry::ItemList::value_type;

public:
    explicit ScriptActionsModel(Registry* registry, QObject* parent);

    void populate();
    [[nodiscard]] std::vector<Item> pendingItems() const;
    [[nodiscard]] ValidationError firstError() const;
    void apply();
    void reset();

    Item& item(int row);

    [[nodiscard]] int rowCount(const QModelIndex& parent) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent) const override;
    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex& index) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    bool removeRows(int row, int count, const QModelIndex& parent) override;

    void addPendingRow() override;
    void removePendingRow() override;

protected:
    void rotateRows(int first, int middle, int last) override;

private:
    static bool isEmptyDraft(const Item& item);

    Registry* m_registry;
    std::vector<Item> m_items;
};
} // namespace Fooyin
