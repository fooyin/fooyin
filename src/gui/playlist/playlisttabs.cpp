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

#include "playlisttabs.h"

#include "playlistcontroller.h"
#include "playlisttabsconfigdialog.h"
#include "playlistuicontroller.h"
#include "presetregistry.h"

#include <core/player/playercontroller.h>
#include <core/playlist/playlisthandler.h>
#include <core/scripting/scripttypes.h>
#include <gui/guiconstants.h>
#include <gui/guisettings.h>
#include <gui/iconloader.h>
#include <gui/trackmimedata.h>
#include <gui/trackselectioncontroller.h>
#include <gui/widgetprovider.h>
#include <gui/widgets/editabletabbar.h>
#include <gui/widgets/popuplineedit.h>
#include <gui/widgets/singletabbedwidget.h>
#include <gui/widgets/toolbutton.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/actions/proxyaction.h>
#include <utils/actions/widgetcontext.h>
#include <utils/settings/settingsmanager.h>
#include <utils/utils.h>

#include <QActionGroup>
#include <QContextMenuEvent>
#include <QEvent>
#include <QIcon>
#include <QJsonArray>
#include <QJsonObject>
#include <QLayout>
#include <QMainWindow>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPointer>
#include <QTimer>

#if (QT_VERSION >= QT_VERSION_CHECK(6, 5, 0))
#include <chrono>
#endif

using namespace std::chrono_literals;
using namespace Qt::StringLiterals;

constexpr auto PlaylistTabsTitleScriptKey = u"PlaylistTabs/TitleScript";
constexpr auto PlaylistTabsPositionKey    = u"PlaylistTabs/Position";
constexpr auto PlaylistTabsExpandKey      = u"PlaylistTabs/ExpandToFill";
constexpr auto PlaylistTabsMultiRowKey    = u"PlaylistTabs/MultiRow";
constexpr auto PlaylistTabsAddButtonKey   = u"PlaylistTabs/ShowAddButton";
constexpr auto PlaylistTabsClearButtonKey = u"PlaylistTabs/ShowClearButton";
constexpr auto PlaylistTabsCloseButtonKey = u"PlaylistTabs/ShowCloseButton";
constexpr auto PlaylistTabsMiddleCloseKey = u"PlaylistTabs/CloseOnMiddleClick";
constexpr auto PlaylistTabsDoubleClickKey = u"PlaylistTabs/DoubleClickAction";

namespace Fooyin {
namespace {
class PlaylistTabButton : public ToolButton
{
public:
    PlaylistTabButton(QWidget* tabBar, SettingsManager* settings, QWidget* parent)
        : ToolButton{parent}
        , m_tabBar{tabBar}
    {
        setAutoRaise(true);

        const auto updateStretch = [this](int value) {
            const auto options = static_cast<Settings::Gui::ToolButtonOptions>(value);
            setStretchEnabled(options & Settings::Gui::Stretch);
        };
        updateStretch(settings->value<Settings::Gui::ToolButtonStyle>());
        settings->subscribe<Settings::Gui::ToolButtonStyle>(this, updateStretch);
    }

