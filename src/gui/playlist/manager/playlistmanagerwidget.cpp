/*
 * Fooyin
 * Copyright © 2026, Luke Taylor <luket@pm.me>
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

#include "playlistmanagerwidget.h"

#include "playlist/playlistcontroller.h"
#include "playlist/playlistuicontroller.h"
#include "playlist/presetregistry.h"
#include "playlistmanagerconfigwidget.h"
#include "playlistmanagerdelegate.h"
#include "playlistmanagermodel.h"

#include <core/coresettings.h>
#include <core/playlist/playlist.h>
#include <core/playlist/playlisthandler.h>
#include <gui/coverprovider.h>
#include <gui/guiconstants.h>
#include <gui/iconloader.h>
#include <gui/playlist/playlistinteractor.h>
#include <gui/trackselectioncontroller.h>
#include <gui/widgets/backgroundimagesource.h>
#include <gui/widgets/expandedtreeview.h>
#include <gui/widgets/widgetbackground.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/actions/proxyaction.h>
#include <utils/actions/widgetcontext.h>
#include <utils/settings/settingsmanager.h>
#include <utils/stringcollator.h>
#include <utils/stringutils.h>
#include <utils/utils.h>

#include <QAbstractItemView>
#include <QAbstractTableModel>
#include <QAction>
#include <QCloseEvent>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QJsonObject>
#include <QKeySequence>
#include <QMainWindow>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QSignalBlocker>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

constexpr auto PlaylistManagerBackground = u"PlaylistManager/Background";
constexpr auto PlaylistManagerState      = "PlaylistManager/State"_L1;
constexpr auto ActivateOnSelection       = "ActivateOnSelection"_L1;

namespace Fooyin {
class PlaylistManagerView : public ExpandedTreeView
{
    Q_OBJECT

public:
    explicit PlaylistManagerView(QWidget* parent)
        : ExpandedTreeView{parent}
        , m_background{new WidgetBackground(viewport(), this)}
    { }

    [[nodiscard]] WidgetBackground* background() const
    {
        return m_background;
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        {
            QPainter painter{viewport()};
            painter.fillRect(viewport()->rect(), palette().brush(QPalette::Base));
            m_background->draw(painter);
        }
        ExpandedTreeView::paintEvent(event);
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if(event->button() == Qt::RightButton) {
            event->ignore();
            return;
        }
        ExpandedTreeView::mousePressEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override
    {
        if(event->button() == Qt::RightButton) {
            event->ignore();
            return;
        }
        ExpandedTreeView::mouseDoubleClickEvent(event);
    }

private:
    WidgetBackground* m_background;
};

namespace {
TrackSelection selectionForPlaylist(const Playlist& playlist)
{
    if(playlist.trackCount() <= 0) {
        return {};
    }

    TrackSelection selection;
    selection.tracks         = playlist.tracks();
    selection.playlistId     = playlist.id();
    selection.playlistBacked = true;

    const auto playlistTracks = playlist.playlistTracks();
    selection.playlistIndexes.reserve(playlistTracks.size());
    selection.playlistEntryIds.reserve(playlistTracks.size());

    for(const PlaylistTrack& track : playlistTracks) {
        selection.playlistIndexes.emplace_back(track.indexInPlaylist);
        selection.playlistEntryIds.emplace_back(track.entryId);
    }

    return selection;
}
} // namespace

PlaylistManagerWidget::PlaylistManagerWidget(ActionManager* actionManager, PlaylistController* playlistController,
                                             PlaylistInteractor* playlistInteractor,
                                             TrackSelectionController* selectionController,
                                             CoverRepository* coverRepository, SettingsManager* settings,
                                             QWidget* parent)
    : FyWidget{parent}
    , m_actionManager{actionManager}
    , m_playlistController{playlistController}
    , m_selectionController{selectionController}
    , m_settings{settings}
    , m_model{new PlaylistManagerModel(playlistInteractor, this)}
    , m_proxyModel{new StringSortProxyModel(this)}
    , m_view{new PlaylistManagerView(this)}
    , m_backgroundSource{new BackgroundImageSource(new CoverProvider(coverRepository, this),
                                                   playlistController->playerController(), selectionController, this)}
    , m_context{new WidgetContext(this, Context{IdList{Id{"Fooyin.Context.PlaylistManager."}.append(id())}}, this)}
    , m_activateAction{new QAction(tr("Activate"), this)}
    , m_editAutoPlaylistAction{new QAction(tr("&Edit autoplaylist"), this)}
    , m_editAutoPlaylistCmd{m_actionManager->registerAction(m_editAutoPlaylistAction,
                                                            Constants::Actions::EditAutoPlaylist, m_context->context())}
    , m_renameAction{new QAction(tr("Re&name playlist"), this)}
    , m_renameCmd{m_actionManager->registerAction(m_renameAction, Constants::Actions::Rename, m_context->context())}
    , m_removeAction{new QAction(tr("&Remove playlist"), this)}
    , m_removeCmd{m_actionManager->registerAction(m_removeAction, Constants::Actions::Remove, m_context->context())}
    , m_savePlaylistAction{new QAction(tr("&Save playlist…"), this)}
    , m_savePlaylistCmd{m_actionManager->registerAction(m_savePlaylistAction, Constants::Actions::SavePlaylist,
                                                        m_context->context())}
    , m_newPlaylistAction{new QAction(tr("Add &new playlist"), this)}
    , m_newPlaylistCmd{m_actionManager->registerAction(m_newPlaylistAction, Constants::Actions::NewPlaylist,
                                                       m_context->context())}
    , m_newAutoPlaylistAction{new QAction(tr("Add new &autoplaylist"), this)}
    , m_newAutoPlaylistCmd{m_actionManager->registerAction(m_newAutoPlaylistAction, Constants::Actions::NewAutoPlaylist,
                                                           m_context->context())}
    , m_activateOnSelection{false}
    , m_selectingPlaylist{false}
    , m_topLevelStateLoaded{false}
{
    setObjectName(PlaylistManagerWidget::name());
    setWindowTitle(PlaylistManagerWidget::name());

    m_actionManager->addContextObject(m_context);

    m_proxyModel->setSourceModel(m_model);
    m_proxyModel->setSortRole(PlaylistManagerModel::SortRole);
    m_proxyModel->setDynamicSortFilter(true);
    m_proxyModel->setSortCaseSensitivity(Qt::CaseInsensitive);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins({});
    layout->addWidget(m_view);

    m_view->setModel(m_proxyModel);
    m_view->setItemDelegate(new PlaylistManagerDelegate(this));
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setSelectionMode(QAbstractItemView::SingleSelection);
    m_view->setSortingEnabled(true);
    m_view->setEditTriggers(QAbstractItemView::EditKeyPressed | QAbstractItemView::SelectedClicked);
    m_view->setDragDropMode(QAbstractItemView::DropOnly);
    m_view->setDropIndicatorShown(true);
    m_view->setDragDropOverwriteMode(true);
    m_view->setDefaultDropAction(Qt::CopyAction);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);

    auto* header = m_view->header();
    header->setStretchLastSection(false);
    header->setSectionsMovable(true);
    header->setHighlightSections(false);
    header->setContextMenuPolicy(Qt::CustomContextMenu);
    header->setSectionResizeMode(PlaylistManagerModel::Name, QHeaderView::Stretch);
    header->setSectionResizeMode(PlaylistManagerModel::Tracks, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(PlaylistManagerModel::Duration, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(PlaylistManagerModel::TotalSize, QHeaderView::ResizeToContents);

    for(const auto column : {PlaylistManagerModel::Duration, PlaylistManagerModel::TotalSize}) {
        header->setSectionHidden(column, true);
    }

    resetToPlaylistIndexOrder();
    setupActions();

    QObject::connect(m_view, &QWidget::customContextMenuRequested, this,
                     &PlaylistManagerWidget::showPlaylistContextMenu);
    QObject::connect(header, &QWidget::customContextMenuRequested, this, &PlaylistManagerWidget::showHeaderContextMenu);
    QObject::connect(m_view, &QAbstractItemView::doubleClicked, this, &PlaylistManagerWidget::activatePlaylist);
    QObject::connect(m_playlistController, &PlaylistController::currentPlaylistChanged, this,
                     &PlaylistManagerWidget::selectCurrentPlaylist);
    QObject::connect(m_model, &QAbstractItemModel::modelReset, this, &PlaylistManagerWidget::selectCurrentPlaylist);
    QObject::connect(m_model, &QAbstractItemModel::rowsInserted, this, &PlaylistManagerWidget::selectCurrentPlaylist);
    QObject::connect(m_view->selectionModel(), &QItemSelectionModel::currentChanged, this,
                     [this](const QModelIndex& current) {
                         if(m_activateOnSelection && !m_selectingPlaylist) {
                             activatePlaylist(current);
                         }
                     });
    QObject::connect(m_view->selectionModel(), &QItemSelectionModel::selectionChanged, this,
                     &PlaylistManagerWidget::updateActionState);

    QObject::connect(m_backgroundSource, &BackgroundImageSource::pixmapChanged, m_view->background(),
                     &WidgetBackground::setPixmap);
    applyConfig(defaultConfig());
    updateActionState();
}

QString PlaylistManagerWidget::name() const
{
    return tr("Playlist Manager");
}

QString PlaylistManagerWidget::layoutName() const
{
    return u"PlaylistManager"_s;
}

void PlaylistManagerWidget::saveLayoutData(QJsonObject& layout)
{
    layout["State"_L1]          = QString::fromUtf8(saveHeaderState().toBase64());
    layout[ActivateOnSelection] = m_activateOnSelection;
    saveConfigToLayout(m_config, layout);
}

void PlaylistManagerWidget::loadLayoutData(const QJsonObject& layout)
{
    if(layout.contains("State"_L1)) {
        m_view->header()->restoreState(QByteArray::fromBase64(layout.value("State"_L1).toString().toUtf8()));
    }

    resetToPlaylistIndexOrder();

    m_activateOnSelection = layout.value(ActivateOnSelection).toBool(m_activateOnSelection);
    applyConfig(configFromLayout(layout));
}

void PlaylistManagerWidget::finalise()
{
    selectCurrentPlaylist();
}

bool PlaylistManagerWidget::isWindowWidget() const
{
    return parentWidget() == nullptr;
}

PlaylistManagerWidget::ConfigData PlaylistManagerWidget::factoryConfig() const
{
    return {};
}

PlaylistManagerWidget::ConfigData PlaylistManagerWidget::defaultConfig() const
{
    auto config{factoryConfig()};
    config.background.loadLayout(QJsonObject::fromVariantMap(m_settings->fileValue(PlaylistManagerBackground).toMap()));
    return config;
}

const PlaylistManagerWidget::ConfigData& PlaylistManagerWidget::currentConfig() const
{
    return m_config;
}

void PlaylistManagerWidget::saveDefaults(const ConfigData& config) const
{
    QJsonObject background;
    config.background.saveLayout(background);
    m_settings->fileSet(PlaylistManagerBackground, background.toVariantMap());
}

void PlaylistManagerWidget::clearSavedDefaults() const
{
    m_settings->fileRemove(PlaylistManagerBackground);
}

BackgroundConfig PlaylistManagerWidget::backgroundConfig() const
{
    return m_config.background;
}

void PlaylistManagerWidget::setBackgroundConfig(const BackgroundConfig& config)
{
    applyConfig({.background = config});
    Q_EMIT configChanged();
}

void PlaylistManagerWidget::applyConfig(const ConfigData& config)
{
    m_config = config;
    m_config.background.normalise();
    if(isWindowWidget() && m_config.background.imageMode == static_cast<int>(BackgroundImageMode::Global)) {
        m_config.background.imageMode = static_cast<int>(BackgroundImageMode::None);
    }

    m_view->background()->setConfig(m_config.background);
    m_backgroundSource->setConfig(m_config.background);
}

PlaylistManagerWidget::ConfigData PlaylistManagerWidget::configFromLayout(const QJsonObject& layout) const
{
    auto config{defaultConfig()};
    config.background.loadLayout(layout);
    return config;
}

void PlaylistManagerWidget::saveConfigToLayout(const ConfigData& config, QJsonObject& layout)
{
    config.background.saveLayout(layout);
}

QSize PlaylistManagerWidget::sizeHint() const
{
    return {720, 420};
}

void PlaylistManagerWidget::openConfigDialog()
{
    showConfigDialog(new PlaylistManagerConfigDialog(this), Qt::NonModal);
}

void PlaylistManagerWidget::showEvent(QShowEvent* event)
{
    if(isWindowWidget() && !m_topLevelStateLoaded) {
        loadTopLevelState();
    }

    FyWidget::showEvent(event);
}

void PlaylistManagerWidget::closeEvent(QCloseEvent* event)
{
    if(isWindowWidget()) {
        saveTopLevelState();
    }

    FyWidget::closeEvent(event);
}

QByteArray PlaylistManagerWidget::saveHeaderState() const
{
    auto* header = m_view->header();
    if(!header) {
        return {};
    }

    const int sortSection = header->sortIndicatorSection();
    const auto sortOrder  = header->sortIndicatorOrder();

    const QSignalBlocker block{header};
    header->setSortIndicator(-1, Qt::AscendingOrder);

    const QByteArray state = header->saveState();
    header->setSortIndicator(sortSection, sortOrder);
    return state;
}

void PlaylistManagerWidget::resetToPlaylistIndexOrder() const
{
    m_proxyModel->sort(-1);
    m_view->header()->setSortIndicator(-1, Qt::AscendingOrder);
}

void PlaylistManagerWidget::addPlaylistContentsMenu(QMenu* menu, const Playlist* playlist) const
{
    if(!menu || !playlist) {
        return;
    }

    const TrackSelection selection = selectionForPlaylist(*playlist);
    if(selection.tracks.empty()) {
        return;
    }

    //: %1 refers to the name of a playlist.
    auto* selectionMenu = new QMenu(tr("%1 contents").arg(playlist->name()), menu);
    m_selectionController->addTrackContextMenu(selectionMenu, selection);
    if(selectionMenu->isEmpty()) {
        delete selectionMenu;
        return;
    }

    menu->addMenu(selectionMenu);
}

void PlaylistManagerWidget::setupActions()
{
    const QStringList editCategory{tr("Edit")};
    const QStringList playlistManagerCategory{tr("Playlist Manager")};

    m_activateAction->setStatusTip(tr("Activate the selected playlist"));
    m_activateAction->setShortcut(QKeySequence(Qt::Key_Return));
    m_activateAction->setShortcutContext(Qt::WidgetShortcut);
    m_activateAction->setShortcutVisibleInContextMenu(true);
    m_view->addAction(m_activateAction);
    QObject::connect(m_activateAction, &QAction::triggered, this, &PlaylistManagerWidget::activateCurrentPlaylist);

    m_editAutoPlaylistAction->setStatusTip(tr("Edit the selected autoplaylist"));
    m_editAutoPlaylistCmd->setCategories(playlistManagerCategory);
    QObject::connect(m_editAutoPlaylistAction, &QAction::triggered, this,
                     &PlaylistManagerWidget::editCurrentAutoPlaylist);

    m_renameAction->setStatusTip(tr("Rename the selected playlist"));
    m_renameAction->setShortcutVisibleInContextMenu(true);
    m_renameCmd->setCategories(editCategory);
    m_renameCmd->setDescription(tr("Rename"));
    m_renameCmd->setAttribute(ProxyAction::UpdateText);
    m_renameCmd->setDefaultShortcut(Qt::Key_F2);
    QObject::connect(m_renameAction, &QAction::triggered, this, [this] { showRenameEditor(); });

    m_removeAction->setStatusTip(tr("Remove the selected playlist"));
    m_removeAction->setShortcutVisibleInContextMenu(true);
    m_removeCmd->setCategories(editCategory);
    m_removeCmd->setDescription(tr("Remove"));
    m_removeCmd->setAttribute(ProxyAction::UpdateText);
    m_removeCmd->setDefaultShortcut(QKeySequence::Delete);
    QObject::connect(m_removeAction, &QAction::triggered, this, &PlaylistManagerWidget::removeCurrentPlaylist);

    m_savePlaylistAction->setStatusTip(tr("Save the selected playlist to the specified file"));
    m_savePlaylistCmd->setAttribute(ProxyAction::UpdateText);
    QObject::connect(m_savePlaylistAction, &QAction::triggered, this, [this] {
        if(const auto* playlist = actionPlaylist()) {
            Q_EMIT savePlaylistRequested(playlist->id());
        }
    });

    m_newPlaylistAction->setStatusTip(tr("Create a new empty playlist"));
    m_newPlaylistAction->setShortcutVisibleInContextMenu(true);
    QObject::connect(m_newPlaylistAction, &QAction::triggered, this, [this] {
        if(auto* newPlaylist = m_playlistController->playlistHandler()->createEmptyPlaylist()) {
            m_playlistController->changeCurrentPlaylist(newPlaylist);
        }
    });

    m_newAutoPlaylistAction->setStatusTip(tr("Create a new autoplaylist"));
    QObject::connect(m_newAutoPlaylistAction, &QAction::triggered, this, [this] { Q_EMIT newAutoPlaylistRequested(); });
}

void PlaylistManagerWidget::updateActionState() const
{
    Playlist* playlist = actionPlaylist();

    const bool hasPlaylist = playlist != nullptr;
    const bool isAuto      = hasPlaylist && playlist->isAutoPlaylist();

    if(m_activateAction) {
        m_activateAction->setEnabled(hasPlaylist);
    }
    if(m_editAutoPlaylistAction) {
        m_editAutoPlaylistAction->setEnabled(isAuto);
    }
    if(m_renameAction) {
        if(m_renameCmd) {
            m_renameAction->setShortcut(m_renameCmd->shortcut());
        }
        m_renameAction->setText(isAuto ? tr("Re&name autoplaylist") : tr("Re&name playlist"));
        m_renameAction->setEnabled(hasPlaylist);
    }
    if(m_removeAction) {
        if(m_removeCmd) {
            m_removeAction->setShortcut(m_removeCmd->shortcut());
        }
        m_removeAction->setText(isAuto ? tr("&Remove autoplaylist") : tr("&Remove playlist"));
        m_removeAction->setEnabled(hasPlaylist);
    }
    if(m_savePlaylistAction) {
        m_savePlaylistAction->setEnabled(hasPlaylist && playlist->trackCount() > 0);
    }
    if(m_newPlaylistAction && m_newPlaylistCmd) {
        m_newPlaylistAction->setShortcut(m_newPlaylistCmd->shortcut());
    }
}

QModelIndex PlaylistManagerWidget::actionProxyIndex() const
{
    if(m_contextMenuIndex.isValid()) {
        return m_contextMenuIndex;
    }
    return m_view->currentIndex();
}

Playlist* PlaylistManagerWidget::actionPlaylist() const
{
    const QModelIndex proxyIndex = actionProxyIndex();
    if(!proxyIndex.isValid()) {
        return nullptr;
    }

    const QModelIndex sourceIndex = m_proxyModel->mapToSource(proxyIndex);
    return m_model->playlistForRow(sourceIndex.row());
}

void PlaylistManagerWidget::activatePlaylist(const QModelIndex& proxyIndex) const
{
    if(!proxyIndex.isValid()) {
        return;
    }

    const QModelIndex sourceIndex = m_proxyModel->mapToSource(proxyIndex);
    if(auto* playlist = m_model->playlistForRow(sourceIndex.row())) {
        m_playlistController->changeCurrentPlaylist(playlist);
    }
}

void PlaylistManagerWidget::activateCurrentPlaylist() const
{
    activatePlaylist(actionProxyIndex());
}

void PlaylistManagerWidget::editAutoPlaylist(Playlist* playlist)
{
    if(!playlist || !playlist->isAutoPlaylist()) {
        return;
    }

    Q_EMIT editAutoPlaylistRequested(playlist->id());
}

void PlaylistManagerWidget::removePlaylist(const Playlist* playlist)
{
    if(!playlist) {
        return;
    }

    m_playlistController->removePlaylist(playlist->id(), this);
}

void PlaylistManagerWidget::editCurrentAutoPlaylist()
{
    editAutoPlaylist(actionPlaylist());
}

void PlaylistManagerWidget::removeCurrentPlaylist()
{
    removePlaylist(actionPlaylist());
}

void PlaylistManagerWidget::showPlaylistContextMenu(const QPoint& pos)
{
    Playlist* playlist{nullptr};
    QModelIndex proxyIndex;

    proxyIndex = m_view->indexAt(pos);
    if(proxyIndex.isValid()) {
        const QModelIndex sourceIndex = m_proxyModel->mapToSource(proxyIndex);
        playlist                      = m_model->playlistForRow(sourceIndex.row());
    }

    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    Utils::forwardMenuStatusTips(menu);

    if(playlist) {
        m_contextMenuIndex = proxyIndex;
        updateActionState();
        QObject::connect(menu, &QObject::destroyed, this, [this] {
            m_contextMenuIndex = QPersistentModelIndex{};
            updateActionState();
        });

        m_playlistController->uiController()->addPlaybackActions(menu, *playlist);
        menu->addAction(m_activateAction);

        if(playlist->isAutoPlaylist()) {
            menu->addAction(m_editAutoPlaylistCmd->action());
        }

        menu->addAction(m_renameCmd->action());

        if(!playlist->isAutoPlaylist() && !playlist->isRemote()) {
            auto* lockAction = new QAction(Gui::iconFromTheme(Constants::Icons::ReadOnly), tr("Lock playlist"), menu);
            lockAction->setCheckable(true);
            lockAction->setChecked(playlist->isLocked());
            QObject::connect(lockAction, &QAction::toggled, this, [this, id = playlist->id()](bool locked) {
                m_playlistController->playlistHandler()->setPlaylistLocked(id, locked);
            });
            menu->addAction(lockAction);
        }

        menu->addAction(m_removeCmd->action());

        menu->addSeparator();

        auto* presetsMenu  = menu->addMenu(tr("Apply preset"));
        const auto presets = m_playlistController->presetRegistry()->items();
        for(const auto& preset : presets) {
            auto* action = presetsMenu->addAction(preset.name);
            QObject::connect(action, &QAction::triggered, this, [this, presetId = preset.id, id = playlist->id()] {
                m_playlistController->applyPresetToPlaylists(presetId, {id});
            });
        }

        menu->addSeparator();
    }

    menu->addAction(m_newPlaylistCmd->action());
    menu->addAction(m_newAutoPlaylistCmd->action());

    const auto removedPlaylists = m_playlistController->playlistHandler()->removedPlaylists();
    if(!removedPlaylists.empty()) {
        auto* restoreMenu = new QMenu(tr("Restore deleted playlist"), menu);
        for(const auto* removedPlaylist : removedPlaylists) {
            const UId removedPlaylistId = removedPlaylist->id();
            auto* restoreAction         = new QAction(removedPlaylist->name(), restoreMenu);
            QObject::connect(restoreAction, &QAction::triggered, this, [this, removedPlaylistId] {
                m_playlistController->playlistHandler()->restorePlaylist(removedPlaylistId);
            });
            restoreMenu->addAction(restoreAction);
        }

        menu->addMenu(restoreMenu);
    }

    menu->addSeparator();

    if(playlist) {
        menu->addAction(m_savePlaylistCmd->action());
    }

    if(auto* saveAllPlaylists = m_actionManager->command(Constants::Actions::SaveAllPlaylists)) {
        menu->addAction(saveAllPlaylists->action());
    }

    if(playlist) {
        if(m_selectionController && playlist->trackCount() > 0) {
            menu->addSeparator();
            addPlaylistContentsMenu(menu, playlist);
        }
    }

    menu->addSeparator();

    auto* optionsMenu = new QMenu(tr("Options"), menu);

    auto* activateOnSelection = new QAction(tr("Activate on selection"), optionsMenu);
    activateOnSelection->setCheckable(true);
    activateOnSelection->setChecked(m_activateOnSelection);
    QObject::connect(activateOnSelection, &QAction::toggled, this,
                     [this](bool enabled) { m_activateOnSelection = enabled; });
    optionsMenu->addAction(activateOnSelection);

    menu->addMenu(optionsMenu);
    addConfigureAction(menu, false);

    menu->popup(m_view->viewport()->mapToGlobal(pos));
}

void PlaylistManagerWidget::showHeaderContextMenu(const QPoint& pos)
{
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    for(const auto column :
        {PlaylistManagerModel::Tracks, PlaylistManagerModel::Duration, PlaylistManagerModel::TotalSize}) {
        auto* action = new QAction(m_model->headerData(column, Qt::Horizontal, Qt::DisplayRole).toString(), menu);
        action->setCheckable(true);
        action->setChecked(!m_view->header()->isSectionHidden(column));
        QObject::connect(action, &QAction::toggled, this,
                         [this, column](bool visible) { m_view->header()->setSectionHidden(column, !visible); });
        menu->addAction(action);
    }

    menu->addSeparator();

    auto* resetAction = new QAction(tr("Restore playlist order"), menu);
    QObject::connect(resetAction, &QAction::triggered, this, [this] { resetToPlaylistIndexOrder(); });
    menu->addAction(resetAction);

    menu->popup(m_view->header()->viewport()->mapToGlobal(pos));
}

void PlaylistManagerWidget::showRenameEditor() const
{
    showRenameEditor(actionProxyIndex());
}

void PlaylistManagerWidget::showRenameEditor(const QModelIndex& proxyIndex) const
{
    if(!proxyIndex.isValid()) {
        return;
    }

    m_view->edit(proxyIndex.siblingAtColumn(PlaylistManagerModel::Name));
}

void PlaylistManagerWidget::selectCurrentPlaylist()
{
    auto* currentPlaylist         = m_playlistController->currentPlaylist();
    const QModelIndex sourceIndex = m_model->indexForPlaylist(currentPlaylist, PlaylistManagerModel::Name);
    if(!sourceIndex.isValid()) {
        return;
    }

    const QModelIndex proxyIndex = m_proxyModel->mapFromSource(sourceIndex);
    if(!proxyIndex.isValid()) {
        return;
    }

    m_selectingPlaylist = true;
    m_view->selectionModel()->setCurrentIndex(proxyIndex,
                                              QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    m_view->scrollTo(proxyIndex, QAbstractItemView::PositionAtCenter);
    m_selectingPlaylist = false;
}

void PlaylistManagerWidget::saveTopLevelState()
{
    QJsonObject layoutData;
    saveLayoutData(layoutData);
    layoutData["Geometry"_L1] = QString::fromUtf8(saveGeometry().toBase64());

    FyStateSettings stateSettings;
    stateSettings.setValue(PlaylistManagerState, layoutData);
}

void PlaylistManagerWidget::loadTopLevelState()
{
    const FyStateSettings stateSettings;

    const QJsonObject layoutData = stateSettings.value(PlaylistManagerState).toJsonObject();
    if(layoutData.isEmpty()) {
        m_topLevelStateLoaded = true;
        return;
    }

    loadLayoutData(layoutData);

    if(layoutData.contains("Geometry"_L1)) {
        restoreGeometry(QByteArray::fromBase64(layoutData.value("Geometry"_L1).toString().toUtf8()));
    }

    m_topLevelStateLoaded = true;
}
} // namespace Fooyin

#include "moc_playlistmanagerwidget.cpp"
#include "playlistmanagerwidget.moc"
