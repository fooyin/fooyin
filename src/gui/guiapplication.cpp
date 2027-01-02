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

#include "guiapplication.h"

#include "artwork/artworkdialog.h"
#include "artwork/artworkfinder.h"
#include "artwork/artworksaveutils.h"
#include "artwork/artworkviewerdialog.h"
#include "autoplaylist/autoplaylistdialog.h"
#include "contextmenuids.h"
#include "conversion/conversioncontroller.h"
#include "conversion/convertersettingsstore.h"
#include "copy/copyactionhandler.h"
#include "dialog/libraryexclusionsdialog.h"
#include "dialog/saveplaylistsdialog.h"
#include "dialog/searchdialog.h"
#include "filters/filterscripting.h"
#include "internalguisettings.h"
#include "logging/logwidget.h"
#include "mainwindow.h"
#include "menubar/editmenu.h"
#include "menubar/filemenu.h"
#include "menubar/helpmenu.h"
#include "menubar/layoutmenu.h"
#include "menubar/librarymenu.h"
#include "menubar/mainmenubar.h"
#include "menubar/playbackmenu.h"
#include "menubar/viewmenu.h"
#include "metadatalookup/metadatalookupdialog.h"
#include "playlist/manager/playlistmanagerwidget.h"
#include "playlist/playlistcontroller.h"
#include "playlist/playlistuicontroller.h"
#include "playlist/playlistwidget.h"
#include "queueviewer/queueviewer.h"
#include "quicksetup/quicksetupdialog.h"
#include "recordings/recordingactionhandler.h"
#include "scripting/customscriptregistry.h"
#include "scripting/scriptcommandhandler.h"
#include "search/searchactionhandler.h"
#include "search/searchcontroller.h"
#include "search/searchwidget.h"
#include "style/fooyinstyle.h"
#include "style/nativestyle.h"
#include "systemtrayicon.h"
#include "theme/artworkpalettecontroller.h"
#include "trackstatisticsdialog.h"
#include "verification/verificationcontroller.h"
#include "widgetmigration.h"
#include "widgets.h"
#include "widgets/globalbackgroundcontroller.h"
#include <gui/playlist/playlistinteractor.h>

#include <core/accountstorage.h>
#include <core/application.h>
#include <core/corepaths.h>
#include <core/coresettings.h>
#include <core/database/database.h>
#include <core/engine/audioencoderregistry.h>
#include <core/engine/enginehandler.h>
#include <core/engine/enginehelpers.h>
#include <core/engine/verification/accuraterip.h>
#include <core/internalcoresettings.h>
#include <core/library/librarymanager.h>
#include <core/library/musiclibrary.h>
#include <core/network/networkutils.h>
#include <core/playlist/playlisthandler.h>
#include <core/playlist/playlistloader.h>
#include <core/plugins/plugininfo.h>
#include <core/plugins/pluginmanager.h>
#include <core/scripting/scriptcontextservice.h>
#include <core/scripting/scriptregistry.h>
#include <core/scripting/scripttypes.h>
#include <core/scripting/trackqueryfilter.h>
#include <gui/coverprovider.h>
#include <gui/coverrepository.h>
#include <gui/guiconstants.h>
#include <gui/guisettings.h>
#include <gui/guistyleprovider.h>
#include <gui/guiutils.h>
#include <gui/iconloader.h>
#include <gui/layout/editablelayout.h>
#include <gui/playlist/currentplaylistcontroller.h>
#include <gui/plugins/conversionactionplugin.h>
#include <gui/plugins/dspguiplugin.h>
#include <gui/plugins/guiplugin.h>
#include <gui/plugins/guiplugincontext.h>
#include <gui/plugins/pluginconfigguiplugin.h>
#include <gui/propertiesdialog.h>
#include <gui/scripting/scripteditor.h>
#include <gui/statusevent.h>
#include <gui/theme/fytheme.h>
#include <gui/theme/themeregistry.h>
#include <gui/trackselectioncontroller.h>
#include <gui/widgetprovider.h>
#include <gui/widgets/elapsedprogressdialog.h>
#include <gui/widgets/expandedtreeview.h>
#include <gui/widgets/textinputdialog.h>
#include <gui/windowcontroller.h>
#include <utils/actions/actioncontainer.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/actions/widgetcontext.h>
#include <utils/async.h>
#include <utils/audioutils.h>
#include <utils/fileutils.h>
#include <utils/settings/advancedsettingsregistry.h>
#include <utils/settings/settingsdialogcontroller.h>
#include <utils/settings/settingsmanager.h>
#include <utils/utils.h>

#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageReader>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QLoggingCategory>
#include <QMessageBox>
#include <QMimeDatabase>
#include <QMouseEvent>
#include <QPixmapCache>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleHints>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <optional>

Q_LOGGING_CATEGORY(GUI_APP, "fy.gui")

using namespace std::chrono_literals;
using namespace Qt::StringLiterals;

constexpr auto ThemeUpdateDelayMs   = 50;
constexpr auto ConverterOutputState = "Converter/Output"_L1;

namespace Fooyin {
namespace {
QString commonMetadataValue(const TrackList& tracks, const QString& field)
{
    if(tracks.empty()) {
        return {};
    }

    const QString value = tracks.front().metaValue(field);
    return !value.isEmpty()
                && std::ranges::all_of(tracks,
                                       [&field, &value](const Track& track) { return track.metaValue(field) == value; })
             ? value
             : QString{};
}

std::optional<LookupMode> musicBrainzLookupMode(const TrackList& tracks)
{
    if(!commonMetadataValue(tracks, u"MUSICBRAINZ_ALBUMID"_s).isEmpty()) {
        return LookupMode::ReleaseId;
    }
    if(!commonMetadataValue(tracks, u"MUSICBRAINZ_RELEASEGROUPID"_s).isEmpty()) {
        return LookupMode::ReleaseGroupId;
    }
    return {};
}

QString pluginIdentifierForRoot(const PluginManager& pluginManager, const QObject* root)
{
    if(!root) {
        return {};
    }

    for(const auto& [pluginId, pluginInfo] : pluginManager.allPluginInfo()) {
        if(pluginInfo && pluginInfo->root() == root) {
            return pluginId;
        }
    }

    return {};
}

std::pair<QString, QString> resolveIconThemes(SettingsManager* settings)
{
    if(!settings) {
        return {};
    }

    QString primaryTheme;
    QString fallbackTheme;

    const auto iconTheme = static_cast<IconThemeOption>(settings->value<Settings::Gui::IconTheme>());
    switch(iconTheme) {
        case IconThemeOption::AutoDetect:
            primaryTheme = Utils::isDarkMode() ? QString::fromLatin1(Constants::DarkIconTheme)
                                               : QString::fromLatin1(Constants::LightIconTheme);
            break;
        case IconThemeOption::Light:
            primaryTheme = QString::fromLatin1(Constants::LightIconTheme);
            break;
        case IconThemeOption::Dark:
            primaryTheme = QString::fromLatin1(Constants::DarkIconTheme);
            break;
        case IconThemeOption::System:
            fallbackTheme = Utils::isDarkMode() ? QString::fromLatin1(Constants::DarkIconTheme)
                                                : QString::fromLatin1(Constants::LightIconTheme);
            break;
    }

    return {primaryTheme, fallbackTheme};
}

void applyInitialIconThemes(SettingsManager* settings)
{
    const auto [primaryTheme, fallbackTheme] = resolveIconThemes(settings);
    Gui::setThemeIconOverrides(primaryTheme, fallbackTheme,
                               settings
                                   && static_cast<IconThemeOption>(settings->value<Settings::Gui::IconTheme>())
                                          == IconThemeOption::AutoDetect);
}

Application* prepareCoreForGuiApplication(Application* core)
{
    // Some widgets and actions resolve icons during construction, so icon
    // theme overrides must be set up before initialising GuiApplication members.
    applyInitialIconThemes(core ? core->settingsManager() : nullptr);
    return core;
}

Id conversionPresetActionId(const QString& presetId)
{
    return Id{u"Tracks.Convert.Preset.%1"_s.arg(presetId)};
}
} // namespace
} // namespace Fooyin

