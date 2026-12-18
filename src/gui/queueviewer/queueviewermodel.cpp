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

#include "queueviewermodel.h"

#include "core/playback/trackplaybacksettings.h"

#include <core/player/playbackqueue.h>
#include <core/player/playercontroller.h>
#include <core/scripting/scripttypes.h>
#include <gui/guiconstants.h>
#include <gui/guisettings.h>
#include <gui/guiutils.h>
#include <gui/iconloader.h>
#include <gui/trackmimedata.h>
#include <utils/modelutils.h>
#include <utils/settings/settingsmanager.h>
#include <utils/utils.h>

#include <QIODevice>
#include <QMimeData>

#include <ranges>

constexpr auto ViewerItems = "application/x-fooyin-queuevieweritems";

namespace {
QByteArray saveQueueItemIds(const QModelIndexList& indexes)
{
    QByteArray result;
    QDataStream stream(&result, QIODevice::WriteOnly);

    for(const QModelIndex& index : indexes) {
        if(!index.isValid()) {
            continue;
        }
        stream << index.data(Fooyin::QueueViewerItem::QueueItemId).toULongLong();
    }
    return result;
}

QList<int> restoreQueueIndexes(const Fooyin::PlaybackQueue& queue, QByteArray data)
{
    QList<int> result;
    QDataStream stream(&data, QIODevice::ReadOnly);

    while(!stream.atEnd()) {
        qulonglong itemId{0};
        stream >> itemId;
        if(stream.status() != QDataStream::Ok) {
            break;
        }
        if(const int index = queue.indexOf(itemId); index >= 0) {
            result.append(index);
        }
    }
    return result;
}
} // namespace

