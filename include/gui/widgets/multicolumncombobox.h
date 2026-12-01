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

#include "fygui_export.h"

#include <QComboBox>

namespace Fooyin {
class MultiColumnComboBoxPrivate;

class FYGUI_EXPORT MultiColumnComboBox : public QComboBox
{
    Q_OBJECT

public:
    explicit MultiColumnComboBox(QWidget* parent = nullptr);
    ~MultiColumnComboBox() override;

    /** Maximum number of columns shown at once. Defaults to 3; values below 1 are clamped to 1. */
    [[nodiscard]] int maximumColumnCount() const;
    void setMaximumColumnCount(int count);

    /** Preferred rows per column. Defaults to 16; values below 1 are clamped to 1.
     * More rows may be used when the column limit is reached. Screen space limits the popup height,
     * with horizontal scrolling when the items cannot fit in the visible columns.
     */
    [[nodiscard]] int preferredRowCount() const;
    void setPreferredRowCount(int count);

    void showPopup() override;

private:
    std::unique_ptr<MultiColumnComboBoxPrivate> p;
};
} // namespace Fooyin
