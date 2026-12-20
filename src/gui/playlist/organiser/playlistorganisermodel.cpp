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

#include "playlistorganisermodel.h"

#include <core/player/playercontroller.h>
#include <core/playlist/playlisthandler.h>
#include <gui/guiconstants.h>
#include <gui/iconloader.h>
#include <gui/scripting/richtextutils.h>
#include <utils/datastream.h>
#include <utils/stringcollator.h>
#include <utils/utils.h>

#include <QApplication>
#include <QIODevice>
#include <QMimeData>
#include <QPalette>

#include <array>
#include <stack>

using namespace Qt::StringLiterals;

constexpr auto OrganiserItems = "application/x-fooyin-playlistorganiseritems";

namespace {
bool cmpTrackIndices(const QModelIndex& index1, const QModelIndex& index2)
{
    QModelIndex item1{index1};
    QModelIndex item2{index2};

    QModelIndexList item1Parents;
    QModelIndexList item2Parents;
    const QModelIndex root;

    while(item1.parent() != item2.parent()) {
        if(item1.parent() != root) {
            item1Parents.push_back(item1);
            item1 = item1.parent();
        }
        if(item2.parent() != root) {
            item2Parents.push_back(item2);
            item2 = item2.parent();
        }
    }
    if(item1.row() == item2.row()) {
        return item1Parents.size() < item2Parents.size();
    }
    return item1.row() < item2.row();
}

struct cmpIndexes
{
    bool operator()(const QModelIndex& index1, const QModelIndex& index2) const
    {
        return cmpTrackIndices(index1, index2);
    }
};

using TrackIndexRangeList = std::vector<QModelIndexList>;

TrackIndexRangeList determineTrackIndexGroups(const QModelIndexList& indexes)
{
    TrackIndexRangeList indexGroups;

    QModelIndexList sortedIndexes{indexes};
    std::ranges::sort(sortedIndexes, cmpTrackIndices);

    auto startOfSequence = sortedIndexes.cbegin();
    while(startOfSequence != sortedIndexes.cend()) {
        auto endOfSequence
            = std::adjacent_find(startOfSequence, sortedIndexes.cend(), [](const auto& lhs, const auto& rhs) {
                  return lhs.parent() != rhs.parent() || rhs.row() != lhs.row() + 1;
              });
        if(endOfSequence != sortedIndexes.cend()) {
            std::advance(endOfSequence, 1);
        }

        indexGroups.emplace_back(startOfSequence, endOfSequence);

        startOfSequence = endOfSequence;
    }

    return indexGroups;
}

QString groupKey(const QString& title)
{
    static const QString prefix = u"Group."_s;
    return prefix + title;
}

QString playlistKey(const QString& name)
{
    static const QString prefix = u"Playlist."_s;
    return prefix + name;
}

} // namespace