    [[nodiscard]] QSize sizeHint() const override
    {
        if(sizePolicy().verticalPolicy() == QSizePolicy::Fixed) {
            return ToolButton::sizeHint();
        }

        const int height = m_tabBar->sizeHint().height();
        return {height, height};
    }

private:
    QWidget* m_tabBar;
};
} // namespace

PlaylistTabs::PlaylistTabs(ActionManager* actionManager, WidgetProvider* widgetProvider,
                           PlaylistController* playlistController, TrackSelectionController* selectionController,
                           SettingsManager* settings, QWidget* parent)
    : WidgetContainer{widgetProvider, settings, parent}
    , m_actionManager{actionManager}
    , m_playlistController{playlistController}
    , m_playlistHandler{m_playlistController->playlistHandler()}
    , m_selectionController{selectionController}
    , m_settings{settings}
    , m_context{new WidgetContext(this, Context{IdList{Id{"Fooyin.Context.PlaylistTabs."}.append(id())}}, this)}
    , m_savePlaylistAction{new QAction(tr("&Save playlist…"), this)}
    , m_savePlaylistCmd{m_actionManager->registerAction(m_savePlaylistAction, Constants::Actions::SavePlaylist,
                                                        m_context->context())}
    , m_layout{new QVBoxLayout(this)}
    , m_tabs{new SingleTabbedWidget(this)}
    , m_currentHoverIndex{-1}
    , m_playIcon{Gui::iconFromTheme(Constants::Icons::Play)}
    , m_pauseIcon{Gui::iconFromTheme(Constants::Icons::Pause)}
    , m_lockedIcon{Gui::iconFromTheme(Constants::Icons::ReadOnly)}
{
    QObject::setObjectName(PlaylistTabs::name());

    m_actionManager->addContextObject(m_context);

    m_savePlaylistAction->setStatusTip(tr("Save the selected playlist to the specified file"));
    m_savePlaylistCmd->setAttribute(ProxyAction::UpdateText);
    QObject::connect(m_savePlaylistAction, &QAction::triggered, this, [this] {
        const UId playlistId
            = m_contextMenuPlaylist.isValid() ? m_contextMenuPlaylist : m_playlistController->currentPlaylistId();
        if(playlistId.isValid()) {
            Q_EMIT savePlaylistRequested(playlistId);
        }
    });

    m_layout->setContentsMargins({});
    m_layout->setAlignment(Qt::AlignTop);
    m_layout->addWidget(m_tabs);

    m_tabs->activeTabBar()->installEventFilter(this);
    m_tabs->tabBar()->setEditTextProvider([this](int index) {
        const auto* playlist = m_playlistHandler->playlistById(playlistId(index));
        return playlist ? playlist->name() : m_tabs->tabText(index);
    });
    m_tabs->setDocumentMode(true);
    m_tabs->setMovable(true);

    applyConfig(defaultConfig());

    setAcceptDrops(true);

    setupConnections();
    setupTabs();

    const auto* currentPlaylist = m_playlistController->currentPlaylist();
    m_savePlaylistAction->setEnabled(currentPlaylist && currentPlaylist->trackCount() > 0);
}

PlaylistTabs::ConfigData PlaylistTabs::factoryConfig() const
{
    return {};
}

PlaylistTabs::ConfigData PlaylistTabs::defaultConfig() const
{
    auto config{factoryConfig()};

    config.titleScript = m_settings->fileValue(PlaylistTabsTitleScriptKey, config.titleScript).toString();
    config.position    = static_cast<PlaylistTabPosition>(
        m_settings->fileValue(PlaylistTabsPositionKey, static_cast<int>(config.position)).toInt());
    config.expand             = m_settings->fileValue(PlaylistTabsExpandKey, config.expand).toBool();
    config.multiRow           = m_settings->fileValue(PlaylistTabsMultiRowKey, config.multiRow).toBool();
    config.showAddButton      = m_settings->fileValue(PlaylistTabsAddButtonKey, config.showAddButton).toBool();
    config.showClearButton    = m_settings->fileValue(PlaylistTabsClearButtonKey, config.showClearButton).toBool();
    config.showCloseButton    = m_settings->fileValue(PlaylistTabsCloseButtonKey, config.showCloseButton).toBool();
    config.closeOnMiddleClick = m_settings->fileValue(PlaylistTabsMiddleCloseKey, config.closeOnMiddleClick).toBool();
    config.doubleClickAction  = playlistClickActionFromInt(
        m_settings->fileValue(PlaylistTabsDoubleClickKey, static_cast<int>(config.doubleClickAction)).toInt());

    if(config.position != PlaylistTabPosition::Bottom) {
        config.position = PlaylistTabPosition::Top;
    }

    return config;
}

const PlaylistTabs::ConfigData& PlaylistTabs::currentConfig() const
{
    return m_config;
}

void PlaylistTabs::applyConfig(const ConfigData& config)
{
    m_config = config;
    m_config.position
        = config.position == PlaylistTabPosition::Bottom ? PlaylistTabPosition::Bottom : PlaylistTabPosition::Top;
    m_config.doubleClickAction = playlistClickActionFromInt(static_cast<int>(config.doubleClickAction));

    if(m_tabs->multiRow() != m_config.multiRow) {
        if(m_editor) {
            m_editor->close();
        }
        m_tabs->activeTabBar()->removeEventFilter(this);
        m_tabs->setMultiRow(m_config.multiRow);
        m_tabs->activeTabBar()->installEventFilter(this);
    }

    m_tabs->setTabPosition(m_config.position == PlaylistTabPosition::Bottom ? SingleTabbedWidget::TabPosition::Bottom
                                                                            : SingleTabbedWidget::TabPosition::Top);
    m_tabs->setTabsClosable(m_config.showCloseButton);
    m_tabs->setExpanding(m_config.expand);

    setupButtons();

    refreshTabTitles();

    m_tabs->update();

    Q_EMIT configChanged();
}

void PlaylistTabs::saveDefaults(const ConfigData& config) const
{
    m_settings->fileSet(PlaylistTabsTitleScriptKey, config.titleScript);
    m_settings->fileSet(PlaylistTabsPositionKey, static_cast<int>(config.position));
    m_settings->fileSet(PlaylistTabsExpandKey, config.expand);
    m_settings->fileSet(PlaylistTabsMultiRowKey, config.multiRow);
    m_settings->fileSet(PlaylistTabsAddButtonKey, config.showAddButton);
    m_settings->fileSet(PlaylistTabsClearButtonKey, config.showClearButton);
    m_settings->fileSet(PlaylistTabsCloseButtonKey, config.showCloseButton);
    m_settings->fileSet(PlaylistTabsMiddleCloseKey, config.closeOnMiddleClick);
    m_settings->fileSet(PlaylistTabsDoubleClickKey, static_cast<int>(config.doubleClickAction));
}

void PlaylistTabs::clearSavedDefaults() const
{
    m_settings->fileRemove(PlaylistTabsTitleScriptKey);
    m_settings->fileRemove(PlaylistTabsPositionKey);
    m_settings->fileRemove(PlaylistTabsExpandKey);
    m_settings->fileRemove(PlaylistTabsMultiRowKey);
    m_settings->fileRemove(PlaylistTabsAddButtonKey);
    m_settings->fileRemove(PlaylistTabsClearButtonKey);
    m_settings->fileRemove(PlaylistTabsCloseButtonKey);
    m_settings->fileRemove(PlaylistTabsMiddleCloseKey);
    m_settings->fileRemove(PlaylistTabsDoubleClickKey);
}

PlaylistTabs::ConfigData PlaylistTabs::configFromLayout(const QJsonObject& layout) const
{
    ConfigData config{defaultConfig()};

    config.titleScript = layout.value("TitleScript"_L1).toString(config.titleScript);
    config.position
        = static_cast<PlaylistTabPosition>(layout.value("TabPosition"_L1).toInt(static_cast<int>(config.position)));
    config.expand             = layout.value("ExpandTabs"_L1).toBool(config.expand);
    config.multiRow           = layout.value("MultiRow"_L1).toBool(config.multiRow);
    config.showAddButton      = layout.value("ShowAddButton"_L1).toBool(config.showAddButton);
    config.showClearButton    = layout.value("ShowClearButton"_L1).toBool(config.showClearButton);
    config.showCloseButton    = layout.value("ShowCloseButton"_L1).toBool(config.showCloseButton);
    config.closeOnMiddleClick = layout.value("CloseOnMiddleClick"_L1).toBool(config.closeOnMiddleClick);
    config.doubleClickAction  = playlistClickActionFromInt(
        layout.value("DoubleClickAction"_L1).toInt(static_cast<int>(config.doubleClickAction)));

    if(config.position != PlaylistTabPosition::Bottom) {
        config.position = PlaylistTabPosition::Top;
    }

    return config;
}

void PlaylistTabs::saveConfigToLayout(const ConfigData& config, QJsonObject& layout)
{
    layout["TitleScript"_L1]        = config.titleScript;
    layout["TabPosition"_L1]        = static_cast<int>(config.position);
    layout["ExpandTabs"_L1]         = config.expand;
    layout["MultiRow"_L1]           = config.multiRow;
    layout["ShowAddButton"_L1]      = config.showAddButton;
    layout["ShowClearButton"_L1]    = config.showClearButton;
    layout["ShowCloseButton"_L1]    = config.showCloseButton;
    layout["CloseOnMiddleClick"_L1] = config.closeOnMiddleClick;
    layout["DoubleClickAction"_L1]  = static_cast<int>(config.doubleClickAction);
}

void PlaylistTabs::setupTabs()
{
    const auto& playlists = m_playlistHandler->playlists();
    for(const auto& playlist : playlists) {
        addPlaylist(playlist);
    }
    // Workaround for issue where QTabBar is scrolled to the right when initialised, hiding tabs before current.
    m_tabs->activeTabBar()->adjustSize();
}

int PlaylistTabs::addPlaylist(const Playlist* playlist)
{
    if(!playlist) {
        return -1;
    }

    const int index = addNewTab(playlistTitle(playlist, m_config.titleScript));
    if(index >= 0) {
        m_tabs->setTabData(index, QVariant::fromValue(playlist->id()));
        updateTabIcon(index, Player::PlayState::Stopped);
        if(playlist->id() == m_playlistController->currentPlaylistId()) {
            m_tabs->setCurrentIndex(index);
        }
    }

    return index;
}

void PlaylistTabs::removePlaylist(const Playlist* playlist)
{
    if(!playlist) {
        return;
    }

    for(int i{0}; i < m_tabs->count(); ++i) {
        if(playlistId(i) == playlist->id()) {
            m_tabs->removeTab(i);
        }
    }
}

int PlaylistTabs::addNewTab(const QString& name)
{
    return addNewTab(name, {});
}

int PlaylistTabs::addNewTab(const QString& name, const QIcon& icon)
{
    if(name.isEmpty()) {
        return -1;
    }

    const int index = m_tabs->addTab(icon, name);

    return index;
}

QString PlaylistTabs::name() const
{
    return tr("Playlist Tabs");
}

QString PlaylistTabs::layoutName() const
{
    return u"PlaylistTabs"_s;
}

void PlaylistTabs::saveLayoutData(QJsonObject& layout)
{
    saveConfigToLayout(m_config, layout);

    if(!m_tabsWidget) {
        return;
    }

    QJsonArray children;
    m_tabsWidget->saveLayout(children);

    layout["Widgets"_L1] = children;
}

void PlaylistTabs::loadLayoutData(const QJsonObject& layout)
{
    applyConfig(configFromLayout(layout));

    if(layout.contains("Widgets"_L1)) {
        const auto children = layout["Widgets"_L1].toArray();
        WidgetContainer::loadWidgets(children);
    }
}

bool PlaylistTabs::canAddWidget() const
{
    return !m_tabsWidget;
}

bool PlaylistTabs::canInsertWidget(int index) const
{
    return index == 0 && !m_tabsWidget;
}

bool PlaylistTabs::canMoveWidget(int /*index*/, int /*newIndex*/) const
{
    return false;
}

int PlaylistTabs::widgetIndex(const Id& id) const
{
    if(!id.isValid() || !m_tabsWidget) {
        return -1;
    }

    if(m_tabsWidget->id() == id) {
        return 0;
    }

    return -1;
}

FyWidget* PlaylistTabs::widgetAtId(const Id& id) const
{
    if(!id.isValid()) {
        return nullptr;
    }

    if(!m_tabsWidget || m_tabsWidget->id() != id) {
        return nullptr;
    }

    return m_tabsWidget;
}

FyWidget* PlaylistTabs::widgetAtIndex(int index) const
{
    if(index != 0) {
        return nullptr;
    }

    return m_tabsWidget;
}

FyWidget* PlaylistTabs::widgetAtPosition(const QPoint& pos) const
{
    const QRect tabBarRect{m_tabs->activeTabBar()->mapTo(this, QPoint{}), m_tabs->activeTabBar()->size()};
    if(tabBarRect.contains(pos)) {
        return const_cast<PlaylistTabs*>(this); // NOLINT
    }

    if(!m_tabsWidget) {
        return nullptr;
    }

    const QRect tabsRect{m_tabs->pos(), m_tabs->size()};
    if(!tabsRect.contains(pos)) {
        return nullptr;
    }

    return m_tabsWidget;
}

QRect PlaylistTabs::widgetGeometry(FyWidget* widget) const
{
    if(widget == this) {
        return {QPoint{}, size()};
    }
    if(widget != m_tabsWidget) {
        return {};
    }

    return {m_tabsWidget->mapTo(this, QPoint{}), m_tabsWidget->size()};
}

int PlaylistTabs::widgetCount() const
{
    return m_tabsWidget ? 1 : 0;
}

WidgetList PlaylistTabs::widgets() const
{
    if(!m_tabsWidget) {
        return {};
    }

    return {m_tabsWidget};
}

int PlaylistTabs::addWidget(FyWidget* widget)
{
    m_tabsWidget = widget;
    m_tabs->setWidget(m_tabsWidget);

    return 0;
}

void PlaylistTabs::insertWidget(int index, FyWidget* widget)
{
    if(m_tabsWidget) {
        return;
    }

    if(index != 0) {
        return;
    }

    addWidget(widget);
}

void PlaylistTabs::moveWidget(int /*index*/, int /*newIndex*/) { }

FyWidget* PlaylistTabs::takeWidget(int index)
{
    if(index != 0 || !m_tabsWidget) {
        return nullptr;
    }

    auto* widget = qobject_cast<FyWidget*>(m_tabs->takeWidget());
    m_tabsWidget = nullptr;
    return widget;
}

QJsonObject PlaylistTabs::saveEditingState() const
{
    auto state          = WidgetContainer::saveEditingState();
    state["Current"_L1] = m_tabs->currentIndex();
    return state;
}

void PlaylistTabs::restoreEditingState(const QJsonObject& state)
{
    WidgetContainer::restoreEditingState(state);
    m_tabs->setCurrentIndex(state.value("Current"_L1).toInt(-1));
}

bool PlaylistTabs::eventFilter(QObject* watched, QEvent* event)
{
    const auto* bar = m_tabs->activeTabBar();
    if(watched != bar) {
        return WidgetContainer::eventFilter(watched, event);
    }

    if(event->type() == QEvent::Resize && m_buttonsWidget && m_buttonsLayout) {
        m_buttonsLayout->invalidate();
        m_buttonsWidget->updateGeometry();
    }

    if(m_tabs->multiRow() && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick)
       && static_cast<QMouseEvent*>(event)->button() != Qt::LeftButton) {
        event->ignore();
        return true;
    }

