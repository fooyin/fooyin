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

#include "copyactionregistry.h"

#include <core/scripting/scriptparser.h>

#include <vector>

class QAction;
class QMenu;

namespace Fooyin {
class ActionManager;
class Command;
class TrackSelectionController;
struct TrackSelection;

class CopyActionHandler : public QObject
{
    Q_OBJECT

public:
    CopyActionHandler(ActionManager* actionManager, TrackSelectionController* selectionController,
                      SettingsManager* settings, QObject* parent = nullptr);
    ~CopyActionHandler() override;

    void registerSettingsPage();

private:
    void refreshActions();
    void updateActions();
    void unregisterActions();
    void populateMenu(QMenu* menu);

    void copy(const CopyAction& item, const TrackSelection& selection);

    ActionManager* m_actionManager;
    TrackSelectionController* m_selectionController;
    SettingsManager* m_settings;

    CopyActionRegistry m_registry;
    ScriptParser m_parser;

    struct Action
    {
        QAction* action;
        Command* command;
    };
    std::vector<Action> m_actions;
};
} // namespace Fooyin