namespace Fooyin {
PlaylistOrganiserModel::PlaylistOrganiserModel(PlaylistHandler* playlistHandler, PlayerController* playerController)
    : m_playlistHandler{playlistHandler}
    , m_playerController{playerController}
{
    QObject::connect(this, &QAbstractItemModel::dataChanged, this,
                     [this](const QModelIndex& first, const QModelIndex& last, const QList<int>& roles) {
                         if(!roles.isEmpty() && !roles.contains(PlaylistOrganiserItem::RichTitle)
                            && !roles.contains(PlaylistOrganiserItem::RightRichTitle)) {
                             return;
                         }
                         for(int row{first.row()}; row <= last.row(); ++row) {
                             itemForIndex(index(row, 0, first.parent()))->invalidateRichText();
                         }
                     });

    const auto refreshGroup = [this](const QModelIndex& parent) {
        if(parent.isValid()) {
            Q_EMIT dataChanged(
                parent, parent,
                {PlaylistOrganiserItem::RichTitle, PlaylistOrganiserItem::RightRichTitle, Qt::SizeHintRole});
        }
    };
    QObject::connect(this, &QAbstractItemModel::rowsInserted, this, refreshGroup);
    QObject::connect(this, &QAbstractItemModel::rowsRemoved, this, refreshGroup);
    QObject::connect(this, &QAbstractItemModel::rowsMoved, this,
                     [refreshGroup](const QModelIndex& sourceStart, int /*sourceParent*/, int /*sourceEnd*/,
                                    const QModelIndex& destinationParent, int /*destinationRow*/) {
                         refreshGroup(sourceStart);
                         if(sourceStart != destinationParent) {
                             refreshGroup(destinationParent);
                         }
                     });

    setDisplayScript(defaultDisplayScript());

    const auto playlistChanged = [this](const QString& key, int role) {
        if(m_nodes.contains(key)) {
            const QModelIndex index = indexOfItem(&m_nodes.at(key));
            Q_EMIT dataChanged(index, index, {role});
        }
    };

    QObject::connect(m_playlistHandler, &PlaylistHandler::activePlaylistChanged, this,
                     [this, playlistChanged](Playlist* playlist) {
                         if(playlist) {
                             const QString prevKey = std::exchange(m_activePlaylistKey, playlistKey(playlist->name()));
                             playlistChanged(prevKey, Qt::ForegroundRole);
                             playlistChanged(prevKey, PlaylistOrganiserItem::PlayingBackground);
                             playlistChanged(m_activePlaylistKey, Qt::ForegroundRole);
                             playlistChanged(m_activePlaylistKey, PlaylistOrganiserItem::PlayingBackground);
                         }
                     });
    QObject::connect(m_playerController, &PlayerController::playStateChanged, this,
                     [this, playlistChanged] { playlistChanged(m_activePlaylistKey, Qt::DecorationRole); });
    QObject::connect(m_playlistHandler, &PlaylistHandler::playlistsPopulated, this, [this] {
        refreshData({PlaylistOrganiserItem::RichTitle, PlaylistOrganiserItem::RightRichTitle, Qt::SizeHintRole});
    });
    QObject::connect(m_playlistHandler, &PlaylistHandler::playlistUpdated, this, [this](Playlist* playlist) {
        refreshPlaylist(playlist, {PlaylistOrganiserItem::RichTitle, PlaylistOrganiserItem::RightRichTitle,
                                   Qt::SizeHintRole, Qt::DecorationRole});
    });
    QObject::connect(m_playlistHandler, &PlaylistHandler::tracksAdded, this,
                     [this](Playlist* playlist, const TrackList&, int) { refreshPlaylist(playlist); });
    QObject::connect(m_playlistHandler, &PlaylistHandler::tracksPatched, this,
                     [this](Playlist* playlist, const PlaylistChangeset&) { refreshPlaylist(playlist); });
    QObject::connect(m_playlistHandler, &PlaylistHandler::tracksChanged, this,
                     [this](Playlist* playlist, const std::vector<int>&) { refreshPlaylist(playlist); });
    QObject::connect(m_playlistHandler, &PlaylistHandler::tracksUpdated, this,
                     [this](Playlist* playlist, const std::vector<int>&) { refreshPlaylist(playlist); });
    QObject::connect(m_playlistHandler, &PlaylistHandler::tracksRemoved, this,
                     [this](Playlist* playlist, const std::vector<int>&) { refreshPlaylist(playlist); });
}

QString PlaylistOrganiserModel::defaultDisplayScript()
{
    return u"%node_name%$if(%is_group%, \\[%count%\\],)<right>$if($not(%is_group%),%count%)"_s;
}

QString PlaylistOrganiserModel::displayScript() const
{
    return m_displayScriptText;
}

void PlaylistOrganiserModel::populate()
{
    beginResetModel();
    resetRoot();
    m_nodes.clear();

    const PlaylistList playlists = m_playlistHandler->playlists();

    for(const auto& playlist : playlists) {
        auto* item = &m_nodes.emplace(playlistKey(playlist->name()), PlaylistOrganiserItem{playlist, rootItem()})
                          .first->second;
        rootItem()->appendChild(item);
    }

    endResetModel();
}

void PlaylistOrganiserModel::populateMissing()
{
    const PlaylistList playlists = m_playlistHandler->playlists();

    for(const auto& playlist : playlists) {
        const QString key = playlistKey(playlist->name());
        if(!m_nodes.contains(key)) {
            const int row = rowCount({});

            beginInsertRows({}, row, row);
            auto* item = &m_nodes.emplace(key, PlaylistOrganiserItem{playlist, rootItem()}).first->second;
            rootItem()->appendChild(item);
            endInsertRows();
        }
    }
}

QByteArray PlaylistOrganiserModel::saveModel()
{
    QByteArray data;
    QDataStream stream{&data, QIODeviceBase::WriteOnly};
    stream.setVersion(QDataStream::Qt_6_0);

    std::stack<PlaylistOrganiserItem*> itemsToSave;
    itemsToSave.push(rootItem());

    while(!itemsToSave.empty()) {
        PlaylistOrganiserItem* item = itemsToSave.top();
        itemsToSave.pop();

        stream << static_cast<int>(item->type());

        if(item->type() == PlaylistOrganiserItem::PlaylistItem) {
            stream << item->playlist()->dbId();
        }
        else if(item->type() == PlaylistOrganiserItem::GroupItem) {
            stream << item->title();
        }

        if(item->type() != PlaylistOrganiserItem::PlaylistItem) {
            const auto children = item->children();
            stream << static_cast<qsizetype>(children.size());
            for(PlaylistOrganiserItem* child : children | std::views::reverse) {
                itemsToSave.push(child);
            }
        }
    }

    data = qCompress(data, 9);

    return data;
}

bool PlaylistOrganiserModel::restoreModel(QByteArray data)
{
    if(data.isEmpty()) {
        return false;
    }

    data = qUncompress(data);

    QDataStream stream{&data, QIODeviceBase::ReadOnly};
    stream.setVersion(QDataStream::Qt_6_0);

    beginResetModel();
    resetRoot();
    m_nodes.clear();

    while(!stream.atEnd()) {
        recurseSaveModel(stream, rootItem());
    }

    endResetModel();

    return true;
}

void PlaylistOrganiserModel::setDisplayScript(const QString& displayScript)
{
    if(std::exchange(m_displayScriptText, displayScript) == displayScript) {
        return;
    }

    m_displayScript = m_scriptParser.parse(displayScript);
    refreshData({PlaylistOrganiserItem::RichTitle, PlaylistOrganiserItem::RightRichTitle, Qt::SizeHintRole});
}

void PlaylistOrganiserModel::setColours(const QColor& playingTextColour,
                                        const std::optional<BrushSource>& playingBackgroundBrush)
{
    if(m_playingTextColour == playingTextColour && m_playingBackgroundBrush == playingBackgroundBrush) {
        return;
    }

    m_playingTextColour      = playingTextColour;
    m_playingBackgroundBrush = playingBackgroundBrush;

    refreshData({Qt::ForegroundRole, PlaylistOrganiserItem::PlayingBackground});
}

QModelIndex PlaylistOrganiserModel::createGroup(const QModelIndex& parent)
{
    auto* parentItem    = itemForIndex(parent);
    const QString title = findUniqueName(u"New Group"_s);
    auto* item          = &m_nodes.emplace(groupKey(title), PlaylistOrganiserItem{title, parentItem}).first->second;

    const int row = parentItem->childCount();
    beginInsertRows(parent, row, row);
    parentItem->appendChild(item);
    endInsertRows();

    return index(row, 0, parent);
}

QModelIndex PlaylistOrganiserModel::createPlaylist(Playlist* playlist, const QModelIndex& parent)
{
    auto* parentItem = itemForIndex(parent);
    auto* item
        = &m_nodes.emplace(playlistKey(playlist->name()), PlaylistOrganiserItem{playlist, parentItem}).first->second;

    const int row = parentItem->childCount();
    beginInsertRows(parent, row, row);
    parentItem->appendChild(item);
    endInsertRows();

    return index(row, 0, parent);
}

void PlaylistOrganiserModel::playlistAdded(Playlist* playlist)
{
    beginInsertRows({}, rowCount({}), rowCount({}));
    auto* item
        = &m_nodes.emplace(playlistKey(playlist->name()), PlaylistOrganiserItem{playlist, rootItem()}).first->second;
    rootItem()->appendChild(item);
    endInsertRows();
}

void PlaylistOrganiserModel::playlistInserted(Playlist* playlist, const QString& group, int index)
{
    const QString key = groupKey(group);
    if(!group.isEmpty() && !m_nodes.contains(key)) {
        return;
    }

    auto* groupItem              = group.isEmpty() ? rootItem() : &m_nodes.at(key);
    const QModelIndex groupIndex = indexOfItem(groupItem);
    int row{index};
    if(row < 0 || row >= rowCount(groupIndex)) {
        row = rowCount(groupIndex);
    }

    beginInsertRows(groupIndex, row, row);
    auto* item
        = &m_nodes.emplace(playlistKey(playlist->name()), PlaylistOrganiserItem{playlist, groupItem}).first->second;
    groupItem->insertChild(row, item);
    endInsertRows();
}

void PlaylistOrganiserModel::playlistRenamed(Playlist* playlist)
{
    if(!playlist) {
        return;
    }

    const auto playlistIt = std::ranges::find_if(std::as_const(m_nodes), [playlist](const auto& pair) {
        return pair.second.type() == PlaylistOrganiserItem::PlaylistItem
            && pair.second.playlist()->id() == playlist->id();
    });

    if(playlistIt != m_nodes.end()) {
        auto playlistItem  = m_nodes.extract(playlistIt);
        playlistItem.key() = playlistKey(playlist->name());

        auto* item = &m_nodes.insert(std::move(playlistItem)).position->second;
        item->setTitle(playlist->name());

        const QModelIndex index = indexForPlaylist(playlist);
        Q_EMIT dataChanged(index, index,
                           {PlaylistOrganiserItem::RichTitle, PlaylistOrganiserItem::RightRichTitle, Qt::SizeHintRole});
    }
}

void PlaylistOrganiserModel::playlistRemoved(Playlist* playlist)
{
    if(!playlist) {
        return;
    }

    const QString key = playlistKey(playlist->name());
    if(!m_nodes.contains(key)) {
        return;
    }

    const auto* item = &m_nodes.at(key);
    const int row    = item->row();
    auto* parent     = item->parent();

    beginRemoveRows(indexOfItem(parent), row, row);
    parent->removeChild(row);
    parent->resetChildren();
    endRemoveRows();

    m_nodes.erase(key);
}

void PlaylistOrganiserModel::sortAllPlaylists(const SortOrder order)
{
    Q_EMIT layoutAboutToBeChanged();
    sortPlaylists(rootItem(), order);
    Q_EMIT layoutChanged();
}

void PlaylistOrganiserModel::sortGroupPlaylists(const QModelIndexList& indices, const SortOrder order)
{
    if(indices.size() != 1) {
        return;
    }

    auto* sortGroup = itemForIndex(indices.first());

    if(sortGroup->type() != PlaylistOrganiserItem::Type::GroupItem) {
        return;
    }

    Q_EMIT layoutAboutToBeChanged();
    sortPlaylists(sortGroup, order);
    Q_EMIT layoutChanged();
}

QModelIndex PlaylistOrganiserModel::indexForPlaylist(Playlist* playlist)
{
    if(!playlist) {
        return {};
    }

    const QString key = playlistKey(playlist->name());
    if(m_nodes.contains(key)) {
        return indexOfItem(&m_nodes.at(key));
    }
    return {};
}

Qt::ItemFlags PlaylistOrganiserModel::flags(const QModelIndex& index) const
{
    Qt::ItemFlags flags = QAbstractItemModel::flags(index);

    if(index.isValid()) {
        flags |= Qt::ItemIsDragEnabled | Qt::ItemIsEditable;
    }
    if(!hasChildren(index)) {
        flags |= Qt::ItemNeverHasChildren;
    }

    flags |= Qt::ItemIsDropEnabled;

    return flags;
}

bool PlaylistOrganiserModel::hasChildren(const QModelIndex& parent) const
{
    return parent.data(PlaylistOrganiserItem::ItemType).toInt() != PlaylistOrganiserItem::PlaylistItem;
}

QVariant PlaylistOrganiserModel::data(const QModelIndex& index, int role) const
{
    if(!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return {};
    }

    auto* item      = itemForIndex(index);
    const auto type = item->type();

    const bool currentIsActive = type == PlaylistOrganiserItem::PlaylistItem && m_playlistHandler->activePlaylist()
                              && item->playlist()->id() == m_playlistHandler->activePlaylist()->id();

    switch(role) {
        case Qt::EditRole:
            return item->title();
        case Qt::ForegroundRole:
            if(currentIsActive && m_playingTextColour.isValid()) {
                return m_playingTextColour;
            }
            break;
        case PlaylistOrganiserItem::PlayingBackground: {
            if(currentIsActive) {
                if(m_playingBackgroundBrush) {
                    return QVariant::fromValue(*m_playingBackgroundBrush);
                }
                QColor colour = QApplication::palette().highlight().color();
                colour.setAlpha(90);
                return QVariant::fromValue(BrushSource{colour});
            }
            break;
        }
        case Qt::DecorationRole:
            if(currentIsActive) {
                const auto state = m_playerController->playState();
                if(state == Player::PlayState::Playing) {
                    return Gui::pixmapFromTheme(Constants::Icons::Play);
                }
                if(state == Player::PlayState::Paused) {
                    return Gui::pixmapFromTheme(Constants::Icons::Pause);
                }
            }
            if(type == PlaylistOrganiserItem::PlaylistItem && item->playlist()->isLocked()) {
                if(item->playlist()->isRemote()) {
                    return Gui::pixmapFromTheme(Constants::Icons::PlaylistRemote);
                }
                return Gui::pixmapFromTheme(Constants::Icons::ReadOnly);
            }
            break;

        case PlaylistOrganiserItem::ItemType:
            return QVariant::fromValue(item->type());
        case PlaylistOrganiserItem::PlaylistData:
            return QVariant::fromValue(item->playlist());
        case PlaylistOrganiserItem::RichTitle:
        case PlaylistOrganiserItem::RightRichTitle: {
            if(!item->hasRichText()) {
                item->setRichText(evaluateRichScript(m_displayScript, item));
            }
            return role == PlaylistOrganiserItem::RichTitle ? item->richTitle() : item->rightRichTitle();
        }
        default:
            break;
    }

    return {};
}

bool PlaylistOrganiserModel::setData(const QModelIndex& index, const QVariant& value, int role)
{
    if(role != Qt::EditRole) {
        return false;
    }

    auto* item      = itemForIndex(index);
    const auto type = item->type();

    if(type == PlaylistOrganiserItem::PlaylistItem) {
        const QString name = value.toString();
        if(item->title() != name) {
            m_playlistHandler->renamePlaylist(item->playlist()->id(), name);
        }
    }
    else if(type == PlaylistOrganiserItem::GroupItem) {
        const QString oldTitle = item->title();
        const QString title    = value.toString();
        if(oldTitle != title) {
            const QString newTitle = findUniqueName(title);
            item->setTitle(newTitle);

            auto groupItem  = m_nodes.extract(groupKey(oldTitle));
            groupItem.key() = groupKey(newTitle);
            m_nodes.insert(std::move(groupItem));
        }
    }

    Q_EMIT dataChanged(index, index,
                       {PlaylistOrganiserItem::RichTitle, PlaylistOrganiserItem::RightRichTitle, Qt::SizeHintRole});

    return true;
}

QStringList PlaylistOrganiserModel::mimeTypes() const
{
    return {QString::fromLatin1(OrganiserItems), QString::fromLatin1(Constants::Mime::TrackIds)};
}

bool PlaylistOrganiserModel::canDropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column,
                                             const QModelIndex& parent) const
{
    if(action == Qt::MoveAction && data->hasFormat(QString::fromLatin1(OrganiserItems))) {
        return parent.data(PlaylistOrganiserItem::ItemType).toInt() != PlaylistOrganiserItem::PlaylistItem;
    }

    if(const auto* playlist = parent.data(PlaylistOrganiserItem::PlaylistData).value<Playlist*>();
       playlist && (playlist->isAutoPlaylist() || playlist->isLocked())) {
        return false;
    }

    if(data->hasFormat(QString::fromLatin1(Constants::Mime::TrackIds)) || data->hasUrls()) {
        return true;
    }

    return QAbstractItemModel::canDropMimeData(data, action, row, column, parent);
}