    if(m_tabs->multiRow() && event->type() == QEvent::MouseButtonRelease) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if(mouse->button() == Qt::MiddleButton) {
            const auto pos = mouse->position().toPoint();
            if(bar->rect().contains(pos)) {
                middleClicked(m_tabs->tabAt(pos));
            }
            return true;
        }
    }

    if(event->type() == QEvent::MouseButtonDblClick && m_config.doubleClickAction != PlaylistClickAction::Rename) {
        const auto* mouseEvent = static_cast<QMouseEvent*>(event);
        const int index        = m_tabs->tabAt(mouseEvent->position().toPoint());
        if(mouseEvent->button() == Qt::LeftButton && index >= 0) {
            if(m_config.doubleClickAction == PlaylistClickAction::Play) {
                const auto id = playlistId(index);
                m_playlistController->changeCurrentPlaylist(id);
                m_playlistController->playerController()->startPlayback(id);
            }
            event->accept();
            return true;
        }
    }

    return WidgetContainer::eventFilter(watched, event);
}

void PlaylistTabs::changeEvent(QEvent* event)
{
    WidgetContainer::changeEvent(event);

    switch(event->type()) {
        case QEvent::PaletteChange:
        case QEvent::StyleChange:
        case QEvent::ThemeChange:
            refreshTabIcons();
            break;
        default:
            break;
    }
}

