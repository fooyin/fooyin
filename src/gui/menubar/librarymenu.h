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

#pragma once

#include <core/library/musiclibrary.h>

#include <QObject>

#include <map>

class QAction;
class QMenu;
class QString;

namespace Fooyin {
class Application;
class ActionManager;
class DbExecutor;
class LibraryManager;
class MusicLibrary;

class LibraryMenu : public QObject
{
    Q_OBJECT

public:
    LibraryMenu(Application* core, ActionManager* actionManager, QObject* parent = nullptr);

Q_SIGNALS:
    void requestSearch(const QString& search);
    void showLibraryTracks(const Fooyin::TrackList& tracks, const QString& title);
    void requestQuickSearch();

private:
    void setupSwitchMenu(QMenu* menu, ActionManager* actionManager);
    void scanFolder(Application* core);
    void removeUnavailbleTracks();
    void optimiseDatabase();
    void cleanupDatabase();

    DbExecutor* m_dbExecutor;
    MusicLibrary* m_library;
    LibraryManager* m_libraryManager;

    std::map<int, QAction*> m_switchActions;
    WriteRequest m_deleteRequest;
    int m_activeLibraryScanId;
};
} // namespace Fooyin