Qt::DropActions PlaylistOrganiserModel::supportedDropActions() const
{
    return Qt::MoveAction | Qt::CopyAction;
}

Qt::DropActions PlaylistOrganiserModel::supportedDragActions() const
{
    return Qt::MoveAction;
}

QMimeData* PlaylistOrganiserModel::mimeData(const QModelIndexList& indexes) const
{
    auto* mimeData = new QMimeData();
    mimeData->setData(QString::fromLatin1(OrganiserItems), saveIndexes(indexes));
    return mimeData;
}

bool PlaylistOrganiserModel::dropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column,
                                          const QModelIndex& parent)
{
    if(!canDropMimeData(data, action, row, column, parent)) {
        return false;
    }

    if(data->hasFormat(QString::fromLatin1(Constants::Mime::TrackIds))) {
        auto trackData = data->data(QString::fromLatin1(Constants::Mime::TrackIds));
        std::vector<int> ids;
        QDataStream stream(&trackData, QIODevice::ReadOnly);
        stream >> ids;

        if(const auto* item = itemForIndex(parent)) {
            if(item->type() == PlaylistOrganiserItem::PlaylistItem) {
                Q_EMIT tracksDroppedOnPlaylist(ids, item->playlist()->id());
            }
            else {
                Q_EMIT tracksDroppedOnGroup(ids, item->title(), row);
            }
            return true;
        }
    }
    else if(data->hasUrls()) {
        if(const auto* item = itemForIndex(parent)) {
            if(item->type() == PlaylistOrganiserItem::PlaylistItem) {
                Q_EMIT filesDroppedOnPlaylist(data->urls(), item->playlist()->id());
            }
            else {
                Q_EMIT filesDroppedOnGroup(data->urls(), item->title(), row);
            }
            return true;
        }
    }

    return itemsDropped(data, row, parent);
}

