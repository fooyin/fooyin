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

#include "fygui_export.h"

#include "fileopenaction.h"
#include "internalguisettings.h"
#include "widgets.h"

#include <core/engine/enginedefs.h>
#include <core/scripting/scriptparser.h>
#include <core/track.h>
#include <gui/coverprovider.h>
#include <gui/layout/layoutprovider.h>
#include <gui/playlist/playlistinteractor.h>
#include <gui/plugins/guiplugincontext.h>
#include <gui/trackselectioncontroller.h>
#include <gui/widgetprovider.h>

#include <QBasicTimer>
#include <QObject>
#include <QPointer>

#include <functional>
#include <memory>
#include <set>
#include <vector>

class QTimerEvent;
class QAction;
class QStyle;

namespace Fooyin {
class ActionManager;
class AdvancedSettingsRegistry;
class Application;
class ArtworkPaletteController;
class CoverRepository;
class ConversionController;
class Command;
class EditableLayout;
class GuiStyleProvider;
class EditMenu;
class FileMenu;
class HelpMenu;
class LibraryMenu;
class LogWidget;
class MainMenuBar;
class MainWindow;
class MetadataLookupDialog;
enum class LookupMode : uint8_t;
class Playlist;
class AutoPlaylistDialog;
class PlaylistController;
class PlaylistManagerWidget;
class PlaybackMenu;
class PropertiesDialog;
class QueueViewer;
class SearchActionHandler;
class CopyActionHandler;
class RecordingActionHandler;
class SearchController;
class ScriptCommandHandler;
class ScriptSubscription;
class SystemTrayIcon;
class ThemeRegistry;
class VerificationController;
class UId;
class ViewMenu;
class WindowController;
class WidgetContext;
class LayoutMenu;
class SettingsManager;
class MusicLibrary;
class PlayerController;
class PlaylistHandler;
struct StoredConversionPreset;
class CustomScriptRegistry;

class FYGUI_EXPORT GuiApplication : public QObject
{
    Q_OBJECT

public:
    explicit GuiApplication(Application* core);
    ~GuiApplication() override;

    void startup();
    void shutdown();
    static void promptForRestart(QWidget* parent, const QString& title, SettingsManager* settings = nullptr);

    void raise();
    void openFiles(const QList<QUrl>& files, FileOpenAction action);
    void executeCommand(const QString& commandId) const;
    void savePlaylist(const UId& playlistId) const;
    void setVolume(double volume) const;
    void increaseVolume() const;
    void decreaseVolume() const;
    void toggleMute() const;

    void createNewLayout();

    void createNewAutoPlaylist(std::function<void(Playlist*)> onFinished = {});
    void editAutoPlaylist(const UId& playlistId);

    void searchForArtwork(const TrackList& tracks, Track::Cover type, bool quick);
    void attachArtwork(const TrackList& tracks, Track::Cover type, const QString& filepath);
    void removeArtwork(const TrackList& tracks, const std::set<Track::Cover>& types);
    void removeAllArtwork(const TrackList& tracks);

    [[nodiscard]] ActionManager* actionManager() const;
    [[nodiscard]] MainMenuBar* mainMenuBar() const;
    [[nodiscard]] LayoutProvider* layoutProvider() const;
    [[nodiscard]] PlaylistController* playlistController() const;
    [[nodiscard]] TrackSelectionController* trackSelection() const;
    [[nodiscard]] SearchController* searchController() const;
    [[nodiscard]] PropertiesDialog* propertiesDialog() const;
    [[nodiscard]] ScriptCommandHandler* scriptCommandHandler() const;
    [[nodiscard]] EditableLayout* editableLayout() const;
    [[nodiscard]] WidgetProvider* widgetProvider() const;
    [[nodiscard]] ThemeRegistry* themeRegistry() const;
    [[nodiscard]] GuiStyleProvider* styleProvider() const;
    [[nodiscard]] AdvancedSettingsRegistry* advancedSettingsRegistry() const;
    [[nodiscard]] CoverRepository* coverRepository() const;

    bool eventFilter(QObject* watched, QEvent* event) override;

Q_SIGNALS:
    void startupFinished();

protected:
    void timerEvent(QTimerEvent* event) override;

private:
    void initialise();
    void setupConnections();
    void initialisePlugins();
    void showQuickSetup();

    void showPluginsNotFoundMessage();
    void initialiseTray();
    void updateWindowTitle();
    void checkArtwork();
    void handleTrackStatus(const Engine::TrackStatusContext& context);
    void handleTracksDeleted(const TrackList& tracks);

    void removeExpiredCovers(const TrackList& tracks);

    void registerActions();
    void rescanTracks(const TrackList& tracks, bool onlyModified) const;

    void setupScanMenu();
    void setupArtworkMenu();
    void setupPlaybackStatisticsMenu();
    void setupConvertMenu();
    void refreshConversionPresetActions();
    void setupUtilitiesMenu();

    void startConversionPreset(const StoredConversionPreset& preset, const TrackList& tracks);
    void startDefaultConversion(const TrackList& tracks);
    void startLastUsedConversion(const TrackList& tracks);
    void showConvertedFiles(const TrackList& tracks);