namespace Fooyin {
namespace {
using QueueIndexLookup = std::unordered_map<PlaylistTrack, std::vector<int>, PlaylistTrack::PlaylistTrackHash>;

QueueIndexLookup buildQueueIndexLookup(const PlaybackQueue& queue, std::span<const int> visibleIndexes)
{
    QueueIndexLookup indexes;

    for(int row{0}; const int index : visibleIndexes) {
        indexes[queue.items()[index].track].push_back(row++);
    }

    return indexes;
}

std::span<const int> queueIndexesFor(const QueueIndexLookup& queueIndexes, const PlaylistTrack& track)
{
    if(const auto it = queueIndexes.find(track); it != queueIndexes.cend()) {
        return std::span{it->second};
    }

    return {};
}

ScriptQueueItemState queueItemState(const PlaybackQueue& queue, PlaybackQueueItemId itemId, int index, int currentIndex)
{
    if(itemId != 0 && itemId == queue.currentItemId()) {
        return ScriptQueueItemState::Current;
    }

    return index <= currentIndex ? ScriptQueueItemState::Played : ScriptQueueItemState::Upcoming;
}

void setQueueScriptData(ScriptContextData& data, const PlaylistTrack& queueTrack, std::span<const int> queueIndexes,
                        int queueTotal, ScriptQueueItemState state)
{
    auto& row      = data.playlistData;
    row.playlistId = queueTrack.playlistId;
    row.entryId    = queueTrack.entryId;
    row.trackIndex = queueTrack.indexInPlaylist;

    row.queueIndexes.clear();
    for(const int index : queueIndexes) {
        row.queueIndexes.push_back(index);
    }

    row.queueTotal     = queueTotal;
    row.queueItemState = state;
}
} // namespace

QueueViewerModel::QueueViewerModel(CoverRepository* coverRepository, PlayerController* playerController,
                                   SettingsManager* settings, ScriptContextService* scriptContext, QObject* parent)
    : TreeModel{parent}
    , m_playerController{playerController}
    , m_scriptContext{scriptContext}
    , m_settings{settings}
    , m_coverProvider{coverRepository}
    , m_scriptSubscription{m_scriptContext->subscribe(this)}
    , m_showCurrent{false}
    , m_showUpcomingTracks{false}
    , m_showIcon{true}
    , m_currentQueueItemId{0}
    , m_iconSize{CoverProvider::findThumbnailSize({36, 36})}
    , m_currentTrackItem{nullptr}
{
    QObject::connect(&m_coverProvider, &CoverProvider::coverAdded, this, [this](const Track& track) {
        if(m_trackParents.contains(track.albumHash())) {
            const auto items = m_trackParents.at(track.albumHash());
            for(const QueueViewerItem* item : items) {
                const QModelIndex index = indexOfItem(item);
                Q_EMIT dataChanged(index, index, {Qt::DecorationRole});
            }
        }
    });

    m_settings->subscribe<Settings::Gui::RatingFullStarSymbol>(this, [this](const QString&) { regenerateTitles(); });
    m_settings->subscribe<Settings::Gui::RatingHalfStarSymbol>(this, [this](const QString&) { regenerateTitles(); });
    m_settings->subscribe<Settings::Gui::RatingEmptyStarSymbol>(this, [this](const QString&) { regenerateTitles(); });

    QObject::connect(m_scriptSubscription, &ScriptSubscription::changed, this, &QueueViewerModel::regenerateTitles);
    QObject::connect(m_playerController, &PlayerController::stopAfterQueueItemChanged, this, [this]() {
        const int rows = rowCount({});
        if(rows > 0) {
            Q_EMIT dataChanged(index(0, 0, {}), index(rows - 1, 0, {}), {Qt::DecorationRole});
        }
    });

    m_visibleQueueIndexes = visibleQueueIndexes(m_playerController->playbackQueue());
    m_queueIndexes        = buildQueueIndexLookup(m_playerController->playbackQueue(), m_visibleQueueIndexes);
    updateShowCurrent();
}

Qt::ItemFlags QueueViewerModel::flags(const QModelIndex& index) const
{
    Qt::ItemFlags flags = QAbstractItemModel::flags(index);

    const bool isCurrentQueueItem = showsUpcomingTracks() && index.isValid()
                                 && m_playerController->currentQueueItemId() != 0
                                 && queueIndex(index) == m_playerController->playbackQueue().currentIndex();

    if(index.isValid() && (!m_currentTrackItem || index.row() > 0) && !isCurrentQueueItem) {
        flags |= Qt::ItemIsDragEnabled | Qt::ItemNeverHasChildren;
    }
    else {
        flags |= Qt::ItemIsDropEnabled;
    }

    return flags;
}

bool QueueViewerModel::hasChildren(const QModelIndex& parent) const
{
    return !parent.isValid();
}

QVariant QueueViewerModel::headerData(int /*section*/, Qt::Orientation orientation, int role) const
{
    if(orientation == Qt::Orientation::Vertical) {
        return {};
    }

    if(role == Qt::TextAlignmentRole) {
        return Qt::AlignCenter;
    }

    if(role != Qt::DisplayRole) {
        return {};
    }

    if(m_playerController->playbackQueueMode() == PlaybackQueueMode::QueueAsPlaybackSource) {
        return m_showUpcomingTracks ? tr("Upcoming Tracks") : tr("Playing Tracks");
    }

    return tr("Playback Queue");
}

QVariant QueueViewerModel::data(const QModelIndex& index, int role) const
{
    if(!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return {};
    }

    const auto* item = itemForIndex(index);

    const bool isSequence = m_playerController->playbackQueueMode() == PlaybackQueueMode::QueueAsPlaybackSource;
    const bool isPlaying
        = m_playerController->currentIsQueueTrack()
       && ((isSequence && item->queueItemId() == m_playerController->currentQueueItemId())
           || (!isSequence && item->track() == m_playerController->currentPlaylistTrack() && index.row() == 0));

    switch(role) {
        case Qt::DisplayRole:
            return item->title();
        case QueueViewerItem::RichTitle:
            return item->richTitle();
        case QueueViewerItem::RightRichTitle:
            return item->rightRichTitle();
        case QueueViewerItem::ShowArtwork:
            return m_showIcon;
        case QueueViewerItem::IsPlaybackIcon:
            return (isPlaying && m_playerController->playState() != Player::PlayState::Stopped)
                || item->queueItemId() == m_playerController->stopAfterQueueItemId();
        case Qt::DecorationRole:
            if(isPlaying) {
                switch(m_playerController->playState()) {
                    case Player::PlayState::Playing:
                        return Gui::pixmapFromTheme(Constants::Icons::Play);
                    case Player::PlayState::Paused:
                        return Gui::pixmapFromTheme(Constants::Icons::Pause);
                    case Player::PlayState::Stopped:
                        break;
                }
            }
            if(item->queueItemId() == m_playerController->stopAfterQueueItemId()) {
                return Gui::pixmapFromTheme(Constants::Icons::Stop);
            }
            if(data(index, QueueViewerItem::IsExcluded).toBool()) {
                return Gui::pixmapFromTheme(Constants::Icons::Excluded);
            }
            if(m_showIcon) {
                return m_coverProvider.trackCoverThumbnail(item->track().track, m_iconSize);
            }
            break;
        case Qt::TextAlignmentRole:
            return static_cast<int>(Qt::AlignVCenter | Qt::AlignLeft);
        case QueueViewerItem::Track:
            return QVariant::fromValue(item->track());
        case QueueViewerItem::QueueItemId:
            return QVariant::fromValue<qulonglong>(item->queueItemId());
        case QueueViewerItem::IsExcluded: {
            const auto* queueItem = m_playerController->playbackQueue().item(queueIndex(index));
            const bool excluded   = queueItem && isExcluded(*queueItem)
                                 && (!isPlaying || m_playerController->playState() == Player::PlayState::Stopped);
            if(role == QueueViewerItem::IsExcluded) {
                return excluded;
            }
            break;
        }
        default:
            break;
    }

    return {};
}

QStringList QueueViewerModel::mimeTypes() const
{
    return {QString::fromLatin1(ViewerItems), QString::fromLatin1(Constants::Mime::Tracks),
            QString::fromLatin1(Constants::Mime::TrackIds), QString::fromLatin1(Constants::Mime::QueueTracks)};
}

bool QueueViewerModel::canDropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column,
                                       const QModelIndex& parent) const
{
    if(action == Qt::MoveAction && data->hasFormat(QString::fromLatin1(ViewerItems))) {
        if(showsUpcomingTracks()) {
            return row != 0 || m_currentQueueItemId == 0;
        }
        return !m_currentTrackItem || row > 0;
    }
    if((action == Qt::CopyAction || action == Qt::MoveAction)
       && (data->hasFormat(QString::fromLatin1(Constants::Mime::Tracks))
           || data->hasFormat(QString::fromLatin1(Constants::Mime::TrackIds))
           || data->hasFormat(QString::fromLatin1(Constants::Mime::QueueTracks)))) {
        return true;
    }

    return QAbstractItemModel::canDropMimeData(data, action, row, column, parent);
}

