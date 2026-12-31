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

#include "playlistorganiser.h"

#include "guistyleutils.h"
#include "playlist/playlistcontroller.h"
#include "playlist/playlistuicontroller.h"
#include "playlist/presetregistry.h"
#include "playlistorganiserconfigwidget.h"
#include "playlistorganiserdelegate.h"
#include "playlistorganisermodel.h"

#include <core/library/musiclibrary.h>
#include <core/player/playercontroller.h>
#include <core/playlist/playlist.h>
#include <core/playlist/playlisthandler.h>
#include <core/track.h>
#include <gui/coverprovider.h>
#include <gui/guiconstants.h>
#include <gui/guisettings.h>
#include <gui/iconloader.h>
#include <gui/playlist/playlistinteractor.h>
#include <gui/scripting/richtextutils.h>
#include <gui/widgets/backgroundimagesource.h>
#include <gui/widgets/widgetbackground.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/actions/widgetcontext.h>
#include <utils/crypto.h>
#include <utils/settings/settingsmanager.h>
#include <utils/utils.h>

#include <QApplication>
#include <QContextMenuEvent>
#include <QFileInfo>
#include <QJsonObject>
#include <QMainWindow>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QSignalBlocker>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>
#include <ranges>
#include <set>
#include <stack>

using namespace Qt::StringLiterals;

constexpr auto OrganiserBackground              = u"PlaylistOrganiser/Background";
constexpr auto OrganiserModel                   = "PlaylistOrganiser/Model";
constexpr auto OrganiserState                   = "PlaylistOrganiser/State";
constexpr auto OrganiserDisplayScript           = u"PlaylistOrganiser/DisplayScript";
constexpr auto OrganiserLeftScript              = "PlaylistOrganiser/LeftScript";
constexpr auto OrganiserRightScript             = "PlaylistOrganiser/RightScript";
constexpr auto OrganiserPlayingTextColour       = "PlaylistOrganiser/PlayingTextColour";
constexpr auto OrganiserPlayingBackgroundColour = "PlaylistOrganiser/PlayingBackgroundColour";
constexpr auto OrganiserDoubleClickAction       = "PlaylistOrganiser/DoubleClickAction";

constexpr auto LegacyLeftScript  = "%node_name%$if(%is_group%, \\[%count%\\],)"_L1;
constexpr auto LegacyRightScript = "$if($not(%is_group%),%count%)"_L1;

namespace {
QByteArray saveExpandedState(const QTreeView* view, const QAbstractItemModel* model)
{
    QByteArray data;
    QDataStream stream{&data, QIODeviceBase::WriteOnly};
    stream.setVersion(QDataStream::Qt_6_0);

    std::stack<QModelIndex> indexesToSave;
    indexesToSave.emplace();

    while(!indexesToSave.empty()) {
        const QModelIndex index = indexesToSave.top();
        indexesToSave.pop();

        if(model->hasChildren(index)) {
            if(index.isValid()) {
                stream << view->isExpanded(index);
            }
            const int childCount = model->rowCount(index);
            for(int row{childCount - 1}; row >= 0; --row) {
                indexesToSave.push(model->index(row, 0, index));
            }
        }
    }

    data = qCompress(data, 9);

    return data;
}

void restoreExpandedState(QTreeView* view, const QAbstractItemModel* model, QByteArray data)
{
    if(data.isEmpty()) {
        return;
    }

    data = qUncompress(data);

    QDataStream stream{&data, QIODeviceBase::ReadOnly};
    stream.setVersion(QDataStream::Qt_6_0);

    std::stack<QModelIndex> indexesToSave;
    indexesToSave.emplace();

    while(!indexesToSave.empty()) {
        const QModelIndex index = indexesToSave.top();
        indexesToSave.pop();

        if(model->hasChildren(index)) {
            if(index.isValid()) {
                bool expanded;
                stream >> expanded;
                view->setExpanded(index, expanded);
            }
            const int childCount = model->rowCount(index);
            for(int row{childCount - 1}; row >= 0; --row) {
                indexesToSave.push(model->index(row, 0, index));
            }
        }
    }
}

bool isPlaylistUrl(const QUrl& url)
{
    if(!url.isLocalFile()) {
        return false;
    }

    static const QStringList extensions = [] {
        QStringList values = Fooyin::Playlist::supportedPlaylistExtensions();
        std::ranges::transform(values, values.begin(), [](const QString& ext) { return ext.toLower(); });
        return values;
    }();

    const QString extension = QFileInfo(url.toLocalFile()).suffix().toLower();
    return extensions.contains(extension);
}

QString normaliseColour(const QString& colour)
{
    const QColor parsedColour{colour};
    return parsedColour.isValid() ? parsedColour.name(QColor::HexArgb) : QString{};
}

std::optional<Fooyin::BrushSource> readPlayingBackgroundBrush(const QJsonValue& value,
                                                              const std::optional<Fooyin::BrushSource>& fallback = {})
{
    if(value.isUndefined()) {
        return fallback;
    }
    if(value.isString()) {
        const QColor colour{value.toString()};
        return colour.isValid() ? std::optional<Fooyin::BrushSource>{colour} : std::nullopt;
    }
    if(const auto brush = Fooyin::readBrushSource(value, QString{})) {
        return *brush;
    }
    return {};
}

} // namespace