std::vector<UId> PlaylistOrganiserModel::playlistIds(const QModelIndexList& indexes) const
{
    std::vector<UId> playlistIds;
    std::stack<QModelIndex> pendingIndexes;

    for(const QModelIndex& index : indexes) {
        if(index.isValid()) {
            pendingIndexes.push(index);
        }
    }

    while(!pendingIndexes.empty()) {
        const QModelIndex index = pendingIndexes.top();
        pendingIndexes.pop();

        const auto* item = itemForIndex(index);
        if(item->type() == PlaylistOrganiserItem::PlaylistItem) {
            const UId playlistId = item->playlist()->id();
            if(std::ranges::find(playlistIds, playlistId) == playlistIds.cend()) {
                playlistIds.push_back(playlistId);
            }
            continue;
        }

        for(int row{0}; row < rowCount(index); ++row) {
            pendingIndexes.push(this->index(row, 0, index));
        }
    }

    return playlistIds;
}

std::vector<QString> PlaylistOrganiserModel::groupNames(const QModelIndexList& indexes) const
{
    std::vector<QString> names;

    for(const QModelIndex& index : indexes) {
        if(!index.isValid()) {
            continue;
        }

        const auto* item = itemForIndex(index);
        if(item->type() != PlaylistOrganiserItem::GroupItem) {
            continue;
        }

        QModelIndex parent = index.parent();
        while(parent.isValid() && !indexes.contains(parent)) {
            parent = parent.parent();
        }

        if(!parent.isValid() && std::ranges::find(names, item->title()) == names.cend()) {
            names.push_back(item->title());
        }
    }

    return names;
}