Qt::DropActions QueueViewerModel::supportedDropActions() const
{
    return Qt::MoveAction | Qt::CopyAction;
}

Qt::DropActions QueueViewerModel::supportedDragActions() const
{
    return Qt::MoveAction;
}

QMimeData* QueueViewerModel::mimeData(const QModelIndexList& indexes) const
{
    auto* mimeData = new QMimeData();
    mimeData->setData(QString::fromLatin1(ViewerItems), saveQueueItemIds(indexes));
    return mimeData;
}

bool QueueViewerModel::dropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column,
                                    const QModelIndex& parent)
{
    if(!canDropMimeData(data, action, row, column, parent)) {
        return false;
    }

    if(data->hasFormat(QString::fromLatin1(ViewerItems))) {
        const auto queueIndexes
            = restoreQueueIndexes(m_playerController->playbackQueue(), data->data(QString::fromLatin1(ViewerItems)));
        if(queueIndexes.isEmpty()) {
            return false;
        }

        Q_EMIT queueTracksMoved(insertionQueueIndex(row), queueIndexes);
        return true;
    }
    if(data->hasFormat(QString::fromLatin1(Constants::Mime::QueueTracks))) {
        Q_EMIT playlistTracksDropped(insertionQueueIndex(row),
                                     data->data(QString::fromLatin1(Constants::Mime::QueueTracks)));
        return true;
    }

    const auto mimeTracks = TrackMimeData::tracksFrom(data);
    if((mimeTracks && !mimeTracks->empty()) || data->hasFormat(QString::fromLatin1(Constants::Mime::TrackIds))) {
        Q_EMIT tracksDropped(insertionQueueIndex(row), data);
        return true;
    }

    return false;
}

