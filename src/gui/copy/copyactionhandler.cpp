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

#include "copyactionhandler.h"

#include "scripting/scriptcommandhandler.h"
#include "settings/scripting/copyactionspage.h"

#include <core/scripting/scriptregistry.h>
#include <gui/guiconstants.h>
#include <gui/trackselectioncontroller.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/settings/settingsdialogcontroller.h>

#include <QAction>
#include <QClipboard>
#include <QGuiApplication>
#include <QMenu>

#include <unordered_set>

using namespace Qt::StringLiterals;

namespace Fooyin {
CopyActionHandler::CopyActionHandler(ActionManager* actionManager, TrackSelectionController* selectionController,
                                     SettingsManager* settings, QObject* parent)
    : QObject{parent}
    , m_actionManager{actionManager}
    , m_selectionController{selectionController}
    , m_settings{settings}
    , m_registry{settings, this}
{
    m_selectionController->registerTrackContextDynamicSubmenu(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::TrackSelection, Constants::Actions::CopyAs,
        tr("Copy as"), [this](QMenu* menu, const TrackSelection&) { populateMenu(menu); },
        Constants::Actions::OpenFolder);

    QObject::connect(&m_registry, &CopyActionRegistry::actionsChanged, this, &CopyActionHandler::refreshActions);
    QObject::connect(m_selectionController, &TrackSelectionController::actionDestinationsChanged, this,
                     &CopyActionHandler::updateActions);
    QObject::connect(m_actionManager, &ActionManager::contextChanged, this, &CopyActionHandler::updateActions);

    refreshActions();
}

CopyActionHandler::~CopyActionHandler()
{
    unregisterActions();
}

void CopyActionHandler::registerSettingsPage()
{
    new CopyActionsPage(&m_registry, m_settings, this);
}

void CopyActionHandler::refreshActions()
{
    unregisterActions();

    const auto items = m_registry.items();
    for(const auto& item : items) {
        if(!item.isEnabled) {
            continue;
        }

        auto* action = new QAction(QString{item.name}.replace(u'&', u"&&"_s), this);
        const Id id{u"Tracks.CopyAs.%1"_s.arg(item.id)};
        auto* command = m_actionManager->registerAction(action, id);
        command->setDescription(tr("Copy as: %1").arg(item.name));
        command->setCategories({tr("Tracks"), tr("Copy as")});
        command->setSupportsShortcutTarget(ShortcutTarget::NowPlaying, true);
        command->action()->setShortcutVisibleInContextMenu(true);

        m_selectionController->setSelectionActionValidator(
            action, [](const TrackSelection& selection) { return !selection.tracks.empty(); });

        QObject::connect(action, &QAction::triggered, this, [this, action, item] {
            if(const auto* selection = ScriptCommandHandler::selectionForAction(action, m_selectionController)) {
                copy(item, *selection);
            }
        });

        m_actions.emplace_back(action, command);
    }

    updateActions();
}

void CopyActionHandler::updateActions()
{
    const auto* selection = m_selectionController->selectedSelection();
    for(const auto& item : m_actions) {
        item.action->setEnabled(selection && !selection->tracks.empty());
    }
}

void CopyActionHandler::unregisterActions()
{
    for(const auto& item : m_actions) {
        m_selectionController->setSelectionActionValidator(item.action, {});
        m_actionManager->unregisterAction(item.action, item.command->id());
        item.action->deleteLater();
    }
    m_actions.clear();
}

void CopyActionHandler::populateMenu(QMenu* menu)
{
    for(const auto& item : m_actions) {
        menu->addAction(item.command->action());
    }

    menu->addSeparator();

    const auto* configure = menu->addAction(tr("Configure…"));
    QObject::connect(configure, &QAction::triggered, this,
                     [this] { m_settings->settingsDialog()->openAtPage(Constants::Page::InterfaceCopyActions); });
}

void CopyActionHandler::copy(const CopyAction& item, const TrackSelection& selection)
{
    if(selection.tracks.empty() || !ScriptRegistry::instance().isFinalised()) {
        return;
    }

    const auto pattern = m_parser.parse(item.pattern);
    if(!pattern.isValid()) {
        return;
    }

    QStringList results;
    std::unordered_set<QString> seen;
    for(const auto& track : selection.tracks) {
        auto text = m_parser.evaluate(pattern, track);
        if(text.isEmpty() || (item.removeDuplicates && !seen.insert(text).second)) {
            continue;
        }
        results.append(std::move(text));
    }

    if(!results.empty()) {
        QGuiApplication::clipboard()->setText(results.join(item.separator));
    }
}
} // namespace Fooyin

#include "moc_copyactionhandler.cpp"
