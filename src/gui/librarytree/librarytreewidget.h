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

#include "librarytreecontroller.h"
#include "librarytreegroup.h"
#include "librarytreescriptcontext.h"

#include <core/track.h>
#include <gui/brushsource.h>
#include <gui/coverartworktypes.h>
#include <gui/fywidget.h>
#include <gui/widgets/backgroundconfig.h>
#include <utils/crypto.h>

#include <QByteArray>
#include <QModelIndex>
#include <QSize>

#include <map>
#include <optional>
#include <vector>

class QAction;
class QComboBox;
class QHBoxLayout;
class QItemSelection;
class QJsonObject;
class QMenu;
class QModelIndex;
class QPoint;
class QVBoxLayout;

namespace Fooyin {
class ActionManager;
class Application;
class BackgroundImageSource;
class CoverRepository;
class LibraryManager;
class LibraryTreeController;
class LibraryTreeGroupRegistry;
class LibraryTreeDelegate;
class LibraryTreeModel;
class LibraryTreeSortModel;
class LibraryTreeView;
class MusicLibrary;
class GuiStyleProvider;
class PlayerController;
class Playlist;
class PlaylistController;
class PlaylistHandler;
struct PlaylistTrack;
class SettingsManager;
class SearchController;
class SearchWidget;
class SignalThrottler;
class TrackSelectionController;
class WidgetContext;
enum class TrackAction;

class LibraryTreeWidget : public FyWidget,
                          public BackgroundConfigurableWidget<LibraryTreeWidget>
{
    Q_OBJECT
    Q_INTERFACES(Fooyin::BackgroundConfigurable)

    friend class BackgroundConfigurableWidget;

public:
    enum class ControlsPosition : uint8_t
    {
        Top = 0,
        Bottom,
    };

    LibraryTreeWidget(ActionManager* actionManager, PlaylistController* playlistController,
                      TrackSelectionController* trackSelection, LibraryTreeController* controller, Application* core,
                      CoverRepository* coverRepository, GuiStyleProvider* styleProvider, QWidget* parent = nullptr);
    ~LibraryTreeWidget() override;

    [[nodiscard]] QString name() const override;
    [[nodiscard]] QString layoutName() const override;

    void saveLayoutData(QJsonObject& layout) override;
    void loadLayoutData(const QJsonObject& layout) override;
    void populateContextMenu(QMenu* menu) override;

    void enableIntegratedControls(SearchController* searchController, bool visibleByDefault = false);
    void searchEvent(const SearchRequest& request) override;

    struct ConfigData
    {
        int doubleClickAction{0};
        int middleClickAction{0};
        bool sendPlayback{true};
        bool playlistEnabled{false};
        bool autoSwitch{true};
        bool preservePlaybackPlaylist{true};
        QString playlistName{LibraryTreeController::defaultPlaylistName()};
        bool restoreState{true};
        bool expandOnSingleClick{false};
        bool showControls{false};
        ControlsPosition controlsPosition{ControlsPosition::Bottom};
        int autoExpandSearchResultLimit{10};
        bool animated{true};
        bool showHeader{true};
        bool showScrollbar{true};
        bool alternatingRows{false};
        bool showSummaryNode{true};
        QString summaryNodeTitle{defaultLibraryTreeSummaryTitle()};
        int rowHeight{0};
        std::optional<ArtworkSourcePreference> coverSource;
        QSize iconSize{36, 36};
        int artworkCornerRadius{0};
        QString playingRowFont;
        std::optional<BrushSource> playingRowBrush;
        BackgroundConfig background;
    };

    [[nodiscard]] ConfigData factoryConfig() const;
    [[nodiscard]] ConfigData defaultConfig() const;
    [[nodiscard]] const ConfigData& currentConfig() const;
    void saveDefaults(const ConfigData& config) const;
    void clearSavedDefaults() const;

    void applyConfig(const ConfigData& config);
    [[nodiscard]] ConfigData configFromLayout(const QJsonObject& layout) const;
    static void saveConfigToLayout(const ConfigData& config, QJsonObject& layout);

Q_SIGNALS:
    void configChanged();

protected:
    void contextMenuEvent(QContextMenuEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

    void openConfigDialog() override;

private:
    void applyBackground();

    void setupConnections();
    void refreshGroupingSelector();
    void setControlsPosition(ControlsPosition position);
    void setControlsVisible(bool visible);
    void reset();

    void addDisplayMenu(QMenu* parent);
    void changeGrouping(const LibraryTreeGrouping& newGrouping);

    void activePlaylistChanged(Playlist* playlist) const;
    void playlistTrackChanged(const PlaylistTrack& track);

    void addGroupMenu(QMenu* parent);
    void addOpenMenu(QMenu* menu);

    void setScrollbarEnabled(bool enabled) const;
    void setupHeaderContextMenu(const QPoint& pos);
    void selectionChanged(const QItemSelection& selected, const QItemSelection& deselected) const;
    void applySelectedTracks(const TrackList& selectedTracks) const;
    void syncSelectionPlaylist(const TrackList& tracks) const;
    void queueSelectedTracks(TrackAction action) const;
    void dequeueSelectedTracks() const;

    void searchChanged(const SearchRequest& request);
    void refreshSearch();
    [[nodiscard]] bool shouldAutoExpandSearchResults(const TrackList& tracks) const;
    void expandSearchResults();

    [[nodiscard]] TrackList sourceTracks() const;

    void handlePlayback(const QModelIndexList& indexes, const QModelIndex& selectedIndex = {});
    void handlePlaySelection();
    void handlePlayTrack(const QModelIndex& index);
    void handleDoubleClick(const QModelIndex& index);
    void handleMiddleClick(const QModelIndex& index) const;

    void handleTracksAdded(const TrackList& tracks);
    void handleTracksUpdated(const TrackList& tracks);

    void restoreSelection(const std::vector<Md5Hash>& expandedKeys, const std::vector<Md5Hash>& selectedKeys);
    [[nodiscard]] QByteArray saveState() const;
    void restoreIndexState(const QByteArray& topKey, const std::vector<QByteArray>& keys, int currentIndex = 0);
    void restoreState(const QByteArray& state, bool force = false);

    ActionManager* m_actionManager;
    LibraryManager* m_libraryManager;
    MusicLibrary* m_library;
    PlaylistHandler* m_playlistHandler;
    PlayerController* m_playerController;
    PlaylistController* m_playlistController;
    LibraryTreeGroupRegistry* m_groupsRegistry;
    TrackSelectionController* m_trackSelection;
    SettingsManager* m_settings;
    GuiStyleProvider* m_styleProvider;
    bool m_styleInitialised;
    BackgroundImageSource* m_backgroundSource;

    SignalThrottler* m_resetThrottler;
    LibraryTreeGrouping m_grouping;

    QVBoxLayout* m_layout;
    QHBoxLayout* m_controlsLayout;
    QComboBox* m_groupSelector;
    SearchWidget* m_searchBar;
    bool m_controlsVisibleByDefault;
    LibraryTreeView* m_libraryTree;
    LibraryTreeDelegate* m_delegate;
    LibraryTreeModel* m_model;
    LibraryTreeSortModel* m_sortProxy;

    WidgetContext* m_widgetContext;

    QAction* m_addToQueueAction;
    QAction* m_queueNextAction;
    QAction* m_sendToQueueAction;
    QAction* m_removeFromQueueAction;
    QAction* m_playAction;

    TrackAction m_doubleClickAction;
    TrackAction m_middleClickAction;

    QString m_currentSearch;
    EmptySearchMode m_currentEmptySearchMode;
    TrackList m_filteredTracks;
    uint64_t m_searchRevision;

    bool m_updating;
    QByteArray m_pendingState;
    QByteArray m_pendingResetState;
    ConfigData m_config;

    Playlist* m_playlist;
    std::map<int, QString> m_playlistGroups;
};
} // namespace Fooyin
