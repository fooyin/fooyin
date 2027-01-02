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

#include "playercontrol.h"

#include <core/playback/streamrecorder.h>
#include <core/player/playercontroller.h>
#include <gui/guiconstants.h>
#include <gui/guisettings.h>
#include <gui/guiutils.h>
#include <gui/iconloader.h>
#include <gui/widgets/toolbutton.h>
#include <utils/actions/actioncontainer.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/settings/settingsmanager.h>
#include <utils/utils.h>

#include <QAction>
#include <QBoxLayout>
#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QMenu>
#include <QResizeEvent>
#include <QStyleOptionToolButton>

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
class RecordButton : public ToolButton
{
public:
    using ToolButton::ToolButton;

protected:
    void initStyleOption(QStyleOptionToolButton* option) const override
    {
        ToolButton::initStyleOption(option);
        if(isChecked()) {
            // Use the pressed state without applying the checked icon tint
            option->state &= ~(QStyle::State_On | QStyle::State_Raised);
            option->state |= QStyle::State_Sunken;
            option->activeSubControls |= QStyle::SC_ToolButton;
        }
    }
};
} // namespace

PlayerControl::PlayerControl(ActionManager* actionManager, PlayerController* playerController, StreamRecorder* recorder,
                             SettingsManager* settings, QWidget* parent)
    : FyWidget{parent}
    , m_actionManager{actionManager}
    , m_playerController{playerController}
    , m_layout{new QHBoxLayout(this)}
    , m_stop{new ToolButton(settings, this)}
    , m_prev{new ToolButton(settings, this)}
    , m_pause{new ToolButton(settings, this)}
    , m_play{new ToolButton(settings, this)}
    , m_playPause{new ToolButton(settings, this)}
    , m_next{new ToolButton(settings, this)}
    , m_randomTrack{new ToolButton(settings, this)}
    , m_record{new RecordButton(settings, this)}
    , m_showStop{true}
    , m_showPrev{true}
    , m_showPause{false}
    , m_showPlay{false}
    , m_showPlayPause{true}
    , m_showNext{true}
    , m_showRandomTrack{false}
    , m_showRecord{false}
    , m_orientation{Qt::Horizontal}
    , m_autoOrientation{true}
{
    m_layout->setContentsMargins({});
    m_layout->setSpacing(0);

    for(auto* button : {m_stop, m_prev, m_pause, m_play, m_playPause, m_next, m_randomTrack, m_record}) {
        m_layout->addWidget(button);
    }

    if(const auto* stopCmd = m_actionManager->command(Constants::Actions::Stop)) {
        m_stop->setDefaultAction(stopCmd->action());
    }
    if(const auto* prevCmd = m_actionManager->command(Constants::Actions::Previous)) {
        m_prev->setDefaultAction(prevCmd->action());
    }
    if(const auto* pauseCmd = m_actionManager->command(Constants::Actions::Pause)) {
        m_pause->setDefaultAction(pauseCmd->action());
    }
    if(const auto* playCmd = m_actionManager->command(Constants::Actions::Play)) {
        m_play->setDefaultAction(playCmd->action());
    }
    if(const auto* playCmd = m_actionManager->command(Constants::Actions::PlayPause)) {
        m_playPause->setDefaultAction(playCmd->action());
    }
    if(const auto* nextCmd = m_actionManager->command(Constants::Actions::Next)) {
        m_next->setDefaultAction(nextCmd->action());
    }
    if(const auto* randomTrackCmd = m_actionManager->command(Constants::Actions::RandomTrack)) {
        m_randomTrack->setDefaultAction(randomTrackCmd->action());
    }
    if(const auto* options = m_actionManager->actionContainer(Constants::Menus::Recording)) {
        m_record->setMenu(options->menu());
        m_record->setPopupMode(QToolButton::InstantPopup);
        m_record->setCheckable(true);

        const auto updateRecord = [this, recorder] {
            m_record->setChecked(recorder->recording());
            if(!m_record->isChecked()) {
                m_record->setToolTip(tr("Stream recording options"));
            }
            else if(recorder->continuous()) {
                m_record->setToolTip(tr("Recording stream continuously"));
            }
            else if(recorder->settings().mode == RecordingMode::Temporary) {
                m_record->setToolTip(tr("Keeping tracks temporarily"));
            }
            else if(recorder->settings().mode == RecordingMode::Automatic) {
                m_record->setToolTip(tr("Saving tracks automatically"));
            }
            else {
                m_record->setToolTip(tr("Stopping recording"));
            }
        };

        QObject::connect(recorder, &StreamRecorder::changed, this, updateRecord);
        updateRecord();
    }

    m_pause->hide();
    m_play->hide();
    m_randomTrack->hide();
    m_record->hide();
    updateIcons();

    QObject::connect(m_playerController, &PlayerController::playStateChanged, this, &PlayerControl::stateChanged);

    settings->subscribe<Settings::Gui::IconTheme>(this, [this] { updateIcons(); });
}

