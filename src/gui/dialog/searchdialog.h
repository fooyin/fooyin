/*
 * Fooyin
 * Copyright © 2024, Luke Taylor <luket@pm.me>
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

#include "playlist/playlistwidget.h"

#include <QDialog>
#include <QModelIndexList>

class QLineEdit;
class QItemSelection;
class QMenu;
class QString;

namespace Fooyin {
class ActionManager;
class Application;
class CoverProvider;
class GuiStyleProvider;
class PlaylistInteractor;
class SettingsManager;
class TrackSelectionController;

class SearchDialog : public QDialog
{
    Q_OBJECT

public:
    enum class Target : uint8_t
    {
        Playlist,
        Library,
        Tracks,
    };

    SearchDialog(ActionManager* actionManager, PlaylistInteractor* playlistInteractor, CoverProvider* coverProvider,
                 Application* core, GuiStyleProvider* styleProvider, TrackSelectionController* selectionController,
                 Target target, QWidget* parent = nullptr);
    SearchDialog(ActionManager* actionManager, PlaylistInteractor* playlistInteractor, CoverProvider* coverProvider,
                 Application* core, GuiStyleProvider* styleProvider, TrackSelectionController* selectionController,
                 const TrackList& tracks, const QString& title, QWidget* parent = nullptr);

    void done(int value) override;

    [[nodiscard]] QSize sizeHint() const override;

    void setSearch(const QString& search);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    SearchDialog(ActionManager* actionManager, PlaylistInteractor* playlistInteractor, CoverProvider* coverProvider,
                 Application* core, GuiStyleProvider* styleProvider, TrackSelectionController* selectionController,
                 Target target, const TrackList& tracks, QWidget* parent);

    void navigateResults(int delta);
    void playCurrentResult();

    void search();
    void updateTitle();
    void showOptionsMenu();
    void showHistoryMenu();
    void populateHistoryMenu(QMenu* menu);
    void rememberSearch();
    void selectInPlaylist();

    void saveState();
    void loadState();

    Target m_target;
    QString m_title;
    PlaylistInteractor* m_playlistInteractor;
    SettingsManager* m_settings;

    QLineEdit* m_searchBar;
    PlaylistWidget* m_view;
    bool m_autoSelect;
    bool m_showAll;
    bool m_historyRecorded;
};
} // namespace Fooyin
