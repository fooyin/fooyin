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

#include "widgets.h"

#include "artwork/artworkdialog.h"
#include "artwork/artworkfinder.h"
#include "artwork/artworkproperties.h"
#include "contextmenuids.h"
#include "controls/commandbutton.h"
#include "controls/dspchainselector.h"
#include "controls/lovecontrol.h"
#include "controls/mainmenubutton.h"
#include "controls/outputselector.h"
#include "controls/playercontrol.h"
#include "controls/playlistcontrol.h"
#include "controls/ratingcontrol.h"
#include "controls/replaygainmodeselector.h"
#include "controls/seekbar.h"
#include "controls/volumecontrol.h"
#include "copy/copyactionhandler.h"
#include "dialog/playbackpropertiestab.h"
#include "dirbrowser/dirbrowser.h"
#include "dsp/dsppresetregistry.h"
#include "dsp/dspsettingscontroller.h"
#include "dsp/dspsettingsregistry.h"
#include "dsp/resamplersettingswidget.h"
#include "dsp/skipsilencesettingswidget.h"
#include "filters/filtercontextmenu.h"
#include "filters/filtercontroller.h"
#include "filters/filterwidget.h"
#include "filters/libraryfilterswitcher.h"
#include "filters/libraryfiltertabs.h"
#include "filters/libraryswitcher.h"
#include "filters/tracklistwidget.h"
#include "gui/plugins/guiplugincontext.h"
#include "guiapplication.h"
#include "internalguisettings.h"
#include "librarytree/librarytreecontroller.h"
#include "librarytree/librarytreewidget.h"
#include "mainwindow.h"
#include "nowplayingoutput/nowplayingoutputpage.h"
#include "nowplayingoutput/nowplayingoutputservice.h"
#include "playlist/manager/playlistmanagerwidget.h"
#include "playlist/organiser/playlistorganiser.h"
#include "playlist/playlistbox.h"
#include "playlist/playlistcontroller.h"
#include "playlist/playlisttabs.h"
#include "playlist/playlistwidget.h"
#include "queueviewer/queueviewer.h"
#include "recordings/recordingswidget.h"
#include "replaygain/replaygainwidget.h"
#include "scriptdisplay/scriptdisplay.h"
#include "search/searchactionhandler.h"
#include "search/searchwidget.h"
#include "selectioninfo/infowidget.h"
#include "selectioninfo/selectioninfofieldregistry.h"
#include "selectioninfo/selectioninfosettingspage.h"
#include "settings/advanced/advancedpage.h"
#include "settings/artwork/artworkdownloadpage.h"
#include "settings/artwork/artworkgeneralpage.h"
#include "settings/artwork/artworksearchingpage.h"
#include "settings/artwork/artworksourcespage.h"
#include "settings/context/trackcontextmenupage.h"
#include "settings/generalpage.h"
#include "settings/guibackgroundpage.h"
#include "settings/guigeneralpage.h"
#include "settings/guilayoutpage.h"
#include "settings/guithemespage.h"
#include "settings/guitrackdisplaypage.h"
#include "settings/library/libraryfilterpage.h"
#include "settings/library/librarygeneralpage.h"
#include "settings/library/librarymetadatapage.h"
#include "settings/library/libraryratingspage.h"
#include "settings/library/librarysortingpage.h"
#include "settings/networkpage.h"
#include "settings/playback/decoderpage.h"
#include "settings/playback/devicepage.h"
#include "settings/playback/dspmanagerpage.h"
#include "settings/playback/fadingpage.h"
#include "settings/playback/outputpage.h"
#include "settings/playback/playbackpage.h"
#include "settings/playback/playbackqueuepage.h"
#include "settings/playback/recordingpage.h"
#include "settings/playback/replaygainpage.h"
#include "settings/playlist/playlistcolumnpage.h"
#include "settings/playlist/playlistgeneralpage.h"
#include "settings/playlist/playlistpresetspage.h"
#include "settings/playlist/playlistsavingpage.h"
#include "settings/plugins/pluginspage.h"
#include "settings/scripting/customscriptspage.h"
#include "settings/searchpage.h"
#include "settings/shellintegrationpage.h"
#include "settings/shortcuts/shortcutspage.h"
#include "settings/widgets/statuswidgetpage.h"
#include "splitters/splitterwidget.h"
#include "splitters/tabstackwidget.h"
#include "widgets/coverwidget.h"
#include "widgets/dummy.h"
#include "widgets/spacer.h"
#include "widgets/statuswidget.h"

#include <core/application.h>
#include <core/coresettings.h>
#include <core/internalcoresettings.h>
#include <core/library/libraryfilterregistry.h>
#include <core/library/musiclibrary.h>
#include <core/player/playercontroller.h>
#include <core/playlist/cuedocument.h>
#include <core/playlist/playlisthandler.h>
#include <core/playlist/playlistloader.h>
#include <gui/coverprovider.h>
#include <gui/coverrepository.h>
#include <gui/guiconstants.h>
#include <gui/guisettings.h>
#include <gui/layout/editablelayout.h>
#include <gui/output/outputprofilemanager.h>
#include <gui/playlist/playlistinteractor.h>
#include <gui/settings/context/staticcontextmenupage.h>
#include <gui/statusevent.h>
#include <gui/theme/themeregistry.h>
#include <gui/trackselectioncontroller.h>
#include <gui/widgetprovider.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/settings/advancedsettingsregistry.h>
#include <utils/settings/settingsdialogcontroller.h>
#include <utils/stringutils.h>

using namespace Qt::StringLiterals;

namespace {
QStringList normaliseExtensionList(QStringList extensions)
{
    for(QString& extension : extensions) {
        extension = extension.trimmed().toLower();
    }
    extensions.removeAll(QString{});
    extensions.removeDuplicates();
    return extensions;
}
} // namespace

