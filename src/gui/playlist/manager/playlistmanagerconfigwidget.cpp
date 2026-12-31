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

#include "playlistmanagerconfigwidget.h"

#include <gui/widgets/backgroundconfigwidget.h>

#include <QGridLayout>

namespace Fooyin {
PlaylistManagerConfigDialog::PlaylistManagerConfigDialog(PlaylistManagerWidget* manager)
    : WidgetConfigDialog{manager, tr("Playlist Manager Settings"), manager}
    , m_background{new BackgroundConfigWidget(this)}
{
    if(manager->isWindowWidget()) {
        m_background->setOptions(BackgroundConfigWidget::NoGlobalSource);
    }

    contentLayout()->addWidget(m_background);
    QObject::connect(manager, &PlaylistManagerWidget::configChanged, this,
                     &PlaylistManagerConfigDialog::syncCurrentConfig);
    loadCurrentConfig();
}

PlaylistManagerWidget::ConfigData PlaylistManagerConfigDialog::config() const
{
    return {.background = m_background->config()};
}

void PlaylistManagerConfigDialog::setConfig(const PlaylistManagerWidget::ConfigData& config)
{
    m_background->setConfig(config.background);
}
} // namespace Fooyin
