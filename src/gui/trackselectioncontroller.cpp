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

#include <gui/trackselectioncontroller.h>

#include "artwork/artworkexporter.h"
#include "contextmenuids.h"
#include "internalguisettings.h"
#include "playlist/playlistcontroller.h"

#include <core/coresettings.h>
#include <core/library/libraryutils.h>
#include <core/player/playercontroller.h>
#include <core/playlist/playlisthandler.h>
#include <core/track.h>
#include <gui/contextmenuutils.h>
#include <gui/guiconstants.h>
#include <gui/iconloader.h>
#include <gui/scripting/scriptcommandhandler.h>
#include <gui/statusevent.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/actions/proxyaction.h>
#include <utils/fileutils.h>
#include <utils/settings/settingsmanager.h>
#include <utils/utils.h>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QCoreApplication>
#include <QFileDialog>
#include <QFileInfo>
#include <QImageReader>
#include <QMainWindow>
#include <QMenuBar>
#include <QPointer>
#include <QScopedValueRollback>

#include <functional>
#include <memory>
#include <ranges>
#include <unordered_map>

using namespace Qt::StringLiterals;

constexpr auto TempSelectionPlaylist = "␟TempSelectionPlaylist␟";
constexpr auto SeparatorIdPrefix     = "separator:"_L1;

namespace Fooyin {
namespace {
enum class MenuNodeType : uint8_t
{
    Root = 0,
    Action,
    Submenu,
    Separator,
};

struct MenuNode
{
    MenuNodeType type{MenuNodeType::Root};
    QPointer<QObject> owner;
    Id id;
    QString title;
    TrackContextMenuArea area{TrackContextMenuArea::Track};
    TrackSelectionController::TrackContextMenuRenderer renderer;
    std::vector<std::unique_ptr<MenuNode>> children;
    MenuNode* parent{nullptr};
};

struct TopLevelRenderEntry
{
    const MenuNode* node{nullptr};
    bool isBoundary{false};
};

QString promptForArtworkPath(QWidget* parent)
{
    QStringList imagePatterns;
    const auto formats = QImageReader::supportedImageFormats();
    for(const QByteArray& format : formats) {
        imagePatterns.emplace_back(u"*.%1"_s.arg(QString::fromLatin1(format)));
    }

    const QString filter = QObject::tr("Images (%1)").arg(imagePatterns.join(u' '));
    return QFileDialog::getOpenFileName(parent, QObject::tr("Open Image"), QDir::homePath(), filter, nullptr,
                                        QFileDialog::DontResolveSymlinks);
}

bool canEditPlaylist(const Playlist* playlist)
{
    return playlist && !playlist->isAutoPlaylist() && !playlist->isLocked();
}
} // namespace

class TrackSelectionControllerPrivate : public QObject
{
    Q_OBJECT

public:
    struct SelectionActionState
    {
        bool addCurrent{false};
        bool addActive{false};
        bool sendCurrent{false};
        bool sendNew{false};
        bool addToQueue{false};
        bool queueNext{false};
        bool sendToQueue{false};
        bool removeFromQueue{false};
        bool openFolder{false};
        bool copyLocation{false};
        bool copyDirectoryPath{false};
        bool searchArtwork{false};
        bool extractArtwork{false};
        bool attachArtwork{false};
        bool removeArtwork{false};
        bool openProperties{false};
    };

    TrackSelectionControllerPrivate(TrackSelectionController* self, ActionManager* actionManager,
                                    AudioLoader* audioLoader, SettingsManager* settings,
                                    PlaylistController* playlistController);

    void setupBuiltInMenus();

    [[nodiscard]] MenuNode* rootForArea(TrackContextMenuArea area);

    bool registerSubmenu(QObject* owner, TrackContextMenuArea area, const Id& parentId, const Id& id,
                         const QString& title, const Id& beforeId = {});
    bool registerAction(QObject* owner, TrackContextMenuArea area, const Id& parentId, const Id& id,
                        const QString& title, const TrackSelectionController::TrackContextMenuRenderer& renderer,
                        const Id& beforeId = {});
    bool registerSeparator(QObject* owner, TrackContextMenuArea area, const Id& parentId, const Id& id = {},
                           const Id& beforeId = {});

    void renderArea(QMenu* menu, TrackContextMenuArea area, const TrackSelection& selection);
    void renderNode(QMenu* menu, const MenuNode& node, const TrackSelection& selection) const;
    void renderChildNodes(QMenu* menu, const std::vector<std::unique_ptr<MenuNode>>& nodes,
                          const TrackSelection& selection) const;
    void appendNodeInfo(const MenuNode& node, std::vector<TrackContextMenuNodeInfo>& nodes) const;
    [[nodiscard]] QStringList topLevelLayout(TrackContextMenuArea area) const;
    [[nodiscard]] std::vector<TopLevelRenderEntry> orderedRootEntries(const MenuNode& root) const;

    void refreshDisabledNodes();
    [[nodiscard]] bool isNodeDisabled(const Id& id) const;
    [[nodiscard]] static bool hasVisibleActions(const QMenu* menu);

    bool hasTracks() const;
    bool hasContextTracks() const;

    WidgetContext* contextObject(QWidget* widget) const;
    bool addContextObject(WidgetContext* context);
    void removeContextObject(WidgetContext* context);
    [[nodiscard]] bool contextHasFocus(WidgetContext* context) const;
    void updateActiveContext(QWidget* widget);

    [[nodiscard]] Playlist* actionPlaylist() const;
    void handleActions(PlaylistAction::ActionOptions options, Playlist* playlist = nullptr) const;
    void sendToNewPlaylist(PlaylistAction::ActionOptions options, const QString& playlistName) const;
    void sendToCurrentPlaylist(PlaylistAction::ActionOptions options) const;
    void addToCurrentPlaylist(bool startPlaybackIfStopped = false) const;
    void addToActivePlaylist() const;
    void addToPlaylist(const UId& playlistId, const TrackList& tracks) const;
    void addPlaylistTargets(QMenu* menu, const TrackSelection& selection,
                            const std::optional<UId>& excludedPlaylistId = {}) const;
    void startPlayback(PlaylistAction::ActionOptions options);
    void startPlayback(const TrackList& tracks, int trackIndex);
    void addToQueue() const;
    void queueNext(PlaylistAction::ActionOptions options = {}) const;
    void openFolder(const TrackSelection& selection) const;
    void copyLocation(const TrackSelection& selection) const;
    void copyDirectoryPath(const TrackSelection& selection) const;
    void searchArtwork(const TrackSelection& selection, bool quick) const;
    void extractArtwork(const TrackSelection& selection) const;
    void attachArtwork(const TrackSelection& selection, Track::Cover coverType, QWidget* parent) const;
    void removeArtwork(const TrackSelection& selection) const;
    void openProperties(const TrackSelection& selection) const;
    void sendToQueue(PlaylistAction::ActionOptions options) const;
    [[nodiscard]] QueueTracks queueTracksForSelection(const TrackSelection& selection) const;
    [[nodiscard]] bool canDequeue(const TrackSelection& selection) const;
    [[nodiscard]] bool allTracksInSameFolder(const TrackSelection& selection) const;
    [[nodiscard]] bool canWrite(const TrackSelection& selection) const;

    const TrackSelection* ambientSelection() const;
    const TrackSelection* currentSelection() const;
    const TrackSelection* selectionForContext(WidgetContext* context) const;
    bool setDisplaySelection(WidgetContext* context, const TrackSelection& selection);

    [[nodiscard]] SelectionActionState actionState(const TrackSelection* selection) const;
    [[nodiscard]] std::optional<bool> actionEnabled(const QAction* action, const SelectionActionState& state) const;
    void applyActionState(const SelectionActionState& state) const;
    void updateActionState();

    TrackSelectionController* m_self;

    ActionManager* m_actionManager;
    AudioLoader* m_audioLoader;
    SettingsManager* m_settings;
    PlaylistController* m_playlistController;
    PlaylistHandler* m_playlistHandler;

    std::unordered_map<QWidget*, WidgetContext*> m_contextWidgets;
    std::unordered_map<WidgetContext*, TrackSelection> m_contextSelection;
    std::unordered_map<const QAction*, std::function<bool(const TrackSelection&)>> m_selectionActionValidators;
    WidgetContext* m_activeContext{nullptr};
    WidgetContext* m_displayContext{nullptr};
    TrackSelection m_displaySelection;
    std::optional<TrackSelection> m_menuSelection;
    uint64_t m_menuSelectionGeneration{0};
    Playlist* m_tempPlaylist{nullptr};
    const TrackSelection* m_actionSelection{nullptr};
    const BrowsingAction* m_browsingAction{nullptr};

    MenuNode m_trackRoot;
    MenuNode m_queueRoot;
    MenuNode m_playlistRoot;
    std::unordered_map<Id, MenuNode*, Id::IdHash> m_menuNodes;
    IdSet m_disabledNodeIds;