void PlaylistTabs::contextMenuEvent(QContextMenuEvent* event)
{
    const QPoint point = event->pos();
    const int index    = m_tabs->tabAt(m_tabs->activeTabBar()->mapFrom(this, point));

    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    Utils::forwardMenuStatusTips(menu);

    QObject::connect(menu, &QMenu::aboutToHide, m_tabs, &SingleTabbedWidget::clearHoverState);

    auto* createPlaylist = new QAction(tr("Add new playlist"), menu);
    QObject::connect(createPlaylist, &QAction::triggered, this, [this] {
        if(auto* playlist = m_playlistHandler->createEmptyPlaylist()) {
            m_playlistController->changeCurrentPlaylist(playlist);
        }
    });

    auto* createAutoPlaylist = new QAction(tr("Add new autoplaylist"), menu);
    QObject::connect(createAutoPlaylist, &QAction::triggered, this, [this] { Q_EMIT newAutoPlaylistRequested(); });

    const auto id         = playlistId(index);
    const auto* playlist  = m_playlistHandler->playlistById(id);
    m_contextMenuPlaylist = playlist ? id : UId{};
    m_savePlaylistAction->setEnabled(playlist && playlist->trackCount() > 0);

    QObject::connect(menu, &QObject::destroyed, this, [this] {
        m_contextMenuPlaylist = {};
        const auto* current   = m_playlistController->currentPlaylist();
        m_savePlaylistAction->setEnabled(current && current->trackCount() > 0);
    });

    if(playlist) {
        m_playlistController->uiController()->addPlaybackActions(menu, *playlist);

        if(playlist->isAutoPlaylist()) {
            auto* editAutoPlaylist = new QAction(tr("Edit autoplaylist"), menu);
            QObject::connect(editAutoPlaylist, &QAction::triggered, this,
                             [this, playlistId = playlist->id()] { Q_EMIT editAutoPlaylistRequested(playlistId); });
            menu->addAction(editAutoPlaylist);
        }

        auto* renameAction
            = new QAction(playlist->isAutoPlaylist() ? tr("Rename autoplaylist") : tr("Rename playlist"), menu);
        QObject::connect(renameAction, &QAction::triggered, this, [this, index] { showEditor(index); });

        menu->addAction(renameAction);

        if(!playlist->isAutoPlaylist() && !playlist->isRemote()) {
            auto* lockAction = new QAction(m_lockedIcon, tr("Lock playlist"), menu);
            lockAction->setCheckable(true);
            lockAction->setChecked(playlist->isLocked());
            QObject::connect(lockAction, &QAction::toggled, this,
                             [this, id](bool locked) { m_playlistHandler->setPlaylistLocked(id, locked); });
            menu->addAction(lockAction);
        }
        menu->addSeparator();

        auto* presetsMenu  = menu->addMenu(tr("Apply preset"));
        const auto presets = m_playlistController->presetRegistry()->items();
        for(const auto& preset : presets) {
            const auto* action = presetsMenu->addAction(preset.name);
            QObject::connect(action, &QAction::triggered, this, [this, presetId = preset.id, id] {
                m_playlistController->applyPresetToPlaylists(presetId, {id});
            });
        }

        menu->addSeparator();
    }

    menu->addAction(createPlaylist);
    menu->addAction(createAutoPlaylist);

    const auto removedPlaylists = m_playlistHandler->removedPlaylists();
    if(!removedPlaylists.empty()) {
        auto* restoreMenu = new QMenu(tr("Restore deleted playlist"), menu);
        for(const auto* removedPlaylist : removedPlaylists) {
            const UId removedPlaylistId = removedPlaylist->id();
            auto* restoreAction         = new QAction(removedPlaylist->name(), restoreMenu);
            QObject::connect(restoreAction, &QAction::triggered, this,
                             [this, removedPlaylistId] { m_playlistHandler->restorePlaylist(removedPlaylistId); });
            restoreMenu->addAction(restoreAction);
        }

        menu->addMenu(restoreMenu);
    }

    if(playlist) {
        menu->addSeparator();

        auto* moveLeft = new QAction(tr("Move left"), menu);
        moveLeft->setEnabled(index > 0);
        QObject::connect(moveLeft, &QAction::triggered, m_tabs, [this, index] { m_tabs->moveTab(index, index - 1); });

        auto* moveRight = new QAction(tr("Move right"), menu);
        moveRight->setEnabled(index < m_tabs->count() - 1);
        QObject::connect(moveRight, &QAction::triggered, m_tabs, [this, index] { m_tabs->moveTab(index, index + 1); });

        menu->addAction(moveLeft);
        menu->addAction(moveRight);

        menu->addSeparator();

        menu->addAction(m_savePlaylistAction);
        if(const auto* saveAllPlaylists = m_actionManager->command(Constants::Actions::SaveAllPlaylists)) {
            menu->addAction(saveAllPlaylists->action());
        }

        menu->addSeparator();

        if(playlist) {
            auto* removeAction
                = new QAction(playlist->isAutoPlaylist() ? tr("Remove autoplaylist") : tr("Remove playlist"), menu);
            QObject::connect(removeAction, &QAction::triggered, this,
                             [this, id] { m_playlistController->removePlaylist(id, this); });

            menu->addAction(removeAction);
        }

        menu->addSeparator();

        if(playlist->trackCount() > 0) {
            TrackSelection selection;
            selection.tracks         = playlist->tracks();
            selection.playlistId     = playlist->id();
            selection.playlistBacked = true;

            const auto playlistTracks = playlist->playlistTracks();
            selection.playlistIndexes.reserve(playlistTracks.size());
            selection.playlistEntryIds.reserve(playlistTracks.size());
            for(const PlaylistTrack& track : playlistTracks) {
                selection.playlistIndexes.emplace_back(track.indexInPlaylist);
                selection.playlistEntryIds.emplace_back(track.entryId);
            }

            //: %1 refers to the name of a playlist.
            auto* selectionMenu = new QMenu(tr("%1 contents").arg(playlist->name()), menu);
            m_selectionController->addTrackContextMenu(selectionMenu, selection);
            menu->addMenu(selectionMenu);
        }
    }

    if(playlist) {
        addConfigureAction(menu);
    }
    else {
        menu->addSeparator();

        auto* positionMenu  = menu->addMenu(tr("Tab position"));
        auto* positionGroup = new QActionGroup(positionMenu);
        const auto position = m_config.position;

        const auto addPositionAction
            = [this, positionMenu, positionGroup, position](const QString& text, PlaylistTabPosition tabPosition) {
                  auto* action = positionMenu->addAction(text);
                  action->setCheckable(true);
                  action->setChecked(position == tabPosition);
                  positionGroup->addAction(action);
                  QObject::connect(action, &QAction::triggered, this, [this, tabPosition] {
                      auto config     = m_config;
                      config.position = tabPosition;
                      applyConfig(config);
                  });
              };

        addPositionAction(tr("Top"), PlaylistTabPosition::Top);
        addPositionAction(tr("Bottom"), PlaylistTabPosition::Bottom);

        addConfigureAction(menu);
    }

    menu->popup(mapToGlobal(point));
}

