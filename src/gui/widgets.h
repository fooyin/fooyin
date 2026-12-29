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

#include "dsp/dspsettingsregistry.h"
#include "pluginsettingsregistry.h"

#include <core/track.h>

#include <QObject>
#include <memory>

class QWidget;

namespace Fooyin {
class Application;
class ArtworkFinder;
class CopyActionHandler;
class CustomScriptRegistry;
class CoverRepository;
class CoverProvider;
class CoverWidget;
class DspPresetRegistry;
class DspSettingsController;
class FyWidget;
class GuiApplication;
class GuiStyleProvider;
struct GuiPluginContext;
class LibraryTreeController;
class LibraryTreeWidget;
class MainWindow;
class NowPlayingOutputService;
class OutputProfileManager;
class PlaylistController;
class PlaylistInteractor;
class ScriptCommandHandler;
class SearchActionHandler;
class SelectionInfoFieldRegistry;
class SettingsManager;
class StatusWidget;
class ThemeRegistry;
class WidgetProvider;

namespace Filters {
class FilterController;
class LibraryFilterRegistry;
} // namespace Filters

class Widgets : public QObject
{
    Q_OBJECT

public:
    Widgets(Application* core, GuiApplication* gui, const GuiPluginContext& guiPluginContext, MainWindow* mainWindow,
            PlaylistInteractor* playlistInteractor, QObject* parent = nullptr);
    ~Widgets() override;

    void registerWidgets();
    void registerPages(SearchActionHandler& searchActions, CopyActionHandler& copyActions,
                       CustomScriptRegistry& customScripts);
    void registerAdvancedSettings();
    void registerDspSettings();
    void registerDspWidgets();
    void registerPropertiesTabs();
    void registerFontEntries() const;
    [[nodiscard]] DspSettingsRegistry* dspSettingsRegistry() const;
    [[nodiscard]] DspSettingsController* dspSettingsController() const;
    [[nodiscard]] PluginSettingsRegistry* pluginSettingsRegistry() const;
    [[nodiscard]] OutputProfileManager* outputProfileManager() const;

    void showLibraryTree();
    void showArtworkDialog(const TrackList& tracks, Track::Cover type, bool quick);
    void removeArtwork(const TrackList& tracks, Track::Cover type);
    void embedArtwork(const Track& track, Track::Cover type, const CoverImage& image);
    void refreshCoverWidgets();

private:
    FyWidget* createDirBrowser();
    LibraryTreeWidget* createLibraryTree(QWidget* parent, bool controlsVisibleByDefault = false);

    Application* m_core;
    GuiApplication* m_gui;

    MainWindow* m_window;
    SettingsManager* m_settings;
    GuiStyleProvider* m_styleProvider;
    CoverRepository* m_coverRepository;

    ArtworkFinder* m_artworkFinder;
    CoverProvider* m_coverProvider;
    PlaylistInteractor* m_playlistInteractor;
    PlaylistController* m_playlistController;
    LibraryTreeController* m_libraryTreeController;
    Filters::FilterController* m_filterController;
    Filters::LibraryFilterRegistry* m_libraryFilterRegistry;
    SelectionInfoFieldRegistry* m_selectionInfoFieldRegistry;
    DspPresetRegistry* m_dspPresetRegistry;
    OutputProfileManager* m_outputProfileManager;
    NowPlayingOutputService* m_nowPlayingOutputService;
    std::unique_ptr<DspSettingsRegistry> m_dspSettingsRegistry;
    std::unique_ptr<DspSettingsController> m_dspSettingsController;
    std::unique_ptr<PluginSettingsRegistry> m_pluginSettingsRegistry;
    ScriptCommandHandler* m_scriptCommandHandler;
};
} // namespace Fooyin