void QueueViewerModel::reset(const PlaybackQueue& queue)
{
    beginResetModel();
    resetRoot();
    m_currentTrackItem.reset();
    m_trackItems.clear();
    m_trackParents.clear();
    m_itemsById.clear();
    m_visibleQueueIndexes = visibleQueueIndexes(queue);
    m_queueIndexes        = buildQueueIndexLookup(queue, m_visibleQueueIndexes);
    m_currentQueueItemId  = queue.currentItemId();

    const int queueTotal        = static_cast<int>(m_visibleQueueIndexes.size());
    const int currentQueueIndex = queue.currentIndex();
    auto context                = m_scriptContext->playbackSnapshot();
    const ScriptEvaluationOptions options{.escapeRichText = true, .ratingSymbols = Gui::ratingStarSymbols(*m_settings)};

    for(const int queueIndex : m_visibleQueueIndexes) {
        const auto& queueItem = queue.items()[queueIndex];
        const auto& track     = queueItem.track;
        auto* item            = m_trackItems.emplace_back(std::make_unique<QueueViewerItem>(track, queueItem.id)).get();
        setQueueScriptData(context.data, track, queueIndexesFor(m_queueIndexes, track), queueTotal,
                           queueItemState(queue, queueItem.id, queueIndex, currentQueueIndex));
        item->generateTitle(&m_scriptParser, &m_scriptFormatter, m_displayScript, context.context(), options);
        rootItem()->appendChild(item);
        m_trackParents[track.track.albumHash()].emplace_back(item);
        m_itemsById.emplace(queueItem.id, item);
    }

    if(shouldShowCurrentRow()) {
        m_currentTrackItem = makeCurrentTrackItem();
        rootItem()->insertChild(0, m_currentTrackItem.get());
        rootItem()->resetChildren();
    }

    endResetModel();
}

bool QueueViewerModel::updateTracks(const PlaybackQueue& queue)
{
    auto visibleIndexes = visibleQueueIndexes(queue);
    if(queue.currentItemId() != m_currentQueueItemId || visibleIndexes.size() != m_trackItems.size()
       || static_cast<bool>(m_currentTrackItem) != shouldShowCurrentRow()) {
        return false;
    }

    for(size_t row{0}; row < m_trackItems.size(); ++row) {
        if(m_trackItems[row]->queueItemId() != queue.items()[visibleIndexes[row]].id) {
            return false;
        }
    }
    m_visibleQueueIndexes = std::move(visibleIndexes);

    const auto& dependencies = m_scriptSubscription->dependencies();
    const bool usesRowContext
        = dependencies.unclassified || std::ranges::any_of(dependencies.sources, [](ScriptDataSourceId source) {
              return source != ScriptSources::TrackMetadata;
          });

    ScriptChanges titleChanges;
    bool tracksChanged{false};
    const auto updateItem = [&](QueueViewerItem* item, const PlaylistTrack& track) {
        const auto previous        = item->track();
        const bool metadataChanged = !previous.track.sameDataAs(track.track);
        if(!metadataChanged && previous == track) {
            return;
        }

        item->setTrack(track);
        tracksChanged = true;

        if(metadataChanged) {
            if(item != m_currentTrackItem.get()) {
                const QString previousAlbum = previous.track.albumHash();
                const QString currentAlbum  = track.track.albumHash();
                if(previousAlbum != currentAlbum) {
                    if(const auto album = m_trackParents.find(previousAlbum); album != m_trackParents.end()) {
                        std::erase(album->second, item);
                        if(album->second.empty()) {
                            m_trackParents.erase(album);
                        }
                    }
                    m_trackParents[currentAlbum].push_back(item);
                }
            }
            const auto modelIndex = indexOfItem(item);
            Q_EMIT dataChanged(
                modelIndex, modelIndex,
                {Qt::DecorationRole, Qt::SizeHintRole, QueueViewerItem::Track, QueueViewerItem::IsExcluded});
        }

        if(metadataChanged || usesRowContext) {
            titleChanges.push_back({.track = track.track, .playlistId = {}, .queueItemId = item->queueItemId()});
        }
    };

    for(size_t row{0}; row < m_trackItems.size(); ++row) {
        updateItem(m_trackItems[row].get(), queue.items()[m_visibleQueueIndexes[row]].track);
    }
    if(m_currentTrackItem) {
        updateItem(m_currentTrackItem.get(), m_playerController->currentPlaylistTrack());
    }

    if(tracksChanged) {
        m_queueIndexes = buildQueueIndexLookup(queue, m_visibleQueueIndexes);
    }
    if(!titleChanges.empty()) {
        regenerateTitles(titleChanges);
    }
    if(!m_trackItems.empty()) {
        Q_EMIT dataChanged(indexOfItem(m_trackItems.front().get()), indexOfItem(m_trackItems.back().get()),
                           {Qt::DecorationRole, Qt::SizeHintRole, QueueViewerItem::IsExcluded});
    }

    return true;
}