namespace Fooyin {
Widgets::Widgets(Application* core, GuiApplication* gui, const GuiPluginContext& guiPluginContext,
                 MainWindow* mainWindow, PlaylistInteractor* playlistInteractor, QObject* parent)
    : QObject{parent}
    , m_core{core}
    , m_gui{gui}
    , m_window{mainWindow}
    , m_settings{m_core->settingsManager()}
    , m_styleProvider{guiPluginContext.styleProvider}
    , m_coverRepository{guiPluginContext.coverRepository}
    , m_artworkFinder{new ArtworkFinder(m_core->networkManager(), m_settings, this)}
    , m_coverProvider{new CoverProvider(m_coverRepository, this)}
    , m_playlistInteractor{playlistInteractor}
    , m_playlistController{playlistInteractor->playlistController()}
    , m_libraryTreeController{new LibraryTreeController(m_settings, this)}
    , m_filterController{new Filters::FilterController(
          gui->actionManager(), m_core->corePluginContext(), guiPluginContext.playlistSelection, gui->trackSelection(),
          gui->editableLayout(), gui->coverRepository(), m_settings, gui->styleProvider(), this)}
    , m_libraryFilterRegistry{new Filters::LibraryFilterRegistry(m_settings, this)}
    , m_selectionInfoFieldRegistry{new SelectionInfoFieldRegistry(m_settings, this)}
    , m_dspPresetRegistry{new DspPresetRegistry(m_settings, this)}
    , m_outputProfileManager{new OutputProfileManager(m_core->engine(), m_core->dspChainStore(), m_dspPresetRegistry,
                                                      m_settings, this)}
    , m_nowPlayingOutputService{new NowPlayingOutputService(m_core, this)}
    , m_dspSettingsRegistry{std::make_unique<DspSettingsRegistry>()}
    , m_dspSettingsController{std::make_unique<DspSettingsController>(m_core->dspChainStore(),
                                                                      m_dspSettingsRegistry.get(), this)}
    , m_pluginSettingsRegistry{std::make_unique<PluginSettingsRegistry>()}
    , m_scriptCommandHandler{guiPluginContext.scriptCommandHandler}
{
    m_outputProfileManager->reapplyCurrentProfile();
}

Widgets::~Widgets() = default;

void Widgets::registerWidgets()
{
    using ::operator|;
    using Component = AppearanceComponent;

    auto* provider = m_gui->widgetProvider();

    provider->registerWidget(u"Dummy"_s, [this] { return new Dummy(m_settings, m_window); }, tr("Dummy"));
    provider->setIsHidden(u"Dummy"_s, true);

    provider->registerWidget(
        u"SplitterVertical"_s, [this, provider] { return new VerticalSplitterWidget(provider, m_settings, m_window); },
        tr("Splitter (Top/Bottom)"));
    provider->setAppearanceComponents(u"SplitterVertical"_s, Component::Splitter | Component::RubberBand);
    provider->setSubMenus(u"SplitterVertical"_s, {tr("Splitters")});
    provider->setCanSplit(u"SplitterVertical"_s, true);

    provider->registerWidget(
        u"SplitterHorizontal"_s,
        [this] { return new HorizontalSplitterWidget(m_gui->widgetProvider(), m_settings, m_window); },
        tr("Splitter (Left/Right)"));
    provider->setAppearanceComponents(u"SplitterHorizontal"_s, Component::Splitter | Component::RubberBand);
    provider->setSubMenus(u"SplitterHorizontal"_s, {tr("Splitters")});
    provider->setCanSplit(u"SplitterHorizontal"_s, true);

    provider->registerWidget(
        u"PlaylistSwitcher"_s,
        [this] {
            auto* playlistBox = new PlaylistBox(m_gui->actionManager(), m_playlistController, m_window);
            QObject::connect(playlistBox, &PlaylistBox::newAutoPlaylistRequested, m_gui,
                             &GuiApplication::createNewAutoPlaylist);
            QObject::connect(playlistBox, &PlaylistBox::editAutoPlaylistRequested, m_gui,
                             &GuiApplication::editAutoPlaylist);
            return playlistBox;
        },
        tr("Playlist Switcher"));
    provider->setSubMenus(u"PlaylistSwitcher"_s, {tr("Playlist")});
    provider->setAppearanceComponents(u"PlaylistSwitcher"_s, Component::ComboBox);

    provider->registerWidget(
        u"PlaylistTabs"_s,
        [this] {
            auto* playlistTabs = new PlaylistTabs(m_gui->actionManager(), m_gui->widgetProvider(), m_playlistController,
                                                  m_gui->trackSelection(), m_settings, m_window);
            QObject::connect(playlistTabs, &PlaylistTabs::filesDropped, m_playlistInteractor,
                             &PlaylistInteractor::filesToPlaylist);
            QObject::connect(playlistTabs, &PlaylistTabs::tracksDropped, m_playlistInteractor,
                             &PlaylistInteractor::trackIdsToPlaylist);
            QObject::connect(playlistTabs, &PlaylistTabs::trackListDropped, m_playlistInteractor,
                             &PlaylistInteractor::tracksToPlaylist);
            QObject::connect(playlistTabs, &PlaylistTabs::savePlaylistRequested, m_gui, &GuiApplication::savePlaylist);
            QObject::connect(playlistTabs, &PlaylistTabs::newAutoPlaylistRequested, m_gui,
                             &GuiApplication::createNewAutoPlaylist);
            QObject::connect(playlistTabs, &PlaylistTabs::editAutoPlaylistRequested, m_gui,
                             &GuiApplication::editAutoPlaylist);
            return playlistTabs;
        },
        tr("Playlist Tabs"));
    provider->setAppearanceComponents(u"PlaylistTabs"_s, Component::Tab | Component::ToolButton | Component::LineEdit);
    provider->setSubMenus(u"PlaylistTabs"_s, {tr("Playlist")});
    provider->setCanSplit(u"PlaylistTabs"_s, true);

    provider->registerWidget(
        u"PlaylistOrganiser"_s,
        [this] {
            auto* organiser = new PlaylistOrganiser(m_gui->actionManager(), m_playlistInteractor,
                                                    m_gui->trackSelection(), m_coverRepository, m_settings, m_window);
            QObject::connect(organiser, &PlaylistOrganiser::newAutoPlaylistRequested, m_gui,
                             &GuiApplication::createNewAutoPlaylist);
            QObject::connect(organiser, &PlaylistOrganiser::editAutoPlaylistRequested, m_gui,
                             &GuiApplication::editAutoPlaylist);
            return organiser;
        },
        tr("Playlist Organiser"));
    provider->setAppearanceComponents(u"PlaylistOrganiser"_s, Component::ItemView | Component::ScrollBar
                                                                  | Component::LineEdit | Component::Frame);
    provider->setSubMenus(u"PlaylistOrganiser"_s, {tr("Playlist")});

    provider->registerWidget(
        u"PlaylistManager"_s,
        [this] {
            auto* playlistManager
                = new PlaylistManagerWidget(m_gui->actionManager(), m_playlistController, m_playlistInteractor,
                                            m_gui->trackSelection(), m_coverRepository, m_settings, m_window);
            QObject::connect(playlistManager, &PlaylistManagerWidget::savePlaylistRequested, m_gui,
                             &GuiApplication::savePlaylist);
            QObject::connect(playlistManager, &PlaylistManagerWidget::newAutoPlaylistRequested, m_gui,
                             &GuiApplication::createNewAutoPlaylist);
            QObject::connect(playlistManager, &PlaylistManagerWidget::editAutoPlaylistRequested, m_gui,
                             &GuiApplication::editAutoPlaylist);
            return playlistManager;
        },
        tr("Playlist Manager"));
    provider->setAppearanceComponents(u"PlaylistManager"_s, Component::ItemView | Component::Header
                                                                | Component::ScrollBar | Component::LineEdit
                                                                | Component::Frame);
    provider->setSubMenus(u"PlaylistManager"_s, {tr("Playlist")});

    provider->registerWidget(
        u"PlaybackQueue"_s,
        [this] {
            return new QueueViewer(m_core, m_gui->actionManager(), m_playlistInteractor, m_gui->trackSelection(),
                                   m_coverRepository, m_window);
        },
        tr("Playback Queue"));
    provider->setAppearanceComponents(u"PlaybackQueue"_s, Component::ItemView | Component::Header | Component::ScrollBar
                                                              | Component::RubberBand | Component::Frame);

    provider->registerWidget(
        u"TabStack"_s, [this, provider] { return new TabStackWidget(provider, m_settings, m_window); },
        tr("Tab Stack"));
    provider->setAppearanceComponents(u"TabStack"_s, Component::Tab | Component::ToolButton | Component::LineEdit);
    provider->setSubMenus(u"TabStack"_s, {tr("Splitters")});
    provider->setCanSplit(u"TabStack"_s, true);

    provider->registerWidget(u"LibraryTree"_s, [this] { return createLibraryTree(m_window); }, tr("Library Tree"));
    provider->setAppearanceComponents(u"LibraryTree"_s, Component::ItemView | Component::Header | Component::ScrollBar
                                                            | Component::ComboBox | Component::LineEdit
                                                            | Component::Frame);

    provider->registerWidget(u"CommandButton"_s,
                             [this] {
                                 return new CommandButton(m_gui->actionManager(), m_core->playerController(),
                                                          m_scriptCommandHandler, m_settings, m_window);
                             },
                             tr("Command Button"), {.supportsToolbar = true, .toolbarAreas = Qt::AllToolBarAreas});
    provider->setSubMenus(u"CommandButton"_s, {tr("Controls")});
    provider->setAppearanceComponents(u"CommandButton"_s, Component::ToolButton);

    provider->registerWidget(u"MainMenuButton"_s,
                             [this] {
                                 auto* command = m_gui->actionManager()->command(Constants::Actions::ShowMainMenu);
                                 return new MainMenuButton(m_gui->mainMenuBar(), command->action(), m_settings,
                                                           m_window);
                             },
                             tr("Main Menu Button"), {.supportsToolbar = true, .toolbarAreas = Qt::AllToolBarAreas});
    provider->setSubMenus(u"MainMenuButton"_s, {tr("Controls")});
    provider->setAppearanceComponents(u"MainMenuButton"_s, Component::ToolButton);

    provider->registerWidget(u"PlayerControls"_s,
                             [this] {
                                 return new PlayerControl(m_gui->actionManager(), m_core->playerController(),
                                                          m_core->streamRecorder(), m_settings, m_window);
                             },
                             tr("Player Controls"), {.supportsToolbar = true, .toolbarAreas = Qt::AllToolBarAreas});
    provider->setSubMenus(u"PlayerControls"_s, {tr("Controls")});
    provider->setAppearanceComponents(u"PlayerControls"_s, Component::ToolButton);

    provider->registerWidget(u"PlaylistControls"_s,
                             [this] { return new PlaylistControl(m_core->playerController(), m_settings, m_window); },
                             tr("Playlist Controls"), {.supportsToolbar = true, .toolbarAreas = Qt::AllToolBarAreas});
    provider->setSubMenus(u"PlaylistControls"_s, {tr("Controls")});
    provider->setAppearanceComponents(u"PlaylistControls"_s, Component::ToolButton);

    provider->registerWidget(
        u"RatingControl"_s,
        [this] {
            auto* control = new RatingControl(m_core->playerController(), m_core->library(), m_settings, m_window);
            auto* library = m_core->library();
            QObject::connect(control, &RatingControl::trackRated, library,
                             [library](const Track& track) { library->updateTrackStats(track, Track::Stat::Rating); });
            return control;
        },
        tr("Rating Control"), {.supportsToolbar = true, .toolbarAreas = Qt::AllToolBarAreas});
    provider->setSubMenus(u"RatingControl"_s, {tr("Controls")});

    provider->registerWidget(
        u"LoveControl"_s,
        [this] {
            auto* control = new LoveControl(m_core->playerController(), m_core->library(), m_settings, m_window);
            auto* library = m_core->library();
            QObject::connect(control, &LoveControl::trackLoved, library,
                             [library](const Track& track) { library->updateTrackStats(track, Track::Stat::Loved); });
            return control;
        },
        tr("Love Control"), {.supportsToolbar = true, .toolbarAreas = Qt::AllToolBarAreas});
    provider->setSubMenus(u"LoveControl"_s, {tr("Controls")});

    provider->registerWidget(u"VolumeControls"_s,
                             [this] { return new VolumeControl(m_gui->actionManager(), m_settings, m_window); },
                             tr("Volume Controls"), {.supportsToolbar = true, .toolbarAreas = Qt::AllToolBarAreas});
    provider->setSubMenus(u"VolumeControls"_s, {tr("Controls")});
    provider->setAppearanceComponents(u"VolumeControls"_s, Component::Slider | Component::ToolButton);

    provider->registerWidget(
        u"SeekBar"_s,
        [this] { return new SeekBar(m_gui->actionManager(), m_core->playerController(), m_settings, m_window); },
        tr("Seekbar"), {.supportsToolbar = true, .toolbarAreas = Qt::AllToolBarAreas});
    provider->setSubMenus(u"SeekBar"_s, {tr("Controls")});
    provider->setAppearanceComponents(u"SeekBar"_s, Component::Slider);

    provider->registerWidget(u"OutputSelector"_s,
                             [this] { return new OutputSelector(m_outputProfileManager, m_settings, m_window); },
                             tr("Output Selector"), {.supportsToolbar = true});
    provider->setSubMenus(u"OutputSelector"_s, {tr("Controls")});
    provider->setAppearanceComponents(u"OutputSelector"_s, Component::ComboBox);

    provider->registerWidget(
        u"ReplayGainMode"_s, [this] { return new ReplayGainModeSelector(m_settings, m_window); },
        tr("ReplayGain Mode"));
    provider->setSubMenus(u"ReplayGainMode"_s, {tr("Controls")});
    provider->setAppearanceComponents(u"ReplayGainMode"_s, Component::ComboBox);

    provider->registerWidget(
        u"DspSelector"_s,
        [this] { return new DspChainSelector(m_core->dspChainStore(), m_dspPresetRegistry, m_settings, m_window); },
        tr("DSP Selector"), {.supportsToolbar = true});
    provider->setSubMenus(u"DspSelector"_s, {tr("Controls")});
    provider->setAppearanceComponents(u"DspSelector"_s, Component::ComboBox);

    provider->registerWidget(
        u"SelectionInfo"_s,
        [this] {
            return new InfoWidget(m_core, m_gui->actionManager(), m_gui->trackSelection(), m_selectionInfoFieldRegistry,
                                  m_window);
        },
        tr("Selection Info"));
    provider->setAppearanceComponents(u"SelectionInfo"_s, Component::ItemView | Component::Header | Component::ScrollBar
                                                              | Component::Frame);

    provider->registerWidget(
        u"ArtworkPanel"_s,
        [this] {
            auto* coverWidget = new CoverWidget(m_gui->actionManager(), m_core->playerController(),
                                                m_core->playlistHandler(), m_gui->trackSelection(),
                                                m_core->audioLoader(), m_coverRepository, m_settings, m_window);
            QObject::connect(m_core->library(), &MusicLibrary::tracksMetadataChanged, coverWidget,
                             &CoverWidget::reloadCover);
            QObject::connect(coverWidget, &CoverWidget::requestArtworkSearch, this, &Widgets::showArtworkDialog);
            QObject::connect(coverWidget, &CoverWidget::requestArtworkRemoval, this, &Widgets::removeArtwork);
            QObject::connect(coverWidget, &CoverWidget::requestArtworkEmbedding, this, &Widgets::embedArtwork);
            return coverWidget;
        },
        tr("Artwork Panel"));

    provider->registerWidget(
        u"Playlist"_s,
        [this] {
            return PlaylistWidget::createMainPlaylist(m_gui->actionManager(), m_playlistInteractor,
                                                      m_gui->trackSelection(), m_coverProvider, m_core, m_styleProvider,
                                                      m_window);
        },
        tr("Playlist"));
    provider->setAppearanceComponents(u"Playlist"_s, Component::ItemView | Component::Header | Component::ScrollBar
                                                         | Component::LineEdit | Component::RubberBand
                                                         | Component::Frame);
    provider->setSubMenus(u"Playlist"_s, {tr("Playlist")});
    provider->setLimit(u"Playlist"_s, 1);

    provider->registerWidget(u"Spacer"_s, [this] { return new Spacer(m_window); }, tr("Spacer"),
                             {.supportsToolbar = true});

    provider->registerWidget(
        u"StatusBar"_s,
        [this] {
            auto* statusWidget = new StatusWidget(m_core, m_gui->actionManager(), m_playlistController,
                                                  m_gui->trackSelection(), m_window);
            m_window->installStatusWidget(statusWidget);
            return statusWidget;
        },
        tr("Status Bar"));
    provider->setLimit(u"StatusBar"_s, 1);

    provider->registerWidget(u"SearchBar"_s,
                             [this] {
                                 return new SearchWidget(m_gui->searchController(), m_gui->playlistController(),
                                                         m_core->library(), m_core->libraryManager(), m_settings,
                                                         m_window);
                             },
                             tr("Search Bar"), {.supportsToolbar = true});
    provider->setAppearanceComponents(u"SearchBar"_s, Component::LineEdit);

    provider->registerWidget(u"DirectoryBrowser"_s, [this] { return createDirBrowser(); }, tr("Directory Browser"));
    provider->setAppearanceComponents(u"DirectoryBrowser"_s, Component::ItemView | Component::Header
                                                                 | Component::ScrollBar | Component::ToolButton
                                                                 | Component::LineEdit | Component::Frame);

    provider->registerWidget(
        u"ScriptDisplay"_s,
        [this] {
            return new ScriptDisplay(m_core, m_gui->trackSelection(), m_coverProvider, m_scriptCommandHandler,
                                     m_gui->actionManager(), m_window);
        },
        tr("Script Display"));

    provider->registerWidget(
        u"LibraryFilter"_s, [this] { return m_filterController->createFilter(); }, tr("Library Filter"));
    provider->setAppearanceComponents(u"LibraryFilter"_s, Component::ItemView | Component::Header | Component::ScrollBar
                                                              | Component::RubberBand | Component::Frame);
    provider->setSubMenus(u"LibraryFilter"_s, {tr("Filters")});

    const auto registerAlbumBrowser
        = [this, provider](const QString& key, const QString& name, Filters::FilterWidgetType type) {
              provider->registerWidget(key, [this, type] { return m_filterController->createFilter(type); }, name);
              provider->setAppearanceComponents(key, provider->appearanceComponents(u"LibraryFilter"_s));
              provider->setSubMenus(key, {tr("Filters")});
          };
    registerAlbumBrowser(u"CoverFlow"_s, tr("Cover Flow"), Filters::FilterWidgetType::CoverFlow);
    registerAlbumBrowser(u"AlbumGrid"_s, tr("Album Grid"), Filters::FilterWidgetType::AlbumGrid);

    provider->registerWidget(
        u"TrackViewer"_s,
        [this] {
            auto* playlist = PlaylistWidget::createDetachedTracks(m_gui->actionManager(), m_playlistInteractor,
                                                                  m_gui->trackSelection(), m_coverProvider, m_core,
                                                                  m_styleProvider, {});
            return m_filterController->createTrackList(playlist);
        },
        tr("Track Viewer"));
    provider->setAppearanceComponents(u"TrackViewer"_s, Component::ItemView | Component::Header | Component::ScrollBar
                                                            | Component::LineEdit | Component::RubberBand
                                                            | Component::Frame);
    provider->setSubMenus(u"TrackViewer"_s, {tr("Filters")});

    provider->registerWidget(
        u"SavedFilterTabs"_s,
        [this, provider] {
            return new Filters::LibraryFilterTabs(m_libraryFilterRegistry, m_core->library(), provider, m_settings);
        },
        tr("Saved Filter Tabs"));
    provider->setAppearanceComponents(u"SavedFilterTabs"_s,
                                      Component::Tab | Component::ToolButton | Component::LineEdit);
    provider->setSubMenus(u"SavedFilterTabs"_s, {tr("Filters")});
    provider->setCanSplit(u"SavedFilterTabs"_s, true);

    provider->registerWidget(
        u"SavedFilterSelector"_s,
        [this] { return new Filters::LibraryFilterSwitcher(m_libraryFilterRegistry, m_core->library(), m_settings); },
        tr("Saved Filter Selector"), {.supportsToolbar = true});
    provider->setAppearanceComponents(u"SavedFilterSelector"_s, Component::ComboBox);
    provider->setSubMenus(u"SavedFilterSelector"_s, {tr("Filters")});

    provider->registerWidget(
        u"LibrarySwitcher"_s,
        [this]() { return new Filters::LibrarySwitcher(m_core->libraryManager(), m_core->library(), m_settings); },
        tr("Library Switcher"), {.supportsToolbar = true});
    provider->setAppearanceComponents(u"LibrarySwitcher"_s, Component::ComboBox);
    provider->setSubMenus(u"LibrarySwitcher"_s, {tr("Filters")});

    provider->registerWidget(
        u"StreamRecordings"_s,
        [this] { return new RecordingsWidget(m_core->streamRecorder(), m_gui, m_playlistInteractor, m_window); },
        tr("Stream Recordings"));
    provider->setSubMenus(u"StreamRecordings"_s, {tr("Internet")});
}

void Widgets::registerPages(SearchActionHandler& searchActions, CopyActionHandler& copyActions,
                            CustomScriptRegistry& customScripts)
{
    new GeneralPage(m_settings, this);
    registerCustomScriptPages(&customScripts, m_settings, this);
    new GuiGeneralPage(m_gui->layoutProvider(), m_gui->editableLayout(), m_gui->themeRegistry(),
                       m_gui->playlistController()->presetRegistry(), m_settings, this);
    new GuiTrackDisplayPage(m_settings, this);
    new GuiBackgroundPage(m_settings, m_gui->editableLayout(), this);
    new SelectionInfoSettingsPage(m_selectionInfoFieldRegistry, m_settings, this);
    copyActions.registerSettingsPage();
    new GuiLayoutPage(m_gui->layoutProvider(), m_gui->editableLayout(), m_gui->widgetProvider(), m_settings, this);
    new GuiThemesPage(m_gui->themeRegistry(), m_settings, m_gui->widgetProvider(), m_gui->actionManager(), m_window,
                      this);
    new TrackContextMenuPage(m_gui->trackSelection(), m_settings, this);

    new StaticContextMenuPage(
        m_settings,
        makeStaticContextMenuDescriptor<Settings::Gui::Internal::ContextMenuLibraryTreeDisabledSections,
                                        Settings::Gui::Internal::ContextMenuLibraryTreeLayout>(
            Constants::Page::InterfaceContextMenuLibraryTree,
            {.context = "LibraryTreeWidget", .sourceText = QT_TRANSLATE_NOOP("LibraryTreeWidget", "Library Tree")},
            {.context    = "LibraryTreeWidget",
             .sourceText = QT_TRANSLATE_NOOP("LibraryTreeWidget",
                                             "Unchecked items will be hidden from the library tree context menu.")},
            ContextMenuIds::LibraryTree::DefaultItems, m_settings),
        this);
    new StaticContextMenuPage(
        m_settings,
        makeStaticContextMenuDescriptor<Settings::Gui::Internal::ContextMenuPlaylistDisabledSections,
                                        Settings::Gui::Internal::ContextMenuPlaylistLayout>(
            Constants::Page::InterfaceContextMenuPlaylistWidget,
            {.context = "PlaylistWidget", .sourceText = QT_TRANSLATE_NOOP("PlaylistWidget", "Playlist")},
            {.context = "PlaylistWidget",
             .sourceText
             = QT_TRANSLATE_NOOP("PlaylistWidget", "Unchecked items will be hidden from the playlist context menu.")},
            ContextMenuIds::Playlist::DefaultItems, m_settings),
        this);
    new StaticContextMenuPage(
        m_settings,
        makeStaticContextMenuDescriptor<Settings::Gui::Internal::ContextMenuDirBrowserDisabledSections,
                                        Settings::Gui::Internal::ContextMenuDirBrowserLayout>(
            Constants::Page::InterfaceContextMenuDirBrowser,
            {.context = "DirBrowser", .sourceText = QT_TRANSLATE_NOOP("DirBrowser", "Directory Browser")},
            {.context    = "DirBrowser",
             .sourceText = QT_TRANSLATE_NOOP(
                 "DirBrowser", "Unchecked items will be hidden from the directory browser context menu.")},
            ContextMenuIds::DirBrowser::DefaultItems, m_settings),
        this);
    new StaticContextMenuPage(
        m_settings,
        makeStaticContextMenuDescriptor<Settings::Gui::Internal::ContextMenuQueueViewerDisabledSections,
                                        Settings::Gui::Internal::ContextMenuQueueViewerLayout>(
            Constants::Page::InterfaceContextMenuQueueViewer,
            {.context = "QueueViewer", .sourceText = QT_TRANSLATE_NOOP("QueueViewer", "Playback Queue")},
            {.context    = "QueueViewer",
             .sourceText = QT_TRANSLATE_NOOP("QueueViewer",
                                             "Unchecked items will be hidden from the playback queue context menu.")},
            ContextMenuIds::QueueViewer::DefaultItems, m_settings),
        this);
    new StaticContextMenuPage(
        m_settings,
        makeStaticContextMenuDescriptor<Settings::Gui::Internal::ContextMenuLayoutEditingDisabledSections,
                                        Settings::Gui::Internal::ContextMenuLayoutEditingLayout>(
            Constants::Page::InterfaceContextMenuLayoutEditing,
            {.context = "EditableLayout", .sourceText = QT_TRANSLATE_NOOP("EditableLayout", "Layout Editing")},
            {.context    = "EditableLayout",
             .sourceText = QT_TRANSLATE_NOOP("EditableLayout",
                                             "Unchecked items will be hidden from the layout editing context menu.")},
            ContextMenuIds::LayoutEditing::DefaultItems, m_settings),
        this);

    new StaticContextMenuPage(
        m_settings,
        makeStaticContextMenuDescriptor(
            Filters::FilterContextMenu::PageId,
            {.context = "FilterWidget", .sourceText = QT_TRANSLATE_NOOP("FilterWidget", "Library Filter")},
            {.context    = "FilterWidget",
             .sourceText = QT_TRANSLATE_NOOP("FilterWidget",
                                             "Unchecked items will be hidden from the library filter context menu.")},
            Filters::FilterContextMenu::DefaultItems,
            ContextMenuSettings::makeFileStringListReader(m_settings, Filters::FilterContextMenu::DisabledSectionsKey,
                                                          Filters::FilterContextMenu::defaultDisabledSections()),
            ContextMenuSettings::makeFileStringListWriter(m_settings, Filters::FilterContextMenu::DisabledSectionsKey),
            ContextMenuSettings::makeFileStringListReader(m_settings, Filters::FilterContextMenu::LayoutKey),
            ContextMenuSettings::makeFileStringListWriter(m_settings, Filters::FilterContextMenu::LayoutKey),
            Filters::FilterContextMenu::defaultDisabledSections()),
        this);

    new ArtworkGeneralPage(m_settings, m_coverRepository, this);
    new ArtworkSearchingPage(m_settings, this);
    new ArtworkSourcesPage(m_artworkFinder, m_settings, this);
    new ArtworkDownloadPage(m_settings, this);
    new LibraryGeneralPage(m_core->libraryManager(), m_core->library(), m_settings, this);
    new LibraryMetadataPage(m_core->library(), m_settings, this);
    new LibraryRatingsPage(m_settings, this);
    new LibrarySortingPage(m_core->sortingRegistry(), m_settings, this);
    new Filters::LibraryFilterPage(m_libraryFilterRegistry, m_settings, this);
    new PlaybackPage(m_settings, this);
    new RecordingPage(m_core, this);
    new PlaybackQueuePage(m_settings, this);
    new NowPlayingOutputPage(m_core, this);
    new DspManagerPage(m_core->dspChainStore(), m_dspPresetRegistry, m_dspSettingsRegistry.get(), m_settings, this);
    new FadingPage(m_settings, this);
    new PlaylistGeneralPage(m_settings, this);
    new PlaylistSavingPage(m_core->playlistLoader()->supportedSaveExtensions(), m_settings, this);
    new PlaylistColumnPage(m_playlistController->columnRegistry(), m_settings, this);
    new PlaylistPresetsPage(
        m_playlistController, m_gui->editableLayout(), m_settings,
        [this](QWidget* parent) {
            return PlaylistWidget::createPreview(m_gui->actionManager(), m_playlistInteractor, m_gui->trackSelection(),
                                                 m_coverProvider, m_core, m_styleProvider, parent);
        },
        this);
    auto* pluginPage = new PluginPage(m_core->pluginManager(), m_pluginSettingsRegistry.get(), m_settings, this);
    QObject::connect(m_window, &MainWindow::pluginInstallRequested, pluginPage,
                     [this, pluginPage](const QString& filepath) { pluginPage->installPlugin(filepath, m_window); });
    new ShellIntegrationPage(m_settings, this);
    new ShortcutsPage(m_gui->actionManager(), m_settings, this);
    new OutputPage(m_core->engine(), m_settings, this);
    new DevicePage(m_outputProfileManager, m_dspPresetRegistry, m_settings, this);
    new DecoderPage(m_core->audioLoader().get(), m_core->pluginManager(), m_pluginSettingsRegistry.get(), m_settings,
                    this);
    new ReplayGainPage(m_settings, this);
    new NetworkPage(m_settings, this);
    new SearchPage(m_settings, this);
    searchActions.registerSettingsPage();
    new StatusWidgetPage(m_settings, this);
    new AdvancedPage(m_gui->advancedSettingsRegistry(), m_settings->settingsDialog(), this);
}

void Widgets::registerAdvancedSettings()
{
    auto* advancedSettingsRegistry = m_gui->advancedSettingsRegistry();

    advancedSettingsRegistry->add(
        {.id           = QString::fromLatin1(Settings::Gui::PresetComboBoxModeKey),
         .category     = {tr("Interface"), tr("Presets")},
         .label        = tr("Preset combo box mode"),
         .description  = tr("‘Editable’ allows preset names to be entered directly.\n‘Selection only’ opens a naming "
                            "dialog when saving.\nApplies when preset controls are next opened."),
         .defaultValue = true,
         .editor       = AdvancedSettingRadioButtons{.options = {{.value = true, .label = tr("Editable")},
                                                                 {.value = false, .label = tr("Selection only")}}},
         .read =
             [] {
                 const FySettings settings;
                 return settings.value(Settings::Gui::PresetComboBoxModeKey, true).toBool();
             },
         .write =
             [](const QVariant& value) {
                 FySettings settings;
                 settings.setValue(Settings::Gui::PresetComboBoxModeKey, value.toBool());
                 return true;
             },
         .normalise = {},
         .validate  = {}});

    using SearchBarPosition = SettingsDialogController::SearchBarPosition;
    advancedSettingsRegistry->add<Settings::Gui::SettingsSearchBarPosition>(
        {.category    = {tr("Interface"), tr("Settings Dialog")},
         .label       = tr("Search bar"),
         .description = tr("Visibility and position of the search bar in the settings dialog"),
         .editor
         = AdvancedSettingRadioButtons{.options
                                       = {{.value = static_cast<int>(SearchBarPosition::Hidden), .label = tr("Hidden")},
                                          {.value = static_cast<int>(SearchBarPosition::Top), .label = tr("Top")},
                                          {.value = static_cast<int>(SearchBarPosition::Bottom),
                                           .label = tr("Bottom")}}},
         .normalise = {},
         .validate  = {}});

    advancedSettingsRegistry->add(
        {.id           = QString::fromLatin1(Settings::Gui::Internal::ConfirmMetadataWipe),
         .category     = {tr("Tagging"), tr("Metadata Lookup")},
         .label        = tr("Confirm before wiping writable tags"),
         .description  = {},
         .defaultValue = true,
         .editor       = AdvancedSettingCheckBox{},
         .read =
             [] {
                 const FyStateSettings settings;
                 return settings.value(Settings::Gui::Internal::ConfirmMetadataWipe, true).toBool();
             },
         .write =
             [](const QVariant& value) {
                 FyStateSettings settings;
                 settings.setValue(Settings::Gui::Internal::ConfirmMetadataWipe, value.toBool());
                 return true;
             },
         .normalise = {},
         .validate  = {}});

    advancedSettingsRegistry->add<Settings::Gui::Internal::ImageAllocationLimit>(
        {.category    = {tr("Interface"), GuiApplication::tr("Display")},
         .label       = tr("Image allocation limit"),
         .description = tr("Maximum image allocation size in MiB. Set to 0 to disable the limit."),
         .editor      = AdvancedSettingSpinBox{.minimum          = 0,
                                               .maximum          = 1024,
                                               .singleStep       = 1,
                                               .suffix           = u" MiB"_s,
                                               .specialValueText = {}},
         .normalise   = {},
         .validate    = {}});
    advancedSettingsRegistry->add<Settings::Gui::Internal::GlobalPixmapCacheSize>(
        {.category    = {tr("Interface"), GuiApplication::tr("Display")},
         .label       = tr("Global pixmap cache size"),
         .description = tr("Memory limit for cached icons, scaled artwork and other rendered images shared across the "
                           "application"),
         .editor      = AdvancedSettingSpinBox{.minimum          = 1,
                                               .maximum          = 1024,
                                               .singleStep       = 1,
                                               .suffix           = u" MiB"_s,
                                               .specialValueText = {}},
         .normalise   = {},
         .validate    = {}});
    advancedSettingsRegistry->add<Settings::Gui::Internal::EditingMenuLevels>(
        {.category    = {tr("Interface"), tr("Layout Editing")},
         .label       = tr("Menu levels"),
         .description = tr("Number of widget levels shown in the layout editing context menu"),
         .editor
         = AdvancedSettingSpinBox{.minimum = 1, .maximum = 4, .singleStep = 1, .suffix = {}, .specialValueText = {}},
         .normalise = {},
         .validate  = {}});
    advancedSettingsRegistry->add<Settings::Gui::SeekBarMouseFocus>(
        {.category    = {tr("Interface"), tr("Seeking")},
         .label       = tr("Focus seekbars when clicked"),
         .description = tr("Give seekbars keyboard focus after clicking them"),
         .editor      = AdvancedSettingCheckBox{},
         .normalise   = {},
         .validate    = {}});
    advancedSettingsRegistry->add<Settings::Gui::DragOnlyAfterSelect>(
        {.category    = {tr("Interface"), tr("Selection")},
         .label       = tr("Drag only after selecting"),
         .description = tr("Require a row to be selected before it can be dragged from item views"),
         .editor      = AdvancedSettingCheckBox{},
         .normalise   = {},
         .validate    = {}});
    advancedSettingsRegistry->add(
        {.id           = QString::fromLatin1(Settings::Gui::Internal::SelectionRubberBand),
         .category     = {tr("Interface"), tr("Selection")},
         .label        = tr("Show selection rubber band"),
         .description  = tr("Show a rectangle when dragging to select items."),
         .defaultValue = false,
         .editor       = AdvancedSettingCheckBox{},
         .read =
             [] {
                 const FySettings settings;
                 return settings.value(Settings::Gui::Internal::SelectionRubberBand, false).toBool();
             },
         .write =
             [](const QVariant& value) {
                 FySettings settings;
                 settings.setValue(Settings::Gui::Internal::SelectionRubberBand, value.toBool());
                 return true;
             },
         .normalise = {},
         .validate  = {}});
    advancedSettingsRegistry->add<Settings::Gui::ConfirmPlaylistRemoval>(
        {.category    = {tr("Playlist"), tr("General")},
         .label       = tr("Confirm before removing playlists"),
         .description = {},
         .editor      = AdvancedSettingCheckBox{},
         .normalise   = {},
         .validate    = {}});
    advancedSettingsRegistry->add<Settings::Gui::Internal::PlaylistInlineEditDelayMs>(
        {.category    = {tr("Playlist"), tr("General")},
         .label       = tr("Inline editing delay"),
         .description = tr("Delay before starting inline editing after clicking a selected editable cell"),
         .editor      = AdvancedSettingSpinBox{.minimum          = 0,
                                               .maximum          = 10000,
                                               .singleStep       = 100,
                                               .suffix           = u" ms"_s,
                                               .specialValueText = {}},
         .normalise   = {},
         .validate    = {}});
    advancedSettingsRegistry->add<Settings::Core::Internal::VBRUpdateInterval>(
        {.category    = {tr("Playback"), tr("Decoding")},
         .label       = tr("VBR update interval"),
         .description = tr("Interval used to refresh VBR playback information. Set to 0 to disable."),
         .editor      = AdvancedSettingSpinBox{.minimum          = 0,
                                               .maximum          = 300000,
                                               .singleStep       = 100,
                                               .suffix           = u" ms"_s,
                                               .specialValueText = {}},
         .normalise   = {},
         .validate    = {}});
    advancedSettingsRegistry->add<Settings::Core::Internal::RemoteReadAheadKb>(
        {.category    = {tr("Playback"), tr("Buffering")},
         .label       = tr("Read-ahead for remote streams"),
         .description = tr("Maximum network data buffered for remote streams.\nChanges apply to newly opened "
                           "streams."),
         .editor      = AdvancedSettingSpinBox{.minimum          = 0,
                                               .maximum          = 1048576,
                                               .singleStep       = 256,
                                               .suffix           = u" KiB"_s,
                                               .specialValueText = {}},
         .normalise   = {},
         .validate    = {}});
    advancedSettingsRegistry->add<Settings::Core::Internal::RemoteBufferLengthMs>(
        {.category    = {tr("Playback"), tr("Buffering")},
         .label       = tr("Buffer length for remote streams"),
         .description = tr("Maximum decoded audio buffered for remote streams"),
         .editor      = AdvancedSettingSpinBox{.minimum          = 2000,
                                               .maximum          = 30000,
                                               .singleStep       = 500,
                                               .suffix           = u" ms"_s,
                                               .specialValueText = {}},
         .normalise   = {},
         .validate    = {}});
    advancedSettingsRegistry->add<Settings::Core::Internal::RemotePrebufferMs>(
        {.category    = {tr("Playback"), tr("Buffering")},
         .label       = tr("Prebuffer for remote streams"),
         .description = tr("Decoded audio buffered before starting or resuming remote playback.\nSet to 0 to choose "
                           "automatically from the remote buffer length."),
         .editor      = AdvancedSettingSpinBox{.minimum          = 0,
                                               .maximum          = 5000,
                                               .singleStep       = 250,
                                               .suffix           = u" ms"_s,
                                               .specialValueText = tr("Auto")},
         .normalise   = {},
         .validate    = {}});
    advancedSettingsRegistry->add<Settings::Core::Internal::RemoteOpenTimeoutMs>(
        {.category    = {tr("Playback"), tr("Buffering")},
         .label       = tr("Open timeout for remote streams"),
         .description = tr("Maximum time spent opening and probing remote streams"),
         .editor      = AdvancedSettingSpinBox{.minimum          = 1000,
                                               .maximum          = 120000,
                                               .singleStep       = 1000,
                                               .suffix           = u" ms"_s,
                                               .specialValueText = {}},
         .normalise   = {},
         .validate    = {}});
    advancedSettingsRegistry->add<Settings::Gui::Internal::OutputDeviceRefreshMs>(
        {.category    = {tr("Playback"), tr("Output")},
         .label       = tr("Device refresh interval"),
         .description = tr("Interval used to refresh the list of available output devices. Set to 0 to disable."),
         .editor      = AdvancedSettingSpinBox{.minimum          = 0,
                                               .maximum          = 60000,
                                               .singleStep       = 500,
                                               .suffix           = u" ms"_s,
                                               .specialValueText = tr("Disabled")},
         .normalise =
             [](const QVariant& value) {
                 const int interval = value.toInt();
                 return interval <= 0 ? 0 : std::max(interval, 1000);
             },
         .validate = {}});
    advancedSettingsRegistry->add<Settings::Core::Internal::OutputAutoResample>(
        {.category    = {tr("Playback"), tr("Output")},
         .label       = tr("Automatically resample unsupported output rates"),
         .description = tr("Resample audio when the selected output device uses a different sample rate"),
         .editor      = AdvancedSettingCheckBox{},
         .normalise   = {},
         .validate    = {}});
    advancedSettingsRegistry->add<Settings::Core::Internal::OutputResamplerPreference>(
        {.category    = {tr("Playback"), tr("Output")},
         .label       = tr("Automatic resampling preference"),
         .description = tr("Preferred resampler DSP names, in order. Other registered resamplers are used as "
                           "fallbacks."),
         .editor      = AdvancedSettingStringListLineEdit{.separator = u';'},
         .normalise =
             [](const QVariant& value) {
                 QStringList result;
                 for(const QString& name : value.toStringList()) {
                     const QString trimmed = name.trimmed();
                     if(!trimmed.isEmpty() && !result.contains(trimmed, Qt::CaseInsensitive)) {
                         result.push_back(trimmed);
                     }
                 }
                 return QVariant::fromValue(result);
             },
         .validate = {}});
    advancedSettingsRegistry->add(
        Settings::Core::Internal::LibraryScanReaders, Settings::Core::Internal::DefaultLibraryScanReaders,
        {.category    = {tr("Library"), tr("Scanning")},
         .label       = tr("Parallel readers"),
         .description = tr("Number of files read concurrently during initial scans and full rescans.\n"
                           "Higher values may improve scan speed on fast storage."),
         .editor      = AdvancedSettingSpinBox{.minimum          = 1,
                                               .maximum          = Settings::Core::Internal::MaxLibraryScanReaders,
                                               .singleStep       = 1,
                                               .suffix           = {},
                                               .specialValueText = {}},
         .normalise   = {},
         .validate    = {}});
    advancedSettingsRegistry->add(
        Settings::Core::Internal::LibraryScanPendingFiles, Settings::Core::Internal::DefaultLibraryScanPendingFiles,
        {.category = {tr("Library"), tr("Scanning")},
         .label    = tr("Pending files limit"),
         .description
         = tr("Maximum number of files being read or waiting to be processed during initial scans and full rescans.\n"
              "The effective limit is at least the number of parallel readers."),
         .editor    = AdvancedSettingSpinBox{.minimum          = 1,
                                             .maximum          = Settings::Core::Internal::MaxLibraryScanPendingFiles,
                                             .singleStep       = 1,
                                             .suffix           = {},
                                             .specialValueText = {}},
         .normalise = {},
         .validate  = {}});
    advancedSettingsRegistry->add(
        Settings::Core::Internal::ExtraTagCompressionMinSize,
        Settings::Core::Internal::DefaultExtraTagCompressionMinSize,
        {.category    = {tr("Library"), tr("Metadata Compression")},
         .label       = tr("Minimum extra tag size"),
         .description = tr("Compress extra tags whose combined UTF-16 value size reaches this threshold.\n"
                           "Set to 0 to disable compression. Changes take effect after restarting fooyin."),
         .editor      = AdvancedSettingSpinBox{.minimum          = 0,
                                               .maximum          = 64 * 1024 * 1024,
                                               .singleStep       = 1,
                                               .suffix           = tr(" bytes"),
                                               .specialValueText = tr("Disabled")},
         .normalise   = {},
         .validate    = {}});

    advancedSettingsRegistry->add(
        Settings::Core::Internal::ExtraTagCompressionLevel, Settings::Core::Internal::DefaultExtraTagCompressionLevel,
        {.category    = {tr("Library"), tr("Metadata Compression")},
         .label       = tr("Compression level"),
         .description = tr("Higher levels may reduce memory use at the cost of slower metadata loading and updates.\n"
                           "Changes take effect after restarting fooyin."),
         .editor
         = AdvancedSettingSpinBox{.minimum = 1, .maximum = 9, .singleStep = 1, .suffix = {}, .specialValueText = {}},
         .normalise = [](const QVariant& value) { return std::clamp(value.toInt(), 1, 9); },
         .validate  = {}});

    const auto normaliseExtraTagNames = [](const QVariant& value) {
        QStringList fields;
        for(const auto& field : value.toStringList()) {
            const QString normalised = field.trimmed().toUpper();
            if(!normalised.isEmpty() && !fields.contains(normalised)) {
                fields.push_back(normalised);
            }
        }
        return QVariant::fromValue(fields);
    };

    advancedSettingsRegistry->add(
        Settings::Core::Internal::ExtraTagCompressionAlways, QStringList{},
        {.category    = {tr("Library"), tr("Metadata Compression")},
         .label       = tr("Extra tags to compress below the threshold"),
         .description = tr("Semicolon-separated extra tag names that bypass the size threshold when compression "
                           "is enabled.\nValues are compressed only when this saves space.\n"
                           "Changes take effect after restarting fooyin."),
         .editor      = AdvancedSettingStringListLineEdit{.separator = u';'},
         .normalise   = normaliseExtraTagNames,
         .validate    = {}});
    advancedSettingsRegistry->add(
        Settings::Core::Internal::ExtraTagCompressionNever, QStringList{},
        {.category    = {tr("Library"), tr("Metadata Compression")},
         .label       = tr("Extra tags to keep uncompressed"),
         .description = tr("Semicolon-separated extra tag names to keep uncompressed.\nThis takes precedence over "
                           "the size threshold and other field overrides.\n"
                           "Changes take effect after restarting fooyin."),
         .editor      = AdvancedSettingStringListLineEdit{.separator = u';'},
         .normalise   = normaliseExtraTagNames,
         .validate    = {}});

    const auto normaliseCueFields = [](const QVariant& value) {
        return QVariant::fromValue(CueMetadataScope::normaliseFields(value.toStringList()));
    };

    const auto validateCueFields = [](const QVariant& value) -> QString {
        for(const auto& field : value.toStringList()) {
            if(CueMetadataScope::isProtectedField(field)) {
                return tr("The CUE scope of ‘%1’ cannot be changed.").arg(field);
            }
            if(!std::ranges::all_of(field, [](QChar ch) { return ch.isLetterOrNumber() || ch == u'_'; })) {
                return tr("Field names may contain only letters, numbers and underscores.");
            }
        }
        return {};
    };

    advancedSettingsRegistry->add(
        CueGlobalFieldsKey, CueMetadataScope::defaultGlobalFields(),
        {.category    = {tr("Tagging"), tr("CUE Sheets")},
         .label       = tr("Fields always saved globally"),
         .description = tr("Semicolon-separated metadata field names\n"
                           "Edits update the global CUE field and remove its track overrides.\n"
                           "This list takes precedence over fields that preserve their existing scope."),
         .editor      = AdvancedSettingStringListLineEdit{.separator = u';'},
         .normalise   = normaliseCueFields,
         .validate    = validateCueFields});
    advancedSettingsRegistry->add(
        CueInheritedFieldsKey, CueMetadataScope::defaultInheritedFields(),
        {.category = {tr("Tagging"), tr("CUE Sheets")},
         .label    = tr("Fields that preserve their existing scope"),
         .description
         = tr("Semicolon-separated metadata field names.\nInherited global fields are edited globally, "
              "while existing track overrides remain track-specific.\nMissing fields are added to the edited track. "
              "Fields absent from both scope lists are saved per track."),
         .editor    = AdvancedSettingStringListLineEdit{.separator = u';'},
         .normalise = normaliseCueFields,
         .validate  = validateCueFields});

    advancedSettingsRegistry->add<Settings::Core::PreserveTimestamps>(
        {.category    = {tr("Tagging")},
         .label       = tr("Preserve timestamps"),
         .description = tr("Preserve file access and modification timestamps when updating tags"),
         .editor      = AdvancedSettingCheckBox{},
         .normalise   = {},
         .validate    = {}});
    advancedSettingsRegistry->add(
        Utils::PreferredFallbackEncodingSetting, QString{},
        {.category    = {tr("General"), tr("Text Encoding")},
         .label       = tr("Preferred fallback encoding"),
         .description = tr("Encoding preferred when the best automatic match is low-confidence or Latin-compatible text"),
         .editor = AdvancedSettingRadioButtons{.options = {{.value = QString{}, .label = tr("Auto")},
                                                           {.value = u"windows-1251"_s, .label = u"Windows-1251"_s},
                                                           {.value = u"GB18030"_s, .label = u"GB18030"_s}}},
         .normalise = {},
         .validate  = {}});
    advancedSettingsRegistry->add(
        Settings::Core::Internal::SplitId3v23SemicolonSeparatedTags, true,
        {.category    = {tr("Tagging"), u"ID3"_s},
         .label       = tr("Split ID3v2.3 semicolon-separated tags"),
         .description = tr("Split ID3v2.3 values with non-standard ‘;’ separators when reading tags."),
         .editor      = AdvancedSettingCheckBox{},
         .normalise   = {},
         .validate    = {}});
    advancedSettingsRegistry->add(
        Settings::Core::Internal::Id3v2WriteVersion, static_cast<int>(Id3v2WriteVersion::V4),
        {.category    = {tr("Tagging"), u"MP3"_s},
         .label       = tr("ID3v2 revision"),
         .description = tr("ID3v2 revision used when writing MP3 tags"),
         .editor      = AdvancedSettingRadioButtons{.options = {{.value = static_cast<int>(Id3v2WriteVersion::V3),
                                                                 .label = tr("Write ID3v2.3 tags")},
                                                                {.value = static_cast<int>(Id3v2WriteVersion::V4),
                                                                 .label = tr("Write ID3v2.4 tags")}}},
         .normalise   = {},
         .validate    = {}});
    advancedSettingsRegistry->add(
        Settings::Core::Internal::Mp3TagWritingScheme, static_cast<int>(Mp3TagWritingScheme::Id3v2AndId3v1),
        {.category    = {tr("Tagging"), u"MP3"_s},
         .label       = tr("Tag writing scheme for untagged files"),
         .description = tr("Tag types created when writing an MP3 file that has no existing tags"),
         .editor
         = AdvancedSettingRadioButtons{.options
                                       = {{.value = static_cast<int>(Mp3TagWritingScheme::Id3v2AndId3v1),
                                           .label = tr("ID3v2 + ID3v1")},
                                          {.value = static_cast<int>(Mp3TagWritingScheme::Id3v2), .label = tr("ID3v2")},
                                          {.value = static_cast<int>(Mp3TagWritingScheme::ApeAndId3v1),
                                           .label = tr("APE + ID3v1")},
                                          {.value = static_cast<int>(Mp3TagWritingScheme::Ape), .label = tr("APE")}}},
         .normalise = {},
         .validate  = {}});
    advancedSettingsRegistry->add(
        {.id           = QString::fromLatin1(Settings::Core::Internal::ReaderProbeAllExtensions),
         .category     = {tr("Playback"), tr("Decoding")},
         .label        = tr("Probe all readers for extensions"),
         .description  = tr("Semicolon-separated extensions where all readers are tried and the reader with the most "
                            "subsongs or chapters is used."),
         .defaultValue = Settings::Core::Internal::defaultReaderProbeAllExtensions(),
         .editor       = AdvancedSettingStringListLineEdit{.separator = u';'},
         .read =
             [this] {
                 return m_settings->fileContains(Settings::Core::Internal::ReaderProbeAllExtensions)
                          ? m_settings->fileValue(Settings::Core::Internal::ReaderProbeAllExtensions)
                          : m_settings->fileValue(Settings::Core::Internal::FFmpegPriorityExtensions,
                                                  Settings::Core::Internal::defaultReaderProbeAllExtensions());
             },
         .write =
             [this](const QVariant& value) {
                 return m_settings->fileSet(Settings::Core::Internal::ReaderProbeAllExtensions, value.toStringList());
             },
         .normalise = [](const QVariant& value) { return normaliseExtensionList(value.toStringList()); },
         .validate  = {}});
    advancedSettingsRegistry->add<Settings::Core::Internal::OpusHeaderWriteMode>(
        {.category    = {tr("Playback"), tr("ReplayGain")},
         .label       = tr("Opus header gain"),
         .description = tr("ReplayGain value written to the Opus header when updating metadata"),
         .editor      = AdvancedSettingRadioButtons{.options = {{.value = static_cast<int>(OpusRGWriteMode::Track),
                                                                 .label = tr("Use Track Gain")},
                                                                {.value = static_cast<int>(OpusRGWriteMode::Album),
                                                                 .label = tr("Use Album Gain")},
                                                                {.value = static_cast<int>(OpusRGWriteMode::LeaveNull),
                                                                 .label = tr("Leave null")}}},
         .normalise   = {},
         .validate    = {}});
}

void Widgets::registerDspSettings()
{
    m_dspSettingsRegistry->registerProvider(std::make_unique<SkipSilenceSettingsProvider>());
    m_dspSettingsRegistry->registerProvider(std::make_unique<ResamplerSettingsProvider>());
}

void Widgets::registerDspWidgets()
{
    auto* widgetProvider = m_gui->widgetProvider();

    const auto providers = m_dspSettingsRegistry->providers();
    for(auto* settingsProvider : providers) {
        if(!settingsProvider || !settingsProvider->showAsLayoutWidget()) {
            continue;
        }

        const QString dspId = settingsProvider->id();
        const QString key   = DspSettingsRegistry::layoutWidgetKey(dspId);
        if(widgetProvider->widgetExists(key)) {
            continue;
        }

        widgetProvider->registerWidget(
            key, [this, dspId] { return m_dspSettingsController->createLayoutWidget(dspId); },
            settingsProvider->displayName(), {.supportsToolbar = settingsProvider->showAsToolbarWidget()});
        widgetProvider->setSubMenus(key, {tr("DSP")});
    }
}

void Widgets::registerPropertiesTabs()
{
    m_gui->propertiesDialog()->addTab(tr("Details"), [this](const TrackList& tracks) {
        return new InfoPropertiesTab(tracks, m_core->libraryManager(), m_gui->actionManager(), m_settings,
                                     m_selectionInfoFieldRegistry, m_window);
    });
    m_gui->propertiesDialog()->addTab(tr("ReplayGain"), [this](const TrackList& tracks) {
        return new ReplayGainWidget(m_core->library(), m_core->audioLoader().get(), m_gui->trackSelection(), tracks,
                                    m_settings, m_window);
    });
    m_gui->propertiesDialog()->addTab(tr("Artwork"), [this](const TrackList& tracks) {
        const bool canWrite = std::ranges::all_of(tracks, [this](const Track& track) {
            return !track.hasCue() && !track.isInArchive() && m_core->audioLoader()->canWriteMetadata(track);
        });
        return new ArtworkProperties(m_core->audioLoader().get(), m_core->library(), m_coverRepository, m_settings,
                                     tracks, !canWrite, m_window);
    });
    m_gui->propertiesDialog()->addTab(tr("Playback"), [this](const TrackList& tracks) {
        return new PlaybackPropertiesTab(m_core->library(), tracks, m_window);
    });
}

void Widgets::registerFontEntries() const
{
    auto* themeReg = m_gui->themeRegistry();

    themeReg->registerFontEntry(tr("Default"), {});
    themeReg->registerFontEntry(tr("Lists"), u"QAbstractItemView"_s);
    themeReg->registerFontEntry(tr("Column headers"), u"QHeaderView"_s, u"QAbstractItemView"_s);
    themeReg->registerFontEntry(tr("Library Tree"), u"Fooyin::LibraryTreeView"_s);
    themeReg->registerFontEntry(tr("Playlist"), u"Fooyin::PlaylistView"_s);
    themeReg->registerFontEntry(tr("Playlist column headers"), u"Fooyin::PlaylistHeaderView"_s, u"QHeaderView"_s);
    themeReg->registerFontEntry(tr("Script Display"), u"Fooyin::ScriptDisplay"_s);
    themeReg->registerFontEntry(tr("Script Editor"), u"Fooyin::ScriptEditorTextEdit"_s);
    themeReg->registerFontEntry(tr("Status bar"), u"Fooyin::StatusLabel"_s);
    themeReg->registerFontEntry(tr("Tabs"), u"Fooyin::EditableTabBar"_s);
    themeReg->registerFontEntry(tr("Filters"), u"Fooyin::Filters::FilterView"_s);
}

DspSettingsRegistry* Widgets::dspSettingsRegistry() const
{
    return m_dspSettingsRegistry.get();
}

DspSettingsController* Widgets::dspSettingsController() const
{
    return m_dspSettingsController.get();
}

PluginSettingsRegistry* Widgets::pluginSettingsRegistry() const
{
    return m_pluginSettingsRegistry.get();
}

OutputProfileManager* Widgets::outputProfileManager() const
{
    return m_outputProfileManager;
}

void Widgets::showLibraryTree()
{
    auto* libraryTree = createLibraryTree(nullptr, true);
    libraryTree->showStandaloneWindow(tr("Library Tree"), u"LibraryTree/WindowState"_s);
}

void Widgets::showArtworkDialog(const TrackList& tracks, Track::Cover type, bool quick)
{
    m_gui->searchForArtwork(tracks, type, quick);
}

void Widgets::removeArtwork(const TrackList& tracks, Track::Cover type)
{
    m_gui->removeArtwork(tracks, {type});
}

void Widgets::embedArtwork(const Track& track, Track::Cover type, const CoverImage& image)
{
    TrackCoverData coverData;
    coverData.tracks = {track};
    coverData.coverData.emplace(type, image);

    m_core->library()->writeTrackCovers(coverData).finished.then(this, [this, track](const WriteResult& result) {
        m_coverRepository->removeFromCache(track, *m_settings);
        StatusEvent::post(result.succeeded > 0 ? tr("Embedded artwork in file") : tr("Failed to embed artwork"));
    });
}

void Widgets::refreshCoverWidgets()
{
    const auto coverWidgets = m_gui->editableLayout()->findWidgetsByType<CoverWidget>();
    for(auto* coverWidget : coverWidgets) {
        coverWidget->reloadCover();
    }
}

FyWidget* Widgets::createDirBrowser()
{
    auto* browser
        = new DirBrowser(m_core->audioLoader()->supportedFileExtensions(), m_gui->actionManager(), m_playlistInteractor,
                         m_gui->trackSelection(), m_coverRepository, m_settings, m_window);

    browser->playstateChanged(m_core->playerController()->playState());
    browser->activePlaylistChanged(m_core->playlistHandler()->activePlaylist());
    browser->playlistTrackChanged(m_core->playerController()->currentPlaylistTrack());

    QObject::connect(m_core->playerController(), &PlayerController::playStateChanged, browser,
                     &DirBrowser::playstateChanged);
    QObject::connect(m_core->playerController(), &PlayerController::playlistTrackChanged, browser,
                     &DirBrowser::playlistTrackChanged);
    QObject::connect(m_core->playlistHandler(), &PlaylistHandler::activePlaylistChanged, browser,
                     &DirBrowser::activePlaylistChanged);

    return browser;
}

LibraryTreeWidget* Widgets::createLibraryTree(QWidget* parent, bool controlsVisibleByDefault)
{
    auto* libraryTree
        = new LibraryTreeWidget(m_gui->actionManager(), m_playlistController, m_gui->trackSelection(),
                                m_libraryTreeController, m_core, m_coverRepository, m_styleProvider, parent);
    libraryTree->enableIntegratedControls(m_gui->searchController(), controlsVisibleByDefault);
    return libraryTree;
}

} // namespace Fooyin