namespace Fooyin {
class OrganiserTreeView : public QTreeView
{
public:
    explicit OrganiserTreeView(QWidget* parent = nullptr)
        : QTreeView{parent}
        , m_background{new WidgetBackground(viewport(), this)}
    {
        viewport()->setAutoFillBackground(false);
    }

    void dataChanged(const QModelIndex& topLeft, const QModelIndex& bottomRight, const QList<int>& roles) override
    {
        if(!roles.empty() && std::ranges::all_of(roles, [](int role) {
               return role == Qt::ForegroundRole || role == PlaylistOrganiserItem::PlayingBackground;
           })) {
            viewport()->update();
            return;
        }
        QTreeView::dataChanged(topLeft, bottomRight, roles);
    }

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
        QTreeView::paintEvent(event);
    }

    void initViewItemOption(QStyleOptionViewItem* option) const override
    {
        QTreeView::initViewItemOption(option);
        if(m_background->hasImage()) {
            WidgetBackground::makeRowPaletteTransparent(option->palette);
        }
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if(event->button() == Qt::RightButton && !indexAt(event->pos()).isValid()) {
            clearSelection();
        }
        if(event->button() > Qt::LeftButton) {
            event->ignore();
            return;
        }
        QTreeView::mousePressEvent(event);
    }

private:
    WidgetBackground* m_background;
};