void PlaylistTabs::dragEnterEvent(QDragEnterEvent* event)
{
    if(event->mimeData()->hasUrls() || event->mimeData()->hasFormat(QString::fromLatin1(Constants::Mime::Tracks))
       || event->mimeData()->hasFormat(QString::fromLatin1(Constants::Mime::TrackIds))) {
        event->acceptProposedAction();
    }
}

void PlaylistTabs::dragMoveEvent(QDragMoveEvent* event)
{
    m_currentHoverIndex = m_tabs->tabAt(m_tabs->activeTabBar()->mapFrom(this, event->position().toPoint()));

    if(m_currentHoverIndex >= 0) {
        bool readOnly{false};

        const auto id = playlistId(m_currentHoverIndex);
        if(const auto* playlist = m_playlistHandler->playlistById(id)) {
            readOnly = playlist->isAutoPlaylist() || playlist->isLocked();
        }

        if(readOnly) {
            event->setDropAction(Qt::IgnoreAction);
            event->ignore();
        }
        else {
            event->setDropAction(Qt::CopyAction);
            const auto rect = m_tabs->tabRect(m_currentHoverIndex);
            event->accept(rect.translated(m_tabs->activeTabBar()->mapTo(this, QPoint{})));
        }

        if(!m_hoverTimer.isActive()) {
#if (QT_VERSION >= QT_VERSION_CHECK(6, 5, 0))
            m_hoverTimer.start(1s, this);
#else
            m_hoverTimer.start(1000, this);
#endif
        }
    }
    else {
        m_hoverTimer.stop();
    }
}