    QAction* m_addCurrent;
    QAction* m_addActive;
    QAction* m_sendCurrent;
    QAction* m_sendNew;
    QAction* m_addToQueue;
    QAction* m_queueNext;
    QAction* m_sendToQueue;
    QAction* m_removeFromQueue;
    QAction* m_openFolder;
    QAction* m_copyLocation;
    QAction* m_copyDirectoryPath;
    QAction* m_searchArtwork;
    QAction* m_extractArtwork;
    QAction* m_attachFrontArtwork;
    QAction* m_attachBackArtwork;
    QAction* m_attachArtistArtwork;
    QAction* m_removeArtwork;
    QAction* m_openProperties;
};

TrackSelectionControllerPrivate::TrackSelectionControllerPrivate(TrackSelectionController* self,
                                                                 ActionManager* actionManager, AudioLoader* audioLoader,
                                                                 SettingsManager* settings,
                                                                 PlaylistController* playlistController)
    : QObject{self}
    , m_self{self}
    , m_actionManager{actionManager}
    , m_audioLoader{audioLoader}
    , m_settings{settings}
    , m_playlistController{playlistController}
    , m_playlistHandler{m_playlistController->playlistHandler()}
    , m_trackRoot{.type     = MenuNodeType::Root,
                  .owner    = m_self,
                  .id       = Constants::Menus::Context::TrackSelection,
                  .title    = tr("Track actions"),
                  .area     = TrackContextMenuArea::Track,
                  .renderer = {},
                  .children = {},
                  .parent   = nullptr}
    , m_queueRoot{.type     = MenuNodeType::Root,
                  .owner    = m_self,
                  .id       = Constants::Menus::Context::TrackQueue,
                  .title    = tr("Playback queue"),
                  .area     = TrackContextMenuArea::Queue,
                  .renderer = {},
                  .children = {},
                  .parent   = nullptr}
    , m_playlistRoot{.type     = MenuNodeType::Root,
                     .owner    = m_self,
                     .id       = Constants::Menus::Context::TracksPlaylist,
                     .title    = tr("Playlist actions"),
                     .area     = TrackContextMenuArea::Playlist,
                     .renderer = {},
                     .children = {},
                     .parent   = nullptr}
    , m_addCurrent{new QAction(tr("Append to current playlist"), self)}
    , m_addActive{new QAction(tr("Append to playing playlist"), self)}
    , m_sendCurrent{new QAction(tr("Replace current playlist"), self)}
    , m_sendNew{new QAction(tr("Create or replace named playlist"), self)}
    , m_addToQueue{new QAction(tr("Add to playback queue"), self)}
    , m_queueNext{new QAction(tr("Queue to play next"), self)}
    , m_sendToQueue{new QAction(tr("Replace playback queue"), self)}
    , m_removeFromQueue{new QAction(tr("Remove from playback queue"), self)}
    , m_openFolder{new QAction(tr("Open containing folder"), self)}
    , m_copyLocation{new QAction(tr("Copy file path"), self)}
    , m_copyDirectoryPath{new QAction(tr("Copy directory path"), self)}
    , m_searchArtwork{new QAction(tr("Search for artwork…"), self)}
    , m_extractArtwork{new QAction(tr("Auto-extract artwork to files"), self)}
    , m_attachFrontArtwork{new QAction(tr("Front cover…"), self)}
    , m_attachBackArtwork{new QAction(tr("Back cover…"), self)}
    , m_attachArtistArtwork{new QAction(tr("Artist picture…"), self)}
    , m_removeArtwork{new QAction(tr("Remove all artwork"), self)}
    , m_openProperties{new QAction(tr("Properties"), self)}
{
    m_menuNodes.emplace(m_trackRoot.id, &m_trackRoot);
    m_menuNodes.emplace(m_queueRoot.id, &m_queueRoot);
    m_menuNodes.emplace(m_playlistRoot.id, &m_playlistRoot);

    setupBuiltInMenus();
    refreshDisabledNodes();

    m_settings->subscribe<Settings::Gui::Internal::ContextMenuTrackDisabledSections>(
        this, &TrackSelectionControllerPrivate::refreshDisabledNodes);

    QObject::connect(m_playlistController, &PlaylistController::currentPlaylistChanged, this,
                     [this] { updateActionState(); });
    QObject::connect(m_playlistController, &PlaylistController::playlistsLoaded, this, [this] { updateActionState(); });
    QObject::connect(m_playlistHandler, &PlaylistHandler::activePlaylistChanged, this, [this] { updateActionState(); });
    QObject::connect(m_playlistHandler, &PlaylistHandler::playlistUpdated, this, [this] { updateActionState(); });
    QObject::connect(m_playlistHandler, &PlaylistHandler::playlistRenamed, this, [this] { updateActionState(); });
    QObject::connect(m_playlistHandler, &PlaylistHandler::playlistRemoved, this, [this] { updateActionState(); });

    updateActionState();
}

void TrackSelectionControllerPrivate::setupBuiltInMenus()
{
    Gui::setThemeIcon(m_addToQueue, Constants::Icons::Add);
    Gui::setThemeIcon(m_removeFromQueue, Constants::Icons::Remove);

    const QStringList tracksCategory = {tr("Tracks")};
    const QStringList queueCategory  = {tr("Tracks"), tr("Queue")};

    m_addCurrent->setStatusTip(tr("Append selected tracks to the current playlist"));
    auto* addCurrentCmd = m_actionManager->registerAction(m_addCurrent, Constants::Actions::AddToCurrent);
    addCurrentCmd->setCategories(tracksCategory);
    addCurrentCmd->setDescription(tr("Append to current playlist"));
    addCurrentCmd->setAttribute(ProxyAction::UpdateText);
    QObject::connect(m_addCurrent, &QAction::triggered, m_self, [this] { addToCurrentPlaylist(); });
    registerAction(m_self, TrackContextMenuArea::Playlist, m_playlistRoot.id, Constants::Actions::AddToCurrent,
                   m_addCurrent->text(), [this](QMenu* menu, const TrackSelection&) { menu->addAction(m_addCurrent); });

    m_addActive->setStatusTip(tr("Append selected tracks to the playing playlist"));
    auto* addActiveCmd = m_actionManager->registerAction(m_addActive, Constants::Actions::AddToActive);
    addActiveCmd->setCategories(tracksCategory);
    QObject::connect(m_addActive, &QAction::triggered, m_self, [this] { addToActivePlaylist(); });
    registerAction(m_self, TrackContextMenuArea::Playlist, m_playlistRoot.id, Constants::Actions::AddToActive,
                   m_addActive->text(), [this](QMenu* menu, const TrackSelection&) { menu->addAction(m_addActive); });

    m_sendCurrent->setStatusTip(tr("Replace contents of the current playlist with the selected tracks"));
    auto* sendCurrentCmd = m_actionManager->registerAction(m_sendCurrent, Constants::Actions::SendToCurrent);
    sendCurrentCmd->setCategories(tracksCategory);
    sendCurrentCmd->setDescription(tr("Replace current playlist"));
    sendCurrentCmd->setAttribute(ProxyAction::UpdateText);
    QObject::connect(m_sendCurrent, &QAction::triggered, m_self, [this] {
        if(const auto* selection = currentSelection()) {
            PlaylistAction::ActionOptions options{PlaylistAction::Switch};
            if(selection->playbackOnSend) {
                options |= PlaylistAction::StartPlayback;
            }
            sendToCurrentPlaylist(options);
        }
    });
    registerAction(m_self, TrackContextMenuArea::Playlist, m_playlistRoot.id, Constants::Actions::SendToCurrent,
                   m_sendCurrent->text(),
                   [this](QMenu* menu, const TrackSelection&) { menu->addAction(m_sendCurrent); });

    m_sendNew->setStatusTip(tr("Create or replace a playlist named from the selected tracks"));
    auto* sendNewCmd = m_actionManager->registerAction(m_sendNew, Constants::Actions::SendToNew);
    sendNewCmd->setCategories(tracksCategory);
    QObject::connect(m_sendNew, &QAction::triggered, m_self, [this] {
        if(const auto* selection = currentSelection()) {
            const auto options = PlaylistAction::Switch
                               | (selection->playbackOnSend ? PlaylistAction::StartPlayback : PlaylistAction::Switch);
            sendToNewPlaylist(static_cast<PlaylistAction::ActionOptions>(options), {});
        }
    });
    registerAction(m_self, TrackContextMenuArea::Playlist, m_playlistRoot.id, Constants::Actions::SendToNew,
                   m_sendNew->text(), [this](QMenu* menu, const TrackSelection&) { menu->addAction(m_sendNew); });

    m_addToQueue->setStatusTip(tr("Add the selected tracks to the playback queue"));
    auto* addQueueCmd = m_actionManager->registerAction(m_addToQueue, Constants::Actions::AddToQueue);
    addQueueCmd->setCategories(queueCategory);
    QObject::connect(m_addToQueue, &QAction::triggered, m_self, [this] {
        if(const auto* selection = m_self->selectedSelection()) {
            m_playlistController->playerController()->queueTracks(queueTracksForSelection(*selection));
            updateActionState();
        }
    });
    registerAction(m_self, TrackContextMenuArea::Queue, m_queueRoot.id, Constants::Actions::AddToQueue,
                   m_addToQueue->text(), [this](QMenu* menu, const TrackSelection&) { menu->addAction(m_addToQueue); });

    m_queueNext->setStatusTip(tr("Add the selected tracks to the front of the playback queue"));
    auto* queueNextCmd = m_actionManager->registerAction(m_queueNext, Constants::Actions::QueueNext);
    queueNextCmd->setCategories(queueCategory);
    QObject::connect(m_queueNext, &QAction::triggered, m_self, [this] {
        if(const auto* selection = m_self->selectedSelection()) {
            m_playlistController->playerController()->queueTracksNext(queueTracksForSelection(*selection));
            updateActionState();
        }
    });
    registerAction(m_self, TrackContextMenuArea::Queue, m_queueRoot.id, Constants::Actions::QueueNext,
                   m_queueNext->text(), [this](QMenu* menu, const TrackSelection&) { menu->addAction(m_queueNext); });

    m_sendToQueue->setStatusTip(tr("Replace the playback queue with the selected tracks"));
    auto* sendQueueCmd = m_actionManager->registerAction(m_sendToQueue, Constants::Actions::SendToQueue);
    sendQueueCmd->setCategories(queueCategory);
    QObject::connect(m_sendToQueue, &QAction::triggered, m_self, [this] {
        sendToQueue({});
        updateActionState();
    });
    registerAction(m_self, TrackContextMenuArea::Queue, m_queueRoot.id, Constants::Actions::SendToQueue,
                   m_sendToQueue->text(),
                   [this](QMenu* menu, const TrackSelection&) { menu->addAction(m_sendToQueue); });

    m_removeFromQueue->setStatusTip(tr("Remove the selected tracks from the playback queue"));
    auto* removeQueueCmd = m_actionManager->registerAction(m_removeFromQueue, Constants::Actions::RemoveFromQueue);
    removeQueueCmd->setCategories(queueCategory);
    QObject::connect(m_removeFromQueue, &QAction::triggered, m_self, [this] {
        if(const auto* selection = m_self->selectedSelection()) {
            m_playlistController->playerController()->dequeueTracks(queueTracksForSelection(*selection));
            updateActionState();
        }
    });
    registerAction(m_self, TrackContextMenuArea::Queue, m_queueRoot.id, Constants::Actions::RemoveFromQueue,
                   m_removeFromQueue->text(), [this](QMenu* menu, const TrackSelection& selection) {
                       if(canDequeue(selection)) {
                           menu->addAction(m_removeFromQueue);
                       }
                   });

    m_openFolder->setStatusTip(tr("Open the directory containing the selected tracks"));
    auto* openFolderCmd = m_actionManager->registerAction(m_openFolder, Constants::Actions::OpenFolder);
    openFolderCmd->setCategories(tracksCategory);
    openFolderCmd->setSupportsShortcutTarget(ShortcutTarget::NowPlaying, true);
    QObject::connect(m_openFolder, &QAction::triggered, m_self, [this] {
        if(const auto* selection = m_self->selectedSelection()) {
            openFolder(*selection);
        }
    });
    registerAction(m_self, TrackContextMenuArea::Track, m_trackRoot.id, Constants::Actions::OpenFolder,
                   m_openFolder->text(), [this](QMenu* menu, const TrackSelection&) { menu->addAction(m_openFolder); });

    m_copyLocation->setStatusTip(tr("Copy the file paths of the selected tracks"));
    auto* copyLocationCmd = m_actionManager->registerAction(m_copyLocation, Constants::Actions::CopyLocation);
    copyLocationCmd->setCategories(tracksCategory);
    copyLocationCmd->setSupportsShortcutTarget(ShortcutTarget::NowPlaying, true);
    QObject::connect(m_copyLocation, &QAction::triggered, m_self, [this] {
        if(const auto* selection = m_self->selectedSelection()) {
            copyLocation(*selection);
        }
    });
    registerAction(m_self, TrackContextMenuArea::Track, m_trackRoot.id, Constants::Actions::CopyLocation,
                   m_copyLocation->text(),
                   [this](QMenu* menu, const TrackSelection&) { menu->addAction(m_copyLocation); });

    m_copyDirectoryPath->setStatusTip(tr("Copy the containing directories of the selected tracks"));
    auto* copyDirectoryPathCmd
        = m_actionManager->registerAction(m_copyDirectoryPath, Constants::Actions::CopyDirectoryPath);
    copyDirectoryPathCmd->setCategories(tracksCategory);
    copyDirectoryPathCmd->setSupportsShortcutTarget(ShortcutTarget::NowPlaying, true);
    QObject::connect(m_copyDirectoryPath, &QAction::triggered, m_self, [this] {
        if(const auto* selection = m_self->selectedSelection()) {
            copyDirectoryPath(*selection);
        }
    });
    registerAction(m_self, TrackContextMenuArea::Track, m_trackRoot.id, Constants::Actions::CopyDirectoryPath,
                   m_copyDirectoryPath->text(),
                   [this](QMenu* menu, const TrackSelection&) { menu->addAction(m_copyDirectoryPath); });

    registerSeparator(m_self, TrackContextMenuArea::Track, m_trackRoot.id,
                      ContextMenuIds::TrackSelection::TrackToolsSeparator);

    registerSubmenu(m_self, TrackContextMenuArea::Track, m_trackRoot.id, Constants::Menus::Context::Artwork,
                    QCoreApplication::translate("TrackSelectionController", "Artwork"));

    m_searchArtwork->setStatusTip(tr("Search for artwork for the selected tracks"));
    auto* searchArtworkCmd = m_actionManager->registerAction(m_searchArtwork, Constants::Actions::SearchArtwork);
    searchArtworkCmd->setCategories(tracksCategory);
    QObject::connect(m_searchArtwork, &QAction::triggered, m_self, [this] {
        if(const auto* selection = m_self->selectedSelection()) {
            searchArtwork(*selection, false);
        }
    });
    registerAction(m_self, TrackContextMenuArea::Track, Constants::Menus::Context::Artwork,
                   Constants::Actions::SearchArtwork, m_searchArtwork->text(),
                   [this](QMenu* menu, const TrackSelection&) { menu->addAction(m_searchArtwork); });

    registerSeparator(m_self, TrackContextMenuArea::Track, Constants::Menus::Context::Artwork,
                      ContextMenuIds::TrackSelection::ArtworkSearchSeparator);

    m_extractArtwork->setStatusTip(
        tr("Extract embedded artwork for the selected tracks to files in their directories without prompting"));
    auto* extractArtworkCmd = m_actionManager->registerAction(m_extractArtwork, Constants::Actions::ExportArtwork);
    extractArtworkCmd->setCategories(tracksCategory);
    QObject::connect(m_extractArtwork, &QAction::triggered, m_self, [this] {
        if(const auto* selection = m_self->selectedSelection()) {
            extractArtwork(*selection);
        }
    });
    registerAction(m_self, TrackContextMenuArea::Track, Constants::Menus::Context::Artwork,
                   Constants::Actions::ExportArtwork, m_extractArtwork->text(),
                   [this](QMenu* menu, const TrackSelection&) { menu->addAction(m_extractArtwork); });

    registerSubmenu(m_self, TrackContextMenuArea::Track, Constants::Menus::Context::Artwork,
                    Constants::Menus::Context::ArtworkAttach, tr("Attach image"));

    m_attachFrontArtwork->setStatusTip(tr("Attach an image file as the front cover for the selected tracks"));
    QObject::connect(m_attachFrontArtwork, &QAction::triggered, m_self, [this] {
        const auto* selection = m_self->selectedSelection();
        if(!selection) {
            return;
        }
        attachArtwork(*selection, Track::Cover::Front, Utils::getMainWindow());
    });
    registerAction(m_self, TrackContextMenuArea::Track, Constants::Menus::Context::ArtworkAttach,
                   Id{u"%1.Front"_s.arg(QString::fromLatin1(Constants::Menus::Context::ArtworkAttach))},
                   m_attachFrontArtwork->text(),
                   [this](QMenu* menu, const TrackSelection&) { menu->addAction(m_attachFrontArtwork); });

    m_attachBackArtwork->setStatusTip(tr("Attach an image file as the back cover for the selected tracks"));
    QObject::connect(m_attachBackArtwork, &QAction::triggered, m_self, [this] {
        const auto* selection = m_self->selectedSelection();
        if(!selection) {
            return;
        }
        attachArtwork(*selection, Track::Cover::Back, Utils::getMainWindow());
    });
    registerAction(m_self, TrackContextMenuArea::Track, Constants::Menus::Context::ArtworkAttach,
                   Id{u"%1.Back"_s.arg(QString::fromLatin1(Constants::Menus::Context::ArtworkAttach))},
                   m_attachBackArtwork->text(),
                   [this](QMenu* menu, const TrackSelection&) { menu->addAction(m_attachBackArtwork); });

    m_attachArtistArtwork->setStatusTip(tr("Attach an image file as the artist picture for the selected tracks"));
    QObject::connect(m_attachArtistArtwork, &QAction::triggered, m_self, [this] {
        const auto* selection = m_self->selectedSelection();
        if(!selection) {
            return;
        }
        attachArtwork(*selection, Track::Cover::Artist, Utils::getMainWindow());
    });
    registerAction(m_self, TrackContextMenuArea::Track, Constants::Menus::Context::ArtworkAttach,
                   Id{u"%1.Artist"_s.arg(QString::fromLatin1(Constants::Menus::Context::ArtworkAttach))},
                   m_attachArtistArtwork->text(),
                   [this](QMenu* menu, const TrackSelection&) { menu->addAction(m_attachArtistArtwork); });

    registerSeparator(m_self, TrackContextMenuArea::Track, Constants::Menus::Context::Artwork,
                      ContextMenuIds::TrackSelection::ArtworkAttachSeparator);

    m_removeArtwork->setStatusTip(tr("Remove all artwork associated with the selected tracks (embedded, directory)"));
    auto* removeArtworkCmd = m_actionManager->registerAction(m_removeArtwork, Constants::Actions::RemoveArtwork);
    removeArtworkCmd->setCategories(tracksCategory);
    QObject::connect(m_removeArtwork, &QAction::triggered, m_self, [this] {
        if(const auto* selection = m_self->selectedSelection()) {
            removeArtwork(*selection);
        }
    });
    registerAction(m_self, TrackContextMenuArea::Track, Constants::Menus::Context::Artwork,
                   Constants::Actions::RemoveArtwork, m_removeArtwork->text(),
                   [this](QMenu* menu, const TrackSelection&) { menu->addAction(m_removeArtwork); });

    registerSeparator(m_self, TrackContextMenuArea::Track, m_trackRoot.id,
                      Constants::Menus::Context::TrackFinalSeparator);

    m_openProperties->setStatusTip(tr("Open the properties dialog"));
    auto* openPropsCmd = m_actionManager->registerAction(m_openProperties, Constants::Actions::OpenProperties);
    openPropsCmd->setCategories(tracksCategory);
    openPropsCmd->setSupportsShortcutTarget(ShortcutTarget::NowPlaying, true);
    QObject::connect(m_openProperties, &QAction::triggered, m_self, [this] {
        if(const auto* selection = m_self->selectedSelection()) {
            openProperties(*selection);
        }
    });
    registerAction(m_self, TrackContextMenuArea::Track, m_trackRoot.id, Constants::Actions::OpenProperties,
                   m_openProperties->text(),
                   [this](QMenu* menu, const TrackSelection&) { menu->addAction(m_openProperties); });
}

MenuNode* TrackSelectionControllerPrivate::rootForArea(TrackContextMenuArea area)
{
    switch(area) {
        case TrackContextMenuArea::Track:
            return &m_trackRoot;
        case TrackContextMenuArea::Queue:
            return &m_queueRoot;
        case TrackContextMenuArea::Playlist:
            return &m_playlistRoot;
    }

    return &m_trackRoot;
}

bool TrackSelectionControllerPrivate::registerSubmenu(QObject* owner, TrackContextMenuArea area, const Id& parentId,
                                                      const Id& id, const QString& title, const Id& beforeId)
{
    if(!owner || !id.isValid() || !parentId.isValid() || m_menuNodes.contains(id)) {
        return false;
    }

    if(!m_menuNodes.contains(parentId)) {
        return false;
    }

    MenuNode* parent = m_menuNodes.at(parentId);

    auto node    = std::make_unique<MenuNode>();
    node->type   = MenuNodeType::Submenu;
    node->owner  = owner;
    node->id     = id;
    node->title  = title;
    node->area   = area;
    node->parent = parent;

    auto* nodePtr = node.get();

    if(beforeId.isValid()) {
        const auto beforeIt = std::ranges::find_if(
            parent->children, [&beforeId](const auto& child) { return child && child->id == beforeId; });
        if(beforeIt == parent->children.cend()) {
            return false;
        }
        parent->children.insert(beforeIt, std::move(node));
    }
    else {
        parent->children.emplace_back(std::move(node));
    }

    m_menuNodes.emplace(id, nodePtr);
    return true;
}

bool TrackSelectionControllerPrivate::registerAction(QObject* owner, TrackContextMenuArea area, const Id& parentId,
                                                     const Id& id, const QString& title,
                                                     const TrackSelectionController::TrackContextMenuRenderer& renderer,
                                                     const Id& beforeId)
{
    if(!owner || !id.isValid() || !parentId.isValid() || !renderer || m_menuNodes.contains(id)) {
        return false;
    }

    if(!m_menuNodes.contains(parentId)) {
        return false;
    }

    MenuNode* parent = m_menuNodes.at(parentId);

    auto node      = std::make_unique<MenuNode>();
    node->type     = MenuNodeType::Action;
    node->owner    = owner;
    node->id       = id;
    node->title    = title;
    node->area     = area;
    node->renderer = renderer;
    node->parent   = parent;

    auto* nodePtr = node.get();

    if(beforeId.isValid()) {
        const auto beforeIt = std::ranges::find_if(
            parent->children, [&beforeId](const auto& child) { return child && child->id == beforeId; });
        if(beforeIt == parent->children.cend()) {
            return false;
        }
        parent->children.insert(beforeIt, std::move(node));
    }
    else {
        parent->children.emplace_back(std::move(node));
    }

    m_menuNodes.emplace(id, nodePtr);
    return true;
}

bool TrackSelectionControllerPrivate::registerSeparator(QObject* owner, TrackContextMenuArea area, const Id& parentId,
                                                        const Id& id, const Id& beforeId)
{
    if(!owner || !parentId.isValid() || !m_menuNodes.contains(parentId) || (id.isValid() && m_menuNodes.contains(id))) {
        return false;
    }
    MenuNode* parent = m_menuNodes.at(parentId);

    auto node    = std::make_unique<MenuNode>();
    node->type   = MenuNodeType::Separator;
    node->owner  = owner;
    node->id     = id;
    node->area   = area;
    node->parent = parent;

    auto* nodePtr = node.get();

    if(beforeId.isValid()) {
        const auto beforeIt = std::ranges::find_if(
            parent->children, [&beforeId](const auto& child) { return child && child->id == beforeId; });
        if(beforeIt == parent->children.cend()) {
            return false;
        }
        parent->children.insert(beforeIt, std::move(node));
    }
    else {
        parent->children.emplace_back(std::move(node));
    }

    if(id.isValid()) {
        m_menuNodes.emplace(id, nodePtr);
    }
    return true;
}

void TrackSelectionControllerPrivate::renderArea(QMenu* menu, TrackContextMenuArea area,
                                                 const TrackSelection& selection)
{
    if(!menu) {
        return;
    }

    Utils::forwardMenuStatusTips(menu);

    m_menuSelection = selection;
    updateActionState();

    const uint64_t generation = ++m_menuSelectionGeneration;
    QObject::connect(menu, &QObject::destroyed, m_self, [this, generation] {
        if(m_menuSelectionGeneration == generation) {
            m_menuSelection.reset();
            updateActionState();
        }
    });

    if(const auto* root = rootForArea(area)) {
        const auto entries = orderedRootEntries(*root);

        ContextMenuUtils::renderGroupedMenu(
            menu, entries, [](const auto& entry) { return entry.isBoundary; },
            [this, &selection](const auto& entry, QMenu* targetMenu) {
                if(!entry.node) {
                    return false;
                }

                const int actionCount = static_cast<int>(targetMenu->actions().size());
                renderNode(targetMenu, *entry.node, selection);
                return static_cast<int>(targetMenu->actions().size()) > actionCount;
            });
    }
}

void TrackSelectionControllerPrivate::renderNode(QMenu* menu, const MenuNode& node,
                                                 const TrackSelection& selection) const
{
    if(!menu || !node.owner || (node.id.isValid() && isNodeDisabled(node.id))) {
        return;
    }

    switch(node.type) {
        case MenuNodeType::Separator: {
            menu->addSeparator();
            return;
        }
        case MenuNodeType::Action: {
            node.renderer(menu, selection);
            return;
        }
        case MenuNodeType::Submenu: {
            auto submenu = std::make_unique<QMenu>(node.title, menu);
            Utils::forwardMenuStatusTips(submenu.get());
            if(node.renderer) {
                node.renderer(submenu.get(), selection);
            }
            renderChildNodes(submenu.get(), node.children, selection);
            if(hasVisibleActions(submenu.get())) {
                menu->addMenu(submenu.release());
            }
            return;
        }
        case MenuNodeType::Root:
            return;
    }
}

void TrackSelectionControllerPrivate::renderChildNodes(QMenu* menu, const std::vector<std::unique_ptr<MenuNode>>& nodes,
                                                       const TrackSelection& selection) const
{
    if(!menu) {
        return;
    }

    ContextMenuUtils::renderGroupedMenu(
        menu, nodes, [](const auto& node) { return node && node->type == MenuNodeType::Separator; },
        [this, &selection](const auto& node, QMenu* targetMenu) {
            if(!node) {
                return false;
            }

            const auto actionCount = targetMenu->actions().size();
            renderNode(targetMenu, *node, selection);
            return targetMenu->actions().size() > actionCount;
        });
}

void TrackSelectionControllerPrivate::appendNodeInfo(const MenuNode& node,
                                                     std::vector<TrackContextMenuNodeInfo>& nodes) const
{
    if(node.type != MenuNodeType::Root && node.id.isValid() && node.owner) {
        nodes.push_back(
            {.id       = node.id,
             .parentId = node.parent && node.parent->id.isValid() ? std::optional<Id>{node.parent->id} : std::nullopt,
             .title    = node.title,
             .area     = node.area,
             .isSeparator = node.type == MenuNodeType::Separator,
             .isSubmenu   = node.type == MenuNodeType::Submenu});
    }

    for(const auto& child : node.children) {
        if(child) {
            appendNodeInfo(*child, nodes);
        }
    }
}

QStringList TrackSelectionControllerPrivate::topLevelLayout(TrackContextMenuArea area) const
{
    switch(area) {
        case TrackContextMenuArea::Track:
            return m_settings->value<Settings::Gui::Internal::ContextMenuTrackLayout>();
        case TrackContextMenuArea::Queue:
        case TrackContextMenuArea::Playlist:
            return {};
    }

    return {};
}

std::vector<TopLevelRenderEntry> TrackSelectionControllerPrivate::orderedRootEntries(const MenuNode& root) const
{
    struct RootEntry
    {
        QString id;
        TopLevelRenderEntry entry;
        bool isSeparator{false};
    };

    std::vector<RootEntry> rootEntries;

    for(const auto& child : root.children) {
        if(!child || !child->id.isValid()) {
            continue;
        }

        rootEntries.emplace_back(child->id.name(), TopLevelRenderEntry{.node = child.get()},
                                 child->type == MenuNodeType::Separator);
    }

    QStringList effectiveLayout;
    const QStringList defaultLayout = [&rootEntries] {
        QStringList ids;
        ids.reserve(static_cast<qsizetype>(rootEntries.size()));

        for(const auto& entry : rootEntries) {
            ids.emplace_back(entry.id);
        }

        return ids;
    }();
    const QStringList savedLayout = topLevelLayout(root.area);
    effectiveLayout = savedLayout.isEmpty() ? defaultLayout
                                            : ContextMenuUtils::effectiveContextMenuLayout(defaultLayout, savedLayout);

    std::vector<TopLevelRenderEntry> orderedEntries;
    orderedEntries.reserve(rootEntries.size()
                           + static_cast<size_t>(std::ranges::count_if(
                               effectiveLayout, [](const auto& id) { return id.startsWith(SeparatorIdPrefix); })));

    for(const auto& id : std::as_const(effectiveLayout)) {
        if(id.startsWith(SeparatorIdPrefix)) {
            orderedEntries.push_back({.isBoundary = true});
            continue;
        }

        const auto entryIt = std::ranges::find_if(rootEntries, [&id](const auto& entry) { return entry.id == id; });
        if(entryIt == rootEntries.cend()) {
            continue;
        }

        orderedEntries.push_back(entryIt->entry);
    }

    return orderedEntries;
}

void TrackSelectionControllerPrivate::refreshDisabledNodes()
{
    m_disabledNodeIds.clear();

    const auto disabledIds = m_settings->value<Settings::Gui::Internal::ContextMenuTrackDisabledSections>();
    for(const QString& idName : disabledIds) {
        const Id id{idName};
        if(id.isValid()) {
            m_disabledNodeIds.insert(id);
        }
    }
}

bool TrackSelectionControllerPrivate::isNodeDisabled(const Id& id) const
{
    return !ContextMenuUtils::showAllActions() && m_disabledNodeIds.contains(id);
}

bool TrackSelectionControllerPrivate::hasVisibleActions(const QMenu* menu)
{
    return menu && std::ranges::any_of(menu->actions(), [](const QAction* action) {
               return action && action->isVisible() && !action->isSeparator();
           });
}

bool TrackSelectionControllerPrivate::hasTracks() const
{
    const auto* selection = currentSelection();
    return selection && !selection->tracks.empty();
}

bool TrackSelectionControllerPrivate::hasContextTracks() const
{
    if(!m_activeContext) {
        return false;
    }

    return m_contextSelection.contains(m_activeContext) && !m_contextSelection.at(m_activeContext).tracks.empty();
}

WidgetContext* TrackSelectionControllerPrivate::contextObject(QWidget* widget) const
{
    if(m_contextWidgets.contains(widget)) {
        return m_contextWidgets.at(widget);
    }
    return nullptr;
}

bool TrackSelectionControllerPrivate::addContextObject(WidgetContext* context)
{
    if(!context) {
        return false;
    }

    QWidget* widget = context->widget();
    if(m_contextWidgets.contains(widget)) {
        return true;
    }

    m_contextWidgets.emplace(widget, context);
    QObject::connect(context, &QObject::destroyed, m_self, [this, context] { removeContextObject(context); });

    return true;
}

void TrackSelectionControllerPrivate::removeContextObject(WidgetContext* context)
{
    if(!context) {
        return;
    }

    QObject::disconnect(context, &QObject::destroyed, m_self, nullptr);

    if(!std::erase_if(m_contextWidgets, [context](const auto& v) { return v.second == context; })) {
        return;
    }

    m_contextSelection.erase(context);

    if(m_displayContext == context) {
        m_displayContext   = nullptr;
        m_displaySelection = {};
        Q_EMIT m_self->displaySelectionChanged();
    }

    if(m_activeContext == context) {
        m_activeContext = nullptr;
    }
}

bool TrackSelectionControllerPrivate::contextHasFocus(WidgetContext* context) const
{
    if(!context) {
        return false;
    }

    QWidget* focusedWidget = QApplication::focusWidget();
    while(focusedWidget) {
        if(auto* focusedContext = contextObject(focusedWidget)) {
            return focusedContext == context;
        }
        focusedWidget = focusedWidget->parentWidget();
    }

    return false;
}

void TrackSelectionControllerPrivate::updateActiveContext(QWidget* widget)
{
    if(qobject_cast<QMenuBar*>(widget) || qobject_cast<QMenu*>(widget)) {
        return;
    }

    if(QWidget* focusedWidget = QApplication::focusWidget()) {
        WidgetContext* widgetContext{nullptr};
        while(focusedWidget) {
            widgetContext = contextObject(focusedWidget);
            if(widgetContext) {
                if(std::exchange(m_activeContext, widgetContext) != widgetContext) {
                    const bool displayChanged = setDisplaySelection(widgetContext, m_contextSelection[widgetContext]);
                    updateActionState();
                    QMetaObject::invokeMethod(m_self, [this, displayChanged] {
                        Q_EMIT m_self->selectionChanged();
                        if(displayChanged) {
                            Q_EMIT m_self->displaySelectionChanged();
                        }
                    });
                }
                return;
            }
            focusedWidget = focusedWidget->parentWidget();
        }
    }

    if(std::exchange(m_activeContext, nullptr)) {
        updateActionState();
        QMetaObject::invokeMethod(m_self, &TrackSelectionController::selectionChanged);
    }
}

Playlist* TrackSelectionControllerPrivate::actionPlaylist() const
{
    if(m_browsingAction) {
        return m_browsingAction->playlistId ? m_playlistHandler->playlistById(*m_browsingAction->playlistId) : nullptr;
    }
    return m_playlistController->currentPlaylist();
}

void TrackSelectionControllerPrivate::handleActions(PlaylistAction::ActionOptions options, Playlist* playlist) const
{
    if(playlist && options & PlaylistAction::Switch) {
        m_playlistController->changeCurrentPlaylist(playlist);
    }

    if(options & PlaylistAction::StartPlayback) {
        if(playlist) {
            m_playlistController->playerController()->startPlayback(playlist);
        }
        else {
            m_playlistController->playerController()->next();
        }
    }
}

void TrackSelectionControllerPrivate::sendToNewPlaylist(PlaylistAction::ActionOptions options,
                                                        const QString& playlistName) const
{
    const auto* selection = currentSelection();
    if(!selection || selection->tracks.empty()) {
        return;
    }

    const QString newName = !playlistName.isEmpty() ? playlistName : Track::findCommonField(selection->tracks);

    if(options & PlaylistAction::PreservePlaybackPlaylist) {
        if(m_self->updateResultsPlaylist(selection->tracks,
                                         {.name = newName, .show = false, .preservePlayback = true})) {
            handleActions(options, m_playlistHandler->playlistByName(newName));
            Q_EMIT m_self->actionExecuted(TrackAction::SendNewPlaylist);
        }
        return;
    }

    if(auto* playlist = m_playlistHandler->createPlaylist(newName, selection->tracks)) {
        playlist->changeCurrentIndex(-1);
        handleActions(options, playlist);
        Q_EMIT m_self->actionExecuted(TrackAction::SendNewPlaylist);
    }
}

void TrackSelectionControllerPrivate::sendToCurrentPlaylist(PlaylistAction::ActionOptions options) const
{
    const auto* selection = currentSelection();
    if(!selection || selection->tracks.empty()) {
        return;
    }

    auto* playlist = actionPlaylist();
    if(!canEditPlaylist(playlist)) {
        return;
    }

    m_playlistHandler->createPlaylist(playlist->name(), selection->tracks);
    handleActions(options, playlist);
    Q_EMIT m_self->actionExecuted(TrackAction::SendCurrentPlaylist);
}

void TrackSelectionControllerPrivate::addToCurrentPlaylist(bool startPlaybackIfStopped) const
{
    const auto* selection = currentSelection();
    if(!selection || selection->tracks.empty()) {
        return;
    }

    auto* playlist = actionPlaylist();
    if(!canEditPlaylist(playlist)) {
        return;
    }

    const int firstAddedIndex = playlist->trackCount();
    m_playlistHandler->appendToPlaylist(playlist->id(), selection->tracks);

    if(startPlaybackIfStopped && m_playlistController->playerController()->playState() == Player::PlayState::Stopped) {
        playlist->changeCurrentIndex(firstAddedIndex);
        m_playlistController->playerController()->startPlayback(playlist);
    }

    Q_EMIT m_self->actionExecuted(startPlaybackIfStopped ? TrackAction::AddCurrentPlaylistAndPlayIfStopped
                                                         : TrackAction::AddCurrentPlaylist);
}

void TrackSelectionControllerPrivate::addToActivePlaylist() const
{
    if(const auto* selection = currentSelection(); selection && !selection->tracks.empty()) {
        if(const auto* playlist = m_browsingAction ? actionPlaylist() : m_playlistHandler->activePlaylist();
           canEditPlaylist(playlist)) {
            m_playlistHandler->appendToPlaylist(playlist->id(), selection->tracks);
            Q_EMIT m_self->actionExecuted(TrackAction::AddActivePlaylist);
        }
    }
}

void TrackSelectionControllerPrivate::addToPlaylist(const UId& playlistId, const TrackList& tracks) const
{
    if(tracks.empty()) {
        return;
    }

    if(const auto* playlist = m_playlistHandler->playlistById(playlistId); canEditPlaylist(playlist)) {
        m_playlistHandler->appendToPlaylist(playlistId, tracks);
    }
}

void TrackSelectionControllerPrivate::addPlaylistTargets(QMenu* menu, const TrackSelection& selection,
                                                         const std::optional<UId>& excludedPlaylistId) const
{
    if(!menu || selection.tracks.empty()) {
        return;
    }

    const auto playlists = m_playlistHandler->playlists();
    if(playlists.empty()) {
        return;
    }

    const auto tracks = std::make_shared<TrackList>(selection.tracks);

    for(const auto* playlist : playlists) {
        if(!canEditPlaylist(playlist) || playlist->isTemporary()) {
            continue;
        }
        if(excludedPlaylistId && playlist->id() == *excludedPlaylistId) {
            continue;
        }

        const auto* action = menu->addAction(playlist->name());
        QObject::connect(action, &QAction::triggered, m_self,
                         [this, playlistId = playlist->id(), tracks] { addToPlaylist(playlistId, *tracks); });
    }
}

void TrackSelectionControllerPrivate::startPlayback(PlaylistAction::ActionOptions options)
{
    const auto* selection = currentSelection();
    if(!selection || selection->tracks.empty()) {
        return;
    }

    const auto queueMode = static_cast<PlaybackQueueMode>(m_settings->value<Settings::Core::PlaybackQueueMode>());
    const auto playNowAction
        = static_cast<PlayNowAction>(m_settings->value<Settings::Core::PlaybackQueuePlayNowAction>());

    if(queueMode == PlaybackQueueMode::QueueAsPlaybackSource && playNowAction == PlayNowAction::QueueNext) {
        m_playlistController->playerController()->queueTracksNextAndPlay(queueTracksForSelection(*selection));
        return;
    }

    const bool playSelectionOnly
        = queueMode == PlaybackQueueMode::QueueAsPlaybackSource && playNowAction != PlayNowAction::AllTracks;
    const bool playCurrentView = queueMode == PlaybackQueueMode::QueueAsPlaybackSource
                              && playNowAction == PlayNowAction::AllTracks && !selection->playbackViewTracks.empty();

    if((options & PlaylistAction::TempPlaylist) || playSelectionOnly || playCurrentView) {
        if(!m_tempPlaylist) {
            m_tempPlaylist = m_playlistHandler->createTempPlaylist(QString::fromLatin1(TempSelectionPlaylist));
            if(!m_tempPlaylist) {
                return;
            }
        }

        PlaylistTrackList tracks = queueTracksForSelection(*selection);
        int currentIndex{0};

        if(playSelectionOnly && playNowAction == PlayNowAction::ContainingGroup
           && !selection->playbackGroupTracks.empty()) {
            tracks       = selection->playbackGroupTracks;
            currentIndex = selection->playbackGroupCurrentIndex.value_or(0);
        }
        else if(playCurrentView) {
            tracks       = selection->playbackViewTracks;
            currentIndex = selection->playbackViewCurrentIndex.value_or(0);
        }

        m_playlistHandler->replacePlaylistTracks(m_tempPlaylist->id(), tracks);
        m_tempPlaylist->changeCurrentIndex(currentIndex);
        m_playlistController->playerController()->startPlayback(m_tempPlaylist, tracks);
    }
    else {
        Playlist* playlist = m_playlistController->currentPlaylist();
        if(selection->playlistId) {
            playlist = m_playlistHandler->playlistById(*selection->playlistId);
        }

        if(playlist) {
            if(selection->primaryPlaylistIndex) {
                playlist->changeCurrentIndex(*selection->primaryPlaylistIndex);
            }
            m_playlistController->playerController()->startPlayback(playlist);
        }
    }
}

void TrackSelectionControllerPrivate::startPlayback(const TrackList& tracks, int trackIndex)
{
    if(tracks.empty()) {
        return;
    }

    if(!m_tempPlaylist) {
        m_tempPlaylist = m_playlistHandler->createTempPlaylist(QString::fromLatin1(TempSelectionPlaylist));
        if(!m_tempPlaylist) {
            return;
        }
    }

    m_playlistHandler->replacePlaylistTracks(m_tempPlaylist->id(), tracks);
    m_tempPlaylist->changeCurrentIndex(std::clamp(trackIndex, 0, static_cast<int>(tracks.size()) - 1));
    m_playlistController->playerController()->startPlayback(m_tempPlaylist);
}

void TrackSelectionControllerPrivate::addToQueue() const
{
    const auto* selection = currentSelection();
    if(!selection || selection->tracks.empty()) {
        return;
    }

    m_playlistController->playerController()->queueTracks(queueTracksForSelection(*selection));
    Q_EMIT m_self->actionExecuted(TrackAction::AddToQueue);
}

void TrackSelectionControllerPrivate::queueNext(PlaylistAction::ActionOptions options) const
{
    const auto* selection = currentSelection();
    if(!selection || selection->tracks.empty()) {
        return;
    }

    m_playlistController->playerController()->queueTracksNext(queueTracksForSelection(*selection));
    handleActions(options);
    Q_EMIT m_self->actionExecuted(TrackAction::QueueNext);
}

void TrackSelectionControllerPrivate::openFolder(const TrackSelection& selection) const
{
    if(selection.tracks.empty()) {
        return;
    }

    const Track& track = selection.tracks.front();
    if(track.isRemote() || track.isVirtual()) {
        return;
    }
    if(track.isInArchive()) {
        Utils::File::openDirectory(QFileInfo{track.archivePath()}.absolutePath());
    }
    else {
        Utils::File::openDirectory(track.path());
    }
}

void TrackSelectionControllerPrivate::copyLocation(const TrackSelection& selection) const
{
    if(selection.tracks.empty()) {
        return;
    }

    QStringList paths;
    for(const auto& track : selection.tracks) {
        paths.append(track.prettyFilepath());
    }
    QApplication::clipboard()->setText(paths.join("\n"_L1));
}

void TrackSelectionControllerPrivate::copyDirectoryPath(const TrackSelection& selection) const
{
    if(selection.tracks.empty()) {
        return;
    }

    QStringList paths;
    for(const auto& track : selection.tracks) {
        const QString path = track.isInArchive() ? QFileInfo{track.archivePath()}.absolutePath() : track.path();
        if(!path.isEmpty() && !paths.contains(path)) {
            paths.emplace_back(path);
        }
    }

    QApplication::clipboard()->setText(paths.join("\n"_L1));
}

void TrackSelectionControllerPrivate::searchArtwork(const TrackSelection& selection, bool quick) const
{
    if(selection.tracks.empty()) {
        return;
    }

    Q_EMIT m_self->requestArtworkSearch(selection.tracks, quick);
}

void TrackSelectionControllerPrivate::extractArtwork(const TrackSelection& selection) const
{
    if(selection.tracks.empty()) {
        return;
    }

    const auto summary = ArtworkExporter::extractTracks(
        m_audioLoader, selection.tracks, {Track::Cover::Front, Track::Cover::Back, Track::Cover::Artist});
    StatusEvent::post(ArtworkExporter::statusMessage(summary));
}

void TrackSelectionControllerPrivate::attachArtwork(const TrackSelection& selection, Track::Cover coverType,
                                                    QWidget* parent) const
{
    if(selection.tracks.empty()) {
        return;
    }

    const QString filepath = promptForArtworkPath(parent);
    if(!filepath.isEmpty()) {
        Q_EMIT m_self->requestArtworkAttach(selection.tracks, coverType, filepath);
    }
}

void TrackSelectionControllerPrivate::removeArtwork(const TrackSelection& selection) const
{
    if(selection.tracks.empty()) {
        return;
    }

    Q_EMIT m_self->requestArtworkRemoval(selection.tracks);
}

void TrackSelectionControllerPrivate::openProperties(const TrackSelection& selection) const
{
    if(selection.tracks.empty()) {
        return;
    }

    Q_EMIT m_self->requestPropertiesDialog(selection.tracks);
}

void TrackSelectionControllerPrivate::sendToQueue(PlaylistAction::ActionOptions options) const
{
    const auto* selection = currentSelection();
    if(!selection || selection->tracks.empty()) {
        return;
    }

    m_playlistController->playerController()->replaceTracks(queueTracksForSelection(*selection));
    handleActions(options);
    Q_EMIT m_self->actionExecuted(TrackAction::SendToQueue);
}

QueueTracks TrackSelectionControllerPrivate::queueTracksForSelection(const TrackSelection& selection) const
{
    if(selection.tracks.empty()) {
        return {};
    }

    QueueTracks queueTracks;
    queueTracks.reserve(selection.tracks.size());

    const bool playlistBacked      = selection.playlistBacked && selection.playlistId
                                  && selection.playlistIndexes.size() == selection.tracks.size();
    const bool hasPlaylistEntryIds = selection.playlistEntryIds.size() == selection.tracks.size();
    if(playlistBacked) {
        for(size_t i{0}; i < selection.tracks.size(); ++i) {
            queueTracks.push_back(
                PlaylistTrack{.track           = selection.tracks.at(i),
                              .playlistId      = *selection.playlistId,
                              .entryId         = hasPlaylistEntryIds ? selection.playlistEntryIds.at(i) : UId{},
                              .indexInPlaylist = selection.playlistIndexes.at(i)});
        }
        return queueTracks;
    }

    // A browser can identify its playback source without corresponding playlist rows
    const UId sourceId = selection.playlistId.value_or(UId{});
    for(const Track& track : selection.tracks) {
        queueTracks.emplace_back(track, sourceId);
    }

    return queueTracks;
}

bool TrackSelectionControllerPrivate::canDequeue(const TrackSelection& selection) const
{
    if(selection.tracks.empty()) {
        return false;
    }

    const auto queuedTracks = m_playlistController->playerController()->playbackQueue().tracks();
    if(queuedTracks.empty()) {
        return false;
    }

    std::set<int> selectedTrackIds;
    for(const Track& track : selection.tracks) {
        selectedTrackIds.insert(track.id());
    }

    return std::ranges::any_of(queuedTracks, [&selectedTrackIds](const PlaylistTrack& track) {
        return selectedTrackIds.contains(track.track.id());
    });
}

bool TrackSelectionControllerPrivate::allTracksInSameFolder(const TrackSelection& selection) const
{
    if(selection.tracks.empty()) {
        return false;
    }

    const Track& firstTrack = selection.tracks.front();
    if(std::ranges::any_of(selection.tracks,
                           [](const Track& track) { return track.isRemote() || track.isVirtual(); })) {
        return false;
    }
    const QString firstPath = firstTrack.isInArchive() ? firstTrack.archivePath() : firstTrack.path();
    return std::ranges::all_of(selection.tracks | std::ranges::views::transform([](const Track& track) {
                                   return track.isInArchive() ? track.archivePath() : track.path();
                               }),
                               [&firstPath](const QString& folderPath) { return folderPath == firstPath; });
}

bool TrackSelectionControllerPrivate::canWrite(const TrackSelection& selection) const
{
    if(selection.tracks.empty()) {
        return false;
    }

    std::unordered_map<QString, bool> writableByExtension;
    writableByExtension.reserve(8);

    return std::ranges::all_of(selection.tracks, [this, &writableByExtension](const Track& track) {
        if(track.isInArchive()) {
            return false;
        }
        if(track.hasCue()) {
            return m_audioLoader->canWriteMetadata(track);
        }

        const QString extension = track.extension().toLower();
        if(const auto it = writableByExtension.find(extension); it != writableByExtension.cend()) {
            return it->second;
        }

        const bool canWrite = m_audioLoader->canWriteMetadata(track);
        writableByExtension.emplace(extension, canWrite);
        return canWrite;
    });
}

const TrackSelection* TrackSelectionControllerPrivate::ambientSelection() const
{
    if(m_menuSelection) {
        return &*m_menuSelection;
    }

    if(hasContextTracks()) {
        return &m_contextSelection.at(m_activeContext);
    }

    return nullptr;
}

const TrackSelection* TrackSelectionControllerPrivate::currentSelection() const
{
    if(m_actionSelection) {
        return m_actionSelection;
    }
    if(const auto* invocation = ScriptCommandHandler::currentInvocation(); invocation && invocation->selectionTarget) {
        return &invocation->selectionTarget->selection;
    }
    return ambientSelection();
}

const TrackSelection* TrackSelectionControllerPrivate::selectionForContext(WidgetContext* context) const
{
    const auto it = m_contextSelection.find(context);
    return it != m_contextSelection.cend() ? &it->second : nullptr;
}

bool TrackSelectionControllerPrivate::setDisplaySelection(WidgetContext* context, const TrackSelection& selection)
{
    const bool contextChanged   = std::exchange(m_displayContext, context) != context;
    const bool selectionChanged = std::exchange(m_displaySelection, selection) != selection;
    return contextChanged || selectionChanged;
}

TrackSelectionControllerPrivate::SelectionActionState
TrackSelectionControllerPrivate::actionState(const TrackSelection* selection) const
{
    const bool haveTracks       = selection && !selection->tracks.empty();
    const auto* currentPlaylist = m_playlistController->currentPlaylist();
    const bool canEditCurrent   = canEditPlaylist(currentPlaylist);
    const bool canEditActive    = canEditPlaylist(m_playlistHandler->activePlaylist());
    const bool sameFolder       = haveTracks && allTracksInSameFolder(*selection);
    const bool writable         = haveTracks && canWrite(*selection);
    const bool writableCover
        = haveTracks
       && std::ranges::all_of(selection->tracks,
                              [](const Track& track) { return !track.isRemote() && !track.isVirtual(); })
       && (writable
           || m_settings->value<Settings::Gui::Internal::ArtworkSaveMethods>()
                      .value<ArtworkSaveMethods>()
                      .value(Track::Cover::Front)
                      .method
                  == ArtworkSaveMethod::Directory);
    const bool canRemoveFromQueue = haveTracks && canDequeue(*selection);

    return {
        .addCurrent        = haveTracks && canEditCurrent,
        .addActive         = haveTracks && canEditActive,
        .sendCurrent       = haveTracks && canEditCurrent,
        .sendNew           = haveTracks,
        .addToQueue        = haveTracks,
        .queueNext         = haveTracks,
        .sendToQueue       = haveTracks,
        .removeFromQueue   = canRemoveFromQueue,
        .openFolder        = sameFolder,
        .copyLocation      = haveTracks,
        .copyDirectoryPath = haveTracks,
        .searchArtwork     = writableCover,
        .extractArtwork    = haveTracks,
        .attachArtwork     = writable,
        .removeArtwork     = haveTracks,
        .openProperties    = haveTracks,
    };
}

std::optional<bool> TrackSelectionControllerPrivate::actionEnabled(const QAction* action,
                                                                   const SelectionActionState& state) const
{
    if(action == m_addCurrent) {
        return state.addCurrent;
    }
    if(action == m_addActive) {
        return state.addActive;
    }
    if(action == m_sendCurrent) {
        return state.sendCurrent;
    }
    if(action == m_sendNew) {
        return state.sendNew;
    }
    if(action == m_addToQueue) {
        return state.addToQueue;
    }
    if(action == m_queueNext) {
        return state.queueNext;
    }
    if(action == m_sendToQueue) {
        return state.sendToQueue;
    }
    if(action == m_removeFromQueue) {
        return state.removeFromQueue;
    }
    if(action == m_openFolder) {
        return state.openFolder;
    }
    if(action == m_copyLocation) {
        return state.copyLocation;
    }
    if(action == m_copyDirectoryPath) {
        return state.copyDirectoryPath;
    }
    if(action == m_searchArtwork) {
        return state.searchArtwork;
    }
    if(action == m_extractArtwork) {
        return state.extractArtwork;
    }
    if(action == m_attachFrontArtwork || action == m_attachBackArtwork || action == m_attachArtistArtwork) {
        return state.attachArtwork;
    }
    if(action == m_removeArtwork) {
        return state.removeArtwork;
    }
    if(action == m_openProperties) {
        return state.openProperties;
    }
    return {};
}

void TrackSelectionControllerPrivate::applyActionState(const SelectionActionState& state) const
{
    const auto* playlist{actionPlaylist()};
    const QString name = playlist ? QString{playlist->name()}.replace("&"_L1, "&&"_L1) : QString{};
    m_addCurrent->setText(playlist ? tr("Append to ‘%1’").arg(name) : tr("Append to current playlist"));
    m_sendCurrent->setText(playlist ? tr("Replace contents of ‘%1’").arg(name) : tr("Replace current playlist"));

    m_addCurrent->setEnabled(state.addCurrent);
    m_addActive->setEnabled(state.addActive);
    m_sendCurrent->setEnabled(state.sendCurrent);
    m_sendNew->setEnabled(state.sendNew);
    m_addToQueue->setEnabled(state.addToQueue);
    m_queueNext->setEnabled(state.queueNext);
    m_sendToQueue->setEnabled(state.sendToQueue);
    m_removeFromQueue->setEnabled(state.removeFromQueue);
    m_openFolder->setEnabled(state.openFolder);
    m_copyLocation->setEnabled(state.copyLocation);
    m_copyDirectoryPath->setEnabled(state.copyDirectoryPath);
    m_searchArtwork->setEnabled(state.searchArtwork);
    m_extractArtwork->setEnabled(state.extractArtwork);
    m_attachFrontArtwork->setEnabled(state.attachArtwork);
    m_attachBackArtwork->setEnabled(state.attachArtwork);
    m_attachArtistArtwork->setEnabled(state.attachArtwork);
    m_removeArtwork->setEnabled(state.removeArtwork);
    m_openProperties->setEnabled(state.openProperties);
}

void TrackSelectionControllerPrivate::updateActionState()
{
    applyActionState(actionState(ambientSelection()));
    Q_EMIT m_self->actionDestinationsChanged();
}

TrackSelectionController::TrackSelectionController(ActionManager* actionManager, AudioLoader* audioLoader,
                                                   SettingsManager* settings, PlaylistController* playlistController,
                                                   QObject* parent)
    : QObject{parent}
    , p{std::make_unique<TrackSelectionControllerPrivate>(this, actionManager, audioLoader, settings,
                                                          playlistController)}
{
    QObject::connect(qApp, &QApplication::focusChanged, this,
                     [this](QWidget* /*old*/, QWidget* now) { p->updateActiveContext(now); });
}

TrackSelectionController::~TrackSelectionController() = default;

bool TrackSelectionController::hasTracks() const
{
    return p->hasTracks();
}

const TrackSelection* TrackSelectionController::selectedSelection() const
{
    return p->currentSelection();
}

Track TrackSelectionController::selectedTrack() const
{
    if(const auto* selection = selectedSelection(); selection && !selection->tracks.empty()) {
        return selection->tracks.front();
    }

    return {};
}

TrackList TrackSelectionController::selectedTracks() const
{
    if(const auto* selection = selectedSelection()) {
        return selection->tracks;
    }

    return {};
}

int TrackSelectionController::selectedTrackCount() const
{
    if(const auto* selection = selectedSelection()) {
        return static_cast<int>(selection->tracks.size());
    }

    return 0;
}

const TrackSelection* TrackSelectionController::displaySelection() const
{
    return p->m_displaySelection.tracks.empty() ? nullptr : &p->m_displaySelection;
}

Track TrackSelectionController::displayTrack() const
{
    const auto* selection = displaySelection();
    return selection ? selection->tracks.front() : Track{};
}

TrackList TrackSelectionController::displayTracks() const
{
    const auto* selection = displaySelection();
    return selection ? selection->tracks : TrackList{};
}

bool TrackSelectionController::hasDisplayTracks() const
{
    return !p->m_displaySelection.tracks.empty();
}

std::optional<TrackSelectionTarget> TrackSelectionController::activeSelectionTarget() const
{
    if(!p->m_displayContext) {
        return {};
    }

    return TrackSelectionTarget{.selection = p->m_displaySelection, .context = p->m_displayContext};
}

std::optional<TrackSelectionTarget> TrackSelectionController::playlistSelectionTarget(const UId& playlistId) const
{
    if(!playlistId.isValid()) {
        return {};
    }

    if(p->m_displayContext) {
        const auto* selection = p->selectionForContext(p->m_displayContext);
        if(selection && selection->playlistId == playlistId) {
            return TrackSelectionTarget{.selection = *selection, .context = p->m_displayContext};
        }
    }

    for(const auto& [context, selection] : p->m_contextSelection) {
        if(selection.playlistId == playlistId) {
            return TrackSelectionTarget{.selection = selection, .context = context};
        }
    }

    return {};
}

std::optional<bool> TrackSelectionController::selectionActionEnabled(const QAction* action) const
{
    const auto* selection = p->ambientSelection();
    return selectionActionEnabled(action, selection ? *selection : TrackSelection{});
}

std::optional<bool> TrackSelectionController::selectionActionEnabled(const QAction* action,
                                                                     const TrackSelection& selection) const
{
    if(const auto it = p->m_selectionActionValidators.find(action);
       it != p->m_selectionActionValidators.cend() && it->second) {
        return it->second(selection);
    }
    return p->actionEnabled(action, p->actionState(&selection));
}

void TrackSelectionController::setSelectionActionValidator(QAction* action,
                                                           const std::function<bool(const TrackSelection&)>& validator)
{
    if(!action) {
        return;
    }

    if(!p->m_selectionActionValidators.contains(action)) {
        QObject::connect(action, &QObject::destroyed, this,
                         [this, action] { p->m_selectionActionValidators.erase(action); });
    }
    p->m_selectionActionValidators[action] = validator;
}

void TrackSelectionController::changeSelectedTracks(WidgetContext* context, const TrackSelection& selection)
{
    if(!p->addContextObject(context)) {
        return;
    }

    auto updatedSelection           = selection;
    auto& existing                  = p->m_contextSelection[context];
    updatedSelection.playbackOnSend = existing.playbackOnSend;

    if(p->contextHasFocus(context)) {
        p->m_activeContext = context;
    }

    const bool selectionChanged = std::exchange(existing, updatedSelection) != updatedSelection;
    const bool updatesDisplay   = p->m_activeContext == context || p->m_displayContext == context;
    const bool displayChanged   = updatesDisplay && p->setDisplaySelection(context, updatedSelection);

    if(!selectionChanged && !displayChanged) {
        return;
    }

    p->updateActionState();
    if(selectionChanged) {
        Q_EMIT this->selectionChanged();
    }
    if(displayChanged) {
        Q_EMIT displaySelectionChanged();
    }
}

void TrackSelectionController::changePlaybackOnSend(WidgetContext* context, bool enabled)
{
    if(p->addContextObject(context)) {
        auto& selection = p->m_contextSelection[context];
        if(selection.playbackOnSend == enabled) {
            return;
        }

        selection.playbackOnSend = enabled;
        p->updateActionState();
    }
}

void TrackSelectionController::addTrackContextMenu(QMenu* menu) const
{
    p->renderArea(menu, TrackContextMenuArea::Track, selectedSelection() ? *selectedSelection() : TrackSelection{});
}

void TrackSelectionController::addTrackContextMenu(QMenu* menu, WidgetContext* context) const
{
    const auto* selection = p->selectionForContext(context);
    p->renderArea(menu, TrackContextMenuArea::Track, selection ? *selection : TrackSelection{});
}

void TrackSelectionController::addTrackContextMenu(QMenu* menu, const TrackSelection& selection) const
{
    p->renderArea(menu, TrackContextMenuArea::Track, selection);
}

void TrackSelectionController::addTrackQueueContextMenu(QMenu* menu) const
{
    p->renderArea(menu, TrackContextMenuArea::Queue, selectedSelection() ? *selectedSelection() : TrackSelection{});
}

void TrackSelectionController::addTrackPlaylistContextMenu(QMenu* menu) const
{
    if(!menu) {
        return;
    }

    const auto beforeCount    = static_cast<int>(menu->actions().size());
    const bool hadItemsBefore = beforeCount > 0;

    if(hadItemsBefore) {
        menu->addSeparator();
    }

    const auto beforeRenderCount = static_cast<int>(menu->actions().size());

    p->renderArea(menu, TrackContextMenuArea::Playlist, selectedSelection() ? *selectedSelection() : TrackSelection{});

    const auto actions = menu->actions();

    if(actions.size() > beforeRenderCount) {
        menu->addSeparator();
    }
    else if(hadItemsBefore && actions.size() == beforeCount + 1) {
        if(auto* separator = actions.back(); separator && separator->isSeparator()) {
            menu->removeAction(separator);
            separator->deleteLater();
        }
    }
}

void TrackSelectionController::addTrackAddToPlaylistContextMenu(QMenu* menu) const
{
    p->addPlaylistTargets(menu, selectedSelection() ? *selectedSelection() : TrackSelection{});
}

void TrackSelectionController::addTrackAddToPlaylistContextMenu(QMenu* menu, WidgetContext* context) const
{
    const auto* selection = p->selectionForContext(context);
    p->addPlaylistTargets(menu, selection ? *selection : TrackSelection{});
}

void TrackSelectionController::addTrackAddToOtherPlaylistContextMenu(QMenu* menu) const
{
    const auto* selection = selectedSelection();
    if(!selection || !selection->playlistId) {
        return;
    }

    p->addPlaylistTargets(menu, *selection, selection->playlistId);
}

void TrackSelectionController::addTrackAddToOtherPlaylistContextMenu(QMenu* menu, WidgetContext* context) const
{
    const auto* selection = p->selectionForContext(context);
    if(!selection || !selection->playlistId) {
        return;
    }

    p->addPlaylistTargets(menu, *selection, selection->playlistId);
}

bool TrackSelectionController::registerTrackContextSubmenu(QObject* owner, TrackContextMenuArea area,
                                                           const Id& parentId, const Id& id, const QString& title,
                                                           const Id& beforeId)
{
    return p->registerSubmenu(owner, area, parentId, id, title, beforeId);
}

bool TrackSelectionController::registerTrackContextAction(QObject* owner, TrackContextMenuArea area, const Id& parentId,
                                                          const Id& id, const QString& title,
                                                          const TrackContextMenuRenderer& renderer, const Id& beforeId)
{
    return p->registerAction(owner, area, parentId, id, title, renderer, beforeId);
}

bool TrackSelectionController::registerTrackContextSeparator(QObject* owner, TrackContextMenuArea area,
                                                             const Id& parentId, const Id& id, const Id& beforeId)
{
    return p->registerSeparator(owner, area, parentId, id, beforeId);
}

bool TrackSelectionController::registerTrackContextDynamicSubmenu(QObject* owner, TrackContextMenuArea area,
                                                                  const Id& parentId, const Id& id,
                                                                  const QString& title,
                                                                  const TrackContextMenuRenderer& renderer,
                                                                  const Id& beforeId)
{
    if(!p->registerSubmenu(owner, area, parentId, id, title, beforeId)) {
        return false;
    }
    if(!p->m_menuNodes.contains(id)) {
        return false;
    }

    p->m_menuNodes.at(id)->renderer = renderer;
    return true;
}

std::vector<TrackContextMenuNodeInfo> TrackSelectionController::trackContextMenuNodes() const
{
    std::vector<TrackContextMenuNodeInfo> nodes;
    p->appendNodeInfo(p->m_playlistRoot, nodes);
    p->appendNodeInfo(p->m_queueRoot, nodes);
    p->appendNodeInfo(p->m_trackRoot, nodes);
    return nodes;
}

void TrackSelectionController::addAction(QComboBox* box, const QString& text, TrackAction action)
{
    box->addItem(text, static_cast<int>(action));
}

void TrackSelectionController::addStandardActions(QComboBox* box, ActionGroups groups)
{
    if(groups.testFlag(ActionGroup::Playlist)) {
        if(box->count() > 0) {
            box->insertSeparator(box->count());
        }
        addAction(box, QCoreApplication::translate("TrackSelectionController", "Append to current playlist"),
                  TrackAction::AddCurrentPlaylist);
        addAction(
            box,
            QCoreApplication::translate("TrackSelectionController", "Append to current playlist and play if stopped"),
            TrackAction::AddCurrentPlaylistAndPlayIfStopped);
        addAction(box, QCoreApplication::translate("TrackSelectionController", "Replace current playlist"),
                  TrackAction::SendCurrentPlaylist);

        box->insertSeparator(box->count());
        addAction(box, QCoreApplication::translate("TrackSelectionController", "Append to playing playlist"),
                  TrackAction::AddActivePlaylist);
        addAction(box, QCoreApplication::translate("TrackSelectionController", "Create or replace named playlist"),
                  TrackAction::SendNewPlaylist);
    }

    if(groups.testFlag(ActionGroup::Queue)) {
        if(box->count() > 0) {
            box->insertSeparator(box->count());
        }
        addAction(box, QCoreApplication::translate("TrackSelectionController", "Add to playback queue"),
                  TrackAction::AddToQueue);
        addAction(box, QCoreApplication::translate("TrackSelectionController", "Add to front of playback queue"),
                  TrackAction::QueueNext);
        addAction(box, QCoreApplication::translate("TrackSelectionController", "Replace playback queue"),
                  TrackAction::SendToQueue);
    }
}

bool TrackSelectionController::setCurrentAction(QComboBox* box, int actionValue)
{
    const int index = box->findData(actionValue);
    if(index < 0) {
        return false;
    }

    box->setCurrentIndex(index);
    return true;
}

void TrackSelectionController::executeAction(TrackAction action, PlaylistAction::ActionOptions options,
                                             const QString& playlistName)
{
    switch(action) {
        case TrackAction::SendCurrentPlaylist:
            p->sendToCurrentPlaylist(options);
            break;
        case TrackAction::SendNewPlaylist:
            p->sendToNewPlaylist(options, playlistName);
            break;
        case TrackAction::AddCurrentPlaylist:
            p->addToCurrentPlaylist();
            break;
        case TrackAction::AddCurrentPlaylistAndPlayIfStopped:
            p->addToCurrentPlaylist(true);
            break;
        case TrackAction::AddActivePlaylist:
            p->addToActivePlaylist();
            break;
        case TrackAction::Play:
            p->startPlayback(options);
            break;
        case TrackAction::AddToQueue:
            p->addToQueue();
            break;
        case TrackAction::QueueNext:
            p->queueNext(options);
            break;
        case TrackAction::SendToQueue:
            p->sendToQueue(options);
            break;
        case TrackAction::PlayResultsPlaylist:
        case TrackAction::ReplaceResultsPlaylist:
            if(const auto* selection = p->currentSelection(); selection && !playlistName.isEmpty()) {
                const TrackSelection snapshot{*selection};
                const auto request = prepareBrowsingAction(action, options.testFlag(PlaylistAction::StartPlayback),
                                                           {.name = playlistName});
                executeAction(request, snapshot);
            }
            break;
        case TrackAction::None:
            break;
    }
}

BrowsingAction TrackSelectionController::prepareBrowsingAction(TrackAction action, bool startPlayback,
                                                               const ResultsPlaylistOptions& results) const
{
    BrowsingAction request;
    request.action       = action;
    request.results      = results;
    request.results.show = true;
    request.playlistId
        = action == TrackAction::AddActivePlaylist
            ? (p->m_playlistHandler->activePlaylist() ? std::optional{p->m_playlistHandler->activePlaylist()->id()}
                                                      : std::nullopt)
            : std::optional{p->m_playlistController->currentPlaylistId()};
    if(action == TrackAction::SendCurrentPlaylist || action == TrackAction::SendNewPlaylist) {
        request.options |= PlaylistAction::Switch;
    }
    if(startPlayback) {
        request.options |= PlaylistAction::StartPlayback;
    }
    if(action == TrackAction::Play) {
        request.options |= PlaylistAction::TempPlaylist;
    }
    return request;
}

void TrackSelectionController::executeAction(const BrowsingAction& action, const TrackSelection& selection)
{
    if(selection.tracks.empty()) {
        return;
    }

    const QScopedValueRollback selectionGuard{p->m_actionSelection, &selection};
    const QScopedValueRollback actionGuard{p->m_browsingAction, &action};

    if(action.action == TrackAction::PlayResultsPlaylist || action.action == TrackAction::ReplaceResultsPlaylist) {
        if(action.results.name.isEmpty()) {
            return;
        }
        if(!updateResultsPlaylist(selection.tracks, action.results)) {
            return;
        }
        if(auto* playlist = p->m_playlistHandler->playlistByName(action.results.name);
           playlist
           && (action.action == TrackAction::PlayResultsPlaylist
               || action.options.testFlag(PlaylistAction::StartPlayback))) {
            p->m_playlistController->playerController()->startPlayback(playlist);
        }
        Q_EMIT actionExecuted(action.action);
        return;
    }

    if(action.action == TrackAction::SendNewPlaylist && action.appendToNamedPlaylist) {
        Playlist* playlist{nullptr};
        if(action.playlistId) {
            playlist = p->m_playlistHandler->playlistById(*action.playlistId);
            if(!canEditPlaylist(playlist)) {
                return;
            }
            const int firstIndex = playlist->trackCount();
            p->m_playlistHandler->appendToPlaylist(playlist->id(), selection.tracks);
            playlist->changeCurrentIndex(firstIndex);
        }
        else {
            playlist = p->m_playlistHandler->createNewPlaylist(action.playlistName, selection.tracks);
        }
        p->handleActions(action.options, playlist);
        Q_EMIT actionExecuted(action.action);
        return;
    }

    executeAction(action.action, action.options, action.playlistName);
}

void TrackSelectionController::executeAction(const BrowsingAction& action, WidgetContext* context)
{
    if(const auto* selection = p->selectionForContext(context)) {
        // Playlist changes can synchronously publish another selection
        const TrackSelection snapshot{*selection};
        executeAction(action, snapshot);
    }
}

bool TrackSelectionController::updateResultsPlaylist(const TrackList& tracks, const ResultsPlaylistOptions& options)
{
    if(tracks.empty() || options.name.isEmpty()) {
        return false;
    }

    if(const auto* existing = p->m_playlistHandler->playlistByName(options.name);
       existing && !canEditPlaylist(existing)) {
        return false;
    }

    if(options.preservePlayback) {
        if(const auto* active = p->m_playlistHandler->activePlaylist(); active && active->name() == options.name) {
            const QString playbackName = options.name + u" ("_s + tr("Playback") + u")"_s;
            if(const auto* playback = p->m_playlistHandler->playlistByName(playbackName)) {
                if(!canEditPlaylist(playback)) {
                    return false;
                }
                p->m_playlistHandler->movePlaylistTracks(active->id(), playback->id());
            }
            else {
                p->m_playlistHandler->renamePlaylist(active->id(), playbackName);
            }
        }
    }

    if(auto* playlist = p->m_playlistHandler->createPlaylist(options.name, tracks)) {
        playlist->changeCurrentIndex(-1);
        if(options.show) {
            p->m_playlistController->changeCurrentPlaylist(playlist);
        }
        return true;
    }

    return false;
}

void TrackSelectionController::startPlayback(const TrackList& tracks, int trackIndex)
{
    p->startPlayback(tracks, trackIndex);
}

void TrackSelectionController::tracksUpdated(const TrackList& tracks)
{
    for(auto& selection : p->m_contextSelection | std::views::values) {
        Utils::updateCommonTracks(selection.tracks, tracks, Utils::CommonOperation::Update);
    }
    const bool displayChanged
        = !Utils::updateCommonTracks(p->m_displaySelection.tracks, tracks, Utils::CommonOperation::UpdateChanged)
               .empty();

    p->updateActionState();
    Q_EMIT selectionChanged();
    if(displayChanged) {
        Q_EMIT displaySelectionChanged();
    }
}

void TrackSelectionController::tracksRemoved(const TrackList& tracks)
{
    const TrackSelection previousDisplay{p->m_displaySelection};
    for(auto& selection : p->m_contextSelection | std::views::values) {
        Utils::updateCommonTracks(selection.tracks, tracks, Utils::CommonOperation::Remove);
    }
    Utils::updateCommonTracks(p->m_displaySelection.tracks, tracks, Utils::CommonOperation::Remove);

    p->updateActionState();
    Q_EMIT selectionChanged();
    if(previousDisplay != p->m_displaySelection) {
        Q_EMIT displaySelectionChanged();
    }
}
} // namespace Fooyin

#include "gui/moc_trackselectioncontroller.cpp"
#include "trackselectioncontroller.moc"