    void close();
    void changeVolume(double delta) const;
    void mute() const;
    void setStyle();
    void updateColourScheme() const;
    void scheduleThemeUpdate(bool refreshSystemBaseline = false);
    void applyTheme();
    void updateArtworkPalette();
    void publishAppStyle(const QPalette& palette);
    void handleSystemThemeChanged();
    bool setIconTheme() const;
    void updateApplicationIcon();
    void refreshThemeIcons();
    void refreshAutoDetectedIconTheme() const;
    void registerLayouts();

    void checkTracksNeedUpdate() const;
    void showNeedReloadMessage() const;

    void showScriptEditor();
    void showSearchPlaylistDialog();
    void showSearchLibraryDialog(const QString& search = {});
    void handleSearchRequest(const QString& name, const QString& query, bool newPlaylist);
    void showLibraryTracks(const TrackList& tracks, const QString& title);
    void showPlaybackQueue();
    void showPlaylistManager();
    bool focusIntegratedPlaylistSearch() const;
    void focusSearchBar() const;
    void showQuickSearch() const;
    void showPropertiesDialog(const TrackList& tracks) const;
    void showEngineError(const QString& error) const;
    void showMessage(const QString& title, const Track& track) const;
    void showTrackNotFoundMessage(const Track& track) const;
    void showTrackUnreableMessage(const Track& track) const;

    void showMetadataLookupDialog(LookupMode mode);
    void showMetadataLookupByDiscToc();
    void showMetadataLookupById();

    void createNewPlaylist() const;
    AutoPlaylistDialog* showAutoPlaylistDialog(Playlist* playlist = nullptr);

    void addFiles();
    void addFolders();
    void addStreamUrl();
    void openFilesNow(const QList<QUrl>& urls, FileOpenAction action);

    void loadPlaylist();
    void saveCurrentPlaylist() const;
    void savePlaylistToFile(const Playlist* playlist) const;
    void saveAllPlaylist() const;

    Application* m_core;

    SettingsManager* m_settings;
    ActionManager* m_actionManager;
    MusicLibrary* m_library;
    PlayerController* m_playerController;
    PlaylistHandler* m_playlistHandler;

    std::unique_ptr<WidgetProvider> m_widgetProvider;
    GuiSettings m_guiSettings;
    std::unique_ptr<LayoutProvider> m_layoutProvider;
    std::unique_ptr<EditableLayout> m_editableLayout;
    std::unique_ptr<MainMenuBar> m_menubar;
    std::unique_ptr<MainWindow> m_mainWindow;
    std::unique_ptr<SystemTrayIcon> m_trayIcon;
    WidgetContext* m_mainContext;
    std::unique_ptr<PlaylistController> m_playlistController;
    PlaylistInteractor m_playlistInteractor;
    std::unique_ptr<TrackSelectionController> m_selectionController;
    SearchController* m_searchController;
    std::unique_ptr<SearchActionHandler> m_searchActions;
    std::unique_ptr<CopyActionHandler> m_copyActions;
    std::unique_ptr<CustomScriptRegistry> m_customScriptRegistry;

    FileMenu* m_fileMenu;
    EditMenu* m_editMenu;
    ViewMenu* m_viewMenu;
    LayoutMenu* m_layoutMenu;
    PlaybackMenu* m_playbackMenu;
    LibraryMenu* m_libraryMenu;
    HelpMenu* m_helpMenu;

    std::unique_ptr<RecordingActionHandler> m_recordingActions;
    PropertiesDialog* m_propertiesDialog;
    std::unique_ptr<ScriptCommandHandler> m_scriptCommandHandler;
    WindowController* m_windowController;
    ThemeRegistry* m_themeRegistry;
    GuiStyleProvider* m_styleProvider;
    std::unique_ptr<AdvancedSettingsRegistry> m_advancedSettingsRegistry;
    CoverRepository* m_coverRepository;
    ArtworkPaletteController* m_artworkPaletteController;

    GuiPluginContext m_guiPluginContext;

    std::unique_ptr<LogWidget> m_logWidget;
    QPointer<QueueViewer> m_playbackQueueWidget;
    QPointer<PlaylistManagerWidget> m_playlistManagerWidget;
    Widgets* m_widgets;
    ConversionController* m_conversionController;
    VerificationController* m_verificationController;

    struct ConversionPresetAction
    {
        QString presetId;
        QAction* action;
        Command* command;
    };
    QAction* m_defaultConversionAction;
    Command* m_defaultConversionCommand;
    QAction* m_lastUsedConversionAction;
    Command* m_lastUsedConversionCommand;
    std::vector<ConversionPresetAction> m_conversionPresetActions;

    QAction* m_lookupArtistAlbumAction;
    QAction* m_lookupDiscTocAction;
    QAction* m_lookupIdAction;
    QPointer<MetadataLookupDialog> m_metadataLookupDialog;

    ScriptParser m_scriptParser;
    ScriptSubscription* m_titleSubscription;
    CoverProvider m_coverProvider;

    QBasicTimer m_themeUpdateTimer;
    QPointer<QStyle> m_selectedStyle;
    QPalette m_themePalette;
    bool m_themeUpdatePending;
    bool m_refreshSystemBaseline;
    bool m_applyingTheme;
    quint64 m_resolvedAppStyleRevision;
};
} // namespace Fooyin