void PlaylistOrganiserModel::removeGroups(const std::vector<QString>& names)
{
    QModelIndexList indexes;
    for(const QString& name : names) {
        if(const auto node = m_nodes.find(groupKey(name)); node != m_nodes.cend()) {
            indexes.push_back(indexOfItem(&node->second));
        }
    }

    removeItems(indexes);
    populateMissing();
}

void PlaylistOrganiserModel::refreshData(const QList<int>& roles, PlaylistOrganiserItem* parent)
{
    parent = parent ? parent : rootItem();

    if(parent->childCount() > 0) {
        const QModelIndex parentIndex = indexOfItem(parent);
        Q_EMIT dataChanged(index(0, 0, parentIndex), index(parent->childCount() - 1, 0, parentIndex), roles);

        for(int row{0}; row < parent->childCount(); ++row) {
            if(auto* child = parent->child(row)) {
                refreshData(roles, child);
            }
        }
    }
}

void PlaylistOrganiserModel::refreshPlaylist(Playlist* playlist, const QList<int>& roles)
{
    const QModelIndex index = indexForPlaylist(playlist);
    if(index.isValid()) {
        Q_EMIT dataChanged(index, index,
                           roles.isEmpty() ? QList<int>{PlaylistOrganiserItem::RichTitle,
                                                        PlaylistOrganiserItem::RightRichTitle, Qt::SizeHintRole}
                                           : roles);
    }
}

