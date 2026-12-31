/*
 * Fooyin
 * Copyright © 2023, Luke Taylor <luket@pm.me>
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

#include "gmeplugin.h"

#include "gmechannelsdialog.h"
#include "gmedefs.h"
#include "gmesettings.h"

#include <core/player/playercontroller.h>
#include <gui/guiconstants.h>
#include <gui/windowcontroller.h>
#include <utils/actions/actioncontainer.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>

#include <QAction>
#include <QMainWindow>

namespace Fooyin::Gme {
namespace {
class GmePluginSettingsProvider : public PluginSettingsProvider
{
public:
    explicit GmePluginSettingsProvider(std::shared_ptr<GmeChannelNotifier> notifier)
        : m_notifier{std::move(notifier)}
    { }

protected:
    QDialog* createSettings(QWidget* parent) override
    {
        return new GmeSettings(m_notifier, parent);
    }

private:
    std::shared_ptr<GmeChannelNotifier> m_notifier;
};
} // namespace

void GmePlugin::initialise(const CorePluginContext& context)
{
    m_player = context.playerController;
}

void GmePlugin::initialise(const GuiPluginContext& context)
{
    auto* dialog = new GmeChannelsDialog(m_player, m_notifier.get(), context.windowController->mainWindow());
    auto* action = new QAction(tr("GME Channels"), this);

    const auto updateVisibility = [action, decoder = inputName()](const Player::PlaybackSnapshot& snapshot) {
        action->setEnabled(snapshot.playState != Player::PlayState::Stopped && snapshot.track.isValid()
                           && snapshot.decoder == decoder);
    };
    updateVisibility(m_player->playbackSnapshot());
    QObject::connect(m_player, &PlayerController::playbackSnapshotChanged, action, updateVisibility);

    auto* command = context.actionManager->registerAction(action, "Gme.Channels");
    command->setCategories({tr("View")});
    command->setAttribute(ProxyAction::HideWhenDisabled);

    auto* viewMenu = context.actionManager->actionContainer(Constants::Menus::View);
    const Id group{"Fooyin.Group.View.Channels"};
    const Id separatorId{"View.Channels.Separator"};
    if(!context.actionManager->command(separatorId)) {
        viewMenu->insertGroup(Actions::Groups::Three, group);
        auto* separator = new QAction(viewMenu);
        separator->setSeparator(true);
        viewMenu->addAction(context.actionManager->registerAction(separator, separatorId), group);
    }
    viewMenu->addAction(command, group);

    QObject::connect(action, &QAction::triggered, dialog, [dialog] {
        dialog->show();
        dialog->raise();
        dialog->activateWindow();
    });
}

QString GmePlugin::inputName() const
{
    return InputName;
}

InputCreator GmePlugin::inputCreator() const
{
    InputCreator creator;
    creator.priority = 100;
    creator.decoder  = [notifier = m_notifier] {
        return std::make_unique<GmeDecoder>(notifier);
    };
    creator.reader = [] {
        return std::make_unique<GmeReader>();
    };
    return creator;
}

std::unique_ptr<PluginSettingsProvider> GmePlugin::settingsProvider() const
{
    return std::make_unique<GmePluginSettingsProvider>(m_notifier);
}
} // namespace Fooyin::Gme

#include "moc_gmeplugin.cpp"