void PlaylistTabs::dragLeaveEvent(QDragLeaveEvent* /*event*/)
{
    m_hoverTimer.stop();
}

void PlaylistTabs::timerEvent(QTimerEvent* event)
{
    QWidget::timerEvent(event);

    if(event->timerId() == m_hoverTimer.timerId()) {
        m_hoverTimer.stop();
        if(m_currentHoverIndex >= 0) {
            m_tabs->setCurrentIndex(m_currentHoverIndex);
            tabChanged(m_currentHoverIndex);
        }
    }
}

void PlaylistTabs::dropEvent(QDropEvent* event)
{
    m_hoverTimer.stop();

    const QPoint point = event->position().toPoint();
    const int index    = m_tabs->tabAt(m_tabs->activeTabBar()->mapFrom(this, point));

    const auto id = playlistId(index);
    if(const auto* playlist = m_playlistHandler->playlistById(id)) {
        if(playlist->isAutoPlaylist() || playlist->isLocked()) {
            event->ignore();
            return;
        }
    }

    if(const auto mimeTracks = TrackMimeData::tracksFrom(event->mimeData()); mimeTracks && !mimeTracks->empty()) {
        Q_EMIT trackListDropped(*mimeTracks, id);
        event->acceptProposedAction();
    }
    else if(event->mimeData()->hasFormat(QString::fromLatin1(Constants::Mime::TrackIds))) {
        Q_EMIT tracksDropped(event->mimeData()->data(QString::fromLatin1(Constants::Mime::TrackIds)), id);
        event->acceptProposedAction();
    }
    else if(event->mimeData()->hasUrls()) {
        Q_EMIT filesDropped(event->mimeData()->urls(), id);
        event->acceptProposedAction();
    }
    else {
        event->ignore();
    }
}

void PlaylistTabs::openConfigDialog()
{
    showConfigDialog(new PlaylistTabsConfigDialog(this, this), Qt::NonModal);
}

FyWidget* PlaylistTabs::exchangeWidgetImpl(int index, FyWidget* newWidget)
{
    auto* previous = takeWidget(index);
    m_tabsWidget   = newWidget;
    m_tabs->setWidget(m_tabsWidget);
    return previous;
}

void PlaylistTabs::setupConnections()
{
    QObject::connect(m_tabs->tabBar(), &EditableTabBar::middleClicked, this, &PlaylistTabs::middleClicked);
    QObject::connect(m_tabs, &SingleTabbedWidget::tabCloseRequested, this, [this](const int index) {
        if(index >= 0) {
            const auto id = playlistId(index);
            m_playlistController->removePlaylist(id, this);
        }
    });
    QObject::connect(m_tabs, &SingleTabbedWidget::tabBarDoubleClicked, this, [this](const int index) {
        if(index >= 0 && m_tabs->multiRow() && m_config.doubleClickAction == PlaylistClickAction::Rename) {
            showEditor(index);
        }
        else if(index < 0) {
            if(auto* playlist = m_playlistHandler->createEmptyPlaylist()) {
                m_playlistController->changeCurrentPlaylist(playlist);
            }
        }
    });
    QObject::connect(m_tabs->tabBar(), &EditableTabBar::tabTextChanged, this, &PlaylistTabs::renamePlaylist);
    QObject::connect(m_tabs, &SingleTabbedWidget::currentChanged, this, [this](int index) { tabChanged(index); });
    QObject::connect(m_tabs, &SingleTabbedWidget::tabBarClicked, this, [this](int index) { tabChanged(index); });
    QObject::connect(m_tabs, &SingleTabbedWidget::tabMoved, this, [this](int from, int to) { tabMoved(from, to); });
    QObject::connect(m_playlistController, &PlaylistController::playlistsLoaded, this,
                     [this] { playlistChanged(nullptr, m_playlistController->currentPlaylist()); });
    QObject::connect(m_playlistController, &PlaylistController::currentPlaylistChanged, this,
                     &PlaylistTabs::playlistChanged);
    QObject::connect(m_playlistController->playerController(), &PlayerController::playStateChanged, this,
                     &PlaylistTabs::playStateChanged);
    QObject::connect(m_playlistHandler, &PlaylistHandler::activePlaylistChanged, this,
                     &PlaylistTabs::activePlaylistChanged);
    QObject::connect(m_playlistHandler, &PlaylistHandler::playlistAdded, this, &PlaylistTabs::addPlaylist);
    QObject::connect(m_playlistHandler, &PlaylistHandler::playlistRemoved, this, &PlaylistTabs::removePlaylist);
    QObject::connect(m_playlistHandler, &PlaylistHandler::playlistRenamed, this, &PlaylistTabs::refreshTabTitle);
    QObject::connect(m_playlistHandler, &PlaylistHandler::playlistUpdated, this, &PlaylistTabs::playlistUpdated);
    QObject::connect(m_playlistHandler, &PlaylistHandler::tracksAdded, this, &PlaylistTabs::refreshTabTitle);
    QObject::connect(m_playlistHandler, &PlaylistHandler::tracksChanged, this, &PlaylistTabs::refreshTabTitle);
    QObject::connect(m_playlistHandler, &PlaylistHandler::tracksPatched, this, &PlaylistTabs::refreshTabTitle);
    QObject::connect(m_playlistHandler, &PlaylistHandler::tracksUpdated, this, &PlaylistTabs::refreshTabTitle);
    QObject::connect(m_playlistHandler, &PlaylistHandler::playlistsPopulated, this, &PlaylistTabs::refreshTabTitles);
    QObject::connect(m_playlistHandler, &PlaylistHandler::tracksRemoved, this, &PlaylistTabs::refreshTabTitle);
}