PlaylistOrganiser::PlaylistOrganiser(ActionManager* actionManager, PlaylistInteractor* playlistInteractor,
                                     TrackSelectionController* selectionController, CoverRepository* coverRepository,
                                     SettingsManager* settings, QWidget* parent)
    : FyWidget{parent}
    , m_actionManager{actionManager}
    , m_settings{settings}
    , m_playlistInteractor{playlistInteractor}
    , m_playerController{playlistInteractor->playlistController()->playerController()}
    , m_organiserTree{new OrganiserTreeView(this)}
    , m_model{new PlaylistOrganiserModel(playlistInteractor->handler(), m_playerController)}
    , m_backgroundSource{new BackgroundImageSource(new CoverProvider(coverRepository, this), m_playerController,
                                                   selectionController, this)}
    , m_context{new WidgetContext(this, Context{Id{"Context.PlaylistOrganiser."}.append(Utils::generateUniqueHash())},
                                  this)}
    , m_removePlaylist{new QAction(tr("Remove"), this)}
    , m_removeCmd{actionManager->registerAction(m_removePlaylist, Constants::Actions::Remove, m_context->context())}
    , m_renamePlaylist{new QAction(tr("Rename"), this)}
    , m_renameCmd{actionManager->registerAction(m_renamePlaylist, Constants::Actions::Rename, m_context->context())}
    , m_newGroup{new QAction(tr("New group"), this)}
    , m_newGroupCmd{actionManager->registerAction(m_newGroup, "PlaylistOrganiser.NewGroup", m_context->context())}
    , m_newPlaylist{new QAction(tr("Create playlist"), this)}
    , m_newPlaylistCmd{actionManager->registerAction(m_newPlaylist, Constants::Actions::NewPlaylist,
                                                     m_context->context())}
    , m_newAutoPlaylist{new QAction(tr("Create autoplaylist"), this)}
    , m_newAutoPlaylistCmd{actionManager->registerAction(m_newAutoPlaylist, Constants::Actions::NewAutoPlaylist,
                                                         m_context->context())}
    , m_editAutoPlaylist{new QAction(tr("Edit autoplaylist"), this)}
    , m_editAutoPlaylistCmd{actionManager->registerAction(m_editAutoPlaylist, Constants::Actions::EditAutoPlaylist,
                                                          m_context->context())}

    , m_sortAllPlaylists{new QAction(tr("Sort all playlists"), this)}
    , m_sortAllPlaylistsCmd{actionManager->registerAction(m_sortAllPlaylists, "PlaylistOrganiser.SortAllPlaylists",
                                                          m_context->context())}

    , m_sortGroupPlaylists{new QAction(tr("Sort playlists in group"), this)}
    , m_sortGroupPlaylistsCmd{actionManager->registerAction(
          m_sortGroupPlaylists, "PlaylistOrganiser.SortGroupPlaylists", m_context->context())}
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_organiserTree);

    m_organiserTree->setHeaderHidden(true);
    m_organiserTree->setUniformRowHeights(false);
    m_organiserTree->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_organiserTree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_organiserTree->setDragEnabled(true);
    m_organiserTree->setAcceptDrops(true);
    m_organiserTree->setDragDropMode(QAbstractItemView::DragDrop);
    m_organiserTree->setDefaultDropAction(Qt::MoveAction);
    m_organiserTree->setDropIndicatorShown(true);
    m_organiserTree->setAllColumnsShowFocus(true);
    m_organiserTree->viewport()->installEventFilter(this);

    m_organiserTree->setModel(m_model);
    m_organiserTree->setItemDelegate(new PlaylistOrganiserDelegate(m_organiserTree));

    actionManager->addContextObject(m_context);

    const QStringList editCategory{tr("Edit")};
    const QStringList organiserCategory{tr("Playlist Organiser")};

    m_removeCmd->setCategories(editCategory);
    m_removeCmd->setDefaultShortcut(QKeySequence::Delete);

    m_renameCmd->setCategories(editCategory);
    m_renameCmd->setDefaultShortcut(Qt::Key_F2);
    m_renameCmd->setAttribute(ProxyAction::UpdateText);

    m_newGroupCmd->setCategories(organiserCategory);
    m_newGroup->setStatusTip(tr("Create a new empty group"));
    m_newGroupCmd->setAttribute(ProxyAction::UpdateText);
    m_newGroupCmd->setDefaultShortcut(QKeySequence::AddTab);

    m_sortAllPlaylistsCmd->setCategories(organiserCategory);
    m_sortAllPlaylists->setStatusTip(tr("Sort all playlists alphabetically"));
    m_sortGroupPlaylistsCmd->setCategories(organiserCategory);
    m_sortGroupPlaylists->setStatusTip(tr("Sort playlists in the selected group alphabetically"));

    const auto sortAndRestoreState = [this](auto&& sortFn) {
        const QByteArray state = saveExpandedState(m_organiserTree, m_model);
        sortFn();
        restoreExpandedState(m_organiserTree, m_model, state);
    };

    QAction::connect(m_newGroup, &QAction::triggered, this, [this] { createGroup(actionIndex()); });
    QAction::connect(m_sortAllPlaylists, &QAction::triggered, this, [this, sortAndRestoreState] {
        sortAndRestoreState([this] { m_model->sortAllPlaylists(PlaylistOrganiserModel::SortOrder::Ascending); });
    });
    QAction::connect(m_sortGroupPlaylists, &QAction::triggered, this, [this, sortAndRestoreState] {
        const auto indexes = actionIndexes();
        sortAndRestoreState(
            [this, indexes] { m_model->sortGroupPlaylists(indexes, PlaylistOrganiserModel::SortOrder::Ascending); });
    });
    QObject::connect(m_removePlaylist, &QAction::triggered, this, [this] {
        const QModelIndexList indexes = actionIndexes();
        const auto playlistIds        = m_model->playlistIds(indexes);
        const auto groupNames         = m_model->groupNames(indexes);
        if(m_playlistInteractor->playlistController()->confirmPlaylistRemoval(playlistIds, this)) {
            for(const UId& playlistId : playlistIds) {
                m_playlistInteractor->handler()->removePlaylist(playlistId);
            }
            m_model->removeGroups(groupNames);
        }
    });
    QObject::connect(m_renamePlaylist, &QAction::triggered, this, [this] { m_organiserTree->edit(actionIndex()); });
    QObject::connect(m_newPlaylist, &QAction::triggered, this, [this] { createPlaylist(actionIndex(), false); });
    QObject::connect(m_newAutoPlaylist, &QAction::triggered, this, [this] { createPlaylist(actionIndex(), true); });
    QObject::connect(m_editAutoPlaylist, &QAction::triggered, this, [this] { editAutoPlaylist(actionIndex()); });

    QObject::connect(m_model, &QAbstractItemModel::rowsMoved, this,
                     [this](const QModelIndex& /*source*/, int /*first*/, int /*last*/, const QModelIndex& target) {
                         if(target.isValid()) {
                             m_organiserTree->expand(target);
                         }
                     });
    QObject::connect(m_model, &QAbstractItemModel::rowsInserted, this, [this](const QModelIndex& index) {
        if(index.isValid()) {
            m_organiserTree->expand(index);
        }
    });
    QObject::connect(m_model, &PlaylistOrganiserModel::filesDroppedOnPlaylist, this,
                     &PlaylistOrganiser::filesToPlaylist);
    QObject::connect(m_model, &PlaylistOrganiserModel::filesDroppedOnGroup, this, &PlaylistOrganiser::filesToGroup);
    QObject::connect(m_model, &PlaylistOrganiserModel::tracksDroppedOnPlaylist, this,
                     &PlaylistOrganiser::tracksToPlaylist);
    QObject::connect(m_model, &PlaylistOrganiserModel::tracksDroppedOnGroup, this, &PlaylistOrganiser::tracksToGroup);
    QObject::connect(m_organiserTree->selectionModel(), &QItemSelectionModel::selectionChanged, this,
                     [this] { selectionChanged(); });

    QObject::connect(m_playlistInteractor->handler(), &PlaylistHandler::playlistAdded, this,
                     [this](Playlist* playlist) {
                         if(!m_creatingPlaylist) {
                             m_model->playlistAdded(playlist);
                         }
                     });
    QObject::connect(m_playlistInteractor->handler(), &PlaylistHandler::playlistRemoved, m_model,
                     &PlaylistOrganiserModel::playlistRemoved);
    QObject::connect(m_playlistInteractor->handler(), &PlaylistHandler::playlistRenamed, m_model,
                     &PlaylistOrganiserModel::playlistRenamed);
    QObject::connect(
        m_playlistInteractor->playlistController(), &PlaylistController::currentPlaylistChanged, this,
        [this] { QMetaObject::invokeMethod(m_model, [this] { selectCurrentPlaylist(); }, Qt::QueuedConnection); });
    QObject::connect(m_playlistInteractor->playlistController(), &PlaylistController::playlistsLoaded, this,
                     [this] { selectCurrentPlaylist(); });

    m_settings->subscribe<Settings::Gui::ResolvedAppStyle>(
        this, [this, tracker = Gui::StyleChangeTracker{m_settings->value<Settings::Gui::ResolvedAppStyle>()
                                                           .value<ResolvedAppStyle>()}](const QVariant& var) mutable {
            const auto changes = tracker.update(var.value<ResolvedAppStyle>(), {u"QAbstractItemView"_s});
            if(changes.palette) {
                applyConfig(m_config);
                m_organiserTree->viewport()->update();
            }
            if(changes.fonts) {
                m_organiserTree->doItemsLayout();
            }
        });

    if(m_model->restoreModel(m_settings->fileValue(OrganiserModel).toByteArray())) {
        const auto state = m_settings->fileValue(OrganiserState).toByteArray();
        restoreExpandedState(m_organiserTree, m_model, state);
        m_model->populateMissing();
    }
    else {
        m_model->populate();
    }

    QObject::connect(m_backgroundSource, &BackgroundImageSource::pixmapChanged, m_organiserTree->background(),
                     &WidgetBackground::setPixmap);
    applyConfig(defaultConfig());

    selectCurrentPlaylist();
}

