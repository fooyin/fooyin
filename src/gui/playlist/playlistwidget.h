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

#include "editableplaylistsessionhost.h"
#include "internalguisettings.h"
#include "playlistcolumn.h"
#include "playlistcontroller.h"
#include "playlistmodel.h"
#include "playlistpreset.h"
#include "sortactionhandler.h"

#include <gui/fywidget.h>
#include <gui/trackdisplay.h>
#include <gui/trackselectioncontroller.h>
#include <gui/widgets/autoheaderview.h>
#include <gui/widgets/backgroundconfig.h>

#include <core/library/sortingregistry.h>

#include <QByteArray>
#include <QModelIndexList>
#include <QString>

#include <memory>
#include <optional>

class QVBoxLayout;
class QAction;
class QMenu;

namespace Fooyin {
class ActionManager;
class Application;
class BackgroundImageSource;
class CoverProvider;
class GuiStyleProvider;
class MusicLibrary;
class PlaylistColumnRegistry;
class PlaylistDelegate;
class PlaylistSearchController;
class PlaylistInteractor;
class PlaylistView;
class SettingsManager;
class SettingsDialogController;
class SignalThrottler;
class SortingRegistry;
class WidgetContext;
class PlaylistWidgetSession;

struct PlaylistWidgetLayoutState
{
    PlaylistPreset currentPreset;
    bool singleMode{false};
    PlaylistColumnList columns;
    std::vector<Qt::Alignment> columnAlignments;
    QByteArray headerState;
};

class PlaylistWidget : public FyWidget,
                       public EditablePlaylistSessionHost,
                       public BackgroundConfigurableWidget<PlaylistWidget>
{
    Q_OBJECT
    Q_INTERFACES(Fooyin::BackgroundConfigurable)

    friend class BackgroundConfigurableWidget;

public:
    struct ConfigData
    {
        bool showHeader{true};
        bool stickyHeaders{false};
        bool stickySubheaders{false};
        bool stickyArtwork{false};
        bool showScrollBar{true};
        bool alternatingRows{true};
        int imagePadding{5};
        int imagePaddingTop{0};
        int artworkCornerRadius{0};
        bool artworkReflection{false};
        int artworkReflectionHeight{33};
        int artworkReflectionOpacity{35};
        int artworkReflectionGap{3};
        BackgroundConfig background;
        TrackAction doubleClickAction{TrackAction::Play};
        TrackAction middleClickAction{TrackAction::None};
        bool startPlaybackOnSend{false};
    };

    struct ModeCapabilities
    {
        bool editablePlaylist{false};
        bool playlistBackedSelection{false};
        bool preview{false};
    };

    struct ContextMenuState
    {
        bool hasSelection{false};
        bool showStopAfter{false};
        bool showEditablePlaylistActions{false};
        bool showSortMenu{false};
        bool showClipboard{false};
        bool usePlaylistQueueCommands{false};
        bool disableSortMenu{false};
    };

    struct ContextMenuRequest
    {
        qsizetype selectedCount{0};
        bool showWidgetActions{true};
    };

    static PlaylistWidget* createMainPlaylist(ActionManager* actionManager, PlaylistInteractor* playlistInteractor,
                                              TrackSelectionController* selectionController,
                                              CoverProvider* coverProvider, Application* core,
                                              GuiStyleProvider* styleProvider, QWidget* parent = nullptr);
    static PlaylistWidget* createDetachedPlaylistSearch(ActionManager* actionManager,
                                                        PlaylistInteractor* playlistInteractor,
                                                        TrackSelectionController* selectionController,
                                                        CoverProvider* coverProvider, Application* core,
                                                        GuiStyleProvider* styleProvider, QWidget* parent = nullptr);
    static PlaylistWidget* createDetachedLibrarySearch(ActionManager* actionManager,
                                                       PlaylistInteractor* playlistInteractor,
                                                       TrackSelectionController* selectionController,
                                                       CoverProvider* coverProvider, Application* core,
                                                       GuiStyleProvider* styleProvider, QWidget* parent = nullptr);
    static PlaylistWidget* createDetachedTracks(ActionManager* actionManager, PlaylistInteractor* playlistInteractor,
                                                TrackSelectionController* selectionController,
                                                CoverProvider* coverProvider, Application* core,
                                                GuiStyleProvider* styleProvider, const TrackList& tracks,
                                                QWidget* parent = nullptr);
    static PlaylistWidget* createPreview(ActionManager* actionManager, PlaylistInteractor* playlistInteractor,
                                         TrackSelectionController* selectionController, CoverProvider* coverProvider,
                                         Application* core, GuiStyleProvider* styleProvider, QWidget* parent = nullptr);
    static PlaylistWidget* createConfigurablePreview(ActionManager* actionManager,
                                                     PlaylistInteractor* playlistInteractor,
                                                     TrackSelectionController* selectionController,
                                                     CoverProvider* coverProvider, Application* core,
                                                     GuiStyleProvider* styleProvider, QWidget* parent = nullptr);

    ~PlaylistWidget() override;

    [[nodiscard]] PlaylistView* view() const;
    [[nodiscard]] PlaylistModel* model() const;
    [[nodiscard]] int trackCount() const;
    void setHeaderText(QString text);

    //! Replaces the source tracks when this widget uses a detached tracklist session.
    void setTracks(const TrackList& tracks);
    void startPlayback();

    [[nodiscard]] QString name() const override;
    [[nodiscard]] QString layoutName() const override;
    void saveLayoutData(QJsonObject& layout) override;
    void loadLayoutData(const QJsonObject& layout) override;
    void finalise() override;
    void setConfigDialogTitle(QString title);
    void openConfigDialog(const QString& title);

    [[nodiscard]] ConfigData factoryConfig() const;
    [[nodiscard]] ConfigData defaultConfig() const;
    [[nodiscard]] const ConfigData& currentConfig() const;
    void saveDefaults(const ConfigData& config) const;
    void clearSavedDefaults() const;

    void applyConfig(const ConfigData& config);
    [[nodiscard]] ConfigData configFromLayout(const QJsonObject& layout) const;
    void saveConfigToLayout(const ConfigData& config, QJsonObject& layout) const;

    void searchEvent(const SearchRequest& request) override;
    bool openIntegratedSearch();

    void resetModel() override;
    void resetModelThrottled() const override;
    void changePreset(const PlaylistPreset& preset);
    void setReadOnly(bool readOnly, bool allowSorting);
    void doubleClicked(const QModelIndex& index);
    void middleClicked(const QModelIndex& index);
    void resetSort(bool force = false) override;
    void setHeaderVisible(bool visible) override;
    void setScrollbarVisible(bool visible) override;
    void setAlternatingRowColors(bool enabled) override;
    void selectAll();

    void handlePresetChanged(const PlaylistPreset& preset) override;
    void changePlaylistLayout(Playlist* previousPlaylist, Playlist* playlist) override;
    bool followCurrentTrack() override;
    void sessionHandleRestoredState() override;
    [[nodiscard]] bool hasDelayedStateLoad() const override;
    void clearDelayedStateLoad() override;
    void setDelayedStateLoad(QMetaObject::Connection connection) override;

    void setColumnLayout(const PlaylistColumnLayout& layout);
    void setSingleMode(bool enabled);
    void populateColumnsMenu(QMenu* menu);
    void resetColumnsToDefault();

    [[nodiscard]] const PlaylistWidgetLayoutState& layoutState() const override;
    [[nodiscard]] PlaylistColumnLayout captureColumnLayout() const;
    [[nodiscard]] ActionManager* actionManager() const override;
    [[nodiscard]] PresetRegistry* presetRegistry() const override;
    [[nodiscard]] PlaylistController* playlistController() const override;
    [[nodiscard]] PlayerController* playerController() const override;
    [[nodiscard]] MusicLibrary* musicLibrary() const override;
    [[nodiscard]] PlaylistInteractor* playlistInteractor() const override;
    [[nodiscard]] SettingsManager* settingsManager() const override;
    [[nodiscard]] SignalThrottler* resetThrottler() const override;
    [[nodiscard]] LibraryManager* libraryManager() const override;
    [[nodiscard]] TrackSelectionController* selectionController() const override;
    [[nodiscard]] WidgetContext* playlistContext() const override;
    [[nodiscard]] PlaylistModel* playlistModel() const override;
    [[nodiscard]] PlaylistView* playlistView() const override;

    [[nodiscard]] PlaylistWidget* sessionWidget() override;
    [[nodiscard]] bool sessionVisible() const override;

    [[nodiscard]] PlaylistWidgetSessionHost& sessionHost();
    [[nodiscard]] EditablePlaylistSessionHost& editableSessionHost();

Q_SIGNALS:
    void configChanged();
    void headerMenuAboutToShow(QMenu* menu);
    void singleModeChanged(bool enabled);

protected:
    void openConfigDialog() override;

    void contextMenuEvent(QContextMenuEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void applyBackground();

    PlaylistWidget(ActionManager* actionManager, PlaylistInteractor* playlistInteractor, CoverProvider* coverProvider,
                   Application* core, GuiStyleProvider* styleProvider, TrackSelectionController* selectionController,
                   std::unique_ptr<PlaylistWidgetSession> session, QWidget* parent);

    void populateTrackContextMenu(QMenu* menu, const ContextMenuRequest& request);
    void showHeaderMenu(const QPoint& pos);
    void addSortMenu(QMenu* parent, bool disabled);
    void refreshSortActions();
    void updateSortActionState();
    void addClipboardMenu(QMenu* parent, bool hasSelection) const;
    void addSingleModeAction(QMenu* parent);
    void addPresetMenu(QMenu* parent);
    void addColumnsMenu(QMenu* parent);
    void addSettingsAction(QMenu* menu);

    void savePreset();
    [[nodiscard]] PlaylistColumnLayout columnLayoutForState(const PlaylistWidgetLayoutState& state) const;
    void applyColumnLayout(PlaylistWidgetLayoutState& state, const PlaylistColumnLayout& layout) const;

    void applySessionTexts();
    void refreshViewStyle();
    void updateMetadataEditTriggers(bool readOnly);

    void handleColumnChanged(const PlaylistColumn& column);
    void handleColumnRemoved(int id);
    void setColumnVisible(int columnId, bool visible);
    void ensureDefaultColumns(PlaylistWidgetLayoutState& state) const;
    void applyDefaultHeaderConfiguration();

    [[nodiscard]] PlaylistWidgetLayoutState captureLayoutState() const;
    [[nodiscard]] QString serialiseLayoutState(const PlaylistWidgetLayoutState& state) const;
    [[nodiscard]] std::optional<PlaylistWidgetLayoutState> deserialiseLayoutState(const QString& encoded) const;
    void applyLayoutState(const PlaylistWidgetLayoutState& state);
    void restoreLayoutHeader();
    [[nodiscard]] bool columnAvailable(const PlaylistColumn& column) const;
    void saveRememberedLayout(Playlist* playlist);
    [[nodiscard]] bool remembersLayout(const Playlist* playlist) const;
    void updateSpans();
    void updateVisibleCoverPins();
    void executeClickAction(TrackAction action);

    void handleMetadataWriteRequested(const TrackList& tracks);
    void handleBulkWriteRequested(const TrackList& tracks);

    void setupConnections();
    void setupActions();

    ActionManager* m_actionManager;
    PlaylistInteractor* m_playlistInteractor;
    PlaylistController* m_playlistController;
    CoverProvider* m_coverProvider;
    PlayerController* m_playerController;
    LibraryManager* m_libraryManager;
    TrackSelectionController* m_selectionController;
    MusicLibrary* m_library;
    SettingsManager* m_settings;
    GuiStyleProvider* m_styleProvider;
    SettingsDialogController* m_settingsDialog;

    std::unique_ptr<PlaylistWidgetSession> m_session;
    QMetaObject::Connection m_delayedStateLoad;
    SignalThrottler* m_resetThrottler;

    PlaylistColumnRegistry* m_columnRegistry;
    PresetRegistry* m_presetRegistry;
    SortingRegistry* m_sortRegistry;

    QVBoxLayout* m_layout;
    PlaylistModel* m_model;
    PlaylistDelegate* m_delgate;
    PlaylistView* m_playlistView;
    AutoHeaderView* m_header;
    bool m_pendingHeaderRestore;
    bool m_configurablePreview;
    PlaylistWidgetLayoutState m_layoutState;
    PlaylistWidgetLayoutState m_defaultLayoutState;
    ConfigData m_config;
    QString m_configDialogTitle;
    QString m_loadedPlaylistLayout;

    WidgetContext* m_playlistContext;
    TrackAction m_doubleClickAction;
    TrackAction m_middleClickAction;
    bool m_startPlaybackOnSend;
    QAction* m_playAction;
    std::unique_ptr<SortActionHandler> m_sortActions;

    BackgroundImageSource* m_backgroundSource;

    PlaylistSearchController* m_searchController;
};
} // namespace Fooyin
