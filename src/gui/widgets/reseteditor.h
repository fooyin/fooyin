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

#include <QPointer>
#include <QWidget>

class QAbstractItemDelegate;
class QToolButton;

namespace Fooyin::Gui {
class FYGUI_EXPORT ResetEditor : public QWidget
{
    Q_OBJECT

public:
    explicit ResetEditor(QWidget* parent);

    void setup(QWidget* widget, QObject* filter, QWidget* extraButton = nullptr);
    void commitOnReset(QAbstractItemDelegate* delegate);
    bool takeResetRequest();

    [[nodiscard]] QWidget* input() const;
    [[nodiscard]] QToolButton* resetButton() const;

    bool eventFilter(QObject* watched, QEvent* event) override;

Q_SIGNALS:
    void resetRequested();

private:
    QPointer<QObject> m_filter;
    QWidget* m_input;
    QToolButton* m_resetButton;
    QWidget* m_extraButton;
    bool m_resetRequested;
};
} // namespace Fooyin::Gui