PlaylistOrganiser::~PlaylistOrganiser()
{
    m_settings->fileSet(OrganiserModel, m_model->saveModel());
    m_settings->fileSet(OrganiserState, saveExpandedState(m_organiserTree, m_model));
}

QString PlaylistOrganiser::name() const
{
    return tr("Playlist Organiser");
}

QString PlaylistOrganiser::layoutName() const
{
    return u"PlaylistOrganiser"_s;
}

void PlaylistOrganiser::saveLayoutData(QJsonObject& layout)
{
    saveConfigToLayout(m_config, layout);
}

void PlaylistOrganiser::loadLayoutData(const QJsonObject& layout)
{
    applyConfig(configFromLayout(layout));
}

PlaylistOrganiser::ConfigData PlaylistOrganiser::factoryConfig() const
{
    return {
        .displayScript          = PlaylistOrganiserModel::defaultDisplayScript(),
        .playingTextColour      = {},
        .playingBackgroundBrush = {},
    };
}

PlaylistOrganiser::ConfigData PlaylistOrganiser::defaultConfig() const
{
    auto config{factoryConfig()};

    if(m_settings->fileContains(OrganiserDisplayScript)) {
        config.displayScript = m_settings->fileValue(OrganiserDisplayScript).toString();
    }
    else if(m_settings->fileContains(OrganiserLeftScript) || m_settings->fileContains(OrganiserRightScript)) {
        const QString left   = m_settings->fileValue(OrganiserLeftScript, LegacyLeftScript).toString();
        const QString right  = m_settings->fileValue(OrganiserRightScript, LegacyRightScript).toString();
        config.displayScript = combineAlignedScripts(left, right);
    }

    config.playingTextColour = normaliseColour(m_settings->fileValue(OrganiserPlayingTextColour, {}).toString());
    config.playingBackgroundBrush
        = readPlayingBackgroundBrush(QJsonValue::fromVariant(m_settings->fileValue(OrganiserPlayingBackgroundColour)));
    config.doubleClickAction = playlistClickActionFromInt(
        m_settings->fileValue(OrganiserDoubleClickAction, static_cast<int>(config.doubleClickAction)).toInt());

    config.background.loadLayout(QJsonObject::fromVariantMap(m_settings->fileValue(OrganiserBackground).toMap()));
    return config;
}

const PlaylistOrganiser::ConfigData& PlaylistOrganiser::currentConfig() const
{
    return m_config;
}

