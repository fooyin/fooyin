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

#include <core/track.h>
#include <gui/fywidget.h>

namespace Fooyin {
class LoveControlEditor;
class PlayerController;
class SettingsManager;
class MusicLibrary;

class LoveControl : public FyWidget
{
    Q_OBJECT

public:
    LoveControl(PlayerController* playerController, MusicLibrary* library, SettingsManager* settings,
                QWidget* parent = nullptr);

    [[nodiscard]] QString name() const override;
    [[nodiscard]] QString layoutName() const override;

Q_SIGNALS:
    void trackLoved(const Fooyin::Track& track);

private:
    void updateTrack(const Track& track);
    void updateAppearance();
    void changeLoved(bool loved);

    PlayerController* m_playerController;
    MusicLibrary* m_library;
    SettingsManager* m_settings;
    LoveControlEditor* m_editor;
};
} // namespace Fooyin
