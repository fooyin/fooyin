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

#include "searchactionregistry.h"

#include <core/scripting/scriptparser.h>

#include <vector>

class QAction;
class QMenu;

namespace Fooyin {
class ActionManager;
class Command;
class TrackSelectionController;
struct TrackSelection;

class SearchActionHandler : public QObject
{
    Q_OBJECT

public:
    SearchActionHandler(ActionManager* actionManager, TrackSelectionController* selectionController,
                        SettingsManager* settings, QObject* parent = nullptr);
    ~SearchActionHandler() override;

    void registerSettingsPage();

Q_SIGNALS:
    void searchRequested(const QString& name, const QString& query, bool newPlaylist);

private:
    struct Search
    {
        QString name;
        QString value;
        QString query;
    };

    void refreshActions();
    void updateActions();
    void unregisterActions();
    void populateMenu(QMenu* menu);

    Search searchForItem(int id, const TrackSelection& selection);
    void requestSearch(const Search& search);

    ActionManager* m_actionManager;
    TrackSelectionController* m_selectionController;
    SettingsManager* m_settings;

    SearchActionRegistry m_registry;
    ScriptParser m_parser;

    struct Action
    {
        int id{0};
        QAction* action;
        Command* command;
        QString name;
    };
    std::vector<Action> m_actions;
};
} // namespace Fooyin
