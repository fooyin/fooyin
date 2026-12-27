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

#include "librarytree/librarytreegroup.h"

#include "settings/registrytablemodel.h"

namespace Fooyin {
class LibraryTreeGroupRegistry;
struct LibraryTreeGrouping;

class LibraryTreeGroupModel : public RegistryTableModel<LibraryTreeGrouping>
{
    Q_OBJECT

public:
    explicit LibraryTreeGroupModel(LibraryTreeGroupRegistry* groupsRegistry, QObject* parent = nullptr);

    void populate();
    [[nodiscard]] ValidationError firstError() const;
    int processQueue(int currentRow);

    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    [[nodiscard]] int columnCount(const QModelIndex& parent) const override;

    void addPendingRow() override;

protected:
    [[nodiscard]] bool isEmptyDraft(const Row& row) const override;

private:
    LibraryTreeGroupRegistry* m_groupsRegistry;
};
} // namespace Fooyin