void PlaylistOrganiser::saveDefaults(const ConfigData& config) const
{
    m_settings->fileSet(OrganiserDisplayScript, config.displayScript);
    m_settings->fileRemove(OrganiserLeftScript);
    m_settings->fileRemove(OrganiserRightScript);
    m_settings->fileSet(OrganiserPlayingTextColour, normaliseColour(config.playingTextColour));
    m_settings->fileSet(OrganiserPlayingBackgroundColour,
                        config.playingBackgroundBrush
                            ? QVariant{brushSourceToJson(*config.playingBackgroundBrush).toVariantMap()}
                            : QVariant{});
    m_settings->fileSet(OrganiserDoubleClickAction, static_cast<int>(config.doubleClickAction));

    QJsonObject background;
    config.background.saveLayout(background);
    m_settings->fileSet(OrganiserBackground, background.toVariantMap());
}

void PlaylistOrganiser::clearSavedDefaults() const
{
    m_settings->fileRemove(OrganiserDisplayScript);
    m_settings->fileRemove(OrganiserLeftScript);
    m_settings->fileRemove(OrganiserRightScript);
    m_settings->fileRemove(OrganiserPlayingTextColour);
    m_settings->fileRemove(OrganiserPlayingBackgroundColour);
    m_settings->fileRemove(OrganiserDoubleClickAction);
    m_settings->fileRemove(OrganiserBackground);
}

void PlaylistOrganiser::applyConfig(const ConfigData& config)
{
    m_config.displayScript          = config.displayScript;
    m_config.playingTextColour      = normaliseColour(config.playingTextColour);
    m_config.playingBackgroundBrush = config.playingBackgroundBrush;
    m_config.doubleClickAction      = playlistClickActionFromInt(static_cast<int>(config.doubleClickAction));

    m_config.background = config.background;
    m_config.background.normalise();
    applyBackground();

    const QColor playingTextColour{m_config.playingTextColour};
    m_model->setDisplayScript(m_config.displayScript);
    m_model->setColours(playingTextColour, m_config.playingBackgroundBrush);
}

PlaylistOrganiser::ConfigData PlaylistOrganiser::configFromLayout(const QJsonObject& layout) const
{
    ConfigData config{defaultConfig()};

    if(layout.contains("DisplayScript"_L1)) {
        config.displayScript = layout.value("DisplayScript"_L1).toString();
    }
    else if(layout.contains("LeftScript"_L1) || layout.contains("RightScript"_L1)) {
        const QString left   = layout.contains("LeftScript"_L1)
                                 ? layout.value("LeftScript"_L1).toString()
                                 : m_settings->fileValue(OrganiserLeftScript, LegacyLeftScript).toString();
        const QString right  = layout.contains("RightScript"_L1)
                                 ? layout.value("RightScript"_L1).toString()
                                 : m_settings->fileValue(OrganiserRightScript, LegacyRightScript).toString();
        config.displayScript = combineAlignedScripts(left, right);
    }

    config.playingTextColour = normaliseColour(layout.value("PlayingTextColour"_L1).toString(config.playingTextColour));
    config.playingBackgroundBrush
        = readPlayingBackgroundBrush(layout.value("PlayingBackgroundColour"_L1), config.playingBackgroundBrush);
    config.doubleClickAction = playlistClickActionFromInt(
        layout.value("DoubleClickAction"_L1).toInt(static_cast<int>(config.doubleClickAction)));

    config.background.loadLayout(layout);
    return config;
}

void PlaylistOrganiser::saveConfigToLayout(const ConfigData& config, QJsonObject& layout)
{
    layout.remove("LeftScript"_L1);
    layout.remove("RightScript"_L1);
    layout["DisplayScript"_L1]     = config.displayScript;
    layout["PlayingTextColour"_L1] = normaliseColour(config.playingTextColour);
    layout["PlayingBackgroundColour"_L1]
        = config.playingBackgroundBrush ? QJsonValue{brushSourceToJson(*config.playingBackgroundBrush)} : QJsonValue{};
    layout["DoubleClickAction"_L1] = static_cast<int>(config.doubleClickAction);
    config.background.saveLayout(layout);
}

bool PlaylistOrganiser::eventFilter(QObject* watched, QEvent* event)
{
    if(watched == m_organiserTree->viewport() && event->type() == QEvent::MouseButtonDblClick
       && m_config.doubleClickAction != PlaylistClickAction::Rename) {
        const auto* mouseEvent  = static_cast<QMouseEvent*>(event);
        const QModelIndex index = m_organiserTree->indexAt(mouseEvent->position().toPoint());
        if(mouseEvent->button() == Qt::LeftButton && index.isValid()
           && index.data(PlaylistOrganiserItem::ItemType).toInt() == PlaylistOrganiserItem::PlaylistItem) {
            if(m_config.doubleClickAction == PlaylistClickAction::Play) {
                auto* playlist = index.data(PlaylistOrganiserItem::PlaylistData).value<Playlist*>();
                m_playlistInteractor->playlistController()->changeCurrentPlaylist(playlist);
                m_playerController->startPlayback(playlist);
            }
            event->accept();
            return true;
        }
    }

    return FyWidget::eventFilter(watched, event);
}

