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

#include "playlistmanagerwidget.h"

#include <gui/configdialog.h>

namespace Fooyin {
class BackgroundConfigWidget;

class PlaylistManagerConfigDialog : public WidgetConfigDialog<PlaylistManagerWidget, PlaylistManagerWidget::ConfigData>
{
    Q_OBJECT

public:
    explicit PlaylistManagerConfigDialog(PlaylistManagerWidget* manager);

protected:
    [[nodiscard]] PlaylistManagerWidget::ConfigData config() const override;
    void setConfig(const PlaylistManagerWidget::ConfigData& config) override;

private:
    BackgroundConfigWidget* m_background;
};
} // namespace Fooyin