namespace Fooyin {
GuiApplication::GuiApplication(Application* core)
    : m_core{prepareCoreForGuiApplication(core)}
    , m_settings{m_core->settingsManager()}
    , m_actionManager{new ActionManager(m_settings, this)}
    , m_library{m_core->library()}
    , m_playerController{m_core->playerController()}
    , m_playlistHandler{m_core->playlistHandler()}
    , m_widgetProvider{std::make_unique<WidgetProvider>()}
    , m_guiSettings{m_settings}
    , m_layoutProvider{std::make_unique<LayoutProvider>()}
    , m_editableLayout{std::make_unique<EditableLayout>(m_actionManager, m_widgetProvider.get(), m_layoutProvider.get(),
                                                        m_settings)}
    , m_menubar{std::make_unique<MainMenuBar>(m_actionManager, m_settings)}
    , m_mainWindow{std::make_unique<MainWindow>(m_actionManager, m_menubar.get(), m_library, m_widgetProvider.get(),
                                                m_settings)}
    , m_mainContext{new WidgetContext(m_mainWindow.get(), Context{"Fooyin.MainWindow"}, this)}
    , m_playlistController{std::make_unique<PlaylistController>(m_core)}
    , m_playlistInteractor{m_core->playlistHandler(), m_playlistController.get(), m_library, m_settings}
    , m_selectionController{std::make_unique<TrackSelectionController>(m_actionManager, m_core->audioLoader().get(),
                                                                       m_settings, m_playlistController.get())}
    , m_searchController{new SearchController(m_editableLayout.get(), this)}
    , m_searchActions{std::make_unique<SearchActionHandler>(m_actionManager, m_selectionController.get(), m_settings)}
    , m_copyActions{std::make_unique<CopyActionHandler>(m_actionManager, m_selectionController.get(), m_settings)}
    , m_customScriptRegistry{std::make_unique<CustomScriptRegistry>(m_settings)}
    , m_fileMenu{new FileMenu(m_actionManager, this)}
    , m_editMenu{new EditMenu(m_actionManager, m_core->sortingRegistry(), m_settings, this)}
    , m_viewMenu{new ViewMenu(m_actionManager, m_settings, this)}
    , m_layoutMenu{new LayoutMenu(m_actionManager, m_layoutProvider.get(), m_settings, this)}
    , m_playbackMenu{new PlaybackMenu(m_actionManager, m_playerController, m_settings, this)}
    , m_libraryMenu{new LibraryMenu(m_core, m_actionManager, this)}
    , m_helpMenu{new HelpMenu(m_actionManager, this)}
    , m_recordingActions{std::make_unique<RecordingActionHandler>(m_core, this, &m_playlistInteractor,
                                                                  m_mainWindow.get())}
    , m_propertiesDialog{new PropertiesDialog(m_actionManager, m_settings, this)}
    , m_scriptCommandHandler{std::make_unique<ScriptCommandHandler>(m_actionManager, m_playerController,
                                                                    m_propertiesDialog, m_selectionController.get(),
                                                                    m_playlistController.get())}
    , m_windowController{new WindowController(m_mainWindow.get())}
    , m_themeRegistry{new ThemeRegistry(m_settings, this)}
    , m_styleProvider{new GuiStyleProvider(m_settings, this)}
    , m_advancedSettingsRegistry{std::make_unique<AdvancedSettingsRegistry>(m_settings)}
    , m_coverRepository{new CoverRepository(m_core->audioLoader(), m_core->remoteIoService(),
                                            m_core->libraryManager()->sourceRegistry(), m_settings, this)}
    , m_artworkPaletteController{new ArtworkPaletteController(m_coverRepository, m_playerController, m_settings, this)}
    , m_guiPluginContext{m_actionManager,
                         m_layoutProvider.get(),
                         m_selectionController.get(),
                         m_searchController,
                         m_playlistController.get(),
                         m_propertiesDialog,
                         m_scriptCommandHandler.get(),
                         m_widgetProvider.get(),
                         m_editableLayout.get(),
                         m_windowController,
                         m_themeRegistry,
                         m_styleProvider,
                         m_advancedSettingsRegistry.get(),
                         m_coverRepository,
                         &m_playlistInteractor,
                         m_playlistController.get()}
    , m_logWidget{std::make_unique<LogWidget>(m_settings, m_mainWindow.get())}
    , m_widgets{new Widgets(m_core, this, m_guiPluginContext, m_mainWindow.get(), &m_playlistInteractor, this)}
    , m_conversionController{new ConversionController(
          m_core->audioLoader(), m_core->audioEncoderRegistry(), m_core->dspRegistry(), m_core->dspChainStore(),
          m_widgets->dspSettingsRegistry(), m_settings, m_mainWindow.get(), this)}
    , m_verificationController{new VerificationController(m_core->audioLoader(), m_core->networkManager(),
                                                          m_mainWindow.get(), this)}
    , m_defaultConversionAction{nullptr}
    , m_defaultConversionCommand{nullptr}
    , m_lastUsedConversionAction{nullptr}
    , m_lastUsedConversionCommand{nullptr}
    , m_lookupArtistAlbumAction{nullptr}
    , m_lookupDiscTocAction{nullptr}
    , m_lookupIdAction{nullptr}
    , m_titleSubscription{nullptr}
    , m_coverProvider{m_coverRepository}
    , m_selectedStyle{nullptr}
    , m_themeUpdatePending{false}
    , m_refreshSystemBaseline{false}
    , m_applyingTheme{false}
    , m_resolvedAppStyleRevision{0}
{
    new GlobalBackgroundController(m_mainWindow.get(), &m_coverProvider, m_playerController,
                                   m_selectionController.get(), m_settings);

    updateApplicationIcon();

    const FyStateSettings stateSettings;
    m_logWidget->restoreState(stateSettings);

    m_coverRepository->setPendingTrackCoverProvider(m_core->pendingTrackCoverProvider());

    QObject::connect(m_artworkPaletteController, &ArtworkPaletteController::paletteChanged, this,
                     &GuiApplication::updateArtworkPalette);

    m_guiPluginContext.conversionService = m_conversionController;
    QObject::connect(m_conversionController, &ConversionController::convertedFilesReady, this,
                     &GuiApplication::showConvertedFiles);

    m_editableLayout->setToolbarManager(m_mainWindow->toolbarManager());

    QObject::connect(m_settings->settingsDialog(), &SettingsDialogController::opening, this, [this] {
        const bool isLayoutEditing = m_settings->value<Settings::Gui::LayoutEditing>();
        // Layout editing mode overrides the global action context, so disable it until the dialog closes
        m_settings->set<Settings::Gui::LayoutEditing>(false);
        QObject::connect(
            m_settings->settingsDialog(), &SettingsDialogController::closing, this,
            [this, isLayoutEditing] { m_settings->set<Settings::Gui::LayoutEditing>(isLayoutEditing); },
            Qt::SingleShotConnection);
    });
}

GuiApplication::~GuiApplication() = default;

void GuiApplication::startup()
{
    initialise();
}

void GuiApplication::shutdown()
{
    qApp->removeEventFilter(this);

    FyStateSettings stateSettings;
    m_logWidget->saveState(stateSettings);

    m_actionManager->saveSettings();
    m_searchActions.reset();
    m_copyActions.reset();
    m_recordingActions.reset();

    const auto selection = m_core->library()->activeLibrarySelection();
    if(m_settings->fileValue(Settings::Gui::Internal::RememberLastLibrary, false).toBool() && selection.size() == 1) {
        m_settings->fileSet(Settings::Gui::Internal::LastLibrary, *selection.begin());
    }
    else {
        m_settings->fileRemove(Settings::Gui::Internal::LastLibrary);
    }

    m_editableLayout->saveLayout();
    m_editableLayout.reset();
    m_logWidget.reset();
    m_mainWindow.reset();
    m_playlistController.reset();
}

void GuiApplication::promptForRestart(QWidget* parent, const QString& title, SettingsManager* settings)
{
    QMessageBox message{QMessageBox::Question, title, tr("Restart for changes to take effect. Restart now?"),
                        QMessageBox::Yes | QMessageBox::No, parent};
    if(message.exec() == QMessageBox::Yes) {
        if(settings) {
            settings->storeSettings();
        }
        Application::restart();
    }
}

void GuiApplication::raise()
{
    m_mainWindow->raiseWindow();
}

void GuiApplication::openFiles(const QList<QUrl>& files, FileOpenAction action)
{
    QList<QUrl> media;
    for(const auto& url : files) {
        if(!m_mainWindow->openFooyinFile(url)) {
            media.append(url);
        }
    }
    if(media.isEmpty()) {
        return;
    }

    if(m_playlistController->playlistsHaveLoaded()) {
        openFilesNow(media, action);
        return;
    }

    QObject::connect(
        m_playlistController.get(), &PlaylistController::playlistsLoaded, this,
        [this, media, action] { openFilesNow(media, action); }, Qt::SingleShotConnection);
}

void GuiApplication::executeCommand(const QString& commandId) const
{
    const auto resolved = ScriptCommandHandler::resolveCommand(commandId);
    if(!resolved || (resolved->type == ScriptCommandAliasType::Action && !m_actionManager->command(Id{resolved->id}))) {
        qCWarning(GUI_APP) << "Unknown command:" << commandId;
        return;
    }

    if(!m_scriptCommandHandler->execute(commandId, ScriptCommandTarget::FollowActiveContext, m_mainWindow.get())) {
        qCWarning(GUI_APP) << "Command is currently unavailable:" << commandId;
    }
}

void GuiApplication::savePlaylist(const UId& playlistId) const
{
    // Let QMenu finish activating the action before opening a native dialog (QTBUG-106718)
    QMetaObject::invokeMethod(
        m_mainWindow.get(), [this, playlistId] { savePlaylistToFile(m_playlistHandler->playlistById(playlistId)); },
        Qt::QueuedConnection);
}

void GuiApplication::setVolume(const double volume) const
{
    if(!m_settings->value<Settings::Core::VolumeControlEnabled>()) {
        return;
    }
    m_settings->set<Settings::Core::OutputVolume>(std::clamp(volume, 0.0, 1.0));
}

void GuiApplication::increaseVolume() const
{
    changeVolume(m_settings->value<Settings::Gui::VolumeStep>());
}

void GuiApplication::decreaseVolume() const
{
    changeVolume(-m_settings->value<Settings::Gui::VolumeStep>());
}

void GuiApplication::toggleMute() const
{
    mute();
}

void GuiApplication::createNewLayout()
{
    const QString defaultName = m_layoutProvider->uniqueLayoutName(tr("New Layout"));

    bool success{false};
    QString name = QInputDialog::getText(m_mainWindow.get(), tr("New Layout"), tr("Layout Name") + u":"_s,
                                         QLineEdit::Normal, defaultName, &success)
                       .trimmed();

    const QJsonObject layout{
        {u"Name"_s, name},
        {u"Version"_s, 1},
        {u"Widgets"_s, QJsonArray{QJsonObject{{u"Playlist"_s, QJsonObject{}}}}},
    };

    if(success && !name.isEmpty()) {
        name = m_layoutProvider->uniqueLayoutName(name);
        m_layoutProvider->createLayout(name, FyLayout{name, layout});
        m_editableLayout->changeLayout(m_layoutProvider->layoutByName(name));
    }
}

void GuiApplication::createNewAutoPlaylist(std::function<void(Playlist*)> onFinished)
{
    if(!onFinished) {
        onFinished = [this](Playlist* playlist) {
            if(playlist) {
                m_playlistController->changeCurrentPlaylist(playlist);
            }
        };
    }

    auto* dialog      = showAutoPlaylistDialog();
    auto completion   = std::make_shared<std::function<void(Playlist*)>>(std::move(onFinished));
    const auto finish = [completion](Playlist* playlist) {
        if(auto callback = std::exchange(*completion, {})) {
            callback(playlist);
        }
    };
    QObject::connect(dialog, &AutoPlaylistDialog::playlistCreated, dialog, finish);
    QObject::connect(dialog, &QDialog::finished, dialog, [finish] { finish(nullptr); });
}

void GuiApplication::editAutoPlaylist(const UId& playlistId)
{
    if(auto* playlist = m_playlistHandler->playlistById(playlistId); playlist && playlist->isAutoPlaylist()) {
        showAutoPlaylistDialog(playlist);
    }
}

void GuiApplication::searchForArtwork(const TrackList& tracks, Track::Cover type, bool quick)
{
    if(!quick) {
        auto* search = new ArtworkDialog(m_core->networkManager(), m_core->library(), m_settings, m_coverRepository,
                                         tracks, type, m_mainWindow.get());
        search->setAttribute(Qt::WA_DeleteOnClose);
        search->show();
        return;
    }

    StatusEvent::post(tr("Searching for artwork…"), 0);

    auto* artworkFinder = new ArtworkFinder(m_core->networkManager(), m_settings, this);

    const Track& track = tracks.front();
    ScriptParser parser;

    const QString artist = parser.evaluate(m_settings->value<Settings::Gui::Internal::ArtworkArtistField>(), track);
    const QString album  = parser.evaluate(m_settings->value<Settings::Gui::Internal::ArtworkAlbumField>(), track);
    const QString title{u"%title%"_s};

    const auto finishSearch = [artworkFinder] {
        artworkFinder->disconnect();
        artworkFinder->deleteLater();
        StatusEvent::post(tr("Artwork search finished"));
    };

    QObject::connect(
        artworkFinder, &ArtworkFinder::coverLoaded, this,
        [this, finishSearch, tracks](const QUrl& /*url*/, const ArtworkResult& result) {
            finishSearch();

            const auto saveMethods
                = m_settings->value<Settings::Gui::Internal::ArtworkSaveMethods>().value<ArtworkSaveMethods>();
            const auto& frontMethod = saveMethods[Track::Cover::Front];
            const auto saveResult   = prepareArtworkForSave(result, frontMethod.format, frontMethod.quality);

            if(frontMethod.method == ArtworkSaveMethod::Embedded) {
                TrackCoverData coverData;
                coverData.tracks = tracks;
                coverData.coverData.emplace(Track::Cover::Front,
                                            CoverImage{.mimeType = saveResult.mimeType, .data = saveResult.image});
                m_library->writeTrackCovers(coverData).finished.then(
                    this, [this, tracks](const WriteResult& /*result*/) {
                        for(const Track& updatedTrack : tracks) {
                            m_coverRepository->removeFromCache(updatedTrack, *m_settings);
                        }
                    });
            }
            else {
                ScriptParser trackParser;
                const QString path = trackParser.evaluate(
                    u"%1/%2.%3"_s.arg(frontMethod.dir, frontMethod.filename, saveResult.suffix), tracks.front());
                const QString cleanPath = QDir::cleanPath(path);

                QSaveFile file{cleanPath};
                if(file.open(QIODevice::WriteOnly) && file.write(saveResult.image) == saveResult.image.size()
                   && file.commit()) {
                    for(const Track& updatedTrack : tracks) {
                        m_coverRepository->removeFromCache(updatedTrack, *m_settings);
                    }
                    m_widgets->refreshCoverWidgets();
                }
            }
        });

    QObject::connect(artworkFinder, &ArtworkFinder::searchFinished, this, [finishSearch] { finishSearch(); });

    artworkFinder->findArtwork(Track::Cover::Front, artist, album, title);
}

void GuiApplication::attachArtwork(const TrackList& tracks, Track::Cover type, const QString& filepath)
{
    if(tracks.empty() || filepath.isEmpty()) {
        return;
    }

    QFile file{filepath};
    if(!file.open(QIODevice::ReadOnly)) {
        StatusEvent::post(tr("Failed to open artwork file"));
        return;
    }

    const QByteArray image = file.readAll();
    if(image.isEmpty()) {
        StatusEvent::post(tr("Artwork file is empty"));
        return;
    }

    const QString mimeType = QMimeDatabase().mimeTypeForData(image).name();

    TrackCoverData coverData;
    coverData.tracks = tracks;
    coverData.coverData.emplace(type, CoverImage{.mimeType = mimeType, .data = image});

    m_library->writeTrackCovers(coverData).finished.then(this, [this, tracks](const WriteResult& /*result*/) {
        for(const Track& track : tracks) {
            m_coverRepository->removeFromCache(track, *m_settings);
        }
    });
}

void GuiApplication::removeArtwork(const TrackList& tracks, const std::set<Track::Cover>& types)
{
    TrackCoverData coverData;
    coverData.tracks = tracks;

    for(const auto& coverType : types) {
        coverData.coverData.emplace(coverType, CoverImage{});
    }

    m_library->writeTrackCovers(coverData).finished.then(this, [this, tracks](const WriteResult& /*result*/) {
        for(const Track& track : tracks) {
            m_coverRepository->removeFromCache(track, *m_settings);
        }
    });
}

void GuiApplication::removeAllArtwork(const TrackList& tracks)
{
    removeArtwork(tracks, {Track::Cover::Artist, Track::Cover::Back, Track::Cover::Front, Track::Cover::Other});
}

ActionManager* GuiApplication::actionManager() const
{
    return m_actionManager;
}

MainMenuBar* GuiApplication::mainMenuBar() const
{
    return m_menubar.get();
}

LayoutProvider* GuiApplication::layoutProvider() const
{
    return m_layoutProvider.get();
}

PlaylistController* GuiApplication::playlistController() const
{
    return m_playlistController.get();
}

TrackSelectionController* GuiApplication::trackSelection() const
{
    return m_selectionController.get();
}

SearchController* GuiApplication::searchController() const
{
    return m_searchController;
}

PropertiesDialog* GuiApplication::propertiesDialog() const
{
    return m_propertiesDialog;
}

ScriptCommandHandler* GuiApplication::scriptCommandHandler() const
{
    return m_scriptCommandHandler.get();
}

EditableLayout* GuiApplication::editableLayout() const
{
    return m_editableLayout.get();
}

WidgetProvider* GuiApplication::widgetProvider() const
{
    return m_widgetProvider.get();
}

ThemeRegistry* GuiApplication::themeRegistry() const
{
    return m_themeRegistry;
}

GuiStyleProvider* GuiApplication::styleProvider() const
{
    return m_styleProvider;
}

AdvancedSettingsRegistry* GuiApplication::advancedSettingsRegistry() const
{
    return m_advancedSettingsRegistry.get();
}

CoverRepository* GuiApplication::coverRepository() const
{
    return m_coverRepository;
}

bool GuiApplication::eventFilter(QObject* watched, QEvent* event)
{
    if(event->type() == QEvent::MouseButtonPress && static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
        if(auto* view = qobject_cast<ExpandedTreeView*>(watched->parent()); view && watched == view->viewport()) {
            const FySettings settings;
            view->setSelectionRubberBandEnabled(
                settings.value(Settings::Gui::Internal::SelectionRubberBand, true).toBool());
        }
    }

    if(event->type() == QEvent::Polish) {
        if(auto* editor = qobject_cast<QWidget*>(watched); qobject_cast<QComboBox*>(editor)
                                                           || qobject_cast<QLineEdit*>(editor)
                                                           || qobject_cast<QAbstractSpinBox*>(editor)) {
            QWidget* editorParent = editor->parentWidget();
            for(QWidget* ancestor = editorParent; ancestor; ancestor = ancestor->parentWidget()) {
                if(auto* view = qobject_cast<QAbstractItemView*>(ancestor); view && view->viewport() == editorParent) {
                    // Some styles leave item view editors transparent, allowing the cell text painted underneath
                    // to show through while editing
                    QPalette palette{editor->palette()};
                    const auto makeBaseOpaque = [&palette](QPalette::ColorGroup group) {
                        QColor base = palette.color(group, QPalette::Base);
                        base.setAlpha(255);
                        palette.setColor(group, QPalette::Base, base);
                    };
                    makeBaseOpaque(QPalette::Active);
                    makeBaseOpaque(QPalette::Inactive);
                    makeBaseOpaque(QPalette::Disabled);
                    editor->setPalette(palette);
                    editor->setAutoFillBackground(true);
                    break;
                }
            }
        }
    }

    if(watched == qApp) {
        switch(event->type()) {
            case QEvent::ApplicationFontChange:
                handleSystemThemeChanged();
                break;
            case QEvent::ApplicationPaletteChange:
            case QEvent::ThemeChange:
                refreshAutoDetectedIconTheme();
                handleSystemThemeChanged();
                break;
            default:
                break;
        }
    }
    else if(watched == m_mainWindow.get()) {
        switch(event->type()) {
            case QEvent::FontChange:
                handleSystemThemeChanged();
                break;
            case QEvent::PaletteChange:
            case QEvent::StyleChange:
            case QEvent::ThemeChange:
                refreshAutoDetectedIconTheme();
                handleSystemThemeChanged();
                break;
            default:
                break;
        }
    }

    return QObject::eventFilter(watched, event);
}

void GuiApplication::timerEvent(QTimerEvent* event)
{
    if(event->timerId() == m_themeUpdateTimer.timerId()) {
        m_themeUpdateTimer.stop();
        m_themeUpdatePending = false;
        applyTheme();
        return;
    }

    QObject::timerEvent(event);
}

void GuiApplication::initialise()
{
    qApp->installEventFilter(this);

    Filters::registerScriptFunctions();

    setupConnections();
    registerActions();
    setupScanMenu();
    setupArtworkMenu();
    setupPlaybackStatisticsMenu();
    setupConvertMenu();
    setupUtilitiesMenu();
    setStyle();
    updateColourScheme();
    setIconTheme();
    registerLayouts();

    QImageReader::setAllocationLimit(m_settings->value<Settings::Gui::Internal::ImageAllocationLimit>());

    WidgetMigration::migrateSettings(m_settings);

    m_widgets->registerWidgets();
    m_widgets->registerPages(*m_searchActions, *m_copyActions, *m_customScriptRegistry);
    m_widgets->registerAdvancedSettings();
    m_widgets->registerDspSettings();
    m_widgets->registerPropertiesTabs();
    m_widgets->registerFontEntries();

    m_guiPluginContext.outputProfileManager = m_widgets->outputProfileManager();

    m_actionManager->addContextObject(m_mainContext);

    initialisePlugins();
    m_customScriptRegistry->registerScripts();
    ScriptRegistry::instance().finalise();

    m_widgets->registerDspWidgets();
    m_viewMenu->registerDspSettingsActions(m_widgets->dspSettingsRegistry(), m_widgets->dspSettingsController());
    m_layoutProvider->findLayouts();
    m_layoutMenu->setup();

    if(m_settings->fileValue(Settings::Gui::Internal::RememberLastLibrary, false).toBool()) {
        m_core->library()->setActiveLibrarySelection(
            {m_settings->fileValue(Settings::Gui::Internal::LastLibrary, -1).toInt()});
    }

    m_editableLayout->initialise();

    if(!m_settings->fileContains(Settings::Gui::Internal::RememberLastLibrary)) {
        m_settings->fileSet(Settings::Gui::Internal::RememberLastLibrary, false);
    }

    m_mainWindow->setCentralWidget(m_editableLayout.get());
    m_searchController->loadWidgets();

    const auto openMainWindow = [this] {
        m_mainWindow->open();
        Q_EMIT startupFinished();
        if(m_settings->value<Settings::Core::FirstRun>()) {
            QMetaObject::invokeMethod(this, &GuiApplication::showQuickSetup, Qt::QueuedConnection);
        }
        QMetaObject::invokeMethod(m_mainWindow.get(), [this] { checkTracksNeedUpdate(); }, Qt::QueuedConnection);
    };

    if(m_core->libraryManager()->hasLibrary() && m_core->library()->isEmpty()
       && m_settings->value<Settings::Gui::WaitForTracks>()) {
        QObject::connect(m_core->library(), &MusicLibrary::tracksLoaded, openMainWindow);
    }
    else {
        openMainWindow();
    }

    initialiseTray();
}

void GuiApplication::setupConnections()
{
    QObject::connect(m_library, &MusicLibrary::sourceWriteFailed, this,
                     [](const QString& message) { StatusEvent::post(message); });
    QObject::connect(m_library, &MusicLibrary::tracksMetadataChanged, this, &GuiApplication::removeExpiredCovers);
    QObject::connect(m_library, &MusicLibrary::tracksMetadataChanged, m_selectionController.get(),
                     &TrackSelectionController::tracksUpdated);
    QObject::connect(m_library, &MusicLibrary::tracksUpdated, m_selectionController.get(),
                     &TrackSelectionController::tracksUpdated);
    QObject::connect(m_library, &MusicLibrary::tracksDeleted, m_selectionController.get(),
                     &TrackSelectionController::tracksRemoved);
    QObject::connect(m_library, &MusicLibrary::tracksDeleted, this, &GuiApplication::handleTracksDeleted);

    m_titleSubscription = m_core->scriptContextService()->subscribe(this);
    QObject::connect(m_titleSubscription, &ScriptSubscription::changed, this, &GuiApplication::updateWindowTitle);

    const auto refreshTitle = [this] {
        m_titleSubscription->refresh();
    };
    QObject::connect(m_playerController, &PlayerController::playStateChanged, this, refreshTitle);
    QObject::connect(m_playerController, &PlayerController::currentTrackChanged, this, refreshTitle);
    QObject::connect(m_playlistHandler, &PlaylistHandler::activePlaylistChanged, this, refreshTitle);

    const auto updateTitleForActivePlaylist = [this](Playlist* playlist) {
        if(playlist == m_playlistHandler->activePlaylist()) {
            updateWindowTitle();
        }
    };
    QObject::connect(m_playlistHandler, &PlaylistHandler::tracksAdded, this, updateTitleForActivePlaylist);
    QObject::connect(m_playlistHandler, &PlaylistHandler::tracksChanged, this, updateTitleForActivePlaylist);
    QObject::connect(m_playlistHandler, &PlaylistHandler::tracksUpdated, this, updateTitleForActivePlaylist);
    QObject::connect(m_playlistHandler, &PlaylistHandler::tracksRemoved, this, updateTitleForActivePlaylist);

    m_settings->subscribe<Settings::Gui::Internal::WindowTitleTrackScript>(this, &GuiApplication::updateWindowTitle);
    m_settings->subscribe<Settings::Gui::RatingFullStarSymbol>(this, &GuiApplication::updateWindowTitle);
    m_settings->subscribe<Settings::Gui::RatingHalfStarSymbol>(this, &GuiApplication::updateWindowTitle);
    m_settings->subscribe<Settings::Gui::RatingEmptyStarSymbol>(this, &GuiApplication::updateWindowTitle);

    QObject::connect(m_mainWindow.get(), &MainWindow::layoutImportRequested, this,
                     [this](const QString& filepath) { m_layoutProvider->importLayout(filepath, m_mainWindow.get()); });

    QObject::connect(m_searchActions.get(), &SearchActionHandler::searchRequested, this,
                     &GuiApplication::handleSearchRequest);

    QObject::connect(&m_playlistInteractor, &PlaylistInteractor::editAutoPlaylistRequested, this,
                     &GuiApplication::editAutoPlaylist);
    QObject::connect(m_playerController, &PlayerController::currentTrackChanged, this,
                     &GuiApplication::updateWindowTitle);
    QObject::connect(m_selectionController.get(), &TrackSelectionController::actionExecuted, m_playlistController.get(),
                     &PlaylistController::handleTrackSelectionAction);
    QObject::connect(m_selectionController.get(), &TrackSelectionController::requestPropertiesDialog, this,
                     &GuiApplication::showPropertiesDialog);
    QObject::connect(
        m_selectionController.get(), &TrackSelectionController::requestArtworkSearch, this,
        [this](const TrackList& tracks, bool quick) { this->searchForArtwork(tracks, Track::Cover::Front, quick); });
    QObject::connect(m_selectionController.get(), &TrackSelectionController::requestArtworkAttach, this,
                     &GuiApplication::attachArtwork);
    QObject::connect(m_selectionController.get(), &TrackSelectionController::requestArtworkRemoval, this,
                     &GuiApplication::removeAllArtwork);
    QObject::connect(m_fileMenu, &FileMenu::requestNewPlaylist, this, &GuiApplication::createNewPlaylist);
    QObject::connect(m_fileMenu, &FileMenu::requestNewAutoPlaylist, this, [this] { createNewAutoPlaylist(); });
    QObject::connect(m_fileMenu, &FileMenu::requestExit, this, &GuiApplication::close);
    QObject::connect(m_fileMenu, &FileMenu::requestAddFiles, this, &GuiApplication::addFiles);
    QObject::connect(m_fileMenu, &FileMenu::requestAddFolders, this, &GuiApplication::addFolders);
    QObject::connect(m_fileMenu, &FileMenu::requestAddStreamUrl, this, &GuiApplication::addStreamUrl);
    QObject::connect(m_fileMenu, &FileMenu::requestLoadPlaylist, this, &GuiApplication::loadPlaylist);
    QObject::connect(m_fileMenu, &FileMenu::requestSavePlaylist, this, &GuiApplication::saveCurrentPlaylist);
    QObject::connect(m_fileMenu, &FileMenu::requestSaveAllPlaylists, this, &GuiApplication::saveAllPlaylist);
    QObject::connect(m_editMenu, &EditMenu::requestSearch, this, &GuiApplication::showSearchPlaylistDialog);
    QObject::connect(m_libraryMenu, &LibraryMenu::requestSearch, this, &GuiApplication::showSearchLibraryDialog);
    QObject::connect(m_libraryMenu, &LibraryMenu::showLibraryTracks, this, &GuiApplication::showLibraryTracks);
    QObject::connect(m_libraryMenu, &LibraryMenu::requestQuickSearch, this, &GuiApplication::showQuickSearch);
    QObject::connect(m_viewMenu, &ViewMenu::openQuickSetup, this, &GuiApplication::showQuickSetup);
    QObject::connect(m_viewMenu, &ViewMenu::openPlaybackQueue, this, &GuiApplication::showPlaybackQueue);
    QObject::connect(m_viewMenu, &ViewMenu::openPlaylistManager, this, &GuiApplication::showPlaylistManager);
    QObject::connect(m_viewMenu, &ViewMenu::openLibraryTree, m_widgets, &Widgets::showLibraryTree);
    QObject::connect(m_viewMenu, &ViewMenu::focusSearchBar, this, &GuiApplication::focusSearchBar);
    QObject::connect(m_viewMenu, &ViewMenu::openLog, this, [this] {
        m_logWidget->show();
        m_logWidget->raise();
        m_logWidget->activateWindow();
    });
    QObject::connect(m_viewMenu, &ViewMenu::openScriptEditor, this, &GuiApplication::showScriptEditor);
    QObject::connect(m_viewMenu, &ViewMenu::showNowPlaying, this, [this] {
        if(auto* activePlaylist = m_playlistHandler->activePlaylist()) {
            m_playlistController->uiController()->showNowPlaying();
            m_playlistController->changeCurrentPlaylist(activePlaylist);
        }
    });
    QObject::connect(m_layoutMenu, &LayoutMenu::changeLayout, m_editableLayout.get(), &EditableLayout::changeLayout);
    QObject::connect(m_layoutMenu, &LayoutMenu::newLayout, this, &GuiApplication::createNewLayout);
    QObject::connect(m_layoutMenu, &LayoutMenu::clearLayout, this, [this] {
        const QString name = m_layoutProvider->currentLayout().name();
        QJsonObject layout;
        layout["Name"_L1] = name.isEmpty() ? u"Default"_s : name;
        m_editableLayout->changeLayout(FyLayout{layout.value("Name"_L1).toString(), layout});
    });
    QObject::connect(m_layoutMenu, &LayoutMenu::importLayout, this,
                     [this] { m_layoutProvider->importLayout(m_mainWindow.get()); });
    QObject::connect(m_layoutMenu, &LayoutMenu::exportLayout, this,
                     [this] { m_editableLayout->exportLayout(m_editableLayout.get()); });

    QObject::connect(m_layoutProvider.get(), &LayoutProvider::requestChangeLayout, m_editableLayout.get(),
                     &EditableLayout::changeLayout);
    QObject::connect(m_editableLayout.get(), &EditableLayout::layoutChanged, m_searchController,
                     &SearchController::loadWidgets);

    QObject::connect(m_core->engine(), &EngineController::engineError, this, &GuiApplication::showEngineError);
    QObject::connect(m_core->engine(), &EngineController::trackStatusContextChanged, this,
                     &GuiApplication::handleTrackStatus);

    QObject::connect(
        this, &GuiApplication::startupFinished, m_mainWindow.get(),
        [this] {
            AccountStorage::keychainUnavailable().then(m_mainWindow.get(), [this] {
                auto* warning = new QMessageBox(QMessageBox::Warning, tr("System keychain unavailable"),
                                                tr("fooyin cannot access the system keychain."), QMessageBox::Ok,
                                                m_mainWindow.get());
                warning->setAttribute(Qt::WA_DeleteOnClose);
                warning->setInformativeText(
                    tr("New or changed passwords and tokens will be forgotten when fooyin exits. "
                       "Previously saved credentials will remain unchanged."));
                warning->open();
            });
        },
        Qt::SingleShotConnection);

    m_settings->subscribe<Settings::Gui::LayoutEditing>(this, &GuiApplication::updateWindowTitle);

    const auto updateSettingsSearchBar = [this](int position) {
        m_settings->settingsDialog()->setSearchBarPosition(
            static_cast<SettingsDialogController::SearchBarPosition>(position));
    };
    m_settings->subscribe<Settings::Gui::SettingsSearchBarPosition>(this, updateSettingsSearchBar);
    updateSettingsSearchBar(m_settings->value<Settings::Gui::SettingsSearchBarPosition>());

    m_settings->subscribe<Settings::Gui::IconTheme>(this, [this] {
        setIconTheme();
        QPixmapCache::clear();
        refreshThemeIcons();
    });
    m_settings->subscribe<Settings::Gui::ApplicationIcon>(this, &GuiApplication::updateApplicationIcon);
    m_settings->subscribe<Settings::Gui::CustomApplicationIcon>(this, &GuiApplication::updateApplicationIcon);
    m_settings->subscribe<Settings::Gui::CustomTheme>(this, [this] {
        const auto theme      = m_settings->value<Settings::Gui::CustomTheme>().value<FyTheme>();
        const auto appearance = resolveThemeAppearance(theme.appearance).value_or(ThemeAppearance{});
        if(const auto* style = qobject_cast<const FooyinStyle*>(QApplication::style());
           style && style->appearance() != appearance) {
            setStyle();
        }
        scheduleThemeUpdate();
        if(setIconTheme()) {
            QPixmapCache::clear();
            m_settings->refresh<Settings::Gui::IconTheme>();
        }
    });
    m_settings->subscribe<Settings::Gui::DarkMode>(this, [this] {
        updateColourScheme();
        scheduleThemeUpdate(true);
        if(setIconTheme()) {
            QPixmapCache::clear();
            m_settings->refresh<Settings::Gui::IconTheme>();
        }
    });
    m_settings->subscribe<Settings::Gui::Style>(this, [this] {
        setStyle();
        updateColourScheme();
        scheduleThemeUpdate(true);
        if(setIconTheme()) {
            QPixmapCache::clear();
            m_settings->refresh<Settings::Gui::IconTheme>();
        }
    });

    m_settings->subscribe<Settings::Gui::Internal::ImageAllocationLimit>(m_settings, &QImageReader::setAllocationLimit);

    const auto updateGlobalPixmapCache = [](int sizeMiB) {
        QPixmapCache::setCacheLimit(std::clamp(sizeMiB, 1, 1024) * 1024);
    };
    updateGlobalPixmapCache(m_settings->value<Settings::Gui::Internal::GlobalPixmapCacheSize>());
    m_settings->subscribe<Settings::Gui::Internal::GlobalPixmapCacheSize>(this, updateGlobalPixmapCache);
}

void GuiApplication::initialisePlugins()
{
    if(m_core->pluginManager()->allPluginInfo().empty()) {
        QMetaObject::invokeMethod(this, [this] { showPluginsNotFoundMessage(); }, Qt::QueuedConnection);
        return;
    }

    m_core->pluginManager()->initialisePlugins<GuiPlugin>(
        [this](GuiPlugin* plugin) { plugin->initialise(m_guiPluginContext); });
    m_core->pluginManager()->initialisePlugins<ConversionActionPlugin>([this](ConversionActionPlugin* plugin) {
        for(auto& action : plugin->conversionActions()) {
            m_conversionController->registerAction(std::move(action));
        }
    });
    m_core->pluginManager()->initialisePlugins<DspGuiPlugin>([this](DspGuiPlugin* plugin) {
        auto providers = plugin->settingsProviders();
        for(auto& provider : providers) {
            if(provider && m_widgets->dspSettingsRegistry()) {
                m_widgets->dspSettingsRegistry()->registerProvider(std::move(provider));
            }
        }
    });
    m_core->pluginManager()->initialisePlugins<PluginConfigGuiPlugin>([this](PluginConfigGuiPlugin* plugin) {
        auto provider          = plugin->settingsProvider();
        const auto* root       = dynamic_cast<QObject*>(plugin);
        const QString pluginId = pluginIdentifierForRoot(*m_core->pluginManager(), root);
        if(provider && m_widgets->pluginSettingsRegistry() && !pluginId.isEmpty()) {
            m_widgets->pluginSettingsRegistry()->registerProvider(pluginId, std::move(provider));
        }
    });
}

void GuiApplication::showQuickSetup()
{
    auto* quickSetup
        = new QuickSetupDialog(m_layoutProvider.get(), m_themeRegistry, m_playlistController->presetRegistry(),
                               m_editableLayout.get(), m_settings, m_mainWindow.get());
    quickSetup->setAttribute(Qt::WA_DeleteOnClose);

    quickSetup->show();
}

void GuiApplication::showPluginsNotFoundMessage()
{
    QMessageBox message;
    message.setIcon(QMessageBox::Warning);
    message.setText(tr("Plugins not found"));
    message.setInformativeText(tr("Some plugins are required for full functionality."));
    message.setDetailedText(tr("Plugin search locations:\n\n") + Core::pluginPaths().join(u"\n"_s));

    message.addButton(QMessageBox::Ok);
    QPushButton* quitButton = message.addButton(tr("Quit"), QMessageBox::ActionRole);
    quitButton->setIcon(Gui::iconFromTheme(Constants::Icons::Quit));
    message.setDefaultButton(QMessageBox::Ok);

    message.exec();

    if(message.clickedButton() == quitButton) {
        Application::quit();
    }
}

void GuiApplication::initialiseTray()
{
    m_trayIcon = std::make_unique<SystemTrayIcon>(m_actionManager, m_core->streamRecorder());
    QObject::connect(m_trayIcon.get(), &SystemTrayIcon::toggleVisibility, m_mainWindow.get(),
                     &MainWindow::toggleVisibility);

    if(m_settings->value<Settings::Gui::Internal::ShowTrayIcon>()) {
        m_trayIcon->show();
    }
    m_settings->subscribe<Settings::Gui::Internal::ShowTrayIcon>(this,
                                                                 [this](bool show) { m_trayIcon->setVisible(show); });
}

void GuiApplication::updateWindowTitle()
{
    const QString script = m_settings->value<Settings::Gui::Internal::WindowTitleTrackScript>();
    m_titleSubscription->setScript(script);
    const auto* playlist = m_playlistHandler->activePlaylist();
    m_titleSubscription->setScope(m_playerController->currentTrack(), playlist ? playlist->id() : UId{});

    if(m_playerController->playState() == Player::PlayState::Stopped) {
        m_mainWindow->resetTitle();
        return;
    }

    const Track currentTrack = m_playerController->currentTrack();
    if(!currentTrack.isValid()) {
        m_mainWindow->resetTitle();
        return;
    }

    const auto data = m_core->scriptContextService()->playbackSnapshot(m_playlistHandler->activePlaylist());
    const ScriptEvaluationOptions options{.trackListContextPolicy = TrackListContextPolicy::Fallback,
                                          .ratingSymbols          = Gui::ratingStarSymbols(*m_settings)};
    const QString title = m_scriptParser.evaluate(script, currentTrack, data.context(), options);
    m_mainWindow->setTitle(title);
}

void GuiApplication::checkArtwork()
{
    if(m_settings->value<Settings::Gui::Internal::ArtworkAutoSearch>()) {
        if(const auto track = m_playerController->currentTrack(); track.isValid()) {
            m_coverProvider.trackHasCover(track).then([this, track](const bool hasCover) {
                if(!hasCover) {
                    m_widgets->showArtworkDialog({track}, Track::Cover::Front, true);
                }
            });
        }
    }
}

void GuiApplication::handleTrackStatus(const Engine::TrackStatusContext& context)
{
    const Track& track = context.track;

    if(context.status == Engine::TrackStatus::Invalid) {
        if(track.isValid()) {
            if(track.isInArchive()) {
                if(!QFileInfo::exists(track.archivePath())) {
                    showTrackNotFoundMessage(track);
                }
            }
            else if(!QFileInfo::exists(track.filepath())) {
                showTrackNotFoundMessage(track);
            }
        }
    }
    else if(context.status == Engine::TrackStatus::Unreadable) {
        showTrackUnreableMessage(track);
    }
}

void GuiApplication::handleTracksDeleted(const TrackList& tracks)
{
    const PlaylistTrack currentTrack = m_playerController->currentPlaylistTrack();

    const bool deletingCurrentTrack = currentTrack.isValid()
                                   && m_playerController->playState() == Player::PlayState::Playing
                                   && std::ranges::any_of(tracks, [&currentTrack](const Track& track) {
                                          return sameTrackIdentity(track, currentTrack.track);
                                      });

    if(deletingCurrentTrack) {
        // At this point, the tracks have been removed from playlists,
        // so the next track is now the current track (at the same index)
        const PlaylistTrack nextTrack = m_playlistHandler->currentTrack();
        if(nextTrack.isValid()) {
            m_playerController->changeCurrentTrack(
                nextTrack, {.reason = Player::AdvanceReason::ManualNext, .userInitiated = false});
        }
        else {
            m_playerController->stop();
        }
    }
}

void GuiApplication::removeExpiredCovers(const TrackList& tracks)
{
    for(const Track& track : tracks) {
        if(track.metadataWasModified()) {
            m_coverRepository->removeFromCache(track, *m_settings);
        }
    }
}

void GuiApplication::registerActions()
{
    auto* autoPlaylistSidebar = m_actionManager->registerCommand(Constants::Actions::ToggleAutoPlaylistSidebar);
    autoPlaylistSidebar->setCategories({tr("Playlist"), tr("Autoplaylist")});
    autoPlaylistSidebar->setDescription(tr("Toggle Sidebar"));
    autoPlaylistSidebar->setShortcutConflictScope(Constants::Context::AutoPlaylistDialog);
    autoPlaylistSidebar->setDefaultShortcut(QKeySequence{Qt::CTRL | Qt::Key_B});

    auto* showMainMenu = new QAction(tr("Show Main Menu"), m_mainWindow.get());
    Gui::setThemeIcon(showMainMenu, Constants::Icons::MainMenu);
    auto* showMainMenuCmd = m_actionManager->registerAction(showMainMenu, Constants::Actions::ShowMainMenu);
    showMainMenuCmd->setCategories({tr("View")});
    showMainMenuCmd->setDescription(tr("Show Main Menu"));
    QObject::connect(showMainMenu, &QAction::triggered, m_mainWindow.get(), [this] {
        const auto* invocation = ScriptCommandHandler::currentInvocation();
        m_mainWindow->showHiddenMenu(nullptr, invocation ? invocation->sourceWidget : nullptr);
    });

    auto* toggleMainWindow    = new QAction(tr("Show or hide main window"), m_mainWindow.get());
    auto* toggleMainWindowCmd = m_actionManager->registerAction(toggleMainWindow, Constants::Actions::ToggleMainWindow);
    toggleMainWindowCmd->setCategories({tr("View")});
    QObject::connect(toggleMainWindow, &QAction::triggered, m_mainWindow.get(), &MainWindow::toggleVisibility);

    const QStringList volumeCategory = {tr("Volume")};

    auto* volumeUp = new QAction(tr("Volume up"), m_mainWindow.get());
    Gui::setThemeIcon(volumeUp, Constants::Icons::VolumeHigh);
    auto* volumeUpCmd = m_actionManager->registerAction(volumeUp, Constants::Actions::VolumeUp);
    volumeUpCmd->setCategories(volumeCategory);
    QObject::connect(volumeUp, &QAction::triggered, m_mainWindow.get(),
                     [this] { changeVolume(m_settings->value<Settings::Gui::VolumeStep>()); });

    auto* volumeDown = new QAction(tr("Volume down"), m_mainWindow.get());
    Gui::setThemeIcon(volumeDown, Constants::Icons::VolumeLow);
    auto* volumeDownCmd = m_actionManager->registerAction(volumeDown, Constants::Actions::VolumeDown);
    volumeDownCmd->setCategories(volumeCategory);
    QObject::connect(volumeDown, &QAction::triggered, m_mainWindow.get(),
                     [this] { changeVolume(-m_settings->value<Settings::Gui::VolumeStep>()); });

    auto* muteAction = new QAction(tr("Mute"), m_mainWindow.get());
    Gui::setThemeIcon(muteAction, Constants::Icons::VolumeMute);
    muteAction->setCheckable(true);
    auto* muteCmd = m_actionManager->registerAction(muteAction, Constants::Actions::Mute);
    muteCmd->setCategories(volumeCategory);
    QObject::connect(muteAction, &QAction::triggered, m_mainWindow.get(), [this] { mute(); });

    const auto updateVolumeActions = [this, volumeUp, volumeDown, muteAction] {
        const bool enabled = m_settings->value<Settings::Core::VolumeControlEnabled>();
        volumeUp->setEnabled(enabled);
        volumeDown->setEnabled(enabled);
        muteAction->setEnabled(enabled);
        muteAction->setChecked(enabled && m_settings->value<Settings::Core::OutputVolume>() <= 0.0);
    };
    m_settings->subscribe<Settings::Core::VolumeControlEnabled>(muteAction, updateVolumeActions);
    m_settings->subscribe<Settings::Core::OutputVolume>(muteAction, updateVolumeActions);
    updateVolumeActions();

    auto* clearPlaylistAction = new QAction(tr("Clear Current Playlist"), m_mainWindow.get());
    clearPlaylistAction->setStatusTip(tr("Remove all tracks from the current playlist"));
    Gui::setThemeIcon(clearPlaylistAction, Constants::Icons::Clear);
    auto* clearPlaylistCmd = m_actionManager->registerAction(clearPlaylistAction, Constants::Actions::ClearPlaylist);
    clearPlaylistCmd->setCategories({tr("Playlist")});
    clearPlaylistCmd->setAttribute(ProxyAction::UpdateText);
    QObject::connect(clearPlaylistAction, &QAction::triggered, m_mainWindow.get(),
                     [this] { m_playlistController->clearCurrentPlaylist(); });

    auto updateClearPlaylistState = [this, clearPlaylistAction] {
        clearPlaylistAction->setEnabled(m_playlistController->canClearCurrentPlaylist());
    };
    QObject::connect(m_playlistController.get(), &PlaylistController::playlistsLoaded, m_mainWindow.get(),
                     updateClearPlaylistState);
    QObject::connect(m_playlistController.get(), &PlaylistController::currentPlaylistChanged, m_mainWindow.get(),
                     updateClearPlaylistState);
    QObject::connect(m_playlistController.get(), &PlaylistController::currentPlaylistUpdated, m_mainWindow.get(),
                     updateClearPlaylistState);
    QObject::connect(m_playlistController.get(), &PlaylistController::currentPlaylistTracksPatched, m_mainWindow.get(),
                     updateClearPlaylistState);
    QObject::connect(m_playlistController.get(), &PlaylistController::currentPlaylistTracksChanged, m_mainWindow.get(),
                     updateClearPlaylistState);
    QObject::connect(m_playlistController.get(), &PlaylistController::currentPlaylistTracksRemoved, m_mainWindow.get(),
                     updateClearPlaylistState);
    updateClearPlaylistState();

    auto* lockPlaylistAction
        = new QAction(Gui::iconFromTheme(Constants::Icons::ReadOnly), tr("Lock playlist"), m_mainWindow.get());
    lockPlaylistAction->setCheckable(true);
    lockPlaylistAction->setStatusTip(tr("Prevent changes to the contents of the current playlist"));
    auto* lockPlaylistCmd = m_actionManager->registerAction(lockPlaylistAction, Constants::Actions::LockPlaylist);
    lockPlaylistCmd->setCategories({tr("Playlist")});
    lockPlaylistCmd->setDescription(tr("Lock Current Playlist"));
    QObject::connect(lockPlaylistAction, &QAction::triggered, m_mainWindow.get(), [this](bool locked) {
        if(const auto* playlist = m_playlistController->currentPlaylist()) {
            m_playlistController->playlistHandler()->setPlaylistLocked(playlist->id(), locked);
        }
    });

    const auto updateLockPlaylistState = [this, lockPlaylistAction] {
        const auto* playlist = m_playlistController->currentPlaylist();
        const QSignalBlocker blocker{lockPlaylistAction};
        lockPlaylistAction->setEnabled(playlist && !playlist->isAutoPlaylist());
        lockPlaylistAction->setChecked(playlist && playlist->isLocked());
    };
    QObject::connect(m_playlistController.get(), &PlaylistController::playlistsLoaded, m_mainWindow.get(),
                     updateLockPlaylistState);
    QObject::connect(m_playlistController.get(), &PlaylistController::currentPlaylistChanged, m_mainWindow.get(),
                     updateLockPlaylistState);
    QObject::connect(m_playlistController.get(), &PlaylistController::currentPlaylistUpdated, m_mainWindow.get(),
                     updateLockPlaylistState);
    updateLockPlaylistState();

    const QStringList seekCategory = {tr("Playback"), tr("Seek")};

    auto* seekForwardSmall    = new QAction(tr("Seek forward (small step)"), m_mainWindow.get());
    auto* seekForwardSmallCmd = m_actionManager->registerAction(seekForwardSmall, Constants::Actions::SeekForwardSmall);
    seekForwardSmallCmd->setCategories(seekCategory);
    seekForwardSmallCmd->setDefaultShortcut(QKeySequence{Qt::ALT | Qt::Key_Right});
    QObject::connect(seekForwardSmall, &QAction::triggered, m_mainWindow.get(),
                     [this] { m_playerController->seekForward(m_settings->value<Settings::Gui::SeekStepSmall>()); });

    auto* seekForwardLarge    = new QAction(tr("Seek forward (large step)"), m_mainWindow.get());
    auto* seekForwardLargeCmd = m_actionManager->registerAction(seekForwardLarge, Constants::Actions::SeekForwardLarge);
    seekForwardLargeCmd->setCategories(seekCategory);
    seekForwardLargeCmd->setDefaultShortcut(QKeySequence{Qt::CTRL | Qt::Key_Right});
    QObject::connect(seekForwardLarge, &QAction::triggered, m_mainWindow.get(),
                     [this] { m_playerController->seekForward(m_settings->value<Settings::Gui::SeekStepLarge>()); });

    auto* seekBackwardSmall = new QAction(tr("Seek backward (small step)"), m_mainWindow.get());
    auto* seekBackwardSmallCmd
        = m_actionManager->registerAction(seekBackwardSmall, Constants::Actions::SeekBackwardSmall);
    seekBackwardSmallCmd->setCategories(seekCategory);
    seekBackwardSmallCmd->setDefaultShortcut(QKeySequence{Qt::ALT | Qt::Key_Left});
    QObject::connect(seekBackwardSmall, &QAction::triggered, m_mainWindow.get(),
                     [this] { m_playerController->seekBackward(m_settings->value<Settings::Gui::SeekStepSmall>()); });

    auto* seekBackwardLarge = new QAction(tr("Seek backward (large step)"), m_mainWindow.get());
    auto* seekBackwardLargeCmd
        = m_actionManager->registerAction(seekBackwardLarge, Constants::Actions::SeekBackwardLarge);
    seekBackwardLargeCmd->setCategories(seekCategory);
    seekBackwardLargeCmd->setDefaultShortcut(QKeySequence{Qt::CTRL | Qt::Key_Left});
    QObject::connect(seekBackwardLarge, &QAction::triggered, m_mainWindow.get(),
                     [this] { m_playerController->seekBackward(m_settings->value<Settings::Gui::SeekStepLarge>()); });

    auto setSavePlaylistState = [this] {
        if(auto* savePlaylistCommand = m_actionManager->command(Constants::Actions::SavePlaylist)) {
            if(const auto* playlist = m_playlistController->currentPlaylist()) {
                savePlaylistCommand->action()->setEnabled(playlist->trackCount() > 0);
            }
        }
    };

    QObject::connect(m_playlistController.get(), &PlaylistController::currentPlaylistChanged, m_mainWindow.get(),
                     setSavePlaylistState);
    QObject::connect(m_playlistController->playlistHandler(), &PlaylistHandler::tracksChanged, m_mainWindow.get(),
                     setSavePlaylistState);
    QObject::connect(m_playlistController->playlistHandler(), &PlaylistHandler::tracksAdded, m_mainWindow.get(),
                     setSavePlaylistState);
    QObject::connect(m_playlistController->playlistHandler(), &PlaylistHandler::tracksRemoved, m_mainWindow.get(),
                     setSavePlaylistState);

    auto* removePlaylist = new QAction(tr("Remove Playlist"), m_mainWindow.get());
    auto* removeCmd      = m_actionManager->registerAction(removePlaylist, Constants::Actions::RemovePlaylist);
    removeCmd->setCategories({tr("Playlist")});
    removeCmd->setDescription(tr("Remove Current Playlist"));
    removeCmd->setDefaultShortcut(QKeySequence{Qt::CTRL | Qt::Key_W});
    QObject::connect(removePlaylist, &QAction::triggered, m_mainWindow.get(), [this] {
        if(auto* currentPlaylist = m_playlistController->currentPlaylist()) {
            m_playlistController->removePlaylist(currentPlaylist->id(), m_mainWindow.get());
        }
    });

    auto* toggleMenubar = new QAction(tr("Toggle Menubar"), m_mainWindow.get());
    toggleMenubar->setCheckable(true);
    toggleMenubar->setChecked(m_settings->value<Settings::Gui::ShowMenuBar>());
    auto* toggleMenubarCmd = m_actionManager->registerAction(toggleMenubar, Constants::Actions::ToggleMenubar);
    toggleMenubarCmd->setCategories({tr("View")});
    toggleMenubarCmd->setDefaultShortcut(QKeySequence{Qt::CTRL | Qt::Key_M});
    QObject::connect(toggleMenubar, &QAction::triggered, m_mainWindow.get(),
                     [this](bool visible) { m_settings->set<Settings::Gui::ShowMenuBar>(visible); });
    m_settings->subscribe<Settings::Gui::ShowMenuBar>(
        toggleMenubar, [toggleMenubar](bool visible) { toggleMenubar->setChecked(visible); });

    m_lookupArtistAlbumAction = new QAction(tr("Look up metadata by artist and album…"), this);
    m_lookupArtistAlbumAction->setStatusTip(tr("Look up metadata using the selected tracks’ artist and album"));
    QObject::connect(m_lookupArtistAlbumAction, &QAction::triggered, this,
                     [this] { showMetadataLookupDialog(LookupMode::ArtistAlbum); });
    Command* artistAlbumCommand
        = m_actionManager->registerAction(m_lookupArtistAlbumAction, Constants::Actions::LookupMetadata);
    artistAlbumCommand->setDescription(tr("Look up metadata by artist and album"));
    artistAlbumCommand->setCategories({tr("Tagging")});

    m_lookupDiscTocAction = new QAction(tr("Look up metadata by disc TOC…"), this);
    m_lookupDiscTocAction->setStatusTip(tr("Look up metadata using the selected tracks’ disc TOC"));
    QObject::connect(m_lookupDiscTocAction, &QAction::triggered, this, &GuiApplication::showMetadataLookupByDiscToc);
    Command* discTocCommand
        = m_actionManager->registerAction(m_lookupDiscTocAction, Constants::Actions::LookupMetadataByDiscToc);
    discTocCommand->setDescription(tr("Look up metadata by disc TOC"));
    discTocCommand->setCategories({tr("Tagging")});

    m_lookupIdAction = new QAction(tr("Look up metadata by MusicBrainz ID…"), this);
    m_lookupIdAction->setStatusTip(tr("Look up metadata using a MusicBrainz release identifier"));
    QObject::connect(m_lookupIdAction, &QAction::triggered, this, &GuiApplication::showMetadataLookupById);
    Command* idCommand = m_actionManager->registerAction(m_lookupIdAction, Constants::Actions::LookupMetadataById);
    idCommand->setDescription(tr("Look up metadata by MusicBrainz ID"));
    idCommand->setCategories({tr("Tagging")});

    m_selectionController->registerTrackContextSubmenu(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::TrackSelection,
        Constants::Menus::Context::Tagging, tr("Tagging"), Constants::Menus::Context::TrackFinalSeparator);
    m_selectionController->registerTrackContextAction(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::Tagging, Constants::Actions::LookupMetadata,
        m_lookupArtistAlbumAction->text(), [this](QMenu* menu, const TrackSelection& selection) {
            m_lookupArtistAlbumAction->setEnabled(!selection.tracks.empty());
            menu->addAction(m_lookupArtistAlbumAction);
        });
    m_selectionController->registerTrackContextAction(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::Tagging,
        Constants::Actions::LookupMetadataByDiscToc, m_lookupDiscTocAction->text(),
        [this](QMenu* menu, const TrackSelection& selection) {
            if(!Track::discTocForTracks(selection.tracks).isEmpty()) {
                menu->addAction(m_lookupDiscTocAction);
            }
        });
    m_selectionController->registerTrackContextAction(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::Tagging, Constants::Actions::LookupMetadataById,
        m_lookupIdAction->text(), [this](QMenu* menu, const TrackSelection& selection) {
            m_lookupIdAction->setEnabled(musicBrainzLookupMode(selection.tracks).has_value());
            menu->addAction(m_lookupIdAction);
        });
    m_selectionController->registerTrackContextSeparator(this, TrackContextMenuArea::Track,
                                                         Constants::Menus::Context::Tagging,
                                                         Constants::Menus::Context::TaggingLookupSeparator);

    m_selectionController->registerTrackContextSubmenu(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::TrackSelection,
        ContextMenuIds::TrackSelection::Library, tr("Library"), Constants::Menus::Context::TrackFinalSeparator);

    const auto registerExclusion = [this](const QString& text, const QString& description, const Id& id, bool folders) {
        const auto canExclude = [folders](const TrackSelection& selection) {
            return std::ranges::any_of(selection.tracks, [folders](const Track& track) {
                return track.isInLibrary() && (!folders || !LibraryExclusions::trackPath(track, true).isEmpty());
            });
        };

        auto* exclude = new QAction(text, this);
        exclude->setStatusTip(description);

        Context context{Constants::Context::TrackSelection};
        context.append(Constants::Context::Global);

        auto* command = m_actionManager->registerAction(exclude, id, context);
        command->setCategories({tr("Tracks"), tr("Library")});
        command->setDescription(description);

        m_selectionController->setSelectionActionValidator(exclude, canExclude);

        const auto updateExclude = [this, exclude, canExclude] {
            const auto* selection = m_selectionController->selectedSelection();
            exclude->setEnabled(selection && canExclude(*selection));
        };

        updateExclude();
        QObject::connect(m_selectionController.get(), &TrackSelectionController::selectionChanged, exclude,
                         updateExclude);
        QObject::connect(exclude, &QAction::triggered, this, [this, folders] {
            LibraryExclusionsDialog::excludeTracks(m_selectionController->selectedTracks(), m_core->library(),
                                                   m_core->libraryManager(), m_mainWindow.get(), folders);
        });
        m_selectionController->registerTrackContextAction(
            this, TrackContextMenuArea::Track, ContextMenuIds::TrackSelection::Library, id, text,
            [exclude, canExclude](QMenu* menu, const TrackSelection& selection) {
                if(canExclude(selection)) {
                    menu->addAction(exclude);
                }
            });
    };
    registerExclusion(tr("Exclude files…"), tr("Exclude the selected files from their libraries"),
                      Constants::Actions::ExcludeFromLibrary, false);
    registerExclusion(tr("Exclude containing folders…"),
                      tr("Exclude the selected tracks’ folders and their subfolders"),
                      Constants::Actions::ExcludeFoldersFromLibrary, true);
}

void GuiApplication::rescanTracks(const TrackList& tracks, bool onlyModified) const
{
    auto* scanDialog = new ElapsedProgressDialog(tr("Reading tracks…"), tr("Stop"), 0, 100, Utils::getMainWindow());
    scanDialog->setAttribute(Qt::WA_DeleteOnClose);
    scanDialog->setModal(true);
    scanDialog->setMinimumDuration(500ms);

    auto* library = m_core->library();

    const ScanRequest request = onlyModified ? library->scanModifiedTracks(tracks) : library->scanTracks(tracks);
    scanDialog->startTimer();

    QObject::connect(library, &MusicLibrary::scanProgress, scanDialog,
                     [scanDialog, request](const ScanProgress& progress) {
                         if(progress.id != request.id) {
                             return;
                         }

                         if(scanDialog->wasCancelled()) {
                             request.cancel();
                             scanDialog->close();
                         }

                         const bool isIndeterminate = progress.total <= 0;
                         scanDialog->setBusy(isIndeterminate);

                         if(!isIndeterminate) {
                             scanDialog->setValue(progress.percentage());
                         }
                         if(!progress.file.isEmpty()) {
                             scanDialog->setText(tr("Current file") + ":\n"_L1 + progress.file);
                         }

                         if(progress.phase == ScanProgress::Phase::Finished) {
                             scanDialog->close();
                         }
                     });
}

void GuiApplication::setupScanMenu()
{
    m_selectionController->registerTrackContextSubmenu(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::TrackSelection,
        Constants::Menus::Context::Tagging, tr("Tagging"), Constants::Menus::Context::TrackFinalSeparator);

    auto* rescanAction        = new QAction(tr("Reload tags from files"), m_mainWindow.get());
    auto* rescanChangedAction = new QAction(tr("Reload tags from modified files"), m_mainWindow.get());

    rescanAction->setStatusTip(tr("Replace tags in selected tracks with tags from the files"));
    rescanChangedAction->setStatusTip(tr("Replace tags in selected tracks with tags from the files if modified"));

    auto rescan = [this](const bool onlyModified) {
        if(m_selectionController->hasTracks()) {
            const auto tracks = m_selectionController->selectedTracks();
            rescanTracks(tracks, onlyModified);
        }
    };

    QObject::connect(rescanAction, &QAction::triggered, m_mainWindow.get(), [rescan] { rescan(false); });
    QObject::connect(rescanChangedAction, &QAction::triggered, m_mainWindow.get(), [rescan] { rescan(true); });

    m_selectionController->registerTrackContextAction(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::Tagging, "Tracks.ReloadTags",
        rescanAction->text(), [this, rescanAction](QMenu* menu, const TrackSelection&) {
            rescanAction->setEnabled(m_selectionController->hasTracks());
            menu->addAction(rescanAction);
        });
    m_selectionController->registerTrackContextAction(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::Tagging, "Tracks.ReloadModifiedTags",
        rescanChangedAction->text(), [this, rescanChangedAction](QMenu* menu, const TrackSelection&) {
            rescanChangedAction->setEnabled(m_selectionController->hasTracks());
            menu->addAction(rescanChangedAction);
        });
    m_selectionController->registerTrackContextSeparator(this, TrackContextMenuArea::Track,
                                                         Constants::Menus::Context::Tagging,
                                                         Constants::Menus::Context::TaggingReloadSeparator);
}

void GuiApplication::setupArtworkMenu()
{
    auto* viewArtwork = new QAction(tr("View full size"), this);
    viewArtwork->setStatusTip(tr("View the artwork for the selected track at full size"));

    auto* command = m_actionManager->registerAction(viewArtwork, Constants::Actions::ViewArtwork);
    command->setCategories({tr("Tracks"), tr("Artwork")});

    QObject::connect(viewArtwork, &QAction::triggered, this, [this] {
        const auto* selection = m_selectionController->selectedSelection();
        if(!selection) {
            return;
        }

        if(selection->tracks.empty()) {
            return;
        }

        const Track& track = selection->tracks.front();
        auto* dialog       = new ArtworkViewerDialog(track, m_coverRepository->trackCover(track), m_mainWindow.get());
        dialog->show();

        m_coverRepository->trackCoverOriginal(track).then(dialog, [dialog](const QPixmap& cover) {
            if(!cover.isNull()) {
                dialog->setCover(cover);
            }
        });
    });

    m_selectionController->registerTrackContextAction(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::Artwork, Constants::Actions::ViewArtwork,
        viewArtwork->text(),
        [viewArtwork](QMenu* menu, const TrackSelection& selection) {
            viewArtwork->setEnabled(!selection.tracks.empty());
            menu->addAction(viewArtwork);
        },
        Constants::Actions::SearchArtwork);
}

void GuiApplication::setupPlaybackStatisticsMenu()
{
    auto updateLoved = [this](const std::optional<bool> loved) {
        auto tracks = m_selectionController->selectedTracks();
        if(tracks.empty()) {
            return;
        }

        const bool newLoved = loved.value_or(!std::ranges::all_of(tracks, &Track::isLoved));
        for(auto& track : tracks) {
            track.setLoved(newLoved);
        }
        m_core->library()->updateTrackStats(tracks, Track::Stat::Loved);
    };

    auto registerAction = [this, updateLoved](const QString& text, const QString& description, const char* icon,
                                              const Id& id, const std::optional<bool> loved) {
        auto* action  = new QAction(text, m_mainWindow.get());
        auto* command = m_actionManager->registerAction(action, id);
        Gui::setThemeIcon(action, icon);
        command->setCategories({tr("Tracks"), tr("Playback Statistics")});
        command->setDescription(description);

        QObject::connect(action, &QAction::triggered, m_mainWindow.get(), [updateLoved, loved] { updateLoved(loved); });

        m_selectionController->registerTrackContextAction(
            this, TrackContextMenuArea::Track, Constants::Menus::Context::TrackSelection, id, action->text(),
            [action](QMenu* menu, const TrackSelection& selection) {
                action->setEnabled(!selection.tracks.empty());
                menu->addAction(action);
            },
            Constants::Actions::SearchForSame);
    };

    registerAction(tr("Toggle loved"), tr("Toggle Loved for selected tracks"), Constants::Icons::Love,
                   Constants::Actions::ToggleLove, {});
    registerAction(tr("Love"), tr("Love selected tracks"), Constants::Icons::Love, Constants::Actions::LoveTracks,
                   true);
    registerAction(tr("Unlove"), tr("Unlove selected tracks"), Constants::Icons::Unlove,
                   Constants::Actions::UnloveTracks, false);

    m_selectionController->registerTrackContextSeparator(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::TrackSelection,
        ContextMenuIds::TrackSelection::FileActionsSeparator, Constants::Actions::SearchForSame);
}

void GuiApplication::setupConvertMenu()
{
    auto* convertAction  = new QAction(tr("Converter setup…"), m_mainWindow.get());
    auto* convertCommand = m_actionManager->registerAction(convertAction, Constants::Actions::Convert);
    convertCommand->setCategories({tr("Tracks"), tr("Convert")});
    QObject::connect(convertAction, &QAction::triggered, m_mainWindow.get(), [this] {
        if(m_selectionController->hasTracks()) {
            m_conversionController->showSetup(m_selectionController->selectedTracks());
        }
    });

    m_defaultConversionAction = new QAction(tr("Using default settings"), m_mainWindow.get());
    m_defaultConversionCommand
        = m_actionManager->registerAction(m_defaultConversionAction, Constants::Actions::ConvertDefault);
    m_defaultConversionCommand->setCategories({tr("Tracks"), tr("Convert")});
    m_defaultConversionCommand->setDescription(tr("Convert using default settings"));
    m_defaultConversionCommand->action()->setShortcutVisibleInContextMenu(true);
    QObject::connect(m_defaultConversionAction, &QAction::triggered, this,
                     [this] { startDefaultConversion(m_selectionController->selectedTracks()); });

    m_lastUsedConversionAction = new QAction(tr("Repeat last conversion"), m_mainWindow.get());
    m_lastUsedConversionCommand
        = m_actionManager->registerAction(m_lastUsedConversionAction, Constants::Actions::ConvertLastUsed);
    m_lastUsedConversionCommand->setCategories({tr("Tracks"), tr("Convert")});
    m_lastUsedConversionCommand->action()->setShortcutVisibleInContextMenu(true);
    QObject::connect(m_lastUsedConversionAction, &QAction::triggered, this,
                     [this] { startLastUsedConversion(m_selectionController->selectedTracks()); });

    refreshConversionPresetActions();
    QObject::connect(m_conversionController, &ConversionController::conversionPresetsChanged, this,
                     &GuiApplication::refreshConversionPresetActions);

    m_selectionController->registerTrackContextDynamicSubmenu(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::TrackSelection,
        Constants::Menus::Context::Convert, tr("Convert"),
        [this](QMenu* menu, const TrackSelection& selection) {
            const TrackList tracks = selection.tracks;
            refreshConversionPresetActions();

            menu->addAction(m_defaultConversionCommand->action());
            menu->addAction(m_lastUsedConversionCommand->action());

            if(!m_conversionPresetActions.empty()) {
                menu->addSeparator();
            }

            for(const ConversionPresetAction& presetAction : m_conversionPresetActions) {
                menu->addAction(presetAction.command->action());
            }

            menu->addSeparator();
            QAction* setupAction = menu->addAction(tr("Custom conversion…"));
            setupAction->setEnabled(!tracks.empty());
            QObject::connect(setupAction, &QAction::triggered, this,
                             [this, tracks] { m_conversionController->showSetup(tracks); });
        },
        Constants::Menus::Context::TrackFinalSeparator);
}

void GuiApplication::refreshConversionPresetActions()
{
    const auto presets = ConverterSettings::conversionPresets();

    std::erase_if(m_conversionPresetActions, [this, &presets](const ConversionPresetAction& presetAction) {
        const bool removed = std::ranges::none_of(presets, [&presetAction](const StoredConversionPreset& preset) {
            return preset.preset.id == presetAction.presetId;
        });
        if(removed && presetAction.action) {
            m_actionManager->unregisterAction(presetAction.action, conversionPresetActionId(presetAction.presetId));
            presetAction.action->deleteLater();
        }
        return removed;
    });

    for(const StoredConversionPreset& preset : presets) {
        if(preset.preset.id.isEmpty()) {
            continue;
        }

        const auto existing
            = std::ranges::find(m_conversionPresetActions, preset.preset.id, &ConversionPresetAction::presetId);
        if(existing != m_conversionPresetActions.end()) {
            existing->action->setText(preset.name);
            existing->command->setDescription(tr("Convert using preset %1").arg(preset.name));
            continue;
        }

        auto* action  = new QAction(preset.name, m_mainWindow.get());
        const Id id   = conversionPresetActionId(preset.preset.id);
        auto* command = m_actionManager->registerAction(action, id);
        command->setCategories({tr("Tracks"), tr("Convert")});
        command->setDescription(tr("Convert using preset %1").arg(preset.name));
        command->setAttribute(ProxyAction::UpdateText);
        command->action()->setShortcutVisibleInContextMenu(true);

        QObject::connect(action, &QAction::triggered, this, [this, presetId = preset.preset.id] {
            const auto currentPresets = ConverterSettings::conversionPresets();
            const auto current        = std::ranges::find(
                currentPresets, presetId, [](const StoredConversionPreset& stored) { return stored.preset.id; });
            if(current != currentPresets.cend()) {
                startConversionPreset(*current, m_selectionController->selectedTracks());
            }
        });

        m_conversionPresetActions.push_back({preset.preset.id, action, command});
    }

    if(m_defaultConversionAction) {
        const auto encoders = m_core->audioEncoderRegistry()->availableEncoders();
        const auto encoder  = ConverterSettings::findDefaultEncoderProfile(encoders, &AudioEncoderInfo::id);
        m_defaultConversionAction->setEnabled(encoder != encoders.cend());
    }
    if(m_lastUsedConversionAction) {
        m_lastUsedConversionAction->setEnabled(ConverterSettings::lastUsedConversionPreset().has_value());
    }
}

void GuiApplication::setupUtilitiesMenu()
{
    m_selectionController->registerTrackContextSubmenu(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::TrackSelection,
        Constants::Menus::Context::Utilities, tr("Utilities"), Constants::Menus::Context::TrackFinalSeparator);

    auto* verifyIntegrity = new QAction(tr("Verify integrity"), m_mainWindow.get());
    verifyIntegrity->setStatusTip(tr("Decode the selected tracks and report file or checksum errors"));
    auto* integrityCommand = m_actionManager->registerAction(verifyIntegrity, Constants::Actions::VerifyIntegrity);
    integrityCommand->setCategories({tr("Tracks"), tr("Utilities")});
    integrityCommand->action()->setShortcutVisibleInContextMenu(true);
    QObject::connect(verifyIntegrity, &QAction::triggered, this,
                     [this] { m_verificationController->verifyIntegrity(m_selectionController->selectedTracks()); });

    auto* verifyAccurateRip = new QAction(tr("Verify album with AccurateRip"), m_mainWindow.get());
    verifyAccurateRip->setStatusTip(tr("Verify all tracks from one complete lossless CD rip against AccurateRip"));
    auto* accurateRipCommand
        = m_actionManager->registerAction(verifyAccurateRip, Constants::Actions::VerifyAccurateRip);
    accurateRipCommand->setCategories({tr("Tracks"), tr("Utilities")});
    accurateRipCommand->action()->setShortcutVisibleInContextMenu(true);
    QObject::connect(verifyAccurateRip, &QAction::triggered, this,
                     [this] { m_verificationController->verifyAccurateRip(m_selectionController->selectedTracks()); });

    m_selectionController->registerTrackContextAction(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::Utilities, Constants::Actions::VerifyIntegrity,
        verifyIntegrity->text(), [verifyIntegrity](QMenu* menu, const TrackSelection& selection) {
            verifyIntegrity->setEnabled(!selection.tracks.empty());
            menu->addAction(verifyIntegrity);
        });
    m_selectionController->registerTrackContextAction(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::Utilities, Constants::Actions::VerifyAccurateRip,
        verifyAccurateRip->text(), [verifyAccurateRip](QMenu* menu, const TrackSelection& selection) {
            verifyAccurateRip->setEnabled(AccurateRip::prepareAlbumTracks(selection.tracks).has_value());
            menu->addAction(verifyAccurateRip);
        });
    m_selectionController->registerTrackContextSeparator(this, TrackContextMenuArea::Track,
                                                         Constants::Menus::Context::Utilities,
                                                         Constants::Menus::Context::UtilitiesVerifySeparator);

    auto* resetStatistics = new QAction(tr("Reset track statistics…"), m_mainWindow.get());
    auto* resetCommand    = m_actionManager->registerAction(resetStatistics, "Tracks.ResetPlaybackStatistics");
    resetCommand->setCategories({tr("Tracks"), tr("Playback Statistics")});
    QObject::connect(resetStatistics, &QAction::triggered, this, [this] {
        TrackStatisticsDialog::openReset(m_core->library(), m_core->settingsManager(),
                                         m_selectionController->selectedTracks(), m_mainWindow.get());
    });
    m_selectionController->registerTrackContextAction(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::Utilities, "Tracks.ResetPlaybackStatistics",
        resetStatistics->text(), [resetStatistics](QMenu* menu, const TrackSelection& selection) {
            resetStatistics->setEnabled(!selection.tracks.empty());
            menu->addAction(resetStatistics);
        });
}

void GuiApplication::startConversionPreset(const StoredConversionPreset& stored, const TrackList& tracks)
{
    if(tracks.empty()) {
        return;
    }

    QString askFolder;
    if(stored.preset.destination.mode == DestinationMode::Ask) {
        askFolder = QFileDialog::getExistingDirectory(m_mainWindow.get(), tr("Choose destination"), QDir::homePath());
        if(askFolder.isEmpty()) {
            return;
        }
    }

    StoredConversionPreset lastUsed{stored};
    lastUsed.name        = u"[last used]"_s;
    lastUsed.preset.name = lastUsed.name;
    ConverterSettings::setLastUsedConversionPreset(lastUsed);
    if(m_lastUsedConversionAction) {
        m_lastUsedConversionAction->setEnabled(true);
    }

    ConversionJob job{.tracks = tracks, .preset = stored.preset};
    m_conversionController->start({
        .job                = std::move(job),
        .askFolder          = std::move(askFolder),
        .showReport         = stored.showReport,
        .showOutputFiles    = stored.showOutputFiles,
        .sourceObserver     = {},
        .completion         = {},
        .writeCueSheet      = stored.writeCueSheet,
        .embedCueSheet      = stored.embedCueSheet,
        .transferReplayGain = stored.transferReplayGain,
        .actions            = stored.actions,
    });
}

void GuiApplication::startDefaultConversion(const TrackList& tracks)
{
    const auto encoders = m_core->audioEncoderRegistry()->availableEncoders();
    const auto encoder  = ConverterSettings::findDefaultEncoderProfile(encoders, &AudioEncoderInfo::id);
    if(encoder == encoders.cend()) {
        return;
    }

    StoredConversionPreset preset;
    preset.name                   = u"[default]"_s;
    preset.preset.name            = preset.name;
    preset.preset.encoder.profile = encoder->profile;

    const auto storedProfiles  = ConverterSettings::encoderProfiles();
    const auto profileOverride = std::ranges::find_if(storedProfiles, [&encoder](const StoredEncoderProfile& stored) {
        return stored.overridesBuiltIn && stored.baseEncoderId == encoder->id;
    });
    if(profileOverride != storedProfiles.cend()) {
        preset.preset.encoder.profile
            = ConverterSettings::applyStoredEncoderProfile(std::move(preset.preset.encoder.profile), *profileOverride);
    }

    startConversionPreset(preset, tracks);
}

void GuiApplication::startLastUsedConversion(const TrackList& tracks)
{
    if(const auto preset = ConverterSettings::lastUsedConversionPreset()) {
        startConversionPreset(*preset, tracks);
    }
}

void GuiApplication::showConvertedFiles(const TrackList& tracks)
{
    if(tracks.empty()) {
        return;
    }

    auto* dialog = new QDialog(m_mainWindow.get());
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Converter Output"));
    dialog->resize(800, 480);

    auto* view
        = PlaylistWidget::createDetachedTracks(m_actionManager, &m_playlistInteractor, m_selectionController.get(),
                                               &m_coverProvider, m_core, m_styleProvider, tracks, dialog);

    auto* layout = new QVBoxLayout(dialog);
    layout->setContentsMargins({});
    layout->addWidget(view);

    const FyStateSettings savedSettings;
    const QJsonObject savedState = savedSettings.value(ConverterOutputState).toJsonObject();
    if(!savedState.isEmpty()) {
        view->loadLayoutData(savedState);
        if(const QByteArray geometry = QByteArray::fromBase64(savedState.value("Geometry"_L1).toString().toUtf8());
           !geometry.isEmpty()) {
            dialog->restoreGeometry(geometry);
        }
    }

    QObject::connect(dialog, &QDialog::finished, dialog, [dialog, view] {
        QJsonObject outputState;
        view->saveLayoutData(outputState);
        outputState["Geometry"_L1] = QString::fromUtf8(dialog->saveGeometry().toBase64());

        FyStateSettings outputSettings;
        outputSettings.setValue(ConverterOutputState, outputState);
    });

    view->finalise();
    dialog->show();
}

void GuiApplication::close()
{
    if(m_mainWindow->isVisible()) {
        m_mainWindow->close();
    }
    else {
        m_mainWindow->exit();
    }
}

void GuiApplication::changeVolume(double delta) const
{
    if(!m_settings->value<Settings::Core::VolumeControlEnabled>()) {
        return;
    }

    static constexpr double MinVolumeDb = -60.0;

    const double volume = m_settings->value<Settings::Core::OutputVolume>();
    if(delta == 0.0 || (volume <= 0.0 && delta < 0.0)) {
        return;
    }

    const double currentDb = volume > 0.0 ? Audio::volumeToDb(volume) : MinVolumeDb;
    const double newDb     = currentDb + delta;
    const double newVolume = delta < 0.0 && newDb <= MinVolumeDb ? 0.0 : Audio::dbToVolume(newDb);

    m_settings->set<Settings::Core::OutputVolume>(newVolume);
}

void GuiApplication::mute() const
{
    if(!m_settings->value<Settings::Core::VolumeControlEnabled>()) {
        return;
    }

    const double volume = m_settings->value<Settings::Core::OutputVolume>();
    if(volume > 0.0) {
        m_settings->set<Settings::Core::Internal::MuteVolume>(volume);
        m_settings->set<Settings::Core::OutputVolume>(0.0);
    }
    else {
        m_settings->set<Settings::Core::OutputVolume>(m_settings->value<Settings::Core::Internal::MuteVolume>());
    }
}

void GuiApplication::setStyle()
{
    const auto currStyle = m_settings->value<Settings::Gui::Style>();

    QStyle* style{nullptr};
    if(currStyle.compare("fooyin"_L1, Qt::CaseInsensitive) == 0) {
        const auto theme      = m_settings->value<Settings::Gui::CustomTheme>().value<FyTheme>();
        const auto appearance = resolveThemeAppearance(theme.appearance);
        if(!appearance) {
            qCWarning(GUI_APP) << "Invalid theme appearance:" << appearance.error();
        }
        style = new FooyinStyle(appearance.value_or(ThemeAppearance{}));
    }
    else {
        style = QStyleFactory::create(currStyle);
    }

    if(!style) {
        style = QStyleFactory::create(m_settings->value<Settings::Gui::Internal::SystemStyle>());
    }

    if(style) {
        if(Gui::styleName(style).compare("windows11"_L1, Qt::CaseInsensitive) == 0) {
            style = new NativeStyle(style);
        }
        m_selectedStyle = style;
        QApplication::setStyle(style);
        m_selectedStyle = QApplication::style();
    }
}

void GuiApplication::updateColourScheme() const
{
#ifdef Q_OS_WIN
    const auto* style = QApplication::style();
    const bool useDarkMode
        = style && Gui::styleSupportsDarkMode(Gui::styleName(style)) && m_settings->value<Settings::Gui::DarkMode>();
    QGuiApplication::styleHints()->setColorScheme(useDarkMode ? Qt::ColorScheme::Dark : Qt::ColorScheme::Unknown);
#endif
}

void GuiApplication::scheduleThemeUpdate(bool refreshSystemBaseline)
{
    m_refreshSystemBaseline = m_refreshSystemBaseline || refreshSystemBaseline;

    if(m_applyingTheme) {
        m_themeUpdatePending = true;
        return;
    }

    m_themeUpdateTimer.start(ThemeUpdateDelayMs, this);
}

void GuiApplication::applyTheme()
{
    if(std::exchange(m_applyingTheme, true)) {
        m_themeUpdatePending = true;
        return;
    }

    bool refreshSystemBaseline = std::exchange(m_refreshSystemBaseline, false);
    if(!m_settings->value<Settings::Gui::Style>().isEmpty() && QApplication::style() != m_selectedStyle) {
        setStyle();
        refreshSystemBaseline = true;
    }

    if(refreshSystemBaseline) {
        QApplication::setFont(QFont{});
        QApplication::setPalette(QPalette{});
    }
    else {
        QApplication::setFont(m_settings->value<Settings::Gui::Internal::SystemFont>().value<QFont>());
        QApplication::setPalette(m_settings->value<Settings::Gui::Internal::SystemPalette>().value<QPalette>());
    }

    QTimer::singleShot(ThemeUpdateDelayMs, this, [this] {
        const auto systemFont = QApplication::font();
        m_settings->set<Settings::Gui::Internal::SystemFont>(systemFont);

        const auto currTheme = m_settings->value<Settings::Gui::CustomTheme>().value<FyTheme>();
        if(currTheme.fonts.contains(QString{})) {
            QApplication::setFont(currTheme.fonts.value(QString{}));
        }

        const auto fontEntries = m_themeRegistry->fontEntries();
        for(const auto& className : fontEntries | std::views::keys) {
            if(!className.isEmpty()) {
                QApplication::setFont(m_themeRegistry->resolveFont(className, currTheme, systemFont),
                                      className.toUtf8().constData());
            }
        }

        for(const auto& [className, font] : Utils::asRange(currTheme.fonts)) {
            if(!className.isEmpty() && !fontEntries.contains(className)) {
                QApplication::setFont(font, className.toUtf8().constData());
            }
        }

        const auto systemPalette = QApplication::palette();
        m_settings->set<Settings::Gui::Internal::SystemPalette>(systemPalette);

        auto newPalette{systemPalette};
        if(const auto* style = QApplication::style(); style && Gui::styleSupportsCustomPalette(Gui::styleName(style))) {
            for(const auto& [key, colour] : Utils::asRange(currTheme.colours)) {
                newPalette.setColor(key.group, key.role, colour);
            }
        }

        m_themePalette = newPalette;
        newPalette     = m_artworkPaletteController->palette(m_themePalette);
        QApplication::setPalette(newPalette);
        QPixmapCache::clear();

        QMetaObject::invokeMethod(this, [this, newPalette] { publishAppStyle(newPalette); }, Qt::QueuedConnection);
    });
}

void GuiApplication::updateArtworkPalette()
{
    if(m_applyingTheme) {
        m_themeUpdatePending = true;
        return;
    }

    const auto resolvedStyle = m_settings->value<Settings::Gui::ResolvedAppStyle>().value<ResolvedAppStyle>();
    if(resolvedStyle.revision == 0) {
        return;
    }

    const auto palette = m_artworkPaletteController->palette(m_themePalette);
    if(palette == resolvedStyle.palette) {
        return;
    }

    m_applyingTheme = true;
    QApplication::setPalette(palette);
    QPixmapCache::clear();

    QMetaObject::invokeMethod(this, [this, palette] { publishAppStyle(palette); }, Qt::QueuedConnection);
}

void GuiApplication::publishAppStyle(const QPalette& palette)
{
    ResolvedAppStyle resolvedStyle;
    resolvedStyle.palette     = palette;
    resolvedStyle.defaultFont = QApplication::font();
    resolvedStyle.revision    = ++m_resolvedAppStyleRevision;

    const auto styleFonts = m_themeRegistry->fontEntries();
    for(const auto& className : styleFonts | std::views::keys) {
        if(!className.isEmpty()) {
            resolvedStyle.classFonts.insert(className, QApplication::font(className.toUtf8().constData()));
        }
    }

    m_settings->set<Settings::Gui::ResolvedAppStyle>(QVariant::fromValue(resolvedStyle));
    m_applyingTheme = false;

    if(std::exchange(m_themeUpdatePending, false)) {
        scheduleThemeUpdate();
    }
}

void GuiApplication::handleSystemThemeChanged()
{
    if(m_applyingTheme
       && (m_settings->value<Settings::Gui::Style>().isEmpty() || QApplication::style() == m_selectedStyle)) {
        return;
    }

    scheduleThemeUpdate(true);
}

bool GuiApplication::setIconTheme() const
{
    const auto [primaryTheme, fallbackTheme] = resolveIconThemes(m_settings);
    return Gui::setThemeIconOverrides(primaryTheme, fallbackTheme,
                                      static_cast<IconThemeOption>(m_settings->value<Settings::Gui::IconTheme>())
                                          == IconThemeOption::AutoDetect);
}

void GuiApplication::updateApplicationIcon()
{
    Gui::setApplicationIconOption(
        static_cast<Gui::ApplicationIconOption>(m_settings->value<Settings::Gui::ApplicationIcon>()),
        m_settings->value<Settings::Gui::CustomApplicationIcon>());
    const QIcon icon = Gui::applicationIcon();

    qApp->setWindowIcon(icon);
    m_mainWindow->setWindowIcon(icon);
    if(auto* settingsDialog = m_settings->settingsDialog()) {
        settingsDialog->setWindowIcon(icon);
    }
    m_helpMenu->refreshApplicationIcon();
    if(m_trayIcon) {
        m_trayIcon->refreshIcon();
    }
}

void GuiApplication::refreshThemeIcons()
{
    Gui::refreshThemeIcons(m_actionManager);

    for(const Command* command : m_actionManager->commands()) {
        Gui::refreshThemeIcon(command ? command->action() : nullptr);
    }

    Gui::refreshThemeIcons(this);

    const auto widgets = QApplication::topLevelWidgets();
    for(QWidget* widget : widgets) {
        Gui::refreshThemeIcons(widget);
    }
}

void GuiApplication::refreshAutoDetectedIconTheme() const
{
    if(static_cast<IconThemeOption>(m_settings->value<Settings::Gui::IconTheme>()) != IconThemeOption::AutoDetect) {
        return;
    }

    if(!setIconTheme()) {
        return;
    }

    QPixmapCache::clear();
    m_settings->refresh<Settings::Gui::IconTheme>();
}

void GuiApplication::registerLayouts()
{
    const QDir directory{u":/layouts"_s};
    const auto filenames = directory.entryList({u"*.fyl"_s}, QDir::Files, QDir::Name);
    for(const auto& filename : filenames) {
        const QString path = directory.filePath(filename);
        QFile file{path};
        if(!file.open(QIODevice::ReadOnly)) {
            qCWarning(GUI_APP) << "Failed to open built-in layout:" << path << file.errorString();
            continue;
        }

        const FyLayout layout{file.readAll()};
        if(!layout.isValid()) {
            qCWarning(GUI_APP) << "Invalid built-in layout:" << path;
            continue;
        }

        m_layoutProvider->registerLayout(layout);
    }
}

void GuiApplication::checkTracksNeedUpdate() const
{
    const auto libraryOutOfDate = [this](int threshold) -> bool {
        const int prev = m_core->database()->previousRevision();
        const int curr = m_core->database()->currentRevision();
        return prev > 0 && prev < threshold && curr >= threshold;
    };

    if(m_library->hasLibrary()) {
        if(libraryOutOfDate(7)     /* changed codec storage type */
           || libraryOutOfDate(11) /* removed ReplayGain data in extra tags */
           || libraryOutOfDate(13) /* added more tech fields */
           || libraryOutOfDate(17) /* added file creation date */) {
            showNeedReloadMessage();
        }
    }
}

void GuiApplication::showNeedReloadMessage() const
{
    QMessageBox message;
    message.setIcon(QMessageBox::Warning);
    message.setText(tr("Reload Required"));
    message.setInformativeText(
        tr("Due to a database change, tracks should be reloaded from disk to update their saved metadata."));

    message.addButton(QMessageBox::Ok);
    if(auto* button = message.button(QMessageBox::Ok)) {
        button->setText(tr("Reload Now"));
    }

    const QPushButton* okButton = message.addButton(tr("OK"), QMessageBox::ActionRole);
    message.setDefaultButton(QMessageBox::Ok);

    message.exec();

    if(message.clickedButton() != okButton) {
        m_library->rescanAll();
    }
}

void GuiApplication::showScriptEditor()
{
    auto* scriptEditor = new ScriptEditor(m_core->corePluginContext(), m_selectionController.get(), m_mainWindow.get());
    scriptEditor->setAttribute(Qt::WA_DeleteOnClose);
    scriptEditor->show();
}

void GuiApplication::showSearchPlaylistDialog()
{
    if(m_settings->value<Settings::Gui::PlaylistIntegratedSearch>() && focusIntegratedPlaylistSearch()) {
        return;
    }

    auto* coverProvider = new CoverProvider(m_coverRepository, this);
    auto* search = new SearchDialog(m_actionManager, &m_playlistInteractor, coverProvider, m_core, m_styleProvider,
                                    m_selectionController.get(), SearchDialog::Target::Playlist, m_mainWindow.get());
    search->setAttribute(Qt::WA_DeleteOnClose);
    coverProvider->setParent(search);

    search->show();
}

void GuiApplication::showSearchLibraryDialog(const QString& searchText)
{
    auto* coverProvider = new CoverProvider(m_coverRepository, this);
    auto* search = new SearchDialog(m_actionManager, &m_playlistInteractor, coverProvider, m_core, m_styleProvider,
                                    m_selectionController.get(), SearchDialog::Target::Library, m_mainWindow.get());
    search->setAttribute(Qt::WA_DeleteOnClose);
    coverProvider->setParent(search);

    if(!searchText.isEmpty()) {
        search->setSearch(searchText);
    }

    search->show();
}

void GuiApplication::handleSearchRequest(const QString& name, const QString& query, bool newPlaylist)
{
    if(!newPlaylist) {
        showSearchLibraryDialog(query);
        return;
    }

    const auto options = TrackQueryFilter::defaultSearchOptions();
    Utils::asyncExec([query, options, tracks = m_library->libraryTracks()] {
        TrackQueryFilter filter{options};
        return filter.filter(query, tracks);
    }).then(m_searchActions.get(), [this, name](const TrackList& tracks) {
        if(auto* playlist = m_playlistHandler->createNewPlaylist(name, tracks)) {
            m_playlistController->changeCurrentPlaylist(playlist);
        }
    });
}

void GuiApplication::showLibraryTracks(const TrackList& tracks, const QString& title)
{
    auto* coverProvider = new CoverProvider(m_coverRepository, this);
    auto* search = new SearchDialog(m_actionManager, &m_playlistInteractor, coverProvider, m_core, m_styleProvider,
                                    m_selectionController.get(), tracks, title, m_mainWindow.get());
    search->setAttribute(Qt::WA_DeleteOnClose);
    coverProvider->setParent(search);

    search->show();
}

void GuiApplication::showPlaybackQueue()
{
    if(m_playbackQueueWidget) {
        m_playbackQueueWidget->show();
        m_playbackQueueWidget->raise();
        m_playbackQueueWidget->activateWindow();
        return;
    }

    m_playbackQueueWidget = new QueueViewer(m_core, m_actionManager, &m_playlistInteractor, m_selectionController.get(),
                                            m_coverRepository);
    m_playbackQueueWidget->setAttribute(Qt::WA_DeleteOnClose);
    m_playbackQueueWidget->finalise();

    m_playbackQueueWidget->show();
    m_playbackQueueWidget->raise();
    m_playbackQueueWidget->activateWindow();
}

void GuiApplication::showPlaylistManager()
{
    if(m_playlistManagerWidget) {
        m_playlistManagerWidget->show();
        m_playlistManagerWidget->raise();
        m_playlistManagerWidget->activateWindow();
        return;
    }

    m_playlistManagerWidget
        = new PlaylistManagerWidget(m_actionManager, m_playlistController.get(), &m_playlistInteractor,
                                    m_selectionController.get(), m_coverRepository, m_settings);
    m_playlistManagerWidget->setAttribute(Qt::WA_DeleteOnClose);
    m_playlistManagerWidget->finalise();

    QObject::connect(m_playlistManagerWidget, &PlaylistManagerWidget::savePlaylistRequested, this,
                     &GuiApplication::savePlaylist);
    QObject::connect(m_playlistManagerWidget, &PlaylistManagerWidget::newAutoPlaylistRequested, this,
                     &GuiApplication::createNewAutoPlaylist);
    QObject::connect(m_playlistManagerWidget, &PlaylistManagerWidget::editAutoPlaylistRequested, this,
                     &GuiApplication::editAutoPlaylist);

    m_playlistManagerWidget->show();
    m_playlistManagerWidget->raise();
    m_playlistManagerWidget->activateWindow();
}

bool GuiApplication::focusIntegratedPlaylistSearch() const
{
    const auto playlists = m_editableLayout->findWidgetsByType<PlaylistWidget>();
    for(auto* playlist : playlists) {
        if(playlist && playlist->isVisibleTo(m_mainWindow.get()) && playlist->openIntegratedSearch()) {
            return true;
        }
    }

    return false;
}

void GuiApplication::focusSearchBar() const
{
    const auto searchBars = m_editableLayout->findWidgetsByType<SearchWidget>();
    for(auto* searchBar : searchBars) {
        if(searchBar && searchBar->isVisibleTo(m_mainWindow.get())) {
            searchBar->setFocus(Qt::ShortcutFocusReason);
            return;
        }
    }
}

void GuiApplication::showQuickSearch() const
{
    auto* searchBar = new SearchWidget(m_searchController, m_playlistController.get(), m_library,
                                       m_core->libraryManager(), m_settings);
    searchBar->setAttribute(Qt::WA_DeleteOnClose);
    searchBar->setWindowTitle(SearchWidget::tr("Quick Search"));
    searchBar->show();
}

void GuiApplication::showPropertiesDialog(const TrackList& tracks) const
{
    if(!tracks.empty()) {
        m_propertiesDialog->show(tracks);
    }
}

void GuiApplication::showEngineError(const QString& error) const
{
    if(error.isEmpty()) {
        return;
    }

    QMessageBox message;
    message.setIcon(QMessageBox::Warning);
    message.setText(tr("Playback Error"));
    message.setInformativeText(error);

    message.addButton(QMessageBox::Ok);

    message.exec();
}

void GuiApplication::showMessage(const QString& title, const Track& track) const
{
    if(m_settings->value<Settings::Core::Internal::PlaylistSkipUnavailable>()) {
        m_playerController->next();
        if(m_playerController->playState() == Player::PlayState::Playing) {
            m_playerController->play();
        }
        return;
    }

    QMessageBox message;
    message.setIcon(QMessageBox::Warning);
    message.setText(title);
    message.setInformativeText(track.filepath());

    message.addButton(QMessageBox::Ok);
    if(auto* button = message.button(QMessageBox::Ok)) {
        button->setText(tr("Continue"));
    }
    QPushButton* stopButton = message.addButton(tr("Stop"), QMessageBox::ActionRole);
    stopButton->setIcon(Gui::iconFromTheme(Constants::Icons::Stop));
    message.setDefaultButton(QMessageBox::Ok);

    auto* alwaysSkip = new QCheckBox(tr("Always continue playing if a track is unavailable"), &message);
    message.setCheckBox(alwaysSkip);

    message.exec();

    if(alwaysSkip->isChecked()) {
        m_settings->set<Settings::Core::Internal::PlaylistSkipUnavailable>(true);
    }

    if(message.clickedButton() == stopButton) {
        m_playerController->stop();
    }
    else {
        m_playerController->next();
        if(m_playerController->playState() == Player::PlayState::Playing) {
            m_playerController->play();
        }
    }
}

void GuiApplication::showTrackNotFoundMessage(const Track& track) const
{
    showMessage(tr("Track Not Found"), track);
}

void GuiApplication::showTrackUnreableMessage(const Track& track) const
{
    showMessage(tr("No Decoder Available"), track);
}

void GuiApplication::showMetadataLookupDialog(LookupMode mode)
{
    const auto* selection = m_selectionController->selectedSelection();
    if(!selection || selection->tracks.empty()) {
        return;
    }

    if(m_metadataLookupDialog) {
        // Start new lookup if same tracks
        if(m_metadataLookupDialog->hasSameTracks(selection->tracks)) {
            m_metadataLookupDialog->startLookup(mode);
            m_metadataLookupDialog->raise();
            m_metadataLookupDialog->activateWindow();
            return;
        }

        if(!m_metadataLookupDialog->close()) {
            m_metadataLookupDialog->raise();
            m_metadataLookupDialog->activateWindow();
            return;
        }
    }

    m_metadataLookupDialog
        = new MetadataLookupDialog(selection->tracks, m_library, m_core->audioLoader(), m_core->networkManager(),
                                   m_settings, mode, Utils::getMainWindow());
    m_metadataLookupDialog->show();
    m_metadataLookupDialog->raise();
}

void GuiApplication::showMetadataLookupByDiscToc()
{
    const auto* selection = m_selectionController->selectedSelection();
    if(selection && !Track::discTocForTracks(selection->tracks).isEmpty()) {
        showMetadataLookupDialog(LookupMode::DiscToc);
    }
}

void GuiApplication::showMetadataLookupById()
{
    const auto* selection = m_selectionController->selectedSelection();
    if(!selection) {
        return;
    }

    if(const auto mode = musicBrainzLookupMode(selection->tracks)) {
        showMetadataLookupDialog(*mode);
    }
}

void GuiApplication::createNewPlaylist() const
{
    if(auto* playlist = m_playlistHandler->createEmptyPlaylist()) {
        m_playlistController->changeCurrentPlaylist(playlist);
    }
}

AutoPlaylistDialog* GuiApplication::showAutoPlaylistDialog(Playlist* playlist)
{
    auto* dialog = new AutoPlaylistDialog(
        m_actionManager, m_library, m_playlistHandler, playlist,
        [this](QWidget* parent) {
            return PlaylistWidget::createConfigurablePreview(m_actionManager, &m_playlistInteractor,
                                                             m_selectionController.get(), &m_coverProvider, m_core,
                                                             m_styleProvider, parent);
        },
        m_mainWindow.get());
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
    return dialog;
}

void GuiApplication::addFiles()
{
    const QString audioExtensions
        = Utils::extensionsToWildcards(m_core->audioLoader()->supportedFileExtensions()).join(" "_L1);
    const QString allExtensions = u"%1 %2"_s.arg(audioExtensions, u"*.cue"_s);

    const QString allFilter   = tr("All Supported Media Files (%1)").arg(allExtensions);
    const QString filesFilter = tr("Audio Files (%1)").arg(audioExtensions);
    const QStringList filters{allFilter, filesFilter};

    FyStateSettings stateSettings;

    QUrl dir = QUrl::fromLocalFile(QDir::homePath());
    if(const auto lastPath = stateSettings.value(Settings::Gui::Internal::LastFilePath).toString();
       !lastPath.isEmpty()) {
        dir = lastPath;
    }

    const auto files = QFileDialog::getOpenFileUrls(m_mainWindow.get(), tr("Add Files"), dir, filters.join(";;"_L1),
                                                    nullptr, QFileDialog::DontResolveSymlinks);

    if(files.empty()) {
        return;
    }

    stateSettings.setValue(Settings::Gui::Internal::LastFilePath, files.front());

    m_playlistInteractor.filesToCurrentPlaylist(files);
}

void GuiApplication::addFolders()
{
    const auto dirs = QFileDialog::getExistingDirectoryUrl(m_mainWindow.get(), tr("Add Folders"), QDir::homePath(),
                                                           QFileDialog::DontResolveSymlinks);

    if(dirs.isEmpty()) {
        return;
    }

    m_playlistInteractor.filesToCurrentPlaylist({dirs});
}

void GuiApplication::addStreamUrl()
{
    TextInputDialog dialog{tr("Add Stream URL"), tr("Stream URL:"), m_mainWindow.get()};
    dialog.setPlaceholderText(u"https://"_s);
    dialog.setAcceptButtonText(tr("&Add"));
    dialog.setValidator([](const QString& text) {
        const QUrl url{text.trimmed(), QUrl::StrictMode};
        if(text.trimmed().isEmpty() || !url.isValid() || !Track::isRemotePath(url.toString())) {
            return tr("Enter a valid http:// or https:// URL.");
        }
        return QString{};
    });

    if(dialog.exec() != QDialog::Accepted) {
        return;
    }

    const QString input = dialog.text().trimmed();
    const QUrl url{input, QUrl::StrictMode};
    const QFileInfo urlInfo{url.path()};
    if(!isHlsStreamUrl(url) && m_core->playlistLoader()->parserForExtension(urlInfo.suffix().toLower())) {
        const QString playlistName = !urlInfo.completeBaseName().isEmpty() ? urlInfo.completeBaseName() : url.host();
        m_playlistInteractor.loadPlaylist({{playlistName, url}});
        return;
    }

    m_playlistInteractor.filesToCurrentPlaylist({url});
}

void GuiApplication::openFilesNow(const QList<QUrl>& urls, FileOpenAction action)
{
    const auto destination
        = static_cast<FileOpenDestination>(m_settings->value<Settings::Gui::Internal::OpenFilesDestination>());
    const bool useDefaults = action == FileOpenAction::Default;
    QList files{urls};
    QUrl fileToPlay;

    if(action != FileOpenAction::Enqueue && m_settings->value<Settings::Core::OpenFileAddDirectory>()
       && urls.size() == 1) {
        if(const QFileInfo fileInfo{urls.front().toLocalFile()}; fileInfo.isFile()) {
            QStringList extensions = Utils::extensionsToWildcards(m_core->audioLoader()->supportedFileExtensions());
            extensions.append(u"*.cue"_s);

            if(auto dirFiles = Utils::File::getUrlsInDir(QDir{fileInfo.absolutePath()}, extensions);
               !dirFiles.empty()) {
                files      = std::move(dirFiles);
                fileToPlay = urls.front();
            }
        }
    }

    if(action == FileOpenAction::Enqueue || (useDefaults && destination == FileOpenDestination::Queue)) {
        const bool replace = useDefaults && m_settings->value<Settings::Gui::Internal::OpenFilesReplaceQueue>();
        const bool play    = useDefaults && m_settings->value<Settings::Gui::Internal::OpenFilesPlayQueue>();
        m_playlistInteractor.filesToQueue(files, fileToPlay, replace, play);
        return;
    }

    QString playlistName = m_settings->value<Settings::Core::OpenFilesPlaylist>();
    bool replacePlaylist = useDefaults && m_settings->value<Settings::Core::OpenFilesSendTo>();
    if(destination == FileOpenDestination::Current || destination == FileOpenDestination::Active) {
        const auto* playlist
            = destination == FileOpenDestination::Active ? m_playlistHandler->activePlaylist() : nullptr;
        if(!playlist) {
            playlist = m_playlistController->currentPlaylist();
        }
        if(playlist && !playlist->isAutoPlaylist() && !playlist->isLocked()) {
            playlistName = playlist->name();
        }
        else {
            replacePlaylist = false;
        }
    }

    const bool play = useDefaults && m_settings->value<Settings::Core::Internal::OpenFilesStartPlayback>();
    m_playlistInteractor.filesToNewPlaylist(playlistName, files, fileToPlay, replacePlaylist, play);
}

void GuiApplication::loadPlaylist()
{
    const QString allExtensions
        = Utils::extensionsToWildcards(m_core->playlistLoader()->supportedExtensions()).join(" "_L1);
    const auto playlistFilter
        = Utils::extensionsToFilterList(m_core->playlistLoader()->supportedExtensions(), u"playlists"_s);

    const QString allFilter = tr("All Supported Playlists (%1)").arg(allExtensions);

    const QStringList filters{allFilter, playlistFilter};

    QUrl dir = QUrl::fromLocalFile(QDir::homePath());
    if(const auto lastPath = m_settings->fileValue(Settings::Gui::Internal::LastPlaylistPath).toString();
       !lastPath.isEmpty()) {
        dir = QUrl::fromLocalFile(lastPath);
    }

    const auto files = QFileDialog::getOpenFileUrls(m_mainWindow.get(), tr("Load Playlist"), dir, filters.join(";;"_L1),
                                                    nullptr, QFileDialog::DontResolveSymlinks);

    if(files.empty()) {
        return;
    }

    m_settings->fileSet(Settings::Gui::Internal::LastPlaylistPath,
                        QFileInfo(files.front().toLocalFile()).absolutePath());
    const QList info{[&files] {
        QList<QPair<QString, QUrl>> list;
        for(const QUrl& url : files) {
            list.append(qMakePair(QFileInfo(url.toLocalFile()).completeBaseName(), url));
        }
        return list;
    }()};

    m_playlistInteractor.loadPlaylist(info);
}

void GuiApplication::saveCurrentPlaylist() const
{
    auto* playlist = m_playlistController->currentPlaylist();
    savePlaylistToFile(playlist);
}

void GuiApplication::savePlaylistToFile(const Playlist* playlist) const
{
    if(!playlist || playlist->trackCount() == 0) {
        return;
    }

    const QString playlistFilter
        = Utils::extensionsToFilterList(m_core->playlistLoader()->supportedSaveExtensions(), u"files"_s);

    const QString dir = m_settings->fileValue(Settings::Gui::Internal::LastPlaylistPath, QDir::homePath()).toString();

    QFileDialog saveDialog{m_mainWindow.get(), tr("Save Playlist"), dir, playlistFilter};
    saveDialog.setAcceptMode(QFileDialog::AcceptSave);
    saveDialog.setFileMode(QFileDialog::AnyFile);
    saveDialog.setOption(QFileDialog::DontResolveSymlinks);

    const QStringList filters = playlistFilter.split(";;"_L1, Qt::SkipEmptyParts);
    if(!filters.isEmpty()) {
        saveDialog.selectNameFilter(filters.constFirst());
        if(const QString defaultSuffix = Utils::extensionFromFilter(filters.constFirst()); !defaultSuffix.isEmpty()) {
            saveDialog.setDefaultSuffix(defaultSuffix);
            saveDialog.selectFile(playlist->name() + u'.' + defaultSuffix);
        }
        QObject::connect(&saveDialog, &QFileDialog::filterSelected, &saveDialog, [&saveDialog](const QString& filter) {
            if(const QString suffix = Utils::extensionFromFilter(filter); !suffix.isEmpty()) {
                saveDialog.setDefaultSuffix(suffix);
            }
        });
    }
    else {
        saveDialog.selectFile(playlist->name());
    }

    if(saveDialog.exec() == 0) {
        return;
    }

    const QStringList selectedFiles = saveDialog.selectedFiles();
    if(selectedFiles.isEmpty()) {
        return;
    }

    const QString& file = selectedFiles.constFirst();
    if(file.isEmpty()) {
        return;
    }

    const QString extension = Utils::extensionFromFilter(saveDialog.selectedNameFilter());
    if(extension.isEmpty()) {
        return;
    }

    const QFileInfo info{file};
    m_settings->fileSet(Settings::Gui::Internal::LastPlaylistPath, info.absolutePath());

    m_core->exportPlaylist(*playlist, file, extension);
}

void GuiApplication::saveAllPlaylist() const
{
    auto* savePlaylists = new SavePlaylistsDialog(m_core, m_mainWindow.get());
    savePlaylists->setAttribute(Qt::WA_DeleteOnClose);
    savePlaylists->show();
}
} // namespace Fooyin

#include "moc_guiapplication.cpp"
