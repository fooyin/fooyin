/*
 * Fooyin
 * Copyright © 2022, Luke Taylor <luket@pm.me>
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

#include <core/player/playerdefs.h>
#include <gui/fywidget.h>

class QHBoxLayout;
class QResizeEvent;

namespace Fooyin {
class ActionManager;
class PlayerController;
class SettingsManager;
class StreamRecorder;
class ToolButton;

class PlayerControl : public FyWidget
{
    Q_OBJECT

public:
    PlayerControl(ActionManager* actionManager, PlayerController* playerController, StreamRecorder* recorder,
                  SettingsManager* settings, QWidget* parent = nullptr);

    [[nodiscard]] QString name() const override;
    [[nodiscard]] QString layoutName() const override;

    void saveLayoutData(QJsonObject& layout) override;
    void loadLayoutData(const QJsonObject& layout) override;
    void populateContextMenu(QMenu* menu) override;

protected:
    void changeEvent(QEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void updateOrientation();
    void updateIcons() const;
    void stateChanged(Player::PlayState state) const;

    ActionManager* m_actionManager;
    PlayerController* m_playerController;

    QHBoxLayout* m_layout;
    ToolButton* m_stop;
    ToolButton* m_prev;
    ToolButton* m_pause;
    ToolButton* m_play;
    ToolButton* m_playPause;
    ToolButton* m_next;
    ToolButton* m_randomTrack;
    ToolButton* m_record;

    bool m_showStop;
    bool m_showPrev;
    bool m_showPause;
    bool m_showPlay;
    bool m_showPlayPause;
    bool m_showNext;
    bool m_showRandomTrack;
    bool m_showRecord;
    Qt::Orientation m_orientation;
    bool m_autoOrientation;
};
} // namespace Fooyin
