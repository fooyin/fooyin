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

#pragma once

#include "fygui_export.h"

#include "filterfwd.h"

#include <gui/widgets/extendabletableview.h>
#include <utils/tablemodel.h>
#include <utils/treestatusitem.h>

namespace Fooyin::Filters {
class FilterColumnRegistry;
class FieldItem;

class ColumnItem : public TreeStatusItem<ColumnItem>
{
public:
    ColumnItem();
    explicit ColumnItem(FilterColumn column, ColumnItem* parent);

    [[nodiscard]] FilterColumn column() const;
    [[nodiscard]] bool isEmptyDraft() const;
    void changeColumn(const FilterColumn& column);

private:
    FilterColumn m_column;
};

class FYGUI_EXPORT FiltersColumnModel : public ExtendableTableModel
{
    Q_OBJECT

public:
    explicit FiltersColumnModel(FilterColumnRegistry* columnsRegistry, QObject* parent = nullptr);

    void populate();
    [[nodiscard]] ValidationError firstError() const;
    void processQueue();

    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex& index) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    [[nodiscard]] QModelIndex index(int row, int column, const QModelIndex& parent) const override;
    [[nodiscard]] int rowCount(const QModelIndex& parent) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent) const override;

    [[nodiscard]] bool removeRows(int row, int count, const QModelIndex& parent) override;

    void addPendingRow() override;
    void removePendingRow() override;

private:
    FilterColumnRegistry* m_columnsRegistry;
    ColumnItem m_root;
    std::map<int, ColumnItem> m_nodes;
};
} // namespace Fooyin::Filters