bool QueueViewerModel::updatePlaybackPosition(const PlaybackQueue& queue)
{
    if(m_playerController->playbackQueueMode() != PlaybackQueueMode::QueueAsPlaybackSource) {
        return false;
    }

    auto visibleIndexes       = visibleQueueIndexes(queue);
    const size_t expectedRows = visibleIndexes.size();
    int rowsToRemove{0};

    if(expectedRows > 0) {
        const auto* firstQueueItem = queue.item(visibleIndexes.front());
        const auto firstItem       = firstQueueItem ? m_itemsById.find(firstQueueItem->id) : m_itemsById.cend();
        if(firstItem == m_itemsById.cend()) {
            return false;
        }

        rowsToRemove = firstItem->second->row();
        if((m_trackItems.size() - rowsToRemove) != expectedRows) {
            return false;
        }
        for(size_t row{0}; row < expectedRows; ++row) {
            if(m_trackItems[rowsToRemove + row]->queueItemId() != queue.items()[visibleIndexes[row]].id) {
                return false;
            }
        }
    }
    else {
        rowsToRemove = static_cast<int>(m_trackItems.size());
    }

    const PlaybackQueueItemId previousQueueItemId{m_currentQueueItemId};
    removeLeadingItems(rowsToRemove, std::move(visibleIndexes));

    m_currentQueueItemId = queue.currentItemId();

    const QModelIndex previousIndex = indexForQueueItem(previousQueueItemId);
    const QModelIndex currentIndex  = indexForQueueItem(m_currentQueueItemId);

    const auto updatePlaybackRoles = [this](const QModelIndex& index) {
        if(index.isValid()) {
            Q_EMIT dataChanged(
                index, index,
                {Qt::DecorationRole, Qt::SizeHintRole, QueueViewerItem::IsPlaybackIcon, QueueViewerItem::IsExcluded});
        }
    };

    if(previousQueueItemId != m_currentQueueItemId) {
        updatePlaybackRoles(previousIndex);
        if(currentIndex != previousIndex) {
            updatePlaybackRoles(currentIndex);
        }
    }

    if(rowsToRemove > 0) {
        regenerateTitles({{.source = ScriptSources::Queue, .track = {}, .playlistId = {}}});
    }

    return true;
}

void QueueViewerModel::playbackStateChanged()
{
    updateShowCurrent();

    const auto currentIndex
        = m_currentTrackItem ? indexOfItem(m_currentTrackItem.get()) : indexForQueueItem(m_currentQueueItemId);
    if(currentIndex.isValid()) {
        Q_EMIT dataChanged(
            currentIndex, currentIndex,
            {Qt::DecorationRole, Qt::SizeHintRole, QueueViewerItem::IsPlaybackIcon, QueueViewerItem::IsExcluded});
    }
}

QModelIndex QueueViewerModel::indexForQueueItem(const PlaybackQueueItemId queueItemId) const
{
    if(const auto item = m_itemsById.find(queueItemId); item != m_itemsById.cend()) {
        return indexOfItem(item->second);
    }
    return {};
}

int QueueViewerModel::queueIndex(const QModelIndex& index) const
{
    if(!index.isValid()) {
        return -1;
    }

    int row = index.row();
    if(m_currentTrackItem) {
        --row;
    }

    return row < 0 || std::cmp_greater_equal(row, m_visibleQueueIndexes.size()) ? -1 : m_visibleQueueIndexes[row];
}