void PlaylistOrganiserModel::sortPlaylists(PlaylistOrganiserItem* parent, const SortOrder order)
{
    if(!parent) {
        return;
    }

    auto children = parent->children();
    if(children.empty()) {
        return;
    }

    std::vector<PlaylistOrganiserItem*> playlists;
    playlists.reserve(children.size());

    for(auto* child : children) {
        if(!child) {
            continue;
        }

        if(child->type() == PlaylistOrganiserItem::PlaylistItem) {
            playlists.emplace_back(child);
        }
        else {
            sortPlaylists(child, order);
        }
    }

    if(playlists.size() < 2) {
        return;
    }

    StringCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);

    std::ranges::sort(playlists, [&collator, order](auto* first, auto* second) {
        const int compare = collator.compare(first->title(), second->title());
        return order == Descending ? compare > 0 : compare < 0;
    });

    auto nextPlaylist = playlists.cbegin();
    for(auto& child : children) {
        if(child && child->type() == PlaylistOrganiserItem::PlaylistItem) {
            child = *nextPlaylist;
            ++nextPlaylist;
        }
    }

    parent->clearChildren();
    for(auto* child : children) {
        parent->appendChild(child);
    }
    parent->resetChildren();
}

QString PlaylistOrganiserModel::evaluateScript(const ParsedScript& script, const PlaylistOrganiserItem* item) const
{
    if(!item) {
        return {};
    }

    const bool isGroup = item->type() == PlaylistOrganiserItem::GroupItem;
    const int count    = isGroup ? item->childCount() : item->playlist() ? item->playlist()->trackCount() : 0;
    const ScriptResult name{.value = item->title(), .cond = !item->title().isEmpty()};
    const std::array values{
        ScriptVariableValue{.name = u"NODE_NAME"_s, .result = name}, ScriptVariableValue{u"NODENAME"_s, name},
        ScriptVariableValue{.name = u"IS_GROUP"_s, .result = {.value = isGroup ? u"1"_s : QString{}, .cond = isGroup}},
        ScriptVariableValue{.name = u"COUNT"_s, .result = {.value = QString::number(count), .cond = true}}};
    const auto* playlist = item->playlist();
    const auto libraries = playlist && m_scriptParser.dependencies(script).contains(ScriptSources::Libraries)
                             ? playlist->trackLibraries()
                             : LibraryInfoMap{};
    const ScriptContext context{.playlist = playlist, .libraries = &libraries, .values = values};
    const ScriptEvaluationOptions options{.escapeRichText = true};

    if(playlist) {
        return m_scriptParser.evaluate(script, *playlist, context, options);
    }

    return m_scriptParser.evaluate(script, context, options);
}