void PlaylistTabs::setupButtons()
{
    m_tabs->setCornerWidget(nullptr, m_tabs->tabPosition() == SingleTabbedWidget::TabPosition::Top
                                         ? Qt::TopLeftCorner
                                         : Qt::BottomLeftCorner);

    if(!m_config.showAddButton && !m_config.showClearButton) {
        return;
    }

    m_buttonsWidget = new QWidget(this);
    m_buttonsLayout = new QHBoxLayout(m_buttonsWidget);
    m_buttonsLayout->setContentsMargins({});

    if(m_config.showAddButton) {
        auto* addButton = new PlaylistTabButton(m_tabs->activeTabBar(), m_settings, this);
        addButton->setToolTip(tr("Add playlist"));
        addButton->setIcon(Gui::iconFromTheme(Constants::Icons::Add));
        QObject::connect(addButton, &ToolButton::pressed, this, &PlaylistTabs::createEmptyPlaylist);
        m_buttonsLayout->addWidget(addButton);
    }
    if(m_config.showClearButton) {
        auto* clearButton = new PlaylistTabButton(m_tabs->activeTabBar(), m_settings, this);
        clearButton->setToolTip(tr("Clear playlist"));
        clearButton->setIcon(Gui::iconFromTheme(Constants::Icons::Clear));
        QObject::connect(clearButton, &ToolButton::pressed, m_playlistController,
                         &PlaylistController::clearCurrentPlaylist);
        m_buttonsLayout->addWidget(clearButton);
    }

    m_buttonsLayout->addSpacing(4);

    m_tabs->setCornerWidget(m_buttonsWidget, m_tabs->tabPosition() == SingleTabbedWidget::TabPosition::Top
                                                 ? Qt::TopLeftCorner
                                                 : Qt::BottomLeftCorner);
}

UId PlaylistTabs::playlistId(int index) const
{
    return m_tabs->tabData(index).value<UId>();
}

void PlaylistTabs::middleClicked(int index)
{
    if(index < 0) {
        createEmptyPlaylist();
    }
    else if(m_config.closeOnMiddleClick) {
        const auto id = playlistId(index);
        m_playlistController->removePlaylist(id, this);
    }
}

void PlaylistTabs::showEditor(int index)
{
    if(!m_tabs->multiRow()) {
        m_tabs->tabBar()->showEditor(index);
        return;
    }

    const auto* playlist = m_playlistHandler->playlistById(playlistId(index));
    if(!playlist) {
        return;
    }

    m_editor = new PopupLineEdit(playlist->name(), m_tabs->activeTabBar());
    m_editor->setAttribute(Qt::WA_DeleteOnClose);
    m_editor->setGeometry(m_tabs->tabRect(index));

    QObject::connect(m_editor, &PopupLineEdit::editingCancelled, m_editor, &QWidget::close);
    QObject::connect(m_editor, &PopupLineEdit::editingFinished, this, [this, editor = m_editor, index] {
        if(!editor->text().isEmpty()) {
            renamePlaylist(index, editor->text());
        }
        editor->close();
    });

    m_editor->show();
    m_editor->selectAll();
    m_editor->setFocus(Qt::ActiveWindowFocusReason);
}

void PlaylistTabs::renamePlaylist(int index, const QString& text)
{
    const auto id        = playlistId(index);
    const auto* playlist = m_playlistHandler->playlistById(id);
    if(playlist && text != playlist->name()) {
        m_playlistHandler->renamePlaylist(id, text);
        refreshTabTitle(playlist);
    }
}

void PlaylistTabs::tabChanged(int index) const
{
    const auto id = playlistId(index);
    if(id == m_playlistController->currentPlaylistId()) {
        return;
    }

    if(m_editor) {
        m_editor->close();
    }
    m_tabs->tabBar()->closeEditor();
    if(id.isValid()) {
        m_playlistController->changeCurrentPlaylist(id);
    }
}

void PlaylistTabs::tabMoved(int /*from*/, int to) const
{
    const auto id = playlistId(to);
    if(id.isValid()) {
        m_playlistController->changePlaylistIndex(id, to);
    }
}