QString PlayerControl::name() const
{
    return tr("Player Controls");
}

QString PlayerControl::layoutName() const
{
    return u"PlayerControls"_s;
}

void PlayerControl::saveLayoutData(QJsonObject& layout)
{
    layout["ShowStop"_L1]        = m_showStop;
    layout["ShowPrevious"_L1]    = m_showPrev;
    layout["ShowPause"_L1]       = m_showPause;
    layout["ShowPlay"_L1]        = m_showPlay;
    layout["ShowPlayPause"_L1]   = m_showPlayPause;
    layout["ShowNext"_L1]        = m_showNext;
    layout["ShowRandomTrack"_L1] = m_showRandomTrack;
    layout["ShowRecord"_L1]      = m_showRecord;

    if(!m_autoOrientation) {
        layout["Orientation"_L1] = m_orientation;
    }
}

void PlayerControl::loadLayoutData(const QJsonObject& layout)
{
    const auto updateButton = [](ToolButton* button, bool& member, const bool value) {
        member = value;
        button->setVisible(value);
    };

    if(layout.contains("ShowStop"_L1)) {
        updateButton(m_stop, m_showStop, layout.value("ShowStop"_L1).toBool());
    }
    if(layout.contains("ShowPrevious"_L1)) {
        updateButton(m_prev, m_showPrev, layout.value("ShowPrevious"_L1).toBool());
    }
    if(layout.contains("ShowPause"_L1)) {
        updateButton(m_pause, m_showPause, layout.value("ShowPause"_L1).toBool());
    }
    if(layout.contains("ShowPlay"_L1)) {
        updateButton(m_play, m_showPlay, layout.value("ShowPlay"_L1).toBool());
    }
    if(layout.contains("ShowPlayPause"_L1)) {
        updateButton(m_playPause, m_showPlayPause, layout.value("ShowPlayPause"_L1).toBool());
    }
    if(layout.contains("ShowNext"_L1)) {
        updateButton(m_next, m_showNext, layout.value("ShowNext"_L1).toBool());
    }
    if(layout.contains("ShowRandomTrack"_L1)) {
        updateButton(m_randomTrack, m_showRandomTrack, layout.value("ShowRandomTrack"_L1).toBool());
    }
    if(layout.contains("ShowRecord"_L1)) {
        updateButton(m_record, m_showRecord, layout.value("ShowRecord"_L1).toBool());
    }

    if(layout.contains("Orientation"_L1)) {
        const auto orientation = static_cast<Qt::Orientation>(layout.value("Orientation"_L1).toInt());
        if(orientation == Qt::Horizontal || orientation == Qt::Vertical) {
            m_orientation     = orientation;
            m_autoOrientation = false;
            updateOrientation();
        }
    }
}