void PlaylistOrganiser::contextMenuEvent(QContextMenuEvent* event)
{
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    Utils::forwardMenuStatusTips(menu);

    QObject::connect(menu, &QObject::destroyed, this, [this] {
        m_contextMenuIndex = QPersistentModelIndex{};
        m_removePlaylist->setEnabled(true);
        m_renamePlaylist->setEnabled(true);
    });

    const QPoint point      = m_organiserTree->viewport()->mapFrom(this, event->pos());
    const QModelIndex index = m_organiserTree->indexAt(point);
    m_contextMenuIndex      = index;

    int playlistCount{0};
    int groupCount{0};

    const auto actionRows = actionIndexes();
    for(const auto& actionIndex : actionRows) {
        if(actionIndex.data(PlaylistOrganiserItem::ItemType).toInt() == PlaylistOrganiserItem::PlaylistItem) {
            ++playlistCount;
        }
        else {
            ++groupCount;
        }
    }

    if(playlistCount > 0 && groupCount == 0) {
        m_renamePlaylist->setStatusTip(tr("Rename the selected playlist"));
        m_removePlaylist->setStatusTip(tr("Remove the selected playlists"));
    }
    else if(groupCount > 0 && playlistCount == 0) {
        m_renamePlaylist->setStatusTip(tr("Rename the selected group"));
        m_removePlaylist->setStatusTip(tr("Remove the selected groups"));
    }
    else if(playlistCount > 0 && groupCount > 0) {
        m_removePlaylist->setStatusTip(tr("Remove the selected playlists and groups"));
    }

    m_removePlaylist->setEnabled(index.isValid());
    m_renamePlaylist->setEnabled(actionRows.size() == 1 && index.isValid());

    if(playlistCount == 1 && groupCount == 0) {
        if(const auto* playlist = actionIndex().data(PlaylistOrganiserItem::PlaylistData).value<Playlist*>()) {
            m_playlistInteractor->playlistController()->uiController()->addPlaybackActions(menu, *playlist);

            if(playlist->isAutoPlaylist()) {
                menu->addAction(m_editAutoPlaylistCmd->action());
            }
            else if(!playlist->isRemote()) {
                auto* lockAction
                    = new QAction(Gui::iconFromTheme(Constants::Icons::ReadOnly), tr("Lock playlist"), menu);
                lockAction->setCheckable(true);
                lockAction->setChecked(playlist->isLocked());
                QObject::connect(lockAction, &QAction::toggled, this, [this, id = playlist->id()](bool locked) {
                    m_playlistInteractor->handler()->setPlaylistLocked(id, locked);
                });
                menu->addAction(lockAction);
            }
        }
    }

    menu->addAction(m_renameCmd->action());

    std::set<UId> presetPlaylists;
    std::vector<QModelIndex> pendingIndexes{actionRows.begin(), actionRows.end()};
    while(!pendingIndexes.empty()) {
        const auto selected = pendingIndexes.back();
        pendingIndexes.pop_back();

        if(const auto* playlist = selected.data(PlaylistOrganiserItem::PlaylistData).value<Playlist*>()) {
            presetPlaylists.emplace(playlist->id());
        }
        else {
            for(int row{0}; row < m_model->rowCount(selected); ++row) {
                pendingIndexes.emplace_back(m_model->index(row, 0, selected));
            }
        }
    }

    if(!presetPlaylists.empty()) {
        auto* presetsMenu
            = menu->addMenu(groupCount > 0 ? tr("Apply preset to playlists in group") : tr("Apply preset"));
        for(const auto& preset : m_playlistInteractor->playlistController()->presetRegistry()->items()) {
            const auto* action = presetsMenu->addAction(preset.name);
            QObject::connect(
                action, &QAction::triggered, this,
                [this, presetId = preset.id, ids = std::vector<UId>{presetPlaylists.begin(), presetPlaylists.end()}] {
                    m_playlistInteractor->playlistController()->applyPresetToPlaylists(presetId, ids);
                });
        }
    }

    menu->addAction(m_removeCmd->action());

    if(index.data(PlaylistOrganiserItem::ItemType).toInt() == PlaylistOrganiserItem::PlaylistItem) {
        if(const auto* savePlaylist = m_actionManager->command(Constants::Actions::SavePlaylist)) {
            menu->addSeparator();
            menu->addAction(savePlaylist->action());
            if(const auto* saveAllPlaylists = m_actionManager->command(Constants::Actions::SaveAllPlaylists)) {
                menu->addAction(saveAllPlaylists->action());
            }
        }
    }

    menu->addSeparator();

    menu->addAction(m_newPlaylistCmd->action());
    menu->addAction(m_newAutoPlaylistCmd->action());
    menu->addAction(m_newGroupCmd->action());

    const auto removedPlaylists = m_playlistInteractor->handler()->removedPlaylists();
    if(!removedPlaylists.empty()) {
        auto* restoreMenu = new QMenu(tr("Restore deleted playlist"), menu);
        for(const auto* removedPlaylist : removedPlaylists) {
            const UId removedPlaylistId = removedPlaylist->id();
            auto* restoreAction         = new QAction(removedPlaylist->name(), restoreMenu);
            QObject::connect(restoreAction, &QAction::triggered, this, [this, removedPlaylistId] {
                m_playlistInteractor->handler()->restorePlaylist(removedPlaylistId);
            });
            restoreMenu->addAction(restoreAction);
        }

        menu->addMenu(restoreMenu);
    }

    menu->addSeparator();

    menu->addAction(m_sortAllPlaylistsCmd->action());
    menu->addAction(m_sortGroupPlaylistsCmd->action());

    m_sortGroupPlaylists->setEnabled(groupCount == 1 && playlistCount == 0); // only enable if a group is selected

    menu->addSeparator();
    addConfigureAction(menu, false);

    menu->popup(event->globalPos());
}