void PlaylistTabs::playlistChanged(Playlist* oldPlaylist, Playlist* playlist)
{
    if(oldPlaylist && oldPlaylist != playlist) {
        refreshTabTitle(oldPlaylist);
    }
    if(playlist) {
        refreshTabTitle(playlist);
    }

    if(!m_contextMenuPlaylist.isValid()) {
        m_savePlaylistAction->setEnabled(playlist && playlist->trackCount() > 0);
    }

    if(!playlist) {
        return;
    }

    const int count = m_tabs->count();
    const UId id    = playlist->id();

    for(int i{0}; i < count; ++i) {
        if(playlistId(i) == id) {
            m_tabs->setCurrentIndex(i);
        }
    }
}

void PlaylistTabs::activePlaylistChanged(Playlist* playlist)
{
    const auto* oldPlaylist = m_playlistHandler->playlistById(m_lastActivePlaylist);
    if(oldPlaylist && oldPlaylist != playlist) {
        refreshTabTitle(oldPlaylist);
    }
    if(playlist) {
        refreshTabTitle(playlist);
    }

    const int count = m_tabs->count();
    const UId id    = playlist ? playlist->id() : UId{};

    for(int i{0}; i < count; ++i) {
        const auto tabId = playlistId(i);

        if(playlist && tabId == id) {
            updateTabIcon(i, m_playlistController->playState());
        }
        else if(!m_lastActivePlaylist.isNull() && tabId == m_lastActivePlaylist) {
            updateTabIcon(i, Player::PlayState::Stopped);
        }
    }

    m_lastActivePlaylist = id;
}

void PlaylistTabs::playlistUpdated(const Playlist* playlist)
{
    if(!playlist) {
        return;
    }
    refreshTabTitle(playlist);

    if(playlist->id() == m_playlistController->currentPlaylistId()) {
        if(!m_contextMenuPlaylist.isValid()) {
            m_savePlaylistAction->setEnabled(playlist->trackCount() > 0);
        }
    }

    const int count = m_tabs->count();
    for(int i{0}; i < count; ++i) {
        if(playlistId(i) == playlist->id()) {
            const auto state = playlist->id() == m_lastActivePlaylist ? m_playlistController->playState()
                                                                      : Player::PlayState::Stopped;
            updateTabIcon(i, state);
            break;
        }
    }
}

void PlaylistTabs::playStateChanged(Player::PlayState state)
{
    if(const auto* playlist = m_playlistHandler->activePlaylist()) {
        refreshTabTitle(playlist);
    }
    if(!m_lastActivePlaylist.isValid()) {
        return;
    }

    const int count = m_tabs->count();

    for(int i{0}; i < count; ++i) {
        const auto tabId = playlistId(i);

        if(tabId == m_lastActivePlaylist) {
            updateTabIcon(i, state);
        }
    }
}

void PlaylistTabs::refreshTabTitle(const Playlist* playlist)
{
    if(!playlist) {
        return;
    }

    const int count = m_tabs->count();
    for(int i{0}; i < count; ++i) {
        if(playlistId(i) == playlist->id()) {
            m_tabs->setTabText(i, playlistTitle(playlist, m_config.titleScript));
        }
    }
}

void PlaylistTabs::refreshTabTitles()
{
    const int count = m_tabs->count();
    for(int i{0}; i < count; ++i) {
        const auto id = playlistId(i);
        if(const auto* playlist = m_playlistHandler->playlistById(id)) {
            m_tabs->setTabText(i, playlistTitle(playlist, m_config.titleScript));
        }
    }
}

void PlaylistTabs::refreshTabIcons()
{
    m_playIcon   = Gui::iconFromTheme(Constants::Icons::Play);
    m_pauseIcon  = Gui::iconFromTheme(Constants::Icons::Pause);
    m_lockedIcon = Gui::iconFromTheme(Constants::Icons::ReadOnly);

    const auto* activePlaylist = m_playlistHandler->activePlaylist();
    const auto playState       = m_playlistController->playState();

    for(int i{0}; i < m_tabs->count(); ++i) {
        const auto id    = playlistId(i);
        const auto state = activePlaylist && activePlaylist->id() == id ? playState : Player::PlayState::Stopped;
        updateTabIcon(i, state);
    }
}

void PlaylistTabs::updateTabIcon(int i, Player::PlayState state) const
{
    if(state == Player::PlayState::Playing) {
        m_tabs->setTabIcon(i, m_playIcon);
    }
    else if(state == Player::PlayState::Paused) {
        m_tabs->setTabIcon(i, m_pauseIcon);
    }
    else {
        const auto id            = playlistId(i);
        const auto* playlist     = m_playlistHandler->playlistById(id);
        const QIcon playlistIcon = playlist && playlist->isRemote()
                                     ? Gui::iconFromTheme(Constants::Icons::PlaylistRemote)
                                 : playlist && playlist->isLocked() ? m_lockedIcon
                                                                    : QIcon{};
        m_tabs->setTabIcon(i, playlistIcon);
    }
}

void PlaylistTabs::createEmptyPlaylist() const
{
    if(auto* playlist = m_playlistHandler->createEmptyPlaylist()) {
        m_playlistController->changeCurrentPlaylist(playlist);
    }
}

QString PlaylistTabs::playlistTitle(const Playlist* playlist, const QString& script)
{
    if(!playlist) {
        return {};
    }

    const auto parsed    = m_parser.parse(script);
    const auto libraries = parsed.isValid() && m_parser.dependencies(parsed).contains(ScriptSources::Libraries)
                             ? playlist->trackLibraries()
                             : LibraryInfoMap{};
    const ScriptContext context{.playlist = playlist, .libraries = &libraries};
    const QString title = parsed.isValid() ? m_parser.evaluate(parsed, *playlist, context) : QString{};
    return title.trimmed().isEmpty() ? playlist->name() : title;
}
} // namespace Fooyin

#include "moc_playlisttabs.cpp"
