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

#include "fygui_export.h"

#include <QToolButton>

namespace Fooyin {
class SettingsManager;

class FYGUI_EXPORT ToolButton : public QToolButton
{
    Q_OBJECT

public:
    explicit ToolButton(QWidget* parent = nullptr);
    explicit ToolButton(SettingsManager* settings, QWidget* parent = nullptr);

    void setStretchEnabled(bool enabled);
    void setMenuIndicatorHidden(bool hidden);

    void setIconPadding(int padding);
    void setMinimumIconSize(int size);
    void setMaximumIconSize(int size);

Q_SIGNALS:
    void entered();

protected:
    void initStyleOption(QStyleOptionToolButton* option) const override;
    void actionEvent(QActionEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void applyButtonStyle(int value);

    int m_padding;
    int m_minimumSize;
    int m_maximumSize;
    bool m_stretchEnabled;
    bool m_menuIndicatorHidden;
};
} // namespace Fooyin
