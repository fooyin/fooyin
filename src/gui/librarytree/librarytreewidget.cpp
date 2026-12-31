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

#include "librarytreewidget.h"

#include "artwork/artworksourcepreference.h"
#include "contextmenuids.h"
#include "guistyleutils.h"
#include "internalguisettings.h"
#include "librarytree/librarytreecontroller.h"
#include "librarytreeconfigwidget.h"
#include "librarytreedelegate.h"
#include "librarytreegroupeditordialog.h"
#include "librarytreegroupregistry.h"
#include "librarytreemodel.h"
#include "librarytreeview.h"
#include "playlist/playlistcontroller.h"
#include "search/searchwidget.h"
#include "widgets/librarysetupprompt.h"

#include <core/application.h>
#include <core/coresettings.h>
#include <core/library/libraryinfo.h>
#include <core/library/librarymanager.h>
#include <core/library/musiclibrary.h>
#include <core/player/playercontroller.h>
#include <core/player/playerdefs.h>
#include <core/playlist/playlisthandler.h>
#include <core/scripting/trackqueryfilter.h>
#include <gui/configdialog.h>
#include <gui/contextmenuutils.h>
#include <gui/coverprovider.h>
#include <gui/guiconstants.h>
#include <gui/guisettings.h>
#include <gui/guistyleprovider.h>
#include <gui/guiutils.h>
#include <gui/iconloader.h>
#include <gui/trackselectioncontroller.h>
#include <gui/widgets/backgroundimagesource.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/actions/widgetcontext.h>
#include <utils/async.h>
#include <utils/datastream.h>
#include <utils/fileutils.h>
#include <utils/signalthrottler.h>
#include <utils/tooltipfilter.h>
#include <utils/utils.h>

#include <QActionGroup>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFileInfo>
#include <QGridLayout>
#include <QHeaderView>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMenu>
#include <QPersistentModelIndex>
#include <QSignalBlocker>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>
#include <set>
#include <stack>

using namespace Qt::StringLiterals;

constexpr auto LibTreePlaylist = "␟LibTreePlaylist␟";

// Settings
constexpr auto LibTreeDoubleClickKey           = u"LibraryTree/DoubleClickBehaviour";
constexpr auto LibTreeMiddleClickKey           = u"LibraryTree/MiddleClickBehaviour";
constexpr auto LibTreePlaylistEnabledKey       = u"LibraryTree/SelectionPlaylistEnabled";
constexpr auto LibTreeAutoSwitchKey            = u"LibraryTree/SelectionPlaylistAutoSwitch";
constexpr auto LibTreeAutoPlaylistKey          = u"LibraryTree/SelectionPlaylistName";
constexpr auto LibTreeScrollBarKey             = u"LibraryTree/Scrollbar";
constexpr auto LibTreeAltColoursKey            = u"LibraryTree/AlternatingColours";
constexpr auto LibTreeRowHeightKey             = u"LibraryTree/RowHeight";
constexpr auto LibTreeSendPlaybackKey          = u"LibraryTree/StartPlaybackOnSend";
constexpr auto LibTreeRestoreStateKey          = u"LibraryTree/RestoreState";
constexpr auto LibTreeExpandSingleClickKey     = u"LibraryTree/ExpandOnSingleClick";
constexpr auto LibTreeShowControlsKey          = u"LibraryTree/ShowControls";
constexpr auto LibTreeControlsPosKey           = u"LibraryTree/ControlsPosition";
constexpr auto LibTreeAutoExpandSearchLimitKey = u"LibraryTree/AutoExpandSearchResultLimit";
constexpr auto LibTreeKeepAliveKey             = u"LibraryTree/KeepAlive";
constexpr auto LibTreeAnimatedKey              = u"LibraryTree/Animated";
constexpr auto LibTreeHeaderKey                = u"LibraryTree/Header";
constexpr auto LibTreeShowSummaryNodeKey       = u"LibraryTree/ShowSummaryNode";
constexpr auto LibTreeSummaryNodeTitleKey      = u"LibraryTree/SummaryNodeTitle";
constexpr auto LibTreeCoverSourceKey           = u"LibraryTree/CoverSource";
constexpr auto LibTreeArtworkRadiusKey         = u"LibraryTree/ArtworkCornerRadius";
constexpr auto LibTreePlayingRowFontKey        = u"LibraryTree/PlayingRowFont";
constexpr auto LibTreePlayingRowColourKey      = u"LibraryTree/PlayingRowColour";
constexpr auto LibTreeBackgroundKey            = u"LibraryTree/Background";

