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

#include "queueviewer.h"

#include <gui/configdialog.h>

class QCheckBox;
class QComboBox;
class QGroupBox;
class QLabel;
class QRadioButton;
class QSpinBox;

namespace Fooyin {
class BackgroundConfigWidget;
class ScriptTextEdit;

class QueueViewerConfigDialog : public WidgetConfigDialog<QueueViewer, QueueViewer::ConfigData>
{
    Q_OBJECT

public:
    explicit QueueViewerConfigDialog(QueueViewer* queueViewer, bool showDisplayMode, QWidget* parent = nullptr);

protected:
    void setConfig(const QueueViewer::ConfigData& config) override;
    [[nodiscard]] QueueViewer::ConfigData config() const override;
    void mergeExternalConfig(const QueueViewer::ConfigData& previous, const QueueViewer::ConfigData& current) override;

private:
    void setDisplayModeVisible(bool visible) const;

    BackgroundConfigWidget* m_background;
    ScriptTextEdit* m_displayScript;
    QLabel* m_displayModeLabel;
    QRadioButton* m_playingTracksMode;
    QRadioButton* m_upcomingTracksMode;

    QCheckBox* m_headers;
    QCheckBox* m_scrollBars;
    QCheckBox* m_altRowColours;
    QCheckBox* m_showCurrent;
    QGroupBox* m_showIcon;
    QComboBox* m_coverSource;
    QSpinBox* m_iconWidth;
    QSpinBox* m_iconHeight;
    QSpinBox* m_artworkCornerRadius;
};
} // namespace Fooyin