void PlaylistOrganiser::openConfigDialog()
{
    showConfigDialog(new PlaylistOrganiserConfigDialog(this, this), Qt::NonModal);
}

void PlaylistOrganiser::applyBackground()
{
    m_organiserTree->background()->setConfig(m_config.background);
    m_backgroundSource->setConfig(m_config.background);
}

QModelIndex PlaylistOrganiser::actionIndex() const
{
    if(m_contextMenuIndex.isValid()) {
        return m_contextMenuIndex;
    }

    const auto indexes = actionIndexes();
    return indexes.empty() ? QModelIndex{} : indexes.front();
}

QModelIndexList PlaylistOrganiser::actionIndexes() const
{
    if(m_contextMenuIndex.isValid() && !m_organiserTree->selectionModel()->isSelected(m_contextMenuIndex)) {
        return {m_contextMenuIndex};
    }

    return m_organiserTree->selectionModel()->selectedIndexes();
}

void PlaylistOrganiser::selectionChanged()
{
    const QModelIndexList selectedIndexes = m_organiserTree->selectionModel()->selectedIndexes();
    if(selectedIndexes.empty()) {
        return;
    }

    const QModelIndex firstIndex = selectedIndexes.front();
    if(firstIndex.data(PlaylistOrganiserItem::ItemType).toInt() != PlaylistOrganiserItem::PlaylistItem) {
        return;
    }

    auto* playlist       = firstIndex.data(PlaylistOrganiserItem::PlaylistData).value<Playlist*>();
    const UId playlistId = playlist->id();

    if(std::exchange(m_currentPlaylistId, playlistId) != playlistId) {
        m_playlistInteractor->playlistController()->changeCurrentPlaylist(playlist);
    }
}

void PlaylistOrganiser::selectCurrentPlaylist()
{
    auto* playlist = m_playlistInteractor->playlistController()->currentPlaylist();
    if(!playlist) {
        return;
    }

    const UId playlistId = playlist->id();
    if(std::exchange(m_currentPlaylistId, playlistId) != playlistId) {
        const QModelIndex index = m_model->indexForPlaylist(playlist);
        if(index.isValid()) {
            m_organiserTree->selectionModel()->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect);
        }
    }
}

void PlaylistOrganiser::createGroup(const QModelIndex& index) const
{
    QModelIndex parent{index};
    if(parent.data(PlaylistOrganiserItem::ItemType).toInt() == PlaylistOrganiserItem::PlaylistItem) {
        parent = parent.parent();
    }
    const QModelIndex groupIndex = m_model->createGroup(parent);
    m_organiserTree->edit(groupIndex);
}

void PlaylistOrganiser::createPlaylist(const QModelIndex& index, bool autoPlaylist)
{
    m_creatingPlaylist = true;

    QModelIndex parent{index};
    if(parent.data(PlaylistOrganiserItem::ItemType).toInt() == PlaylistOrganiserItem::PlaylistItem) {
        parent = parent.parent();
    }

    if(autoPlaylist) {
        Q_EMIT newAutoPlaylistRequested(
            [self = QPointer{this}, parent = QPersistentModelIndex{parent}](Playlist* playlist) {
                if(self) {
                    if(playlist) {
                        self->m_model->createPlaylist(playlist, parent);
                    }
                    self->m_creatingPlaylist = false;
                }
            });
        return;
    }

    if(auto* playlist = m_playlistInteractor->handler()->createEmptyPlaylist()) {
        const QModelIndex playlistIndex = m_model->createPlaylist(playlist, parent);
        m_organiserTree->edit(playlistIndex);
    }

    m_creatingPlaylist = false;
}