void QueueViewerModel::regenerateTitles(const ScriptChanges& changes)
{
    std::map<int, QueueViewerItem*> items;
    const auto addItem = [&items](QueueViewerItem* item) {
        items.emplace(item->row(), item);
    };

    const auto addAll = [this, &addItem]() {
        for(const auto& item : m_trackItems) {
            addItem(item.get());
        }
        if(m_currentTrackItem) {
            addItem(m_currentTrackItem.get());
        }
    };

    if(changes.empty()) {
        addAll();
    }

    const auto& dependencies = m_scriptSubscription->dependencies();

    for(const auto& change : changes) {
        if(change.source != InvalidScriptDataSource && !dependencies.unclassified
           && !dependencies.contains(change.source)) {
            continue;
        }

        if(change.queueItemId != 0) {
            if(const auto item = m_itemsById.find(change.queueItemId); item != m_itemsById.end()) {
                addItem(item->second);
            }
        }
        else if(change.track.isValid()) {
            for(const auto& item : m_trackItems) {
                if(item->track().track.sameIdentityAs(change.track)) {
                    addItem(item.get());
                }
            }
            if(m_currentTrackItem && m_currentTrackItem->track().track.sameIdentityAs(change.track)) {
                addItem(m_currentTrackItem.get());
            }
        }
        else {
            addAll();
            break;
        }
    }

    if(items.empty()) {
        return;
    }

    const auto& queue           = m_playerController->playbackQueue();
    const int currentQueueIndex = queue.currentIndex();
    const int queueTotal        = static_cast<int>(m_trackItems.size());
    auto context                = m_scriptContext->playbackSnapshot();
    const ScriptEvaluationOptions options{.escapeRichText = true, .ratingSymbols = Gui::ratingStarSymbols(*m_settings)};

    for(const auto& [row, item] : items) {
        const auto track     = item->track();
        const int queueIndex = this->queueIndex(indexOfItem(item));
        const auto state     = item == m_currentTrackItem.get()
                                 ? ScriptQueueItemState::Current
                                 : queueItemState(queue, item->queueItemId(), queueIndex, currentQueueIndex);
        setQueueScriptData(context.data, track, queueIndexesFor(m_queueIndexes, track), queueTotal, state);

        if(item->generateTitle(&m_scriptParser, &m_scriptFormatter, m_displayScript, context.context(), options)) {
            const auto modelIndex = indexOfItem(item);
            Q_EMIT dataChanged(
                modelIndex, modelIndex,
                {Qt::DisplayRole, Qt::SizeHintRole, QueueViewerItem::RichTitle, QueueViewerItem::RightRichTitle});
        }
    }
}

void QueueViewerModel::removeLeadingItems(const int count, std::vector<int> visibleIndexes)
{
    if(count <= 0) {
        m_visibleQueueIndexes = std::move(visibleIndexes);
        m_queueIndexes        = buildQueueIndexLookup(m_playerController->playbackQueue(), m_visibleQueueIndexes);
        return;
    }

    beginRemoveRows({}, 0, count - 1);
    rootItem()->clearChildren();

    for(const auto& item : m_trackItems | std::views::take(count)) {
        m_itemsById.erase(item->queueItemId());

        const QString albumHash = item->track().track.albumHash();
        if(const auto albumItems = m_trackParents.find(albumHash); albumItems != m_trackParents.end()) {
            std::erase(albumItems->second, item.get());
            if(albumItems->second.empty()) {
                m_trackParents.erase(albumItems);
            }
        }
    }

    m_trackItems.erase(m_trackItems.cbegin(), m_trackItems.cbegin() + count);
    m_visibleQueueIndexes = std::move(visibleIndexes);
    m_queueIndexes        = buildQueueIndexLookup(m_playerController->playbackQueue(), m_visibleQueueIndexes);
    for(const auto& item : m_trackItems) {
        rootItem()->appendChild(item.get());
    }
    endRemoveRows();
}

void QueueViewerModel::setDisplayScript(const QString& displayScript)
{
    if(std::exchange(m_displayScript, displayScript) == displayScript) {
        return;
    }
    m_scriptSubscription->setScript(m_displayScript);
    regenerateTitles();
}

void QueueViewerModel::setShowCurrent(const bool showCurrent)
{
    if(m_showCurrent == showCurrent) {
        return;
    }

    m_showCurrent = showCurrent;
    updateShowCurrent();
}

void QueueViewerModel::setShowUpcomingTracks(const bool showUpcomingTracks)
{
    m_showUpcomingTracks = showUpcomingTracks;
}

void QueueViewerModel::setCoverSource(std::optional<ArtworkSourcePreference> source)
{
    m_coverProvider.setSourcePreference(source);
}

void QueueViewerModel::setShowIcon(const bool showIcon)
{
    if(m_showIcon == showIcon) {
        return;
    }

    m_showIcon = showIcon;
    invalidateData();
}

