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

#include <QWidget>

class QLabel;
class QPushButton;

namespace Fooyin {
class LibraryManager;
class SettingsManager;

class LibrarySetupPrompt : public QWidget
{
    Q_OBJECT

public:
    LibrarySetupPrompt(LibraryManager* libraryManager, SettingsManager* settings, QWidget* parent);
    void setLibrarySource(bool enabled);

    bool eventFilter(QObject* watched, QEvent* event) override;

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void updateVisibility();
    void updateContents();

    LibraryManager* m_libraryManager;
    QLabel* m_label;
    QPushButton* m_button;
    bool m_librarySource;
};
} // namespace Fooyin