RichText PlaylistOrganiserModel::evaluateRichScript(const ParsedScript& script, const PlaylistOrganiserItem* item) const
{
    return m_scriptFormatter.evaluate(evaluateScript(script, item));
}

QByteArray PlaylistOrganiserModel::saveIndexes(const QModelIndexList& indexes) const
{
    QByteArray result;
    QDataStream stream(&result, QIODevice::WriteOnly);

    for(const QModelIndex& index : indexes) {
        if(!index.isValid()) {
            continue;
        }
        const auto* item = itemForIndex(index);
        const QString key
            = item->type() == PlaylistOrganiserItem::GroupItem ? groupKey(item->title()) : playlistKey(item->title());
        stream << key;
    }
    return result;
}

QModelIndexList PlaylistOrganiserModel::restoreIndexes(QByteArray data)
{
    QModelIndexList result;
    QDataStream stream(&data, QIODevice::ReadOnly);

    while(!stream.atEnd()) {
        QString key;
        stream >> key;
        if(m_nodes.contains(key)) {
            result.push_back(indexOfItem(&m_nodes.at(key)));
        }
    }
    return result;
}

void PlaylistOrganiserModel::removeItems(const QModelIndexList& indexes)
{
    if(indexes.empty()) {
        return;
    }

    const auto indexGroups = determineTrackIndexGroups(indexes);

    for(const auto& group : indexGroups | std::views::reverse) {
        const auto children
            = std::views::transform(group, [this](const QModelIndex& index) { return itemForIndex(index); });

        const QModelIndex parent = group.constFirst().parent();
        auto* parentItem         = children.front()->parent();

        const int firstRow = children.front()->row();
        int lastRow        = static_cast<int>(firstRow + children.size()) - 1;

        beginRemoveRows(parent, firstRow, lastRow);
        while(lastRow >= firstRow) {
            deleteNodes(itemForIndex(index(lastRow, 0, parent)));
            parentItem->removeChild(lastRow);
            --lastRow;
        }
        parentItem->resetChildren();
        endRemoveRows();
    }
}