void QueueViewerModel::setIconSize(const QSize& iconSize)
{
    const auto thumbnailSize = CoverProvider::findThumbnailSize(iconSize);
    if(m_iconSize == thumbnailSize) {
        return;
    }

    m_iconSize = thumbnailSize;
    invalidateData();
}

std::unique_ptr<QueueViewerItem> QueueViewerModel::makeCurrentTrackItem()
{
    const int queueTotal    = m_playerController->playbackQueue().trackCount();
    const auto currentTrack = m_playerController->currentPlaylistTrack();
    auto context            = m_scriptContext->playbackSnapshot();
    const ScriptEvaluationOptions options{.escapeRichText = true, .ratingSymbols = Gui::ratingStarSymbols(*m_settings)};
    setQueueScriptData(context.data, currentTrack, queueIndexesFor(m_queueIndexes, currentTrack), queueTotal,
                       ScriptQueueItemState::Current);

    auto currentTrackItem = std::make_unique<QueueViewerItem>(currentTrack);
    currentTrackItem->generateTitle(&m_scriptParser, &m_scriptFormatter, m_displayScript, context.context(), options);
    return currentTrackItem;
}

bool QueueViewerModel::shouldShowCurrentRow() const
{
    return m_showCurrent && m_playerController->playState() != Player::PlayState::Stopped
        && m_playerController->currentIsQueueTrack()
        && m_playerController->playbackQueueMode() == PlaybackQueueMode::PlaylistWithOverrides;
}

int QueueViewerModel::insertionQueueIndex(int row) const
{
    const auto& queue = m_playerController->playbackQueue();
    if(row < 0) {
        return queue.trackCount();
    }
    if(m_currentTrackItem) {
        --row;
    }

    const int firstInsertionIndex = showsUpcomingTracks() ? std::max(0, queue.currentIndex() + 1) : 0;
    if(row < 0) {
        return firstInsertionIndex;
    }
    if(std::cmp_greater_equal(row, m_visibleQueueIndexes.size())) {
        return queue.trackCount();
    }
    return std::max(firstInsertionIndex, m_visibleQueueIndexes[row]);
}

bool QueueViewerModel::isExcluded(const PlaybackQueueItem& item) const
{
    const auto mode      = m_playerController->playMode();
    const bool shuffling = mode & (Playlist::ShuffleTracks | Playlist::ShuffleAlbums | Playlist::Random);
    return item.origin == PlaybackQueueItemOrigin::PlaylistGenerated
        && TrackPlayback::isExcluded(item.track.track, shuffling);
}

std::vector<int> QueueViewerModel::visibleQueueIndexes(const PlaybackQueue& queue) const
{
    int firstIndex{0};
    if(showsUpcomingTracks() && queue.currentIndex() >= 0) {
        firstIndex = queue.currentIndex() + (queue.currentItem() ? 0 : 1);
        firstIndex = std::min(firstIndex, queue.trackCount());
    }

    std::vector<int> indexes;
    indexes.reserve(queue.trackCount() - firstIndex);
    for(int index{firstIndex}; index < queue.trackCount(); ++index) {
        const auto& item = queue.items()[index];
        if(!showsUpcomingTracks() || item.id == queue.currentItemId() || !isExcluded(item)) {
            indexes.push_back(index);
        }
    }
    return indexes;
}

bool QueueViewerModel::showsUpcomingTracks() const
{
    return m_showUpcomingTracks && m_playerController->playbackQueueMode() == PlaybackQueueMode::QueueAsPlaybackSource;
}

void QueueViewerModel::updateShowCurrent()
{
    const bool canInsertCurrentRow  = shouldShowCurrentRow();
    const bool mustRemoveCurrentRow = m_currentTrackItem && !canInsertCurrentRow;

    if(canInsertCurrentRow && !m_currentTrackItem) {
        m_currentTrackItem = makeCurrentTrackItem();

        beginInsertRows({}, 0, 0);
        rootItem()->insertChild(0, m_currentTrackItem.get());
        rootItem()->resetChildren();
        endInsertRows();
    }
    else if(mustRemoveCurrentRow && m_currentTrackItem) {
        beginRemoveRows({}, 0, 0);
        rootItem()->removeChild(0);
        m_currentTrackItem.reset();
        rootItem()->resetChildren();
        endRemoveRows();
    }
}
} // namespace Fooyin
