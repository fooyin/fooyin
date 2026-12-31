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

#include <gui/widgets/backgroundconfig.h>

#include <QDialog>
#include <QPointer>

#include <optional>
#include <vector>

class QDialogButtonBox;
class QLabel;
class QTreeWidget;
class QTreeWidgetItem;

namespace Fooyin {
class BackgroundConfigWidget;
class EditableLayout;
class FyWidget;

class WidgetBackgroundDialog : public QDialog
{
    Q_OBJECT

public:
    explicit WidgetBackgroundDialog(EditableLayout* layout, QWidget* parent = nullptr);

private:
    struct Target
    {
        QPointer<FyWidget> widget;
        QTreeWidgetItem* item;
        BackgroundImageMode source;
    };

    void populate(EditableLayout* layout);
    void selectWidgets(std::optional<BackgroundImageMode> source, bool checked);
    void updateSelection();
    void apply();

    BackgroundConfigWidget* m_background;
    QTreeWidget* m_widgets;
    QLabel* m_selection;
    QDialogButtonBox* m_buttons;
    std::vector<Target> m_targets;
};
} // namespace Fooyin
