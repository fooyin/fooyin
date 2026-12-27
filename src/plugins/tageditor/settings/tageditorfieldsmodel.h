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

#pragma once

#include "tageditorfield.h"

#include <gui/settings/registrytablemodel.h>

namespace Fooyin::TagEditor {
class TagEditorFieldRegistry;

class TagEditorFieldsModel : public RegistryTableModel<TagEditorField>
{
    Q_OBJECT

public:
    explicit TagEditorFieldsModel(TagEditorFieldRegistry* registry, QObject* parent = nullptr);

    void populate();
    [[nodiscard]] ValidationError firstError() const;
    void processQueue();

    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex& index) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    [[nodiscard]] int columnCount(const QModelIndex& parent) const override;

protected:
    [[nodiscard]] bool isEmptyDraft(const Row& row) const override;

private:
    TagEditorFieldRegistry* m_fieldRegistry;
};
} // namespace Fooyin::TagEditor