void PlayerControl::populateContextMenu(QMenu* menu)
{
    const auto setupButtonControl = [this, menu](const QString& title, ToolButton* button, bool* member) {
        auto* action = menu->addAction(title);
        action->setCheckable(true);
        action->setChecked(*member);
        QObject::connect(action, &QAction::triggered, this, [member, button](bool checked) {
            *member = checked;
            button->setVisible(checked);
        });
    };

    setupButtonControl(tr("Show Stop"), m_stop, &m_showStop);
    setupButtonControl(tr("Show Previous"), m_prev, &m_showPrev);
    setupButtonControl(tr("Show Pause"), m_pause, &m_showPause);
    setupButtonControl(tr("Show Play"), m_play, &m_showPlay);
    setupButtonControl(tr("Show Play/Pause"), m_playPause, &m_showPlayPause);
    setupButtonControl(tr("Show Next"), m_next, &m_showNext);
    setupButtonControl(tr("Show Random Track"), m_randomTrack, &m_showRandomTrack);
    setupButtonControl(tr("Show Record"), m_record, &m_showRecord);
    menu->addSeparator();

    Gui::addOrientationMenu(menu, this,
                            {.title      = tr("Orientation"),
                             .automatic  = tr("Automatic"),
                             .horizontal = tr("Horizontal"),
                             .vertical   = tr("Vertical")},
                            m_autoOrientation, m_orientation, [this](std::optional<Qt::Orientation> orientation) {
                                m_autoOrientation = !orientation.has_value();
                                if(orientation) {
                                    m_orientation = *orientation;
                                }
                                updateOrientation();
                            });
}

void PlayerControl::changeEvent(QEvent* event)
{
    FyWidget::changeEvent(event);
    if(event->type() == QEvent::PaletteChange) {
        updateIcons();
    }
}

void PlayerControl::contextMenuEvent(QContextMenuEvent* event)
{
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    populateContextMenu(menu);
    menu->popup(event->globalPos());
}

void PlayerControl::resizeEvent(QResizeEvent* event)
{
    updateOrientation();
    FyWidget::resizeEvent(event);
}

void PlayerControl::updateOrientation()
{
    auto orientation{m_orientation};
    if(m_autoOrientation) {
        orientation = automaticOrientation();
    }
    const auto direction = orientation == Qt::Vertical ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
    if(m_layout->direction() != direction) {
        m_layout->setDirection(direction);
    }
    updateOrientationConstraints(m_autoOrientation, m_layout->minimumSize());
}

void PlayerControl::updateIcons() const
{
    m_stop->setIcon(Gui::iconFromTheme(Constants::Icons::Stop, palette()));
    m_prev->setIcon(Gui::iconFromTheme(Constants::Icons::Prev, palette()));
    m_pause->setIcon(Gui::iconFromTheme(Constants::Icons::Pause, palette()));
    m_play->setIcon(Gui::iconFromTheme(Constants::Icons::Play, palette()));
    m_next->setIcon(Gui::iconFromTheme(Constants::Icons::Next, palette()));
    m_randomTrack->setIcon(Gui::iconFromTheme(Constants::Icons::RandomPlay, palette()));
    m_record->setIcon(Gui::iconFromTheme(Constants::Icons::Record, palette()));

    stateChanged(m_playerController->playState());
}

void PlayerControl::stateChanged(Player::PlayState state) const
{
    switch(state) {
        case Player::PlayState::Stopped:
            m_playPause->setIcon(Gui::iconFromTheme(Constants::Icons::Play, palette()));
            break;
        case Player::PlayState::Playing:
            m_playPause->setIcon(Gui::iconFromTheme(Constants::Icons::Pause, palette()));
            break;
        case Player::PlayState::Paused:
            m_playPause->setIcon(Gui::iconFromTheme(Constants::Icons::Play, palette()));
            break;
    }
}
} // namespace Fooyin

#include "moc_playercontrol.cpp"
