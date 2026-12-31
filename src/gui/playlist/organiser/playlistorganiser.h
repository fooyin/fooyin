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

#include "playlist/playlistclickaction.h"

#include <gui/brushsource.h>
#include <gui/fywidget.h>
#include <gui/widgets/backgroundconfig.h>

#include <QPersistentModelIndex>

#include <functional>
#include <optional>

class QJsonObject;

namespace Fooyin {
class ActionManager;
class BackgroundImageSource;
class Command;
class CoverRepository;
class OrganiserTreeView;
class PlayerController;
class Playlist;
class PlaylistHandler;
class PlaylistInteractor;
class PlaylistOrganiserModel;
class SettingsManager;
class TrackSelectionController;
class WidgetContext;

class PlaylistOrganiser : public FyWidget,
                          public BackgroundConfigurableWidget<PlaylistOrganiser>
{
    Q_OBJECT
    Q_INTERFACES(Fooyin::BackgroundConfigurable)

    friend class BackgroundConfigurableWidget;

public:
    explicit PlaylistOrganiser(ActionManager* actionManager, PlaylistInteractor* playlistInteractor,
                               TrackSelectionController* selectionController, CoverRepository* coverRepository,
                               SettingsManager* settings, QWidget* parent = nullptr);
    ~PlaylistOrganiser() override;

    [[nodiscard]] QString name() const override;
    [[nodiscard]] QString layoutName() const override;
    void saveLayoutData(QJsonObject& layout) override;
    void loadLayoutData(const QJsonObject& layout) override;

    struct ConfigData
    {
        QString displayScript;
        QString playingTextColour;
        std::optional<BrushSource> playingBackgroundBrush;
        PlaylistClickAction doubleClickAction{PlaylistClickAction::Rename};
        BackgroundConfig background{};
    };

    [[nodiscard]] ConfigData factoryConfig() const;
    [[nodiscard]] ConfigData defaultConfig() const;
    [[nodiscard]] const ConfigData& currentConfig() const;
    void saveDefaults(const ConfigData& config) const;
    void clearSavedDefaults() const;

    void applyConfig(const ConfigData& config);

    [[nodiscard]] ConfigData configFromLayout(const QJsonObject& layout) const;
    static void saveConfigToLayout(const ConfigData& config, QJsonObject& layout);

    bool eventFilter(QObject* watched, QEvent* event) override;

Q_SIGNALS:
    void configChanged();
    void newAutoPlaylistRequested(std::function<void(Fooyin::Playlist*)> onFinished = {});
    void editAutoPlaylistRequested(const Fooyin::UId& playlistId);

protected:
    void contextMenuEvent(QContextMenuEvent* event) override;
    void openConfigDialog() override;

private:
    void applyBackground();

    [[nodiscard]] QModelIndex actionIndex() const;
    [[nodiscard]] QModelIndexList actionIndexes() const;
    void selectionChanged();
    void selectCurrentPlaylist();
    void createGroup(const QModelIndex& index) const;
    void createPlaylist(const QModelIndex& index, bool autoPlaylist);
    void editAutoPlaylist(const QModelIndex& index);

    void filesToPlaylist(const QList<QUrl>& urls, const UId& id);
    void filesToGroup(const QList<QUrl>& urls, const QString& group, int index);
    void filesToGroupOrdered(const QList<QUrl>& urls, const QString& group, int index);
    void importPlaylists(const QList<QUrl>& urls, const QString& group, int index);
    void tracksToPlaylist(const std::vector<int>& trackIds, const UId& id);
    void tracksToGroup(const std::vector<int>& trackIds, const QString& group, int index);

    ActionManager* m_actionManager;
    SettingsManager* m_settings;
    PlaylistInteractor* m_playlistInteractor;
    PlayerController* m_playerController;

    OrganiserTreeView* m_organiserTree;
    PlaylistOrganiserModel* m_model;

    BackgroundImageSource* m_backgroundSource;
    WidgetContext* m_context;

    QAction* m_removePlaylist;
    Command* m_removeCmd;
    QAction* m_renamePlaylist;
    Command* m_renameCmd;
    QAction* m_newGroup;
    Command* m_newGroupCmd;
    QAction* m_newPlaylist;
    Command* m_newPlaylistCmd;
    QAction* m_newAutoPlaylist;
    Command* m_newAutoPlaylistCmd;
    QAction* m_editAutoPlaylist;
    Command* m_editAutoPlaylistCmd;

    QAction* m_sortAllPlaylists;
    Command* m_sortAllPlaylistsCmd;

    QAction* m_sortGroupPlaylists;
    Command* m_sortGroupPlaylistsCmd;

    ConfigData m_config;
    QPersistentModelIndex m_contextMenuIndex;
    UId m_currentPlaylistId;
    bool m_creatingPlaylist{false};
};
} // namespace Fooyin