void PlaylistOrganiserModel::recurseSaveModel(QDataStream& stream, PlaylistOrganiserItem* parent)
{
    int itemType;
    stream >> itemType;

    PlaylistOrganiserItem* currParent{parent};

    if(itemType == static_cast<int>(PlaylistOrganiserItem::PlaylistItem)) {
        int playlistId;
        stream >> playlistId;
        if(Playlist* playlist = m_playlistHandler->playlistByDbId(playlistId)) {
            auto* item = &m_nodes.emplace(playlistKey(playlist->name()), PlaylistOrganiserItem{playlist, currParent})
                              .first->second;
            currParent->appendChild(item);
        }
    }
    else if(itemType == static_cast<int>(PlaylistOrganiserItem::GroupItem)) {
        QString title;
        stream >> title;
        auto* item = &m_nodes.emplace(groupKey(title), PlaylistOrganiserItem{title, currParent}).first->second;
        currParent->appendChild(item);
        currParent = item;
    }

    if(itemType != static_cast<int>(PlaylistOrganiserItem::PlaylistItem)) {
        qsizetype childCount;
        stream >> childCount;
        for(qsizetype row{0}; row < childCount; ++row) {
            recurseSaveModel(stream, currParent);
        }
    }
}

QString PlaylistOrganiserModel::findUniqueName(const QString& name) const
{
    return Utils::findUniqueString(name, m_nodes, [](const auto& pair) { return pair.second.title(); });
}

void PlaylistOrganiserModel::deleteNodes(PlaylistOrganiserItem* node)
{
    if(!node) {
        return;
    }

    const int count = node->childCount();
    if(count > 0) {
        for(int row{0}; row < count; ++row) {
            if(PlaylistOrganiserItem* child = node->child(row)) {
                deleteNodes(child);
            }
        }
    }

    const QString title = node->title();

    if(node->type() == PlaylistOrganiserItem::GroupItem) {
        m_nodes.erase(groupKey(title));
    }
    else if(node->type() == PlaylistOrganiserItem::PlaylistItem) {
        m_nodes.erase(playlistKey(title));
    }
}

bool PlaylistOrganiserModel::itemsDropped(const QMimeData* data, int row, const QModelIndex& parent)
{
    if(!data->hasFormat(QString::fromLatin1(OrganiserItems))) {
        return false;
    }

    const QModelIndexList indexes = restoreIndexes(data->data(QString::fromLatin1(OrganiserItems)));
    if(indexes.empty()) {
        return false;
    }

    const auto indexGroups = determineTrackIndexGroups(indexes);

    if(row < 0) {
        row = rowCount(parent);
    }

    for(const auto& group : indexGroups) {
        const auto children = std::views::transform(std::as_const(group),
                                                    [this](const QModelIndex& index) { return itemForIndex(index); });

        auto* sourceParent       = children.front()->parent();
        const QModelIndex source = indexOfItem(sourceParent);
        auto* targetParent       = itemForIndex(parent);

        int currRow{row};
        const int firstRow = children.front()->row();
        const int lastRow  = static_cast<int>(firstRow + children.size()) - 1;

        if(source == parent && currRow >= firstRow && currRow <= lastRow + 1) {
            continue;
        }

        beginMoveRows(source, firstRow, lastRow, parent, row);

        for(PlaylistOrganiserItem* childItem : children) {
            childItem->resetRow();
            const int oldRow = childItem->row();
            if(oldRow < currRow) {
                targetParent->insertChild(currRow, childItem);
                sourceParent->removeChild(oldRow);

                if(source != parent) {
                    ++currRow;
                }
            }
            else {
                sourceParent->removeChild(oldRow);
                targetParent->insertChild(currRow, childItem);

                ++currRow;
            }
        }
        sourceParent->resetChildren();
        targetParent->resetChildren();

        endMoveRows();

        row = currRow;
    }

    rootItem()->resetChildren();

    return true;
}
} // namespace Fooyin

#include "moc_playlistorganisermodel.cpp"