void PlaylistOrganiser::editAutoPlaylist(const QModelIndex& index)
{
    if(!index.isValid()) {
        return;
    }

    if(auto* playlist = index.data(PlaylistOrganiserItem::PlaylistData).value<Playlist*>()) {
        if(playlist->isAutoPlaylist()) {
            Q_EMIT editAutoPlaylistRequested(playlist->id());
        }
    }
}

void PlaylistOrganiser::filesToPlaylist(const QList<QUrl>& urls, const UId& id)
{
    if(urls.empty()) {
        return;
    }

    m_playlistInteractor->filesToPlaylist(urls, id);
}

void PlaylistOrganiser::filesToGroup(const QList<QUrl>& urls, const QString& group, int index)
{
    if(urls.empty()) {
        return;
    }

    filesToGroupOrdered(urls, group, index);
}

void PlaylistOrganiser::filesToGroupOrdered(const QList<QUrl>& urls, const QString& group, int index)
{
    if(urls.empty()) {
        return;
    }

    const QUrl& firstUrl  = urls.constFirst();
    const int insertIndex = index < 0 ? -1 : index;
    QList remainingUrls{urls};

    if(isPlaylistUrl(firstUrl)) {
        remainingUrls.pop_front();

        const QString name = QFileInfo{firstUrl.toLocalFile()}.completeBaseName();
        m_playlistInteractor->playlistFilesToTracks(
            {firstUrl}, [this, group, name, insertIndex, remainingUrls](const TrackList& tracks) {
                int nextIndex = insertIndex;

                const QSignalBlocker block{m_playlistInteractor->handler()};
                if(auto* playlist = m_playlistInteractor->handler()->createNewPlaylist(name, tracks)) {
                    m_model->playlistInserted(playlist, group, insertIndex);
                    if(insertIndex >= 0) {
                        nextIndex = insertIndex + 1;
                    }
                }

                filesToGroupOrdered(remainingUrls, group, nextIndex);
            });
        return;
    }

    QList<QUrl> trackUrls;
    while(!remainingUrls.empty() && !isPlaylistUrl(remainingUrls.constFirst())) {
        trackUrls.append(remainingUrls.constFirst());
        remainingUrls.pop_front();
    }

    m_playlistInteractor->filesToTracks(trackUrls, [this, group, insertIndex, remainingUrls](const TrackList& tracks) {
        int nextIndex{insertIndex};

        const QSignalBlocker block{m_playlistInteractor->handler()};
        const QString name = Track::findCommonField(tracks);

        if(auto* playlist = m_playlistInteractor->handler()->createNewPlaylist(name, tracks)) {
            m_model->playlistInserted(playlist, group, insertIndex);
            if(insertIndex >= 0) {
                nextIndex = insertIndex + 1;
            }
        }

        filesToGroupOrdered(remainingUrls, group, nextIndex);
    });
}

void PlaylistOrganiser::importPlaylists(const QList<QUrl>& urls, const QString& group, int index)
{
    if(urls.empty()) {
        return;
    }

    const QUrl& url       = urls.constFirst();
    const QString name    = QFileInfo{url.toLocalFile()}.completeBaseName();
    const int insertIndex = index < 0 ? -1 : index;

    QList remainingUrls{urls};
    remainingUrls.pop_front();

    m_playlistInteractor->playlistFilesToTracks(
        {url}, [this, group, name, insertIndex, remainingUrls](const TrackList& tracks) {
            int nextIndex = insertIndex;

            const QSignalBlocker block{m_playlistInteractor->handler()};
            if(auto* playlist = m_playlistInteractor->handler()->createNewPlaylist(name, tracks)) {
                m_model->playlistInserted(playlist, group, insertIndex);
                if(insertIndex >= 0) {
                    nextIndex = insertIndex + 1;
                }
            }

            importPlaylists(remainingUrls, group, nextIndex);
        });
}

void PlaylistOrganiser::tracksToPlaylist(const std::vector<int>& trackIds, const UId& id)
{
    const auto tracks = m_playlistInteractor->library()->tracksForIds(trackIds);
    if(tracks.empty()) {
        return;
    }

    if(m_playlistInteractor->handler()->playlistById(id)) {
        m_playlistInteractor->handler()->appendToPlaylist(id, tracks);
    }
}

void PlaylistOrganiser::tracksToGroup(const std::vector<int>& trackIds, const QString& group, int index)
{
    const auto tracks = m_playlistInteractor->library()->tracksForIds(trackIds);
    if(tracks.empty()) {
        return;
    }

    const QSignalBlocker block{m_playlistInteractor->handler()};

    const QString name = Track::findCommonField(tracks);
    if(auto* playlist = m_playlistInteractor->handler()->createNewPlaylist(name, tracks)) {
        m_model->playlistInserted(playlist, group, index);
    }
}
} // namespace Fooyin

#include "moc_playlistorganiser.cpp"