namespace Fooyin {
using namespace Settings::Gui::Internal;

namespace {
QModelIndexList filterAncestors(const QModelIndexList& indexes)
{
    QModelIndexList filteredIndexes;
    QModelIndexList indexesToRemove;

    for(const QModelIndex& index : indexes) {
        const QModelIndex parentIndex = index.parent();
        if(indexes.contains(parentIndex) || filteredIndexes.contains(parentIndex)) {
            for(const QModelIndex& childIndex : filteredIndexes) {
                if(childIndex.parent() == parentIndex) {
                    indexesToRemove.emplace_back(childIndex);
                }
            }
        }
        else {
            filteredIndexes.emplace_back(index);
        }
    }

    for(const QModelIndex& index : std::as_const(indexesToRemove)) {
        filteredIndexes.removeAll(index);
    }

    return filteredIndexes;
}

QModelIndexList getAllChildren(QAbstractItemModel* model, const QModelIndex& parent)
{
    QModelIndexList children;

    if(model->canFetchMore(parent)) {
        model->fetchMore(parent);
    }

    const int childCount = model->rowCount(parent);
    for(int row{0}; row < childCount; ++row) {
        const QModelIndex child = model->index(row, 0, parent);
        children.append(child);
        children.append(getAllChildren(model, child));
    }

    return children;
}

QModelIndexList filterLeafNodes(QAbstractItemModel* model, const QModelIndexList& indexes)
{
    QModelIndexList leafNodes;
    QSet<QModelIndex> processedIndexes;

    for(const QModelIndex& index : indexes) {
        const QModelIndexList children = getAllChildren(model, index);

        if(children.isEmpty()) {
            leafNodes.append(index);
        }
        else {
            for(const QModelIndex& child : children) {
                if(model->rowCount(child) == 0 && !processedIndexes.contains(child)) {
                    leafNodes.append(child);
                    processedIndexes.insert(child);
                }
            }
        }
    }

    return leafNodes;
}

TrackList tracksForIndexes(LibraryTreeSortModel* model, const QModelIndexList& indexes)
{
    TrackList tracks;
    int totalTrackCount{0};

    for(const QModelIndex& index : indexes) {
        totalTrackCount += index.data(LibraryTreeItem::TrackCount).toInt();
    }

    if(totalTrackCount > 0) {
        tracks.reserve(static_cast<size_t>(totalTrackCount));
    }

    model->appendTracksForIndexes(indexes, tracks);

    return tracks;
}

} // namespace

LibraryTreeWidget::LibraryTreeWidget(ActionManager* actionManager, PlaylistController* playlistController,
                                     TrackSelectionController* trackSelection, LibraryTreeController* controller,
                                     Application* core, CoverRepository* coverRepository,
                                     GuiStyleProvider* styleProvider, QWidget* parent)
    : FyWidget{parent}
    , m_actionManager{actionManager}
    , m_libraryManager{core->libraryManager()}
    , m_library{core->library()}
    , m_playlistHandler{playlistController->playlistHandler()}
    , m_playerController{playlistController->playerController()}
    , m_playlistController{playlistController}
    , m_groupsRegistry{controller->groupRegistry()}
    , m_trackSelection{trackSelection}
    , m_settings{core->settingsManager()}
    , m_styleProvider{styleProvider}
    , m_styleInitialised{false}
    , m_backgroundSource{new BackgroundImageSource(new CoverProvider(coverRepository, this), m_playerController,
                                                   m_trackSelection, this)}
    , m_resetThrottler{new SignalThrottler(this)}
    , m_layout{new QVBoxLayout(this)}
    , m_controlsLayout{nullptr}
    , m_groupSelector{nullptr}
    , m_searchBar{nullptr}
    , m_controlsVisibleByDefault{false}
    , m_libraryTree{new LibraryTreeView(this)}
    , m_delegate{new LibraryTreeDelegate(this)}
    , m_model{new LibraryTreeModel(core->libraryManager(), core->audioLoader(), coverRepository, m_settings,
                                   styleProvider, this)}
    , m_sortProxy{new LibraryTreeSortModel(this)}
    , m_widgetContext{new WidgetContext(
          this,
          Context{IdList{Constants::Context::TrackSelection, Id{"Fooyin.Context.LibraryTree."}.append(this->id())}},
          this)}
    , m_addToQueueAction{new QAction(tr("&Add to playback queue"), this)}
    , m_queueNextAction{new QAction(tr("&Queue to play next"), this)}
    , m_sendToQueueAction{new QAction(tr("Replace playback qu&eue"), this)}
    , m_removeFromQueueAction{new QAction(tr("&Remove from playback queue"), this)}
    , m_playAction{new QAction(tr("&Play"), this)}
    , m_doubleClickAction{TrackAction::None}
    , m_middleClickAction{TrackAction::None}
    , m_currentEmptySearchMode{EmptySearchMode::Clear}
    , m_searchRevision{0}
    , m_updating{false}
    , m_playlist{nullptr}
{
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->addWidget(m_libraryTree);

    new LibrarySetupPrompt(m_libraryManager, m_settings, m_libraryTree);

    m_sortProxy->setSourceModel(m_model);
    m_libraryTree->setModel(m_sortProxy);
    m_libraryTree->setItemDelegate(m_delegate);
    m_libraryTree->viewport()->installEventFilter(new ToolTipFilter(this));

    QObject::connect(m_libraryTree, &LibraryTreeView::displayChanged, m_model, &LibraryTreeModel::resetPalette);
    QObject::connect(m_backgroundSource, &BackgroundImageSource::pixmapChanged, m_libraryTree,
                     &LibraryTreeView::setBackgroundPixmap);

    if(const auto initialGroup = m_groupsRegistry->itemByIndex(0)) {
        changeGrouping(initialGroup.value());
    }

    m_actionManager->addContextObject(m_widgetContext);
    Context actionContext = m_widgetContext->context();
    actionContext.erase(Constants::Context::TrackSelection);

    m_model->setPlayState(playlistController->playerController()->playState());

    Gui::setThemeIcon(m_addToQueueAction, Constants::Icons::Add);
    Gui::setThemeIcon(m_removeFromQueueAction, Constants::Icons::Remove);
    Gui::setThemeIcon(m_playAction, Constants::Icons::Play);

    m_playAction->setStatusTip(tr("Start playback of the selected tracks"));
    QObject::connect(m_playAction, &QAction::triggered, this, &LibraryTreeWidget::handlePlaySelection);

    m_addToQueueAction->setEnabled(false);
    m_actionManager->registerAction(m_addToQueueAction, Constants::Actions::AddToQueue, actionContext);
    QObject::connect(m_addToQueueAction, &QAction::triggered, this,
                     [this] { queueSelectedTracks(TrackAction::AddToQueue); });

    m_queueNextAction->setEnabled(false);
    m_actionManager->registerAction(m_queueNextAction, Constants::Actions::QueueNext, actionContext);
    QObject::connect(m_queueNextAction, &QAction::triggered, this,
                     [this] { queueSelectedTracks(TrackAction::QueueNext); });

    m_sendToQueueAction->setStatusTip(tr("Replace the playback queue with the selected tracks"));
    m_sendToQueueAction->setEnabled(false);
    m_actionManager->registerAction(m_sendToQueueAction, Constants::Actions::SendToQueue, actionContext);
    QObject::connect(m_sendToQueueAction, &QAction::triggered, this,
                     [this] { queueSelectedTracks(TrackAction::SendToQueue); });

    m_removeFromQueueAction->setVisible(false);
    m_actionManager->registerAction(m_removeFromQueueAction, Constants::Actions::RemoveFromQueue, actionContext);
    QObject::connect(m_removeFromQueueAction, &QAction::triggered, this, [this] { dequeueSelectedTracks(); });

    setObjectName(LibraryTreeWidget::name());
    setFeature(FyWidget::Search);

    m_config = defaultConfig();
    applyConfig(m_config);

    setupConnections();
}

LibraryTreeWidget::~LibraryTreeWidget()
{
    QObject::disconnect(m_resetThrottler, nullptr, this, nullptr);
}

QString LibraryTreeWidget::name() const
{
    return tr("Library Tree");
}

QString LibraryTreeWidget::layoutName() const
{
    return u"LibraryTree"_s;
}

void LibraryTreeWidget::saveLayoutData(QJsonObject& layout)
{
    saveConfigToLayout(m_config, layout);
    layout["Grouping"_L1] = m_grouping.id;
    layout["State"_L1]    = QString::fromUtf8(saveState().toBase64());

    if(m_searchBar) {
        QJsonObject searchState;
        m_searchBar->saveLayoutData(searchState);
        layout["SearchBar"_L1] = searchState;
    }
}

void LibraryTreeWidget::loadLayoutData(const QJsonObject& layout)
{
    applyConfig(configFromLayout(layout));

    if(layout.contains("Grouping"_L1)) {
        if(const auto grouping = m_groupsRegistry->itemById(layout.value("Grouping"_L1).toInt())) {
            if(grouping->isValid()) {
                changeGrouping(grouping.value());
            }
        }
    }

    if(layout.contains("State"_L1)) {
        m_pendingState = QByteArray::fromBase64(layout.value("State"_L1).toString().toUtf8());
        if(!m_pendingState.isEmpty() && m_config.restoreState) {
            m_libraryTree->setLoading(true);
        }
    }

    if(m_searchBar && layout.value("SearchBar"_L1).isObject()) {
        m_searchBar->loadLayoutData(layout.value("SearchBar"_L1).toObject());
    }
}

void LibraryTreeWidget::populateContextMenu(QMenu* menu)
{
    const bool hasSelection = m_libraryTree->selectionModel()->hasSelection();

    ContextMenuUtils::renderStaticContextMenu(
        menu, ContextMenuIds::LibraryTree::DefaultItems, m_settings->value<ContextMenuLibraryTreeLayout>(),
        m_settings->value<ContextMenuLibraryTreeDisabledSections>(),
        [&](const auto& id, QMenu* targetMenu, const auto& sectionEnabled) {
            if(id == QLatin1StringView{ContextMenuIds::LibraryTree::Play}) {
                if(hasSelection && sectionEnabled(ContextMenuIds::LibraryTree::Play)) {
                    targetMenu->addAction(m_playAction);
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::AddToCurrent}) {
                if(!hasSelection || !sectionEnabled(Constants::Actions::AddToCurrent)) {
                    return;
                }

                if(const auto* addCurrentCmd = m_actionManager->command(Constants::Actions::AddToCurrent)) {
                    targetMenu->addAction(addCurrentCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::AddToActive}) {
                if(!hasSelection || !sectionEnabled(Constants::Actions::AddToActive)) {
                    return;
                }

                if(const auto* addActiveCmd = m_actionManager->command(Constants::Actions::AddToActive)) {
                    targetMenu->addAction(addActiveCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::SendToCurrent}) {
                if(!hasSelection || !sectionEnabled(Constants::Actions::SendToCurrent)) {
                    return;
                }

                if(const auto* sendCurrentCmd = m_actionManager->command(Constants::Actions::SendToCurrent)) {
                    targetMenu->addAction(sendCurrentCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::SendToNew}) {
                if(!hasSelection || !sectionEnabled(Constants::Actions::SendToNew)) {
                    return;
                }

                if(const auto* sendNewCmd = m_actionManager->command(Constants::Actions::SendToNew)) {
                    targetMenu->addAction(sendNewCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::AddToPlaylist}) {
                if(hasSelection && sectionEnabled(Constants::Actions::AddToPlaylist)) {
                    auto* playlistMenu = new QMenu(tr("Add to playlist"), targetMenu);
                    m_trackSelection->addTrackAddToPlaylistContextMenu(playlistMenu, m_widgetContext);
                    if(!playlistMenu->actions().empty()) {
                        targetMenu->addMenu(playlistMenu);
                    }
                    else {
                        playlistMenu->deleteLater();
                    }
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::AddToQueue}) {
                if(!hasSelection || !sectionEnabled(Constants::Actions::AddToQueue)) {
                    return;
                }

                if(const auto* addQueueCmd = m_actionManager->command(Constants::Actions::AddToQueue)) {
                    targetMenu->addAction(addQueueCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::QueueNext}) {
                if(!hasSelection || !sectionEnabled(Constants::Actions::QueueNext)) {
                    return;
                }

                if(const auto* queueNextCmd = m_actionManager->command(Constants::Actions::QueueNext)) {
                    targetMenu->addAction(queueNextCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::SendToQueue}) {
                if(!hasSelection || !sectionEnabled(Constants::Actions::SendToQueue)) {
                    return;
                }

                if(const auto* sendToQueueCmd = m_actionManager->command(Constants::Actions::SendToQueue)) {
                    targetMenu->addAction(sendToQueueCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::RemoveFromQueue}) {
                if(!hasSelection || !sectionEnabled(Constants::Actions::RemoveFromQueue)) {
                    return;
                }

                if(const auto* removeQueueCmd = m_actionManager->command(Constants::Actions::RemoveFromQueue)) {
                    targetMenu->addAction(removeQueueCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{ContextMenuIds::LibraryTree::Grouping}) {
                if(sectionEnabled(ContextMenuIds::LibraryTree::Grouping)) {
                    addGroupMenu(targetMenu);
                }
                return;
            }
            if(id == QLatin1StringView{ContextMenuIds::LibraryTree::Display}) {
                if(sectionEnabled(ContextMenuIds::LibraryTree::Display)) {
                    addDisplayMenu(targetMenu);
                }
                return;
            }
            if(id == QLatin1StringView{ContextMenuIds::LibraryTree::Configure}) {
                if(sectionEnabled(ContextMenuIds::LibraryTree::Configure)) {
                    addConfigureAction(targetMenu, false);
                }
            }
            if(id == QLatin1StringView{ContextMenuIds::LibraryTree::OpenFolder}) {
                if(hasSelection && sectionEnabled(ContextMenuIds::LibraryTree::OpenFolder)) {
                    addOpenMenu(targetMenu);
                }
                return;
            }
            if(id == QLatin1StringView{ContextMenuIds::LibraryTree::TrackActions}) {
                if(hasSelection && sectionEnabled(ContextMenuIds::LibraryTree::TrackActions)) {
                    m_trackSelection->addTrackContextMenu(targetMenu, m_widgetContext);
                }
                return;
            }
        });
}

void LibraryTreeWidget::enableIntegratedControls(SearchController* searchController, bool visibleByDefault)
{
    if(m_searchBar) {
        return;
    }

    m_controlsVisibleByDefault = visibleByDefault;
    m_config.showControls      = defaultConfig().showControls;

    m_groupSelector = new QComboBox(this);
    m_searchBar
        = new SearchWidget(searchController, m_playlistController, m_library, m_libraryManager, m_settings, this);
    m_searchBar->setSearchTarget(this);

    m_controlsLayout = new QHBoxLayout();
    m_controlsLayout->setContentsMargins({});
    m_controlsLayout->addWidget(m_groupSelector);
    m_controlsLayout->addWidget(m_searchBar, 1);

    setControlsVisible(m_config.showControls);
    setControlsPosition(m_config.controlsPosition);

    refreshGroupingSelector();

    QObject::connect(m_groupSelector, &QComboBox::currentIndexChanged, this, [this](int index) {
        if(index < 0) {
            return;
        }

        if(const auto grouping = m_groupsRegistry->itemById(m_groupSelector->itemData(index).toInt())) {
            changeGrouping(grouping.value());
        }
    });
    QObject::connect(m_groupsRegistry, &RegistryBase::itemAdded, this, &LibraryTreeWidget::refreshGroupingSelector);
    QObject::connect(m_groupsRegistry, &RegistryBase::itemChanged, this, &LibraryTreeWidget::refreshGroupingSelector);
    QObject::connect(m_groupsRegistry, &RegistryBase::itemRemoved, this, &LibraryTreeWidget::refreshGroupingSelector);

    Context actionContext = m_widgetContext->context();
    actionContext.erase(Constants::Context::TrackSelection);

    auto* focusSearch = new QAction(tr("Focus search"), this);
    focusSearch->setStatusTip(tr("Focus the integrated search bar"));
    m_actionManager->registerAction(focusSearch, Constants::Actions::SearchPlaylist, actionContext);
    QObject::connect(focusSearch, &QAction::triggered, this, [this] {
        if(!m_config.showControls) {
            auto config{m_config};
            config.showControls = true;
            applyConfig(config);
        }
        m_searchBar->setFocus(Qt::ShortcutFocusReason);
        m_searchBar->selectAll();
    });
}

void LibraryTreeWidget::searchEvent(const SearchRequest& request)
{
    searchChanged(request);
}

LibraryTreeWidget::ConfigData LibraryTreeWidget::factoryConfig() const
{
    ConfigData config;
    config.showControls = m_controlsVisibleByDefault;
    config.showHeader   = !isWindow();
    return config;
}

LibraryTreeWidget::ConfigData LibraryTreeWidget::defaultConfig() const
{
    auto config{factoryConfig()};

    config.doubleClickAction = m_settings->fileValue(LibTreeDoubleClickKey, config.doubleClickAction).toInt();
    config.middleClickAction = m_settings->fileValue(LibTreeMiddleClickKey, config.middleClickAction).toInt();
    config.sendPlayback      = m_settings->fileValue(LibTreeSendPlaybackKey, config.sendPlayback).toBool();
    config.playlistEnabled   = m_settings->fileValue(LibTreePlaylistEnabledKey, config.playlistEnabled).toBool();
    config.autoSwitch        = m_settings->fileValue(LibTreeAutoSwitchKey, config.autoSwitch).toBool();
    config.preservePlaybackPlaylist
        = m_settings->fileValue(LibTreeKeepAliveKey, config.preservePlaybackPlaylist).toBool();
    config.playlistName = m_settings->fileValue(LibTreeAutoPlaylistKey, config.playlistName).toString();
    config.restoreState = m_settings->fileValue(LibTreeRestoreStateKey, config.restoreState).toBool();
    config.expandOnSingleClick
        = m_settings->fileValue(LibTreeExpandSingleClickKey, config.expandOnSingleClick).toBool();
    config.showControls     = m_settings->fileValue(LibTreeShowControlsKey, config.showControls).toBool();
    config.controlsPosition = static_cast<ControlsPosition>(
        m_settings->fileValue(LibTreeControlsPosKey, static_cast<int>(config.controlsPosition)).toInt());
    config.autoExpandSearchResultLimit
        = m_settings->fileValue(LibTreeAutoExpandSearchLimitKey, config.autoExpandSearchResultLimit).toInt();
    config.animated            = m_settings->fileValue(LibTreeAnimatedKey, config.animated).toBool();
    config.showHeader          = m_settings->fileValue(LibTreeHeaderKey, config.showHeader).toBool();
    config.showScrollbar       = m_settings->fileValue(LibTreeScrollBarKey, config.showScrollbar).toBool();
    config.alternatingRows     = m_settings->fileValue(LibTreeAltColoursKey, config.alternatingRows).toBool();
    config.showSummaryNode     = m_settings->fileValue(LibTreeShowSummaryNodeKey, config.showSummaryNode).toBool();
    config.summaryNodeTitle    = m_settings->fileValue(LibTreeSummaryNodeTitleKey, config.summaryNodeTitle).toString();
    config.rowHeight           = m_settings->fileValue(LibTreeRowHeightKey, config.rowHeight).toInt();
    config.coverSource         = artworkSourceFromInt(m_settings->fileValue(LibTreeCoverSourceKey, -1).toInt());
    config.iconSize            = m_settings->value<LibTreeIconSize>().toSize();
    config.artworkCornerRadius = m_settings->fileValue(LibTreeArtworkRadiusKey, config.artworkCornerRadius).toInt();
    config.playingRowFont      = m_settings->fileValue(LibTreePlayingRowFontKey, config.playingRowFont).toString();
    config.playingRowBrush
        = readOptionalBrushSource(QJsonValue::fromVariant(m_settings->fileValue(LibTreePlayingRowColourKey)));
    config.background.loadLayout(QJsonObject::fromVariantMap(m_settings->fileValue(LibTreeBackgroundKey).toMap()));

    return config;
}

const LibraryTreeWidget::ConfigData& LibraryTreeWidget::currentConfig() const
{
    return m_config;
}

void LibraryTreeWidget::saveDefaults(const ConfigData& config) const
{
    m_settings->fileSet(LibTreeDoubleClickKey, config.doubleClickAction);
    m_settings->fileSet(LibTreeMiddleClickKey, config.middleClickAction);
    m_settings->fileSet(LibTreeSendPlaybackKey, config.sendPlayback);
    m_settings->fileSet(LibTreePlaylistEnabledKey, config.playlistEnabled);
    m_settings->fileSet(LibTreeAutoSwitchKey, config.autoSwitch);
    m_settings->fileSet(LibTreeKeepAliveKey, config.preservePlaybackPlaylist);
    m_settings->fileSet(LibTreeAutoPlaylistKey, config.playlistName);
    m_settings->fileSet(LibTreeRestoreStateKey, config.restoreState);
    m_settings->fileSet(LibTreeExpandSingleClickKey, config.expandOnSingleClick);
    m_settings->fileSet(LibTreeShowControlsKey, config.showControls);
    m_settings->fileSet(LibTreeControlsPosKey, static_cast<int>(config.controlsPosition));
    m_settings->fileSet(LibTreeAutoExpandSearchLimitKey, config.autoExpandSearchResultLimit);
    m_settings->fileSet(LibTreeAnimatedKey, config.animated);
    m_settings->fileSet(LibTreeHeaderKey, config.showHeader);
    m_settings->fileSet(LibTreeScrollBarKey, config.showScrollbar);
    m_settings->fileSet(LibTreeAltColoursKey, config.alternatingRows);
    m_settings->fileSet(LibTreeShowSummaryNodeKey, config.showSummaryNode);
    m_settings->fileSet(LibTreeSummaryNodeTitleKey, config.summaryNodeTitle);
    m_settings->fileSet(LibTreeRowHeightKey, config.rowHeight);
    m_settings->fileSet(LibTreeCoverSourceKey, artworkSourceValue(config.coverSource));
    m_settings->set<LibTreeIconSize>(config.iconSize);
    m_settings->fileSet(LibTreeArtworkRadiusKey, config.artworkCornerRadius);
    m_settings->fileSet(LibTreePlayingRowFontKey, config.playingRowFont);
    m_settings->fileSet(LibTreePlayingRowColourKey,
                        config.playingRowBrush ? QVariant{brushSourceToJson(*config.playingRowBrush).toVariantMap()}
                                               : QVariant{});

    QJsonObject background;
    config.background.saveLayout(background);
    m_settings->fileSet(LibTreeBackgroundKey, background.toVariantMap());
}

void LibraryTreeWidget::clearSavedDefaults() const
{
    m_settings->fileRemove(LibTreeDoubleClickKey);
    m_settings->fileRemove(LibTreeMiddleClickKey);
    m_settings->fileRemove(LibTreeSendPlaybackKey);
    m_settings->fileRemove(LibTreePlaylistEnabledKey);
    m_settings->fileRemove(LibTreeAutoSwitchKey);
    m_settings->fileRemove(LibTreeKeepAliveKey);
    m_settings->fileRemove(LibTreeAutoPlaylistKey);
    m_settings->fileRemove(LibTreeRestoreStateKey);
    m_settings->fileRemove(LibTreeExpandSingleClickKey);
    m_settings->fileRemove(LibTreeShowControlsKey);
    m_settings->fileRemove(LibTreeControlsPosKey);
    m_settings->fileRemove(LibTreeAutoExpandSearchLimitKey);
    m_settings->fileRemove(LibTreeAnimatedKey);
    m_settings->fileRemove(LibTreeHeaderKey);
    m_settings->fileRemove(LibTreeScrollBarKey);
    m_settings->fileRemove(LibTreeAltColoursKey);
    m_settings->fileRemove(LibTreeShowSummaryNodeKey);
    m_settings->fileRemove(LibTreeSummaryNodeTitleKey);
    m_settings->fileRemove(LibTreeRowHeightKey);
    m_settings->fileRemove(LibTreeCoverSourceKey);
    m_settings->reset<LibTreeIconSize>();
    m_settings->fileRemove(LibTreeArtworkRadiusKey);
    m_settings->fileRemove(LibTreePlayingRowFontKey);
    m_settings->fileRemove(LibTreePlayingRowColourKey);
    m_settings->fileRemove(LibTreeBackgroundKey);
}

void LibraryTreeWidget::applyConfig(const ConfigData& config)
{
    m_config = config;
    m_config.background.normalise();

    if(!m_config.iconSize.isValid()) {
        m_config.iconSize = factoryConfig().iconSize;
    }

    m_config.rowHeight                   = std::max(m_config.rowHeight, 0);
    m_config.autoExpandSearchResultLimit = std::max(m_config.autoExpandSearchResultLimit, 0);
    m_config.artworkCornerRadius         = std::clamp(m_config.artworkCornerRadius, 0, 100);

    if(m_config.summaryNodeTitle.isEmpty()) {
        m_config.summaryNodeTitle = factoryConfig().summaryNodeTitle;
    }
    if(m_config.controlsPosition != ControlsPosition::Top && m_config.controlsPosition != ControlsPosition::Bottom) {
        m_config.controlsPosition = factoryConfig().controlsPosition;
    }

    m_doubleClickAction = static_cast<TrackAction>(m_config.doubleClickAction);
    m_middleClickAction = static_cast<TrackAction>(m_config.middleClickAction);

    m_libraryTree->setExpandsOnDoubleClick(m_doubleClickAction == TrackAction::None
                                           || m_doubleClickAction == TrackAction::Play);
    m_libraryTree->setExpandsOnSingleClick(m_config.expandOnSingleClick, m_doubleClickAction != TrackAction::None);
    setControlsVisible(m_config.showControls);
    setControlsPosition(m_config.controlsPosition);
    m_trackSelection->changePlaybackOnSend(m_widgetContext, m_config.sendPlayback);
    m_libraryTree->setAnimated(m_config.animated);
    m_libraryTree->setHeaderHidden(!m_config.showHeader);
    setScrollbarEnabled(m_config.showScrollbar);
    m_libraryTree->setAlternatingRowColors(m_config.alternatingRows);
    m_model->setRowHeight(m_config.rowHeight);
    m_model->setCoverSource(m_config.coverSource);
    m_model->setPlayingRowStyle(m_config.playingRowFont, m_config.playingRowBrush);
    m_model->setSummaryNodeConfig(m_config.showSummaryNode, m_config.summaryNodeTitle);
    m_libraryTree->setIconSize(m_config.iconSize);
    m_delegate->setArtworkCornerRadius(m_config.artworkCornerRadius);
    applyBackground();
    m_libraryTree->viewport()->update();

    QMetaObject::invokeMethod(m_libraryTree->itemDelegate(), "sizeHintChanged", Q_ARG(QModelIndex, {}));

    Q_EMIT configChanged();
}

LibraryTreeWidget::ConfigData LibraryTreeWidget::configFromLayout(const QJsonObject& layout) const
{
    ConfigData config{defaultConfig()};

    config.doubleClickAction        = layout.value("DoubleClickAction"_L1).toInt(config.doubleClickAction);
    config.middleClickAction        = layout.value("MiddleClickAction"_L1).toInt(config.middleClickAction);
    config.sendPlayback             = layout.value("SendPlayback"_L1).toBool(config.sendPlayback);
    config.playlistEnabled          = layout.value("PlaylistEnabled"_L1).toBool(config.playlistEnabled);
    config.autoSwitch               = layout.value("AutoSwitch"_L1).toBool(config.autoSwitch);
    config.preservePlaybackPlaylist = layout.value("KeepAlive"_L1).toBool(config.preservePlaybackPlaylist);
    config.playlistName             = layout.value("PlaylistName"_L1).toString(config.playlistName);
    config.restoreState             = layout.value("RestoreState"_L1).toBool(config.restoreState);
    config.expandOnSingleClick      = layout.value("ExpandOnSingleClick"_L1).toBool(config.expandOnSingleClick);
    config.showControls             = layout.value("ShowControls"_L1).toBool(config.showControls);

    if(layout.contains("ControlsPosition"_L1)) {
        const auto position = static_cast<ControlsPosition>(layout.value("ControlsPosition"_L1).toInt());
        if(position == ControlsPosition::Top || position == ControlsPosition::Bottom) {
            config.controlsPosition = position;
        }
    }

    config.autoExpandSearchResultLimit
        = layout.value("AutoExpandSearchResultLimit"_L1).toInt(config.autoExpandSearchResultLimit);
    config.animated         = layout.value("Animated"_L1).toBool(config.animated);
    config.showHeader       = layout.value("ShowHeader"_L1).toBool(config.showHeader);
    config.showScrollbar    = layout.value("ShowScrollbar"_L1).toBool(config.showScrollbar);
    config.alternatingRows  = layout.value("AlternatingRows"_L1).toBool(config.alternatingRows);
    config.showSummaryNode  = layout.value("ShowSummaryNode"_L1).toBool(config.showSummaryNode);
    config.summaryNodeTitle = layout.value("SummaryNodeTitle"_L1).toString(config.summaryNodeTitle);
    config.rowHeight        = layout.value("RowHeight"_L1).toInt(config.rowHeight);

    if(layout.contains("IconWidth"_L1) && layout.contains("IconHeight"_L1)) {
        config.iconSize = {layout.value("IconWidth"_L1).toInt(), layout.value("IconHeight"_L1).toInt()};
    }

    config.coverSource
        = artworkSourceFromInt(layout.value("CoverSource"_L1).toInt(artworkSourceValue(config.coverSource)));
    config.artworkCornerRadius = layout.value("ArtworkCornerRadius"_L1).toInt(config.artworkCornerRadius);
    config.playingRowFont      = layout.value("PlayingRowFont"_L1).toString(config.playingRowFont);
    config.playingRowBrush     = readOptionalBrushSource(layout.value("PlayingRowColour"_L1), config.playingRowBrush);
    config.background.loadLayout(layout.value("Background"_L1).toObject());

    if(!config.iconSize.isValid()) {
        config.iconSize = factoryConfig().iconSize;
    }

    config.rowHeight                   = std::max(config.rowHeight, 0);
    config.autoExpandSearchResultLimit = std::max(config.autoExpandSearchResultLimit, 0);
    config.artworkCornerRadius         = std::clamp(config.artworkCornerRadius, 0, 100);

    if(config.summaryNodeTitle.isEmpty()) {
        config.summaryNodeTitle = factoryConfig().summaryNodeTitle;
    }

    return config;
}

void LibraryTreeWidget::saveConfigToLayout(const ConfigData& config, QJsonObject& layout)
{
    layout["DoubleClickAction"_L1]           = config.doubleClickAction;
    layout["MiddleClickAction"_L1]           = config.middleClickAction;
    layout["SendPlayback"_L1]                = config.sendPlayback;
    layout["PlaylistEnabled"_L1]             = config.playlistEnabled;
    layout["AutoSwitch"_L1]                  = config.autoSwitch;
    layout["KeepAlive"_L1]                   = config.preservePlaybackPlaylist;
    layout["PlaylistName"_L1]                = config.playlistName;
    layout["RestoreState"_L1]                = config.restoreState;
    layout["ExpandOnSingleClick"_L1]         = config.expandOnSingleClick;
    layout["ShowControls"_L1]                = config.showControls;
    layout["ControlsPosition"_L1]            = static_cast<int>(config.controlsPosition);
    layout["AutoExpandSearchResultLimit"_L1] = config.autoExpandSearchResultLimit;
    layout["Animated"_L1]                    = config.animated;
    layout["ShowHeader"_L1]                  = config.showHeader;
    layout["ShowScrollbar"_L1]               = config.showScrollbar;
    layout["AlternatingRows"_L1]             = config.alternatingRows;
    layout["ShowSummaryNode"_L1]             = config.showSummaryNode;
    layout["SummaryNodeTitle"_L1]            = config.summaryNodeTitle;
    layout["RowHeight"_L1]                   = config.rowHeight;
    layout["CoverSource"_L1]                 = artworkSourceValue(config.coverSource);
    layout["IconWidth"_L1]                   = config.iconSize.width();
    layout["IconHeight"_L1]                  = config.iconSize.height();
    layout["ArtworkCornerRadius"_L1]         = config.artworkCornerRadius;
    layout["PlayingRowFont"_L1]              = config.playingRowFont;
    layout["PlayingRowColour"_L1]
        = config.playingRowBrush ? QJsonValue{brushSourceToJson(*config.playingRowBrush)} : QJsonValue{};

    QJsonObject background;
    config.background.saveLayout(background);
    layout["Background"_L1] = background;
}

void LibraryTreeWidget::contextMenuEvent(QContextMenuEvent* event)
{
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    Utils::forwardMenuStatusTips(menu);

    populateContextMenu(menu);
    menu->popup(event->globalPos());
}

void LibraryTreeWidget::keyPressEvent(QKeyEvent* event)
{
    const auto key = event->key();
    if(key == Qt::Key_Enter || key == Qt::Key_Return) {
        handleDoubleClick(m_libraryTree->currentIndex());
    }

    FyWidget::keyPressEvent(event);
}

void LibraryTreeWidget::openConfigDialog()
{
    showConfigDialog(new LibraryTreeConfigDialog(this, m_groupsRegistry, this), Qt::NonModal);
}

void LibraryTreeWidget::applyBackground()
{
    m_libraryTree->setBackgroundConfig(m_config.background);
    m_backgroundSource->setConfig(m_config.background);
}

void LibraryTreeWidget::setupConnections()
{
    const auto resetModel = [this] {
        if(m_pendingResetState.isEmpty()) {
            m_pendingResetState = saveState();
        }
        const bool usingFilteredTracks
            = !m_currentSearch.isEmpty() || m_currentEmptySearchMode == EmptySearchMode::ShowAll;
        m_model->reset(usingFilteredTracks ? m_filteredTracks : sourceTracks());
    };

    QObject::connect(m_resetThrottler, &SignalThrottler::triggered, this, resetModel);

    QObject::connect(m_model, &LibraryTreeModel::dataUpdated, this,
                     [this](const QModelIndex& topLeft, const QModelIndex& bottomRight, const QList<int>& roles) {
                         m_libraryTree->dataChanged(topLeft, bottomRight, roles);
                         if(roles.contains(Qt::FontRole) && !m_config.playingRowFont.isEmpty()) {
                             QMetaObject::invokeMethod(m_libraryTree->itemDelegate(), "sizeHintChanged",
                                                       Q_ARG(QModelIndex, {}));
                         }
                     });
    QObject::connect(m_model, &LibraryTreeModel::modelLoaded, this, [this] { restoreState(m_pendingState); });
    QObject::connect(m_model, &LibraryTreeModel::modelResetFinished, this,
                     [this] { restoreState(std::exchange(m_pendingResetState, {}), true); });

    QObject::connect(m_libraryTree, &LibraryTreeView::doubleClicked, this,
                     [this](const QModelIndex& index) { handleDoubleClick(index); });
    QObject::connect(m_libraryTree, &LibraryTreeView::middleClicked, this,
                     [this](const QModelIndex& index) { handleMiddleClick(index); });
    QObject::connect(m_libraryTree->selectionModel(), &QItemSelectionModel::selectionChanged, this,
                     [this](const QItemSelection& selected, const QItemSelection& deselected) {
                         selectionChanged(selected, deselected);
                     });
    QObject::connect(m_libraryTree->header(), &QHeaderView::customContextMenuRequested, this,
                     [this](const QPoint& pos) { setupHeaderContextMenu(pos); });
    QObject::connect(m_libraryTree, &QAbstractItemView::iconSizeChanged, this, [this](const QSize& size) {
        if(size.isValid() && m_config.iconSize != size) {
            m_config.iconSize = size;
            QMetaObject::invokeMethod(m_libraryTree->itemDelegate(), "sizeHintChanged", Q_ARG(QModelIndex, {}));
            Q_EMIT configChanged();
        }
    });
    QObject::connect(m_groupsRegistry, &LibraryTreeGroupRegistry::groupingChanged, this,
                     [this](const LibraryTreeGrouping& changedGrouping) {
                         if(m_grouping.id == changedGrouping.id) {
                             changeGrouping(changedGrouping);
                         }
                     });

    QObject::connect(m_library, &MusicLibrary::tracksLoaded, this, [this] {
        if(!m_library->hasActiveLibraryRestrictions()) {
            reset();
        }
    });
    QObject::connect(m_library, &MusicLibrary::tracksAdded, this, [this](const TrackList& tracks) {
        if(!m_library->hasActiveLibraryRestrictions()) {
            handleTracksAdded(tracks);
        }
    });
    QObject::connect(m_library, &MusicLibrary::tracksScanned, m_model,
                     [this](int /*id*/, const TrackList& tracks) { handleTracksAdded(tracks); });
    QObject::connect(m_library, &MusicLibrary::tracksMetadataChanged, this, [this](const TrackList& tracks) {
        if(!m_library->hasActiveLibraryRestrictions()) {
            handleTracksUpdated(tracks);
        }
    });
    QObject::connect(m_library, &MusicLibrary::tracksUpdated, this, [this](const TrackList& tracks) {
        if(!m_library->hasActiveLibraryRestrictions()) {
            m_model->refreshTracks(tracks);
        }
    });
    QObject::connect(m_library, &MusicLibrary::tracksDeleted, this, [this](const TrackList& tracks) {
        if(!m_library->hasActiveLibraryRestrictions()) {
            m_model->removeTracks(tracks);
        }
    });
    QObject::connect(m_library, &MusicLibrary::tracksSorted, this, [this] {
        if(!m_library->hasActiveLibraryRestrictions()) {
            reset();
        }
    });
    QObject::connect(m_library, &MusicLibrary::visibleLibraryTracksChanged, this, &LibraryTreeWidget::refreshSearch);

    QObject::connect(m_libraryManager, &LibraryManager::librariesChanged, this, &LibraryTreeWidget::reset);

    QObject::connect(m_playerController, &PlayerController::playStateChanged, this,
                     [this](Player::PlayState state) { m_model->setPlayState(state); });
    QObject::connect(m_playerController, &PlayerController::playlistTrackUpdated, this,
                     [this](const auto& track) { playlistTrackChanged(track); });
    QObject::connect(m_playlistHandler, &PlaylistHandler::activePlaylistChanged, this,
                     [this](auto* playlist) { activePlaylistChanged(playlist); });

    m_styleProvider->subscribe(
        this, [this, tracker = Gui::StyleChangeTracker{}](const ResolvedAppStyle& resolvedStyle) mutable {
            const auto changes      = tracker.update(resolvedStyle, {u"Fooyin::LibraryTreeView"_s});
            const bool initialStyle = !std::exchange(m_styleInitialised, true);
            if(changes.palette) {
                m_libraryTree->setViewPalette(resolvedStyle.palette);
                m_model->resetPalette();
            }
            if(initialStyle) {
                reset();
            }
            else if(changes.fonts) {
                if(m_pendingResetState.isEmpty()) {
                    m_pendingResetState = saveState();
                }
                m_model->refreshText();
            }
        });

    m_settings->subscribe<Settings::Core::UseVariousForCompilations>(this, [this] { reset(); });

    m_settings->subscribe<Settings::Gui::RatingFullStarSymbol>(this, resetModel);
    m_settings->subscribe<Settings::Gui::RatingHalfStarSymbol>(this, resetModel);
    m_settings->subscribe<Settings::Gui::RatingEmptyStarSymbol>(this, resetModel);
}

void LibraryTreeWidget::refreshGroupingSelector()
{
    if(!m_groupSelector) {
        return;
    }

    const QSignalBlocker blocker{m_groupSelector};

    m_groupSelector->clear();
    for(const auto& grouping : m_groupsRegistry->items()) {
        if(!grouping.isEnabled && grouping.id != m_grouping.id) {
            continue;
        }
        m_groupSelector->addItem(grouping.name, grouping.id);
    }
    m_groupSelector->setCurrentIndex(m_groupSelector->findData(m_grouping.id));
}

void LibraryTreeWidget::setControlsPosition(ControlsPosition position)
{
    if(!m_controlsLayout) {
        return;
    }

    QMargins margins;
    if(m_config.showControls) {
        const bool window = isWindow();
        const bool atTop  = position == ControlsPosition::Top;
        margins           = {window ? 6 : 0, atTop ? 6 : 0, window ? 6 : 0, atTop ? 0 : 6};
    }
    m_controlsLayout->setContentsMargins(margins);

    m_layout->removeItem(m_controlsLayout);
    m_layout->insertLayout(position == ControlsPosition::Top ? 0 : 1, m_controlsLayout);
}

void LibraryTreeWidget::setControlsVisible(bool visible)
{
    if(!m_groupSelector || !m_searchBar) {
        return;
    }

    if(!visible) {
        m_searchBar->clear();
    }
    m_groupSelector->setVisible(visible);
    m_searchBar->setVisible(visible);
}

void LibraryTreeWidget::reset()
{
    if(!m_styleProvider->isResolved()) {
        return;
    }

    m_resetThrottler->throttle();
}

void LibraryTreeWidget::addDisplayMenu(QMenu* parent)
{
    auto* displayMenu = new QMenu(tr("Display"), parent);

    const auto addToggle = [this, displayMenu](const QString& text, bool checked, bool ConfigData::* setting) {
        auto* action = displayMenu->addAction(text);
        action->setCheckable(true);
        action->setChecked(checked);
        QObject::connect(action, &QAction::toggled, this, [this, setting](bool enabled) {
            auto config{m_config};
            config.*setting = enabled;
            applyConfig(config);
        });
    };

    addToggle(tr("Show controls"), m_config.showControls, &ConfigData::showControls);
    displayMenu->addSeparator();
    addToggle(tr("Show summary node"), m_config.showSummaryNode, &ConfigData::showSummaryNode);
    addToggle(tr("Show header"), m_config.showHeader, &ConfigData::showHeader);
    addToggle(tr("Show scrollbar"), m_config.showScrollbar, &ConfigData::showScrollbar);
    addToggle(tr("Alternating row colours"), m_config.alternatingRows, &ConfigData::alternatingRows);

    parent->addMenu(displayMenu);
}

void LibraryTreeWidget::changeGrouping(const LibraryTreeGrouping& newGrouping)
{
    if(std::exchange(m_grouping, newGrouping) != newGrouping) {
        m_model->changeGrouping(m_grouping);
        reset();
    }

    refreshGroupingSelector();
}

void LibraryTreeWidget::activePlaylistChanged(Playlist* playlist) const
{
    if(!playlist || !m_playlist) {
        return;
    }

    if(playlist->id() != m_playlist->id()) {
        m_model->setPlayingTrack({}, {});
    }
}

void LibraryTreeWidget::playlistTrackChanged(const PlaylistTrack& track)
{
    if(!m_playlist) {
        return;
    }

    if(m_playlist->id() != track.playlistId) {
        m_model->setPlayingTrack({}, {});
        return;
    }

    if(m_playlistGroups.empty()) {
        m_model->setPlayingTrack({}, track.track);
        return;
    }

    auto groupIt = m_playlistGroups.upper_bound(track.indexInPlaylist);
    if(groupIt != m_playlistGroups.cbegin()) {
        --groupIt;
    }
    m_model->setPlayingTrack(groupIt->second, track.track);
}

void LibraryTreeWidget::addGroupMenu(QMenu* parent)
{
    auto* groupMenu = new QMenu(tr("Grouping"), parent);

    auto* treeGroups = new QActionGroup(groupMenu);

    const auto groups = m_groupsRegistry->items();
    for(const auto& group : groups) {
        if(!group.isEnabled) {
            continue;
        }

        auto* switchGroup = new QAction(group.name, groupMenu);
        QObject::connect(switchGroup, &QAction::triggered, this, [this, group] { changeGrouping(group); });
        switchGroup->setCheckable(true);
        switchGroup->setChecked(m_grouping.id == group.id);
        groupMenu->addAction(switchGroup);
        treeGroups->addAction(switchGroup);
    }

    groupMenu->addSeparator();

    auto* manageGroupings = new QAction(tr("Manage groupings…"), groupMenu);
    QObject::connect(manageGroupings, &QAction::triggered, this, [this] {
        auto* dialog = new LibraryTreeGroupEditorDialog(m_groupsRegistry, this);
        dialog->open();
    });
    groupMenu->addAction(manageGroupings);

    parent->addMenu(groupMenu);
}

void LibraryTreeWidget::addOpenMenu(QMenu* menu)
{
    // Only the Folder Structure grouping maps tree nodes to directories
    if(m_grouping.id != 2) {
        return;
    }

    const auto selected = m_libraryTree->selectionModel()->selectedRows();
    if(selected.size() != 1 || selected.front().data(LibraryTreeItem::Level).toInt() == -1) {
        return;
    }

    QStringList parts;
    for(auto index = selected.front(); index.isValid(); index = index.parent()) {
        parts.prepend(index.data().toString());
    }
    const QString relativePath = parts.join(u'/');

    std::set<int> libraries;
    std::set<QString> folders;

    const auto tracks = selected.front().data(LibraryTreeItem::Tracks).value<TrackList>();
    for(const auto& track : tracks) {
        if(track.isRemote() || track.isVirtual() || !libraries.insert(track.libraryId()).second) {
            continue;
        }

        const auto library = m_library->libraryInfo(track.libraryId());
        if(!library || library->path.isEmpty()) {
            continue;
        }

        const QFileInfo folder{QDir{library->path}, relativePath};
        if(folder.isDir()) {
            folders.insert(folder.absoluteFilePath());
        }
    }

    if(folders.empty()) {
        return;
    }

    const QString title = tr("Open folder");
    auto* target        = folders.size() == 1 ? menu : menu->addMenu(title);
    for(const auto& folder : folders) {
        const QString label = folders.size() == 1 ? title : QDir::toNativeSeparators(folder).replace(u'&', "&&"_L1);
        target->addAction(label, [folder] { Utils::File::openDirectory(folder); });
    }
}

void LibraryTreeWidget::setScrollbarEnabled(bool enabled) const
{
    m_libraryTree->setVerticalScrollBarPolicy(enabled ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
}

void LibraryTreeWidget::setupHeaderContextMenu(const QPoint& pos)
{
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    addGroupMenu(menu);
    addConfigureAction(menu);

    menu->popup(m_libraryTree->header()->viewport()->mapToGlobal(pos));
}

void LibraryTreeWidget::selectionChanged(const QItemSelection& selected, const QItemSelection& deselected) const
{
    if(m_updating) {
        return;
    }

    if(selected.indexes().empty() && deselected.indexes().empty()) {
        return;
    }

    const QModelIndexList filteredIndexes = filterAncestors(m_libraryTree->selectionModel()->selectedRows());

    const auto summaryNodeIt = std::ranges::find_if(filteredIndexes, [](const QModelIndex& index) {
        return index.isValid() && index.data(LibraryTreeItem::Level).toInt() == -1;
    });
    if(summaryNodeIt != filteredIndexes.cend()) {
        const bool usingFilteredTracks
            = !m_currentSearch.isEmpty() || m_currentEmptySearchMode == EmptySearchMode::ShowAll;
        applySelectedTracks(usingFilteredTracks ? m_filteredTracks : sourceTracks());
        return;
    }

    const TrackList selectedTracks = tracksForIndexes(m_sortProxy, filteredIndexes);
    applySelectedTracks(selectedTracks);
}

void LibraryTreeWidget::applySelectedTracks(const TrackList& selectedTracks) const
{
    const TrackList tracks = Gui::sortTracksForLibraryViewerPlaylist(m_settings, selectedTracks);
    m_sortProxy->setDragTracks(tracks);

    TrackSelection selectionState;
    selectionState.tracks = tracks;

    m_trackSelection->changeSelectedTracks(m_widgetContext, selectionState);

    m_addToQueueAction->setEnabled(true);
    m_queueNextAction->setEnabled(true);
    m_sendToQueueAction->setEnabled(true);

    const auto queuedTracks = m_playerController->playbackQueue().tracks();

    bool canDeque{false};
    if(!queuedTracks.empty()) {
        std::set<int> selectedTrackIds;
        for(const Track& track : tracks) {
            selectedTrackIds.insert(track.id());
        }

        canDeque = std::ranges::any_of(queuedTracks, [&selectedTrackIds](const PlaylistTrack& track) {
            return selectedTrackIds.contains(track.track.id());
        });
    }
    m_removeFromQueueAction->setVisible(canDeque);

    syncSelectionPlaylist(tracks);
}

void LibraryTreeWidget::syncSelectionPlaylist(const TrackList& tracks) const
{
    if(!m_config.playlistEnabled || tracks.empty()) {
        return;
    }

    m_trackSelection->updateResultsPlaylist(tracks, {.name             = m_config.playlistName,
                                                     .show             = m_config.autoSwitch,
                                                     .preservePlayback = m_config.preservePlaybackPlaylist});
}

void LibraryTreeWidget::queueSelectedTracks(TrackAction action) const
{
    const QModelIndexList selectedIndexes = m_libraryTree->selectionModel()->selectedIndexes();
    if(selectedIndexes.empty()) {
        return;
    }

    m_trackSelection->executeAction(action);
    m_removeFromQueueAction->setVisible(true);
}

void LibraryTreeWidget::dequeueSelectedTracks() const
{
    const QModelIndexList selectedIndexes = m_libraryTree->selectionModel()->selectedIndexes();
    if(selectedIndexes.empty()) {
        return;
    }

    const QModelIndexList leafNodes = filterLeafNodes(m_sortProxy, selectedIndexes);

    if(leafNodes.empty()) {
        return;
    }

    TrackList tracks;

    for(const QModelIndex& index : leafNodes) {
        const auto indexTracks = index.data(LibraryTreeItem::Tracks).value<TrackList>();
        tracks.insert(tracks.end(), indexTracks.cbegin(), indexTracks.cend());
    }

    if(tracks.empty()) {
        return;
    }

    m_playerController->dequeueTracks(tracks);
    m_removeFromQueueAction->setVisible(false);
}

void LibraryTreeWidget::searchChanged(const SearchRequest& request)
{
    if(m_currentSearch == request.text && m_currentEmptySearchMode == request.emptyMode) {
        return;
    }

    m_currentSearch          = request.text;
    m_currentEmptySearchMode = request.emptyMode;
    refreshSearch();
}

void LibraryTreeWidget::refreshSearch()
{
    const uint64_t revision = ++m_searchRevision;
    const TrackList tracks  = sourceTracks();

    if(m_currentSearch.length() < 1) {
        if(m_currentEmptySearchMode == EmptySearchMode::ShowAll) {
            m_filteredTracks = tracks;
            m_model->reset(m_filteredTracks);
        }
        else {
            m_filteredTracks.clear();
            m_model->reset(tracks);
        }
        return;
    }

    Utils::asyncExec([search = m_currentSearch, tracks, libraries = m_libraryManager->allLibraries()] {
        TrackQueryFilter filter;
        return filter.filter(search, tracks, ScriptContext{.libraries = &libraries});
    }).then(this, [this, search = m_currentSearch, revision](const TrackList& filteredTracks) {
        if(m_currentSearch != search || m_searchRevision != revision) {
            return;
        }

        m_filteredTracks = filteredTracks;

        if(shouldAutoExpandSearchResults(m_filteredTracks)) {
            QObject::connect(m_model, &LibraryTreeModel::modelUpdated, this, &LibraryTreeWidget::expandSearchResults,
                             Qt::SingleShotConnection);
        }

        m_model->reset(m_filteredTracks);
    });
}

bool LibraryTreeWidget::shouldAutoExpandSearchResults(const TrackList& tracks) const
{
    if(m_config.autoExpandSearchResultLimit <= 0 || m_currentSearch.isEmpty() || tracks.empty()) {
        return false;
    }

    return std::cmp_less_equal(tracks.size(), m_config.autoExpandSearchResultLimit);
}

void LibraryTreeWidget::expandSearchResults()
{
    if(!shouldAutoExpandSearchResults(m_filteredTracks)) {
        return;
    }

    const auto expandChildren = [this](auto&& self, const QModelIndex& sourceParent) -> void {
        m_model->ensureChildrenAvailable(sourceParent);

        const int rowCount = m_model->rowCount(sourceParent);
        for(int row{0}; row < rowCount; ++row) {
            const QModelIndex sourceChild = m_model->index(row, 0, sourceParent);
            if(!sourceChild.isValid() || !m_model->hasChildren(sourceChild)) {
                continue;
            }

            m_model->ensureChildrenAvailable(sourceChild);

            const QModelIndex proxyChild = m_sortProxy->mapFromSource(sourceChild);
            if(proxyChild.isValid()) {
                m_libraryTree->expand(proxyChild);
            }

            self(self, sourceChild);
        }
    };

    expandChildren(expandChildren, {});
}

TrackList LibraryTreeWidget::sourceTracks() const
{
    return m_library->visibleLibraryTracks();
}

void LibraryTreeWidget::handlePlayback(const QModelIndexList& indexes, const QModelIndex& selectedIndex)
{
    m_playlistGroups.clear();

    const bool singleTrackSelection = selectedIndex.isValid();
    const QPersistentModelIndex selectedTrackIndex{selectedIndex};
    const QModelIndexList leafNodes = filterLeafNodes(m_sortProxy, indexes);

    if(leafNodes.empty()) {
        return;
    }

    TrackList tracks;
    int row = singleTrackSelection ? -1 : 0;

    QModelIndex parent;
    for(const QModelIndex& index : leafNodes) {
        if(index.data(LibraryTreeItem::TrackCount).toInt() != 1) {
            continue;
        }

        if(tracks.empty()) {
            parent = index.parent();
        }
        else if(index.parent() != parent) {
            if(m_playlistGroups.empty()) {
                m_playlistGroups[0] = parent.data(LibraryTreeItem::Title).toString();
            }
            parent = index.parent();

            m_playlistGroups[static_cast<int>(tracks.size())] = parent.data(LibraryTreeItem::Title).toString();
        }
        const auto indexTracks = index.data(LibraryTreeItem::Tracks).value<TrackList>();
        if(index == selectedTrackIndex) {
            row = static_cast<int>(tracks.size());
        }
        tracks.insert(tracks.end(), indexTracks.cbegin(), indexTracks.cend());
    }

    if(tracks.empty() || row < 0) {
        return;
    }

    const auto queueMode = static_cast<PlaybackQueueMode>(m_settings->value<Settings::Core::PlaybackQueueMode>());
    const auto playNowAction
        = static_cast<PlayNowAction>(m_settings->value<Settings::Core::PlaybackQueuePlayNowAction>());
    if(queueMode == PlaybackQueueMode::QueueAsPlaybackSource && playNowAction != PlayNowAction::AllTracks) {
        const Track selectedTrack = tracks.at(row);
        TrackList selectedTracks  = singleTrackSelection ? TrackList{selectedTrack} : tracks;

        if(playNowAction == PlayNowAction::ContainingGroup && singleTrackSelection) {
            selectedTracks = tracks;
        }
        else if(playNowAction != PlayNowAction::ContainingGroup) {
            row = singleTrackSelection ? 0 : row;
        }

        if(playNowAction == PlayNowAction::QueueNext) {
            m_playerController->queueTracksNextAndPlay(PlaylistTrack::fromTracks(selectedTracks, {}));
            return;
        }
        tracks = std::move(selectedTracks);
    }

    syncSelectionPlaylist(tracks);

    if(parent.isValid() && m_playlistGroups.empty()) {
        m_playlistGroups[0] = parent.data(LibraryTreeItem::Title).toString();
    }

    m_playlist = m_playlistHandler->createTempPlaylist(QString::fromLatin1(LibTreePlaylist), tracks);
    if(m_playlist) {
        m_playlist->changeCurrentIndex(row);
        m_playerController->startPlayback(m_playlist);
    }
}

void LibraryTreeWidget::handlePlaySelection()
{
    const QModelIndexList indexes = m_libraryTree->selectionModel()->selectedRows();
    if(indexes.size() == 1 && !m_sortProxy->hasChildren(indexes.front())) {
        handlePlayTrack(indexes.front());
        return;
    }

    handlePlayback(indexes);
}

void LibraryTreeWidget::handlePlayTrack(const QModelIndex& index)
{
    if(!index.isValid()) {
        return;
    }

    if(m_sortProxy->hasChildren(index)) {
        return;
    }

    const QModelIndex parent = index.parent();
    const int count          = m_sortProxy->rowCount(parent);

    QModelIndexList trackIndexes;

    for(int i{0}; i < count; ++i) {
        trackIndexes.emplace_back(m_sortProxy->index(i, 0, parent));
    }

    handlePlayback(trackIndexes, index);
}

void LibraryTreeWidget::handleDoubleClick(const QModelIndex& index)
{
    if(!index.isValid()) {
        return;
    }

    if(m_doubleClickAction == TrackAction::None) {
        return;
    }

    if(m_doubleClickAction == TrackAction::Play) {
        if(m_config.expandOnSingleClick && m_sortProxy->hasChildren(index)) {
            handlePlayback({index});
        }
        else {
            handlePlayTrack(index);
        }
        return;
    }

    const auto request
        = m_trackSelection->prepareBrowsingAction(m_doubleClickAction, m_config.sendPlayback,
                                                  {.name             = m_config.playlistName,
                                                   .show             = m_config.autoSwitch,
                                                   .preservePlayback = m_config.preservePlaybackPlaylist});
    m_trackSelection->executeAction(request, m_widgetContext);
    m_removeFromQueueAction->setVisible(m_doubleClickAction == TrackAction::AddToQueue
                                        || m_doubleClickAction == TrackAction::SendToQueue);
}

void LibraryTreeWidget::handleMiddleClick(const QModelIndex& index) const
{
    if(!index.isValid()) {
        return;
    }

    const auto request
        = m_trackSelection->prepareBrowsingAction(m_middleClickAction, m_config.sendPlayback,
                                                  {.name             = m_config.playlistName,
                                                   .show             = m_config.autoSwitch,
                                                   .preservePlayback = m_config.preservePlaybackPlaylist});
    m_trackSelection->executeAction(request, m_widgetContext);
    m_removeFromQueueAction->setVisible(m_middleClickAction == TrackAction::AddToQueue
                                        || m_middleClickAction == TrackAction::SendToQueue);
}

void LibraryTreeWidget::handleTracksAdded(const TrackList& tracks)
{
    if(tracks.empty() || m_library->hasActiveLibraryRestrictions()) {
        return;
    }

    if(!m_currentSearch.isEmpty()) {
        const uint64_t revision{m_searchRevision};
        Utils::asyncExec([search = m_currentSearch, tracks, libraries = m_libraryManager->allLibraries()] {
            TrackQueryFilter filter;
            return filter.filter(search, tracks, ScriptContext{.libraries = &libraries});
        }).then(this, [this, search = m_currentSearch, revision](const TrackList& filteredTracks) {
            if(m_currentSearch != search || m_searchRevision != revision) {
                return;
            }

            m_model->addTracks(filteredTracks);
        });
    }
    else {
        m_model->addTracks(tracks);
    }
}

void LibraryTreeWidget::handleTracksUpdated(const TrackList& tracks)
{
    if(tracks.empty() || m_library->hasActiveLibraryRestrictions()) {
        return;
    }

    m_updating = true;

    const QModelIndexList selectedRows = m_libraryTree->selectionModel()->selectedRows();
    const QModelIndexList trackParents = m_model->indexesForTracks(tracks);

    std::vector<Md5Hash> selectedKeys;
    selectedKeys.reserve(selectedRows.size());
    for(const QModelIndex& index : selectedRows) {
        const auto key = index.data(LibraryTreeItem::Key).toByteArray();
        if(!key.isEmpty()) {
            selectedKeys.emplace_back(key);
        }
    }

    std::stack<QModelIndex> checkExpanded;
    for(const QModelIndex& sourceIndex : trackParents) {
        const QModelIndex proxyIndex = m_sortProxy->mapFromSource(sourceIndex);
        if(proxyIndex.isValid()) {
            checkExpanded.emplace(proxyIndex);
        }
    }

    std::vector<Md5Hash> expandedKeys;
    QSet<Md5Hash> expandedKeySet;
    while(!checkExpanded.empty()) {
        const QModelIndex index = checkExpanded.top();
        checkExpanded.pop();
        if(!index.isValid()) {
            continue;
        }

        if(m_libraryTree->isExpanded(index)) {
            const auto key = index.data(LibraryTreeItem::Key).toByteArray();
            if(!key.isEmpty() && !expandedKeySet.contains(key)) {
                expandedKeys.emplace_back(key);
                expandedKeySet.insert(key);
            }
            const int rowCount = m_sortProxy->rowCount(index);
            for(int row{0}; row < rowCount; ++row) {
                checkExpanded.emplace(m_sortProxy->index(row, 0, index));
            }
        }
    }

    QObject::connect(
        m_model, &LibraryTreeModel::modelUpdated, this,
        [this, expandedKeys, selectedKeys] { restoreSelection(expandedKeys, selectedKeys); }, Qt::SingleShotConnection);

    m_model->updateTracks(tracks);
}

void LibraryTreeWidget::restoreSelection(const std::vector<Md5Hash>& expandedKeys,
                                         const std::vector<Md5Hash>& selectedKeys)
{
    const QModelIndexList expandedIndexes = m_model->indexesForKeys(expandedKeys);
    const QModelIndexList selectedIndexes = m_model->indexesForKeys(selectedKeys);

    for(const QModelIndex& index : expandedIndexes) {
        if(index.isValid()) {
            m_libraryTree->setExpanded(m_sortProxy->mapFromSource(index), true);
        }
    }

    QItemSelection indexesToSelect;
    indexesToSelect.reserve(selectedIndexes.size());

    for(const QModelIndex& index : selectedIndexes) {
        if(index.isValid()) {
            const QModelIndex proxyIndex = m_sortProxy->mapFromSource(index);
            indexesToSelect.append({proxyIndex, proxyIndex});
        }
    }

    m_libraryTree->selectionModel()->select(indexesToSelect, QItemSelectionModel::ClearAndSelect);
    m_updating = false;
}

QByteArray LibraryTreeWidget::saveState() const
{
    QByteArray stateData;
    QDataStream stream{&stateData, QIODeviceBase::WriteOnly};
    stream.setVersion(QDataStream::Qt_6_0);

    const QModelIndex topIndex = m_libraryTree->indexAt({0, 0});
    const auto topKey          = topIndex.data(LibraryTreeItem::Key).toByteArray();
    stream << topKey;

    std::vector<QByteArray> keysToSave;
    std::stack<QModelIndex> indexes;
    indexes.emplace();

    while(!indexes.empty()) {
        const QModelIndex index = indexes.top();
        indexes.pop();

        if(m_libraryTree->isExpanded(index) || !index.isValid()) {
            if(index.isValid()) {
                keysToSave.emplace_back(index.data(LibraryTreeItem::Key).toByteArray());
            }

            const int childCount = m_sortProxy->rowCount(index);
            for(int row{0}; row < childCount; ++row) {
                indexes.push(m_sortProxy->index(row, 0, index));
            }
        }
    }

    if(!keysToSave.empty()) {
        stream << keysToSave;
    }

    stateData = qCompress(stateData, 9);
    return stateData;
}

void LibraryTreeWidget::restoreIndexState(const QByteArray& topKey, const std::vector<QByteArray>& keys,
                                          int currentIndex)
{
    // We use queued connections here so any expand calls have a chance to load their children in fetchMore
    if(std::cmp_greater_equal(currentIndex, keys.size())) {
        QMetaObject::invokeMethod(
            m_libraryTree,
            [this, topKey] {
                if(const QModelIndex topIndex = m_model->indexForKey(topKey); topIndex.isValid()) {
                    m_libraryTree->scrollTo(m_sortProxy->mapFromSource(topIndex), QAbstractItemView::PositionAtTop);
                }
                m_libraryTree->setLoading(false);
                m_libraryTree->setAnimated(m_config.animated);
            },
            Qt::QueuedConnection);

        return;
    }

    const auto& key = keys.at(currentIndex);
    if(const auto index = m_model->indexForKey(key); index.isValid()) {
        m_model->ensureChildrenAvailable(index);
        m_libraryTree->expand(m_sortProxy->mapFromSource(index));
        QMetaObject::invokeMethod(
            m_libraryTree, [this, topKey, keys, currentIndex] { restoreIndexState(topKey, keys, currentIndex + 1); },
            Qt::QueuedConnection);
    }
    else {
        restoreIndexState(topKey, keys, currentIndex + 1);
    }
}

void LibraryTreeWidget::restoreState(const QByteArray& state, bool force)
{
    if(state.isEmpty() || (!force && !m_config.restoreState)) {
        return;
    }

    // Disable animation during state restore to prevent visual artifacts
    m_libraryTree->setAnimated(false);

    QByteArray stateData = qUncompress(state);
    QDataStream stream{&stateData, QIODeviceBase::ReadOnly};
    stream.setVersion(QDataStream::Qt_6_0);

    QByteArray topKey;
    stream >> topKey;

    std::vector<QByteArray> keysToRestore;
    stream >> keysToRestore;

    restoreIndexState(topKey, keysToRestore);
}
} // namespace Fooyin

#include "moc_librarytreewidget.cpp"
