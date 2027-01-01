/*
 * Fooyin
 * Copyright © 2022, Luke Taylor <luket@pm.me>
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

#include "playlistmodel.h"

#include "internalguisettings.h"
#include "playlistitem.h"
#include "playlistpopulator.h"
#include "playlistpreset.h"
#include "scripting/inlinetrackeditors.h"
#include <core/constants.h>
#include <core/coresettings.h>
#include <core/engine/audioloader.h>
#include <core/engine/input/ratingtagpolicy.h>
#include <core/metadataoverrides.h>
#include <core/player/playercontroller.h>
#include <core/playlist/playlist.h>
#include <core/playlist/playlisthandler.h>
#include <core/scripting/scriptparser.h>
#include <core/scripting/scripttrackwriter.h>
#include <core/track.h>
#include <gui/coverprovider.h>
#include <gui/guiconstants.h>
#include <gui/guisettings.h>
#include <gui/guistyleprovider.h>
#include <gui/guiutils.h>
#include <gui/iconloader.h>
#include <gui/playlist/playlistinteractor.h>
#include <gui/trackmimedata.h>
#include <gui/widgets/autoheaderview.h>
#include <utils/datastream.h>
#include <utils/heartdelegate.h>
#include <utils/modelutils.h>
#include <utils/settings/settingsmanager.h>
#include <utils/starrating.h>
#include <utils/stringutils.h>
#include <utils/utils.h>

#include <QApplication>
#include <QIODevice>
#include <QLoggingCategory>
#include <QMimeData>

#include <algorithm>
#include <cmath>
#include <optional>
#include <queue>
#include <ranges>
#include <span>
#include <stack>
#include <utility>

using namespace Qt::StringLiterals;

Q_LOGGING_CATEGORY(PLAYLIST_MODEL_TRACE, "fy.trace.playlist.model", QtInfoMsg)

constexpr auto MimeModelId               = "application/x-playlistmodel-id";
constexpr auto MaxPlaylistTracks         = 250;
constexpr int UniformHeightValueMask     = 0xFFFF;
constexpr auto LoadingTextTrackThreshold = 10000;

namespace Fooyin {
namespace {
bool isListIndexColumn(const PlaylistColumn& column)
{
    return column.field.compare("%list_index%"_L1, Qt::CaseInsensitive) == 0;
}

int loadingTextClearTrackCount(const SettingsManager& settings, qsizetype trackCount)
{
    if(trackCount <= LoadingTextTrackThreshold) {
        return 0;
    }

    const int preloadCount = settings.value<Settings::Gui::Internal::PlaylistTrackPreloadCount>();
    if(preloadCount > 0 && preloadCount < LoadingTextTrackThreshold) {
        return 0;
    }

    return LoadingTextTrackThreshold;
}

int uniformHeightKey(int type, int height, bool usesStyleBase = false)
{
    return (type << 17) | (usesStyleBase ? (1 << 16) : 0) | std::min(height, UniformHeightValueMask);
}

QString normaliseWriteField(QString field)
{
    field = field.trimmed();

    if(field.size() >= 2 && field.startsWith('%'_L1) && field.endsWith('%'_L1)) {
        field = field.sliced(1, field.size() - 2).trimmed();
    }

    return field;
}

bool isLoveWriteField(const QString& field)
{
    return field.compare(QLatin1StringView{Constants::MetaData::Loved}, Qt::CaseInsensitive) == 0
        || field.compare(QLatin1StringView{Constants::MetaData::LoveEditor}, Qt::CaseInsensitive) == 0;
}

bool isRatingWriteField(const QString& field)
{
    if(isTextRatingField(field)) {
        return false;
    }
    return field.compare(QLatin1StringView{Constants::MetaData::RatingEditor}, Qt::CaseInsensitive) == 0
        || field.compare(QLatin1StringView{Constants::MetaData::Rating}, Qt::CaseInsensitive) == 0
        || field.compare(QLatin1StringView{Constants::MetaData::Stars}, Qt::CaseInsensitive) == 0;
}

QList<int> playlistTrackChangedRoles()
{
    return {
        PlaylistItem::Role::Column, PlaylistItem::Role::Left, PlaylistItem::Role::Right, Qt::DisplayRole, Qt::EditRole,
        Qt::DecorationRole,         Qt::BackgroundRole,       Qt::SizeHintRole};
}

Data mergeUpdatedItemData(const Data& currentData, const Data& updatedData, const std::set<int>& columnsUpdated)
{
    const auto* currentTrack = std::get_if<PlaylistTrackItem>(&currentData);
    const auto* updatedTrack = std::get_if<PlaylistTrackItem>(&updatedData);
    if(!currentTrack || !updatedTrack) {
        return updatedData;
    }

    PlaylistTrackItem mergedTrack{*currentTrack};
    mergedTrack.setTrack(updatedTrack->track());
    mergedTrack.setPlayingIcon(updatedTrack->playingIcon());
    // A queued refresh may predate an insertion or removal
    mergedTrack.setIndex(currentTrack->index());
    mergedTrack.setRowHeight(updatedTrack->rowHeight());
    mergedTrack.setDepth(updatedTrack->depth());

    if(!columnsUpdated.empty() && !currentTrack->columns().empty() && !updatedTrack->columns().empty()) {
        auto mergedColumns = currentTrack->columns();
        for(const int column : columnsUpdated) {
            if(column >= 0 && std::cmp_less(column, mergedColumns.size())
               && std::cmp_less(column, updatedTrack->columns().size())) {
                mergedColumns[static_cast<size_t>(column)] = updatedTrack->column(column);
            }
        }
        mergedTrack.setColumns(mergedColumns);
    }
    else {
        mergedTrack.setColumns(updatedTrack->columns());
        mergedTrack.setLeftRight(updatedTrack->left(), updatedTrack->right());
    }

    return mergedTrack;
}

bool sameItemData(const Data& currentData, const Data& updatedData)
{
    if(const auto* currentTrack = std::get_if<PlaylistTrackItem>(&currentData)) {
        const auto* updatedTrack = std::get_if<PlaylistTrackItem>(&updatedData);
        return updatedTrack && currentTrack->sameDataAs(*updatedTrack);
    }

    const auto* currentHeader = std::get_if<PlaylistContainerItem>(&currentData);
    const auto* updatedHeader = std::get_if<PlaylistContainerItem>(&updatedData);
    return currentHeader && updatedHeader && currentHeader->sameDataAs(*updatedHeader);
}

bool isEditablePlaylistColumn(const PlaylistColumn& column)
{
    const QString writeField = normaliseWriteField(column.writeField);
    return !writeField.isEmpty() && !column.isPixmap && column.field != QString::fromLatin1(Constants::PlayingIcon);
}

QString editStringForTrack(const Track& track, const QString& writeField)
{
    QString value = track.metaValue(writeField);
    value.replace(QLatin1String{Constants::UnitSeparator}, u"; "_s);
    return value;
}

ScriptFieldValue trackValueForEdit(const QString& writeField, const QVariant& value)
{
    const QString normalisedField = normaliseWriteField(writeField);

    if(isLoveWriteField(normalisedField)) {
        return value.canConvert<HeartValue>() ? QString::number(value.value<HeartValue>().loved()) : value.toString();
    }
    if(isRatingWriteField(normalisedField)) {
        if(value.canConvert<StarRating>()) {
            const float rating = value.value<StarRating>().rating();
            return normalisedField.compare(QLatin1String{Constants::MetaData::RatingEditor}, Qt::CaseInsensitive) == 0
                     ? rating
                     : rating * 5.0F;
        }

        bool ok{false};
        const float rating = value.toFloat(&ok);
        return ok ? rating : -1.0F;
    }

    if(Track::isMultiValueTag(normalisedField)) {
        QStringList listValue = value.toString().split(u';', Qt::SkipEmptyParts);
        std::ranges::transform(listValue, listValue.begin(), [](const QString& val) { return val.trimmed(); });
        return listValue;
    }

    return value.toString();
}

float normalisedRatingForEdit(const QString& writeField, const QVariant& value)
{
    if(value.canConvert<StarRating>()) {
        return value.value<StarRating>().rating();
    }

    bool ok{false};
    const float rating = value.toFloat(&ok);
    if(!ok) {
        return -1.0F;
    }

    const QString normalisedField = normaliseWriteField(writeField);
    return normalisedField.compare(QLatin1StringView{Constants::MetaData::RatingEditor}, Qt::CaseInsensitive) == 0
             ? rating
             : rating / 5.0F;
}

bool cmpItemsPlaylistItems(PlaylistItem* pItem1, PlaylistItem* pItem2, bool reverse = false)
{
    const PlaylistItem* item1{pItem1};
    const PlaylistItem* item2{pItem2};

    while(item1->parent() && item2->parent() && item1->parent() != item2->parent()) {
        if(item1->parent() == item2) {
            return true;
        }
        if(item2->parent() == item1) {
            return false;
        }
        if(item1->parent()->type() != PlaylistItem::Root) {
            item1 = item1->parent();
        }
        if(item2->parent()->type() != PlaylistItem::Root) {
            item2 = item2->parent();
        }
    }

    return reverse ? item1->row() > item2->row() : item1->row() < item2->row();
};

struct cmpItems
{
    bool operator()(PlaylistItem* pItem1, PlaylistItem* pItem2) const
    {
        return cmpItemsPlaylistItems(pItem1, pItem2);
    }
};

struct cmpItemsReverse
{
    bool operator()(PlaylistItem* pItem1, PlaylistItem* pItem2) const
    {
        return cmpItemsPlaylistItems(pItem1, pItem2, true);
    }
};

using ItemPtrSet = std::set<PlaylistItem*, cmpItemsReverse>;

int determineDropIndex(const QAbstractItemModel* model, const QModelIndex& parent, int row)
{
    if(!parent.isValid() && row >= model->rowCount(parent)) {
        return -1;
    }

    const auto getPlaylistIndex = [](const QModelIndex& index) {
        return index.data(PlaylistItem::Index).toInt();
    };

    if(parent.isValid() && model->hasIndex(row, 0, parent)) {
        return getPlaylistIndex(model->index(row, 0, parent));
    }

    if(row == model->rowCount(parent)) {
        const QModelIndex prevIndex = model->index(row - 1, 0, parent);
        return getPlaylistIndex(prevIndex) + 1;
    }

    QModelIndex current = model->index(row, 0, parent);
    while(model->hasChildren(current)) {
        current = model->index(0, 0, current);
    }

    return getPlaylistIndex(current);
}

PlaylistItem* cloneParent(ItemKeyMap& nodes, PlaylistItem* parent)
{
    const auto parentKey{UId::create()};
    auto* newParent = &nodes.emplace(parentKey, *parent).first->second;
    newParent->setKey(parentKey);
    newParent->resetRow();
    newParent->clearChildren();

    return newParent;
}

QModelIndexList optimiseSelection(QAbstractItemModel* model, const QModelIndexList& selection)
{
    std::queue<QModelIndex> stack;

    for(const QModelIndex index : selection) {
        stack.push(index);
    }

    QModelIndexList optimisedSelection;
    QModelIndexList selectedParents;

    while(!stack.empty()) {
        const QModelIndex current = stack.front();
        stack.pop();
        const QModelIndex parent = current.parent();

        if(selection.contains(parent) || selectedParents.contains(parent)) {
            continue;
        }

        bool allChildrenSelected{true};

        if(parent.isValid()) {
            const int rowCount = model->rowCount(parent);
            for(int row{0}; row < rowCount; ++row) {
                const QModelIndex child = model->index(row, 0, parent);
                if(!selection.contains(child) && !selectedParents.contains(child)) {
                    allChildrenSelected = false;
                    break;
                }
            }
        }

        if(!allChildrenSelected || !parent.isValid()) {
            optimisedSelection.append(current);
        }
        else if(!optimisedSelection.contains(parent)) {
            selectedParents.append(parent);
            stack.push(parent);
        }
    }

    return optimisedSelection;
}

ItemPtrSet optimiseSelection(const ItemPtrSet& selection)
{
    std::queue<PlaylistItem*> stack;

    for(PlaylistItem* index : selection) {
        stack.push(index);
    }

    ItemPtrSet optimisedSelection;
    ItemPtrSet selectedParents;

    while(!stack.empty()) {
        PlaylistItem* current = stack.front();
        stack.pop();
        PlaylistItem* parent    = current->parent();
        const bool parentIsRoot = parent->type() == PlaylistItem::Root;

        if(selection.contains(parent) || selectedParents.contains(parent)) {
            continue;
        }

        bool allChildrenSelected{true};

        if(!parentIsRoot) {
            const int rowCount = parent->childCount();
            for(int row{0}; row < rowCount; ++row) {
                PlaylistItem* child = parent->child(row);
                if(!selection.contains(child) && !selectedParents.contains(child)) {
                    allChildrenSelected = false;
                    break;
                }
            }
        }

        if(!allChildrenSelected || parentIsRoot) {
            optimisedSelection.emplace(current);
        }
        else if(!optimisedSelection.contains(parent)) {
            selectedParents.emplace(parent);
            stack.push(parent);
        }
    }

    return optimisedSelection;
}

TrackIndexRangeList determineTrackIndexGroups(const QModelIndexList& indexes, const QModelIndex& target = {},
                                              int row = -1)
{
    TrackIndexRangeList indexGroups;

    QModelIndexList sortedIndexes{indexes};
    std::ranges::sort(sortedIndexes, Utils::sortModelIndexes);

    const auto getIndex = [](const QModelIndex& index) {
        return index.data(PlaylistItem::Index).toInt();
    };

    bool previousSplit{false};

    auto startOfSequence = sortedIndexes.cbegin();
    while(startOfSequence != sortedIndexes.cend()) {
        auto endOfSequence
            = std::adjacent_find(startOfSequence, sortedIndexes.cend(), [](const auto& lhs, const auto& rhs) {
                  return lhs.parent() != rhs.parent() || rhs.row() != lhs.row() + 1;
              });
        if(endOfSequence != sortedIndexes.cend()) {
            std::advance(endOfSequence, 1);
        }

        const bool shouldSplit = row >= 0 && previousSplit && startOfSequence->parent() == target
                              && row >= startOfSequence->row() && row <= std::prev(endOfSequence)->row();
        if(shouldSplit) {
            const auto range   = std::span{startOfSequence, endOfSequence};
            const auto splitIt = std::ranges::find_if(range, [row](const auto& index) { return index.row() >= row; });

            auto beforeRow = std::ranges::subrange(range.begin(), splitIt);
            auto afterRow  = std::ranges::subrange(splitIt, range.end());

            if(!beforeRow.empty()) {
                indexGroups.emplace_back(getIndex(*beforeRow.begin()), getIndex(*std::prev(beforeRow.end())));
            }
            if(!afterRow.empty()) {
                indexGroups.emplace_back(getIndex(*afterRow.begin()), getIndex(*std::prev(afterRow.end())));
            }
        }
        else {
            indexGroups.emplace_back(getIndex(*startOfSequence), getIndex(*std::prev(endOfSequence)));
        }

        if(!previousSplit) {
            previousSplit = startOfSequence->parent() != target;
        }
        startOfSequence = endOfSequence;
    }

    return indexGroups;
}

using IndexGroupsList = std::vector<QModelIndexList>;

IndexGroupsList determineIndexGroups(const QModelIndexList& indexes)
{
    IndexGroupsList indexGroups;

    QModelIndexList sortedIndexes{indexes};
    std::ranges::sort(sortedIndexes, Utils::sortModelIndexes);

    QModelIndexList group;

    auto startOfSequence = sortedIndexes.cbegin();
    while(startOfSequence != sortedIndexes.cend()) {
        auto endOfSequence
            = std::adjacent_find(startOfSequence, sortedIndexes.cend(), [](const auto& lhs, const auto& rhs) {
                  return lhs.parent() != rhs.parent() || rhs.row() != lhs.row() + 1;
              });
        if(endOfSequence != sortedIndexes.cend()) {
            std::advance(endOfSequence, 1);
        }

        group.resize(0);
        for(auto it = startOfSequence; it != endOfSequence; ++it) {
            group.push_back(*it);
        }

        indexGroups.push_back(group);

        startOfSequence = endOfSequence;
    }

    return indexGroups;
}

struct SplitParent
{
    PlaylistItem* source;
    PlaylistItem* target;
    int firstRow{0};
    int finalRow{0};
    std::vector<PlaylistItem*> children;
};

QByteArray saveTracks(const QModelIndexList& indexes)
{
    QByteArray result;
    QDataStream stream(&result, QIODevice::WriteOnly);

    TrackIds trackIds;
    trackIds.reserve(indexes.size());

    std::ranges::transform(indexes, std::back_inserter(trackIds), [](const QModelIndex& index) {
        return index.data(PlaylistItem::Role::PersistentItemData).value<PlaylistTrack>().track.id();
    });

    stream << trackIds;

    return result;
}

QueueTracks savePlaylistTracks(const UId& playlistId, const QModelIndexList& indexes)
{
    QueueTracks tracks;

    for(const QModelIndex& index : indexes) {
        auto track            = index.data(PlaylistItem::Role::PersistentItemData).value<PlaylistTrack>();
        track.playlistId      = playlistId;
        track.indexInPlaylist = index.data(PlaylistItem::Role::Index).toInt();
        tracks.emplace_back(track);

        if(std::cmp_greater_equal(tracks.size(), MaxPlaylistTracks)) {
            break;
        }
    }

    return tracks;
}

QByteArray saveIndexes(const QModelIndexList& indexes, Playlist* playlist)
{
    if(!playlist) {
        return {};
    }

    QByteArray result;
    QDataStream stream(&result, QIODevice::WriteOnly);

    stream << playlist->id();

    for(const QModelIndex& index : indexes) {
        QModelIndex localIndex = index;
        std::stack<int> indexParentStack;

        while(localIndex.isValid()) {
            indexParentStack.push(localIndex.row());
            localIndex = localIndex.parent();
        }

        stream << static_cast<qint32>(indexParentStack.size());

        while(!indexParentStack.empty()) {
            stream << indexParentStack.top();
            indexParentStack.pop();
        }
    }
    return result;
}

std::optional<QModelIndexList> restoreIndexes(QAbstractItemModel* model, QByteArray data, Playlist* playlist)
{
    if(!playlist) {
        return {};
    }

    QModelIndexList result;
    QDataStream stream(&data, QIODevice::ReadOnly);

    UId playlistId;
    stream >> playlistId;

    if(playlistId != playlist->id()) {
        return {};
    }

    while(!stream.atEnd()) {
        qint32 childDepth{0};
        stream >> childDepth;

        QModelIndex currentIndex;
        for(int i{0}; i < childDepth; ++i) {
            int row{0};
            stream >> row;
            currentIndex = model->index(row, 0, currentIndex);
        }
        if(currentIndex.isValid()) {
            result << currentIndex;
        }
    }
    return result;
}

BrushSource playingRowBrush(const SettingsManager& settings)
{
    const QVariant configured = settings.value<Settings::Gui::Internal::PlaylistPlayingRowColour>();
    const auto brush          = readOptionalBrushSource(QJsonValue::fromVariant(configured));
    return brush ? *brush : BrushSource{Gui::defaultPlayingRowColour()};
}

QColor disabledRowColor()
{
    QColor c{Qt::red};
    c.setAlpha(50);

    return c;
}
} // namespace

PlaylistModel::PlaylistModel(PlaylistInteractor* playlistInteractor, AudioLoader* audioLoader,
                             CoverProvider* coverProvider, SettingsManager* settings, GuiStyleProvider* styleProvider,
                             ScriptContextService* scriptContext, QObject* parent)
    : TreeModel{parent}
    , m_audioLoader{audioLoader}
    , m_library{playlistInteractor->library()}
    , m_playerController{playlistInteractor->playerController()}
    , m_scriptContext{scriptContext}
    , m_settings{settings}
    , m_styleProvider{styleProvider}
    , m_columnCoverProvider{new CoverProvider(coverProvider->repository(), this)}
    , m_headerCoverProvider{new CoverProvider(coverProvider->repository(), this)}
    , m_id{UId::create()}
    , m_resetting{false}
    , m_playingBrush{playingRowBrush(*settings)}
    , m_playingFont{settings->value<Settings::Gui::Internal::PlaylistPlayingRowFont>()}
    , m_disabledColour{disabledRowColor()}
    , m_populationGeneration{0}
    , m_pendingTrackGroups{0}
    , m_playlistLoaded{false}
    , m_loadingTextPending{false}
    , m_pixmapPadding{0}
    , m_pixmapPaddingTop{0}
    , m_editorAppearance{settings->value<Settings::Gui::TrackEditorAppearance>().value<TrackEditorAppearance>()}
    , m_scriptSubscription{m_scriptContext->subscribe(this)}
    , m_currentPlaylist{nullptr}
    , m_matchPlayingTrackByIdentity{false}
    , m_currentPlayState{Player::PlayState::Stopped}
{
    m_populator.moveToThread(&m_populatorThread);
    m_populatorThread.start();

    m_settings->subscribe(MetadataOverrides::DatabaseOnlyKey, this, [this] { m_metadataEditable.clear(); });
    m_settings->subscribe<Settings::Gui::TrackEditorAppearance>(this, [this](const QVariant& value) {
        m_editorAppearance = value.value<TrackEditorAppearance>();
        invalidateData();
    });
    auto refreshRatingStars = [this] {
        if(m_currentPlaylist) {
            reset(m_currentPlaylist->playlistTracks());
        }
    };
    m_settings->subscribe<Settings::Gui::RatingFullStarSymbol>(this, refreshRatingStars);
    m_settings->subscribe<Settings::Gui::RatingHalfStarSymbol>(this, refreshRatingStars);
    m_settings->subscribe<Settings::Gui::RatingEmptyStarSymbol>(this, refreshRatingStars);

    m_settings->subscribe<Settings::Gui::ResolvedAppStyle>(this, &PlaylistModel::updateColours);
    m_settings->subscribe<Settings::Gui::Internal::PlaylistPlayingRowColour>(this, &PlaylistModel::updateColours);
    m_settings->subscribe<Settings::Gui::Internal::PlaylistPlayingRowFont>(this, [this](const QVariant& font) {
        m_playingFont = font;
        notifyDataChangedForSubtree({}, {Qt::FontRole});
    });
    m_settings->subscribe<Settings::Gui::IconTheme>(
        this, [this] { notifyDataChangedForSubtree({}, {Qt::DecorationRole, Qt::SizeHintRole}); });

    QObject::connect(this, &PlaylistModel::playlistLoaded, this, [this] {
        if(m_currentPlaylist) {
            qCDebug(PLAYLIST_MODEL_TRACE)
                << "Playlist loaded:" << "playlist=" << m_currentPlaylist->name() << "tracks=" << m_trackIndexes.size()
                << "elapsedMs=" << m_loadTimer.elapsed().count();
        }
    });

    QObject::connect(&m_populator, &PlaylistPopulator::populationFinished, this, [this](uint64_t generation) {
        if(generation != m_populationGeneration) {
            return;
        }
        const bool loadingTextVisible = shouldShowLoadingText();
        m_playlistLoaded              = true;
        m_loadingTextPending          = false;
        syncPlayingTrackIndex();
        syncStopAtTrackIndex();

        if(m_currentPlaylist && m_playingTrack.playlistId == m_currentPlaylist->id()
           && m_playingTrack.indexInPlaylist >= 0) {
            refreshPlaybackRows({m_playingTrack.indexInPlaylist});
        }

        if(loadingTextVisible) {
            Q_EMIT loadingStateChanged();
        }
        Q_EMIT playlistLoaded();

        flushPendingScriptChanges();
    });

    QObject::connect(m_scriptSubscription, &ScriptSubscription::changed, this, &PlaylistModel::refreshScriptData);

    QObject::connect(&m_populator, &PlaylistPopulator::populated, this,
                     [this](PendingDataPtr data) { populateModel(std::move(*data)); });
    QObject::connect(&m_populator, &PlaylistPopulator::populatedTrackGroup, this, [this](PendingDataPtr data) {
        const auto generation = data->generation;
        populateTrackGroup(std::move(*data));
        if(generation == m_populationGeneration) {
            --m_pendingTrackGroups;
            flushPendingScriptChanges();
        }
    });
    QObject::connect(
        &m_populator, &PlaylistPopulator::headersUpdated, this,
        [this](uint64_t generation, const ScriptContextData& context, const ItemKeyMap& data) {
            if(generation != m_populationGeneration) {
                return;
            }

            ItemKeyMap current;
            HeaderUpdateList stale;
            for(const auto& [key, item] : data) {
                if(!m_nodes.contains(key)) {
                    continue;
                }

                const auto& header     = std::get<PlaylistContainerItem>(item.data());
                const auto scriptIndex = item.type() == PlaylistItem::Header ? 0 : header.scriptIndex() + 1;
                if(scriptIndex < 0 || std::cmp_greater_equal(scriptIndex, m_headerDependencies.size())) {
                    continue;
                }

                if(m_scriptContext->isCurrent(context, m_headerDependencies[scriptIndex],
                                              collectHeaderTracks(&m_nodes.at(key)))) {
                    current.emplace(key, item);
                }
                else {
                    auto& node = m_nodes.at(key);
                    stale.push_back({node, collectHeaderTracks(&node)});
                }
            }

            updateModel(current);
            if(!stale.empty()) {
                QMetaObject::invokeMethod(&m_populator, [populator = &m_populator, request = populationRequest(),
                                                         stale] { populator->updateHeaders(request, stale); });
            }
        });

    QObject::connect(
        &m_populator, &PlaylistPopulator::tracksUpdated, this,
        [this](uint64_t generation, const ScriptContextData& context, const ItemList& data,
               const std::set<int>& columnsUpdated) {
            if(generation != m_populationGeneration) {
                return;
            }

            const auto columns = columnsUpdated.empty() ? std::set<int>{0} : columnsUpdated;
            std::map<std::set<int>, ItemList> updates;
            std::map<std::set<int>, std::vector<int>> retries;
            for(const auto& item : data) {
                const auto& track = std::get<PlaylistTrackItem>(item.data()).track();
                std::set<int> current;
                std::set<int> stale;
                for(const int column : columns) {
                    if(column < 0 || std::cmp_greater_equal(column, m_columnDependencies.size())) {
                        continue;
                    }

                    if(m_scriptContext->isCurrent(context, m_columnDependencies[column], std::span{&track.track, 1})) {
                        current.insert(column);
                    }
                    else {
                        stale.insert(column);
                    }
                }

                if(!current.empty()) {
                    updates[current].push_back(item);
                }
                if(!stale.empty()) {
                    retries[stale].push_back(track.indexInPlaylist);
                }
            }

            for(const auto& [fields, items] : updates) {
                updateTracks(items, m_columns.empty() ? std::set<int>{} : fields);
            }
            for(const auto& [fields, rows] : retries) {
                refreshTracks(rows, m_columns.empty() ? std::set<int>{} : fields);
            }
        });

    QObject::connect(playlistInteractor->handler(), &PlaylistHandler::playlistRenamed, this,
                     [this](Playlist* playlist) {
                         if(playlist == m_currentPlaylist) {
                             updateHeader(playlist);
                         }
                     });

    QObject::connect(playlistInteractor, &PlaylistInteractor::playlistRefreshRequested, this,
                     &PlaylistModel::refreshPlaylistRows);

    QObject::connect(m_columnCoverProvider, &CoverProvider::coverAdded, this, &PlaylistModel::coverUpdated);
}

PlaylistModel::~PlaylistModel()
{
    m_populator.closeThread();
    m_populatorThread.quit();
    m_populatorThread.wait();
}

Qt::ItemFlags PlaylistModel::flags(const QModelIndex& index) const
{
    Qt::ItemFlags defaultFlags = QAbstractItemModel::flags(index);
    const auto type            = index.data(PlaylistItem::Type).toInt();

    if(type == PlaylistItem::Track) {
        defaultFlags |= Qt::ItemIsDragEnabled;
        defaultFlags |= Qt::ItemNeverHasChildren;

        if(const auto context = editableTrackContextForColumn(index.column()); context.has_value()) {
            const bool editable = context->ratingField || context->loveField
                                    ? canEditTrack(persistentTrackForIndex(index).track, *context)
                                    : metadataEditable(index);
            if(editable) {
                defaultFlags |= Qt::ItemIsEditable;
            }
        }
    }
    else {
        defaultFlags &= ~Qt::ItemIsSelectable;
    }
    defaultFlags |= Qt::ItemIsDropEnabled;

    return defaultFlags;
}

QVariant PlaylistModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if(role == Qt::TextAlignmentRole) {
        return Qt::AlignCenter;
    }

    if(orientation == Qt::Orientation::Vertical) {
        return {};
    }

    if(role == AutoHeaderView::SectionAlignment) {
        return columnAlignment(section).toInt();
    }

    if(role == Qt::DisplayRole) {
        if(!m_columns.empty()) {
            if(section >= 0 && std::cmp_less(section, m_columns.size())) {
                return m_columns.at(section).name;
            }
        }

        return m_headerText;
    }

    return {};
}

bool PlaylistModel::setHeaderData(int section, Qt::Orientation /*orientation*/, const QVariant& value, int role)
{
    if(role != AutoHeaderView::SectionAlignment) {
        return false;
    }

    if(section < 0 || section >= columnCount({})) {
        return {};
    }

    changeColumnAlignment(section, value.value<Qt::Alignment>());

    invalidateData();

    return true;
}

QVariant PlaylistModel::data(const QModelIndex& index, int role) const
{
    if(!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return {};
    }

    auto* item = itemForIndex(index);

    const PlaylistItem::ItemType type = item->type();

    if(role == Qt::TextAlignmentRole) {
        return QVariant{Qt::AlignVCenter | columnAlignment(index.column())};
    }

    if(role == PlaylistItem::Type) {
        return type;
    }

    if(role == PlaylistItem::BaseKey) {
        return item->baseKey();
    }

    if(role == PlaylistItem::SingleColumnMode) {
        return m_columns.empty();
    }

    switch(type) {
        case PlaylistItem::Header:
            return headerData(item, index.column(), role);
        case PlaylistItem::Track:
            return trackData(item, index, role);
        case PlaylistItem::Subheader:
            return subheaderData(item, index.column(), role);
        default:
            break;
    }

    return {};
}

bool PlaylistModel::setData(const QModelIndex& index, const QVariant& value, int role)
{
    if((role != Qt::EditRole && role != PlaylistItem::RestoreOriginal)
       || !checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return false;
    }

    const auto context = editableTrackContext(index);
    if(!context.has_value()) {
        return false;
    }

    const auto updatedTrack = prepareEditedTrack(index, *context, value, role == PlaylistItem::RestoreOriginal);
    if(!updatedTrack.has_value()) {
        return false;
    }

    if(context->loveField) {
        Q_EMIT tracksLoved({*updatedTrack});
    }
    else if(context->ratingField) {
        Q_EMIT tracksRated({*updatedTrack});
    }
    else {
        Q_EMIT metadataWriteRequested({*updatedTrack});
    }

    Q_EMIT dataChanged(index, index, {Qt::EditRole});
    return true;
}

bool PlaylistModel::hasChildren(const QModelIndex& parent) const
{
    if(!parent.isValid()) {
        return true;
    }

    if(parent.column() != 0) {
        return false;
    }

    const auto* item = itemForIndex(parent);
    return item && item->type() != PlaylistItem::ItemType::Track;
}

QHash<int, QByteArray> PlaylistModel::roleNames() const
{
    auto roles = QAbstractItemModel::roleNames();

    roles.insert(+PlaylistItem::Role::Id, "ID");
    roles.insert(+PlaylistItem::Role::Subtitle, "Subtitle");
    roles.insert(+PlaylistItem::Role::Path, "Path");
    roles.insert(+PlaylistItem::Role::ItemData, "ItemData");
    roles.insert(+PlaylistItem::Role::PersistentItemData, "PersistentItemData");

    return roles;
}

int PlaylistModel::columnCount(const QModelIndex& /*parent*/) const
{
    if(!m_columns.empty()) {
        return static_cast<int>(m_columns.size());
    }
    return 1;
}

QStringList PlaylistModel::mimeTypes() const
{
    return {QString::fromLatin1(Constants::Mime::PlaylistItems), QString::fromLatin1(Constants::Mime::Tracks),
            QString::fromLatin1(Constants::Mime::TrackIds), QString::fromLatin1(Constants::Mime::QueueTracks)};
}

bool PlaylistModel::canDropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column,
                                    const QModelIndex& parent) const
{
    if((action == Qt::MoveAction || action == Qt::CopyAction)
       && (data->hasUrls() || data->hasFormat(QString::fromLatin1(Constants::Mime::PlaylistItems))
           || data->hasFormat(QString::fromLatin1(Constants::Mime::Tracks))
           || data->hasFormat(QString::fromLatin1(Constants::Mime::TrackIds)))) {
        return true;
    }
    return QAbstractItemModel::canDropMimeData(data, action, row, column, parent);
}

Qt::DropActions PlaylistModel::supportedDragActions() const
{
    return Qt::MoveAction | Qt::CopyAction;
}

Qt::DropActions PlaylistModel::supportedDropActions() const
{
    return Qt::MoveAction | Qt::CopyAction;
}

QMimeData* PlaylistModel::mimeData(const QModelIndexList& indexes) const
{
    QModelIndexList sortedIndexes{indexes};
    std::ranges::sort(sortedIndexes, Utils::sortModelIndexes);

    TrackList tracks;
    tracks.reserve(sortedIndexes.size());

    for(const QModelIndex& index : std::as_const(sortedIndexes)) {
        tracks.push_back(index.data(PlaylistItem::Role::PersistentItemData).value<PlaylistTrack>().track);
    }

    auto* mimeData = new TrackMimeData{std::move(tracks)};

    QByteArray modelId;
    QDataStream stream{&modelId, QIODevice::WriteOnly};
    stream << m_id;
    mimeData->setData(QString::fromLatin1(MimeModelId), modelId);

    Gui::populateExternalTrackMimeData(mimeData->tracks(), mimeData);
    mimeData->setData(QString::fromLatin1(Constants::Mime::TrackIds), saveTracks(sortedIndexes));
    if(m_currentPlaylist) {
        mimeData->setData(QString::fromLatin1(Constants::Mime::PlaylistItems),
                          saveIndexes(sortedIndexes, m_currentPlaylist));
        mimeData->setData(QString::fromLatin1(Constants::Mime::QueueTracks),
                          Gui::queueTracksToMimeData(savePlaylistTracks(m_currentPlaylist->id(), sortedIndexes)));
    }

    return mimeData;
}

bool PlaylistModel::dropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column,
                                 const QModelIndex& parent)
{
    if(!canDropMimeData(data, action, row, column, parent)) {
        return false;
    }

    const int dropIndex = determineDropIndex(this, parent, row);
    bool sameModel{false};

    if(data->hasFormat(QString::fromLatin1(MimeModelId))) {
        QByteArray modelData = data->data(QString::fromLatin1(MimeModelId));
        QDataStream stream{&modelData, QIODevice::ReadOnly};

        UId modelId;
        stream >> modelId;

        sameModel = modelId == m_id;
    }

    const QByteArray playlistData = data->data(QString::fromLatin1(Constants::Mime::PlaylistItems));
    const auto indexes
        = sameModel && action == Qt::MoveAction ? restoreIndexes(this, playlistData, m_currentPlaylist) : std::nullopt;

    if(indexes) {
        const TrackIndexRangeList indexRanges = determineTrackIndexGroups(*indexes, parent, row);

        const int finalIndex = m_currentPlaylist->trackCount() - 1;
        const bool validMove = !std::ranges::all_of(indexRanges, [dropIndex, finalIndex](const auto& range) {
            return ((dropIndex >= range.first && dropIndex <= range.last + 1)
                    || (dropIndex == -1 && range.last >= finalIndex));
        });

        if(!validMove) {
            return false;
        }

        MoveOperation operation;
        operation.emplace_back(dropIndex, indexRanges);

        Q_EMIT tracksMoved({operation});

        return true;
    }

    if(m_currentPlaylist && (m_currentPlaylist->isAutoPlaylist() || m_currentPlaylist->isLocked())) {
        return false;
    }

    TrackList tracks;

    if(const auto mimeTracks = TrackMimeData::tracksFrom(data)) {
        tracks = *mimeTracks;
    }
    else {
        tracks = Gui::tracksFromMimeData(m_library, data->data(QString::fromLatin1(Constants::Mime::TrackIds)));
    }

    if(!tracks.empty()) {
        PlaylistTrackList playlistTracks;
        playlistTracks.reserve(tracks.size());

        for(const auto& track : tracks) {
            playlistTracks.emplace_back(track, m_currentPlaylist ? m_currentPlaylist->id() : UId{});
        }

        const TrackGroups groups{{dropIndex, playlistTracks}};
        Q_EMIT tracksInserted(groups);

        return true;
    }

    if(data->hasUrls()) {
        Q_EMIT filesDropped(data->urls(), dropIndex);
        return true;
    }

    return false;
}

bool PlaylistModel::playlistIsLoaded() const
{
    return m_playlistLoaded;
}

bool PlaylistModel::haveTracks() const
{
    return (m_currentPlaylist && m_currentPlaylist->trackCount() > 0) || !m_trackParents.empty();
}

bool PlaylistModel::shouldShowLoadingText() const
{
    if(m_playlistLoaded || !m_currentPlaylist || m_currentPlaylist->trackCount() == 0) {
        return false;
    }

    const int clearTrackCount = loadingTextClearTrackCount(*m_settings, m_currentPlaylist->trackCount());
    if(clearTrackCount <= 0) {
        return false;
    }

    return m_loadingTextPending || std::cmp_less(m_trackIndexes.size(), clearTrackCount);
}

std::expected<PlaylistModel::BulkEditResult, PlaylistModel::BulkEditError>
PlaylistModel::setBulkData(const QModelIndexList& indexes, const QVariant& value, bool restore)
{
    if(indexes.empty()) {
        return std::unexpected{BulkEditError::InvalidRequest};
    }

    TrackList tracksToWrite;
    QModelIndexList changedIndexes;
    std::optional<EditableTrackContext> bulkEditContext;

    for(const QModelIndex& index : indexes) {
        if(!checkIndex(index, CheckIndexOption::IndexIsValid)) {
            continue;
        }

        const auto context = editableTrackContext(index);
        if(!context.has_value()) {
            continue;
        }

        if(!bulkEditContext.has_value()) {
            bulkEditContext = *context;
        }
        else if(context->column != bulkEditContext->column) {
            continue;
        }

        const auto updatedTrack = prepareEditedTrack(index, *bulkEditContext, value, restore);
        if(!updatedTrack.has_value()) {
            continue;
        }

        tracksToWrite.push_back(*updatedTrack);
        changedIndexes.push_back(index);
    }

    if(tracksToWrite.empty()) {
        return std::unexpected{BulkEditError::NoChanges};
    }

    for(const QModelIndex& changedIndex : changedIndexes) {
        Q_EMIT dataChanged(changedIndex, changedIndex, {Qt::EditRole});
    }

    return BulkEditResult{.tracks      = std::move(tracksToWrite),
                          .ratingField = bulkEditContext->ratingField,
                          .loveField   = bulkEditContext->loveField};
}

MoveOperation PlaylistModel::moveTracks(const MoveOperation& operation)
{
    MoveOperation reverseOperation;
    MoveOperationMap pendingGroups;

    const MoveOperationMap moveOpGroups = determineMoveOperationGroups(operation);

    tracksAboutToBeChanged();

    for(const auto& [index, moveGroups] : moveOpGroups | std::views::reverse) {
        const auto [targetItem, end] = itemForTrackIndex(index);

        const int targetRow            = end ? rowCount({}) : targetItem->row();
        PlaylistItem* targetParentItem = end ? rootItem() : targetItem->parent();
        QModelIndex targetParent       = indexOfItem(targetParentItem);
        int targetIndex{0};

        if(end) {
            targetIndex = targetItem->index() + 1;
        }
        else if(targetRow >= targetParentItem->childCount()) {
            targetIndex = targetParentItem->childCount();
        }
        else {
            targetIndex = targetParentItem->child(targetRow)->index();
        }

        int row = targetRow;

        for(const auto& children : moveGroups) {
            if(children.empty()) {
                continue;
            }

            PlaylistItem* sourceParentItem = children.front()->parent();
            if(!sourceParentItem) {
                continue;
            }

            targetParent     = findDropTarget(sourceParentItem, targetParentItem, row);
            targetParentItem = itemForIndex(targetParent);

            const int firstRow = children.front()->row();
            const int lastRow  = children.back()->row();

            if(sourceParentItem->key() == targetParentItem->key() && row >= firstRow && row <= lastRow + 1) {
                // Already in the right place
                row = lastRow + 1;
                continue;
            }

            const int childCount   = static_cast<int>(children.size());
            const int sourceIndex  = children.front()->index();
            const int reverseIndex = sourceIndex + (sourceIndex > targetIndex ? childCount : 0);

            const QModelIndex sourceParent = indexOfItem(sourceParentItem);

            if(!beginMoveRows(sourceParent, firstRow, lastRow, targetParent, row)) {
                continue;
            }
            row = dropMoveRows(sourceParent, children, targetParent, row);
            endMoveRows();

            updateTrackIndexes();
            rootItem()->resetChildren();

            pendingGroups.emplace_back(reverseIndex, MoveOperationItemGroups{children});
        }
    }

    for(const auto& [index, groups] : pendingGroups) {
        for(const auto& children : groups) {
            QModelIndexList childIndexes;
            std::ranges::transform(children, std::back_inserter(childIndexes),
                                   [this](const PlaylistItem* child) { return indexOfItem(child); });
            const TrackIndexRangeList indexRanges = determineTrackIndexGroups(childIndexes);

            reverseOperation.emplace_back(index, indexRanges);
        }
    }

    cleanupHeaders();
    updateTrackIndexes();

    tracksChanged();

    return reverseOperation;
}

Qt::Alignment PlaylistModel::columnAlignment(int column) const
{
    if(column < 0 || std::cmp_greater_equal(column, m_columnAlignments.size())) {
        return Qt::AlignLeft;
    }

    return m_columnAlignments.at(column);
}

void PlaylistModel::changeColumnAlignment(int column, Qt::Alignment alignment)
{
    if(std::cmp_greater_equal(column, m_columnAlignments.size())) {
        m_columnAlignments.resize(column + 1, Qt::AlignLeft);
    }

    m_columnAlignments[column] = alignment;
}

void PlaylistModel::setInlineEditorSelection(QItemSelectionModel* selection, const TrackList& tracks)
{
    m_inlineEditorSelection.update(m_library, selection, tracks);
}

void PlaylistModel::resetColumnAlignment(int column)
{
    if(column < 0 || std::cmp_greater_equal(column, m_columnAlignments.size())) {
        return;
    }

    m_columnAlignments.erase(m_columnAlignments.begin() + column);
}

void PlaylistModel::resetColumnAlignments()
{
    m_columnAlignments.clear();
}

void PlaylistModel::setPixmapColumnSize(int column, int size)
{
    if(std::cmp_greater_equal(column, m_columnSizes.size())) {
        m_columnSizes.resize(column + 1);
    }
    m_columnSizes[column] = size;
}

void PlaylistModel::setPixmapColumnSizes(const std::vector<int>& sizes)
{
    m_columnSizes = sizes;
}

void PlaylistModel::setPixmapPadding(int padding, int topPadding)
{
    if(m_pixmapPadding == padding && m_pixmapPaddingTop == topPadding) {
        return;
    }

    m_pixmapPadding    = padding;
    m_pixmapPaddingTop = topPadding;
    invalidateData();
}

void PlaylistModel::updateColours()
{
    m_playingBrush = playingRowBrush(*m_settings);
    notifyDataChangedForSubtree({}, {Qt::BackgroundRole});
}

void PlaylistModel::setMatchPlayingTrackByIdentity(bool enabled)
{
    if(std::exchange(m_matchPlayingTrackByIdentity, enabled) != enabled) {
        playingTrackChanged(m_playingTrack);
    }
}

QModelIndex PlaylistModel::imageColumnGroupIndex(const QModelIndex& index) const
{
    return m_currentPreset.showCoverBelowEverySubheader ? index.parent() : topLevelContainerIndex(index);
}

QModelIndex PlaylistModel::firstImageColumnTrackIndex(const QModelIndex& index) const
{
    if(!index.isValid()) {
        return {};
    }

    if(m_currentPreset.showCoverBelowEverySubheader) {
        return index.siblingAtRow(0);
    }

    const QModelIndex topLevelContainer = topLevelContainerIndex(index);
    if(!topLevelContainer.isValid()) {
        return firstLeafIndex(index.siblingAtRow(0));
    }

    return firstLeafIndex(this->index(0, 0, topLevelContainer));
}

void PlaylistModel::reset(const PlaylistTrackList& tracks)
{
    m_loadTimer.reset();
    m_populator.stopThread();
    ++m_populationGeneration;
    m_pendingTrackGroups = 0;
    m_pendingScriptChanges.clear();
    m_metadataEditable.clear();
    m_indexesPendingRemoval.clear();

    const bool loadingTextVisible = shouldShowLoadingText();
    m_playlistLoaded              = false;
    m_loadingTextPending          = loadingTextClearTrackCount(*m_settings, tracks.size()) > 0;
    m_resetting                   = true;
    if(loadingTextVisible != shouldShowLoadingText()) {
        Q_EMIT loadingStateChanged();
    }

    if(tracks.empty()) {
        beginResetModel();
        resetRoot();
        m_nodes.clear();
        m_trackParents.clear();
        updateTrackIndexes(false);
        endResetModel();

        m_resetting          = false;
        m_playlistLoaded     = true;
        m_loadingTextPending = false;
        syncPlayingTrackIndex();
        syncStopAtTrackIndex();
        Q_EMIT playlistLoaded();
        return;
    }

    const PlaylistTrackList displayTracks = tracksWithPlayingTrackOverlay(tracks);
    QMetaObject::invokeMethod(&m_populator, [populator = &m_populator, request = populationRequest(), displayTracks] {
        populator->run(request, displayTracks);
    });
}

void PlaylistModel::reset(const PlaylistPreset& preset, const PlaylistColumnList& columns, Playlist* playlist,
                          const PlaylistTrackList& tracks)
{
    if(preset.isValid()) {
        m_currentPreset = preset;
        m_headerCoverProvider->setSourcePreference(preset.header.coverSource);
        m_columnCoverProvider->setSourcePreference(preset.columnCoverSource);
    }

    m_columns         = columns;
    m_pixmapColumns   = pixmapColumns();
    m_currentPlaylist = playlist;
    updateScriptDependencies();
    updateHeader(playlist);

    reset(tracks);
}

void PlaylistModel::reset(const PlaylistPreset& preset, const PlaylistColumnList& columns, Playlist* playlist)
{
    reset(preset, columns, playlist, playlist ? playlist->playlistTracks() : PlaylistTrackList{});
}

PlaylistTrack PlaylistModel::playingTrack() const
{
    return m_playingTrack;
}

void PlaylistModel::stopAfterTrack(const QModelIndex& index)
{
    const int previousStopIndex = m_stopAtIndex.isValid() ? m_stopAtIndex.data(PlaylistItem::Index).toInt() : -1;

    if(std::exchange(m_stopAtIndex, index) == index) {
        m_stopAtIndex = QPersistentModelIndex{};
        m_stopAtTrack = PlaylistTrack{};
    }
    else {
        m_stopAtTrack.indexInPlaylist = m_stopAtIndex.data(PlaylistItem::Index).toInt();
        if(m_currentPlaylist) {
            m_stopAtTrack = m_currentPlaylist->playlistTrack(m_stopAtTrack.indexInPlaylist).value_or(PlaylistTrack{});
        }
    }

    Q_EMIT dataChanged(index, index, {Qt::DecorationRole});

    const bool stopAfterCurrent = index.siblingAtColumn(0) == m_playingIndex;
    m_settings->set<Settings::Core::StopAfterCurrent>(stopAfterCurrent && m_stopAtIndex.isValid());

    refreshPlaybackRows({previousStopIndex, index.data(PlaylistItem::Index).toInt()});
}

TrackIndexResult PlaylistModel::trackIndexAtPlaylistIndex(int index) const
{
    if(m_trackIndexes.empty()) {
        return {};
    }

    if(index >= 0) {
        if(m_trackIndexes.contains(index)) {
            const auto key = m_trackIndexes.at(index);
            if(m_nodes.contains(key)) {
                auto& item = m_nodes.at(key);
                return {.index = indexOfItem(&item), .endOfPlaylist = false};
            }
        }
    }

    // End of playlist - return last track index
    const auto lastIndex = std::prev(m_trackIndexes.cend())->first;
    const auto key       = m_trackIndexes.at(lastIndex);
    if(m_nodes.contains(key)) {
        auto& item = m_nodes.at(key);
        return {.index = indexOfItem(&item), .endOfPlaylist = true};
    }

    return {};
}

QModelIndex PlaylistModel::indexAtPlaylistIndex(int index, bool includeEnd) const
{
    const auto result = trackIndexAtPlaylistIndex(index);
    return !includeEnd && result.endOfPlaylist ? QModelIndex{} : result.index;
}

int PlaylistModel::playlistIndexForTrackEntry(const UId& entryId) const
{
    if(!entryId.isValid() || !m_trackEntryIndexes.contains(entryId)) {
        return -1;
    }

    const auto key = m_trackEntryIndexes.at(entryId);
    if(!m_nodes.contains(key)) {
        return -1;
    }

    const auto& node = m_nodes.at(key);
    return node.index();
}

QModelIndex PlaylistModel::indexAtTrackEntry(const UId& entryId) const
{
    if(!entryId.isValid() || !m_trackEntryIndexes.contains(entryId)) {
        return {};
    }

    const auto key = m_trackEntryIndexes.at(entryId);
    if(!m_nodes.contains(key)) {
        return {};
    }

    const auto& node = m_nodes.at(key);
    const auto index = indexOfItem(&node);
    return index;
}

QModelIndexList PlaylistModel::indexesOfTrackId(int id)
{
    if(!m_trackParents.contains(id)) {
        return {};
    }

    QModelIndexList indexes;

    const auto parents = m_trackParents.at(id);

    for(const auto& parentKey : parents) {
        if(m_nodes.contains(parentKey)) {
            auto* parentItem = &m_nodes.at(parentKey);

            const QModelIndex nodeIndex = indexOfItem(parentItem);
            if(nodeIndex.isValid()) {
                indexes.emplace_back(nodeIndex);
            }
        }
    }

    return indexes;
}

void PlaylistModel::insertTracks(const TrackGroups& tracks)
{
    if(m_currentPlaylist) {
        ++m_pendingTrackGroups;
        QMetaObject::invokeMethod(&m_populator, [populator = &m_populator, request = populationRequest(), tracks] {
            populator->runTracks(request, tracks);
        });
    }
}

void PlaylistModel::updateTracks(const std::vector<int>& indexes)
{
    if(!m_currentPlaylist) {
        return;
    }

    TrackGroups groups;

    auto startOfSequence = indexes.cbegin();
    while(startOfSequence != indexes.cend()) {
        auto endOfSequence = std::adjacent_find(startOfSequence, indexes.cend(),
                                                [](const int lhs, const int rhs) { return rhs != lhs + 1; });
        if(endOfSequence != indexes.cend()) {
            std::advance(endOfSequence, 1);
        }

        const int first = *startOfSequence;

        for(auto it = startOfSequence; it != endOfSequence; ++it) {
            const auto& [index, end] = trackIndexAtPlaylistIndex(*it);
            if(!end) {
                m_indexesPendingRemoval.push_back(index);
                if(const auto track = m_currentPlaylist->playlistTrack(*it)) {
                    groups[first].emplace_back(track.value());
                }
            }
        }

        startOfSequence = endOfSequence;
    }

    insertTracks(groups);
}

void PlaylistModel::refreshTracks(const std::vector<int>& indexes)
{
    std::set<int> columns;
    const auto count = static_cast<int>(m_columns.size());
    for(int i{0}; i < count; ++i) {
        columns.insert(i);
    }

    refreshTracks(indexes, columns);
}

void PlaylistModel::refreshTracks(const std::vector<int>& indexes, const std::set<int>& columns)
{
    TrackItemMap items;

    for(const int index : indexes) {
        const auto& [modelIndex, end] = trackIndexAtPlaylistIndex(index);
        if(!end && modelIndex.isValid()) {
            auto displayTrack = m_currentPlaylist ? m_currentPlaylist->playlistTrack(index)
                                                  : std::optional{persistentTrackForIndex(modelIndex)};
            if(!displayTrack) {
                continue;
            }

            const bool matchesPlayingTrack
                = playbackTrackMatchesPlaylistIndex(m_playingTrack, index)
               || (m_matchPlayingTrackByIdentity && displayTrack->track.sameIdentityAs(m_playingTrack.track));
            if(m_playingTrack.track.isRemote() && matchesPlayingTrack) {
                displayTrack = m_playingTrack;
            }
            items.emplace(*displayTrack, *itemForIndex(modelIndex));
        }
    }

    QMetaObject::invokeMethod(&m_populator, [populator = &m_populator, request = populationRequest(), columns, items] {
        populator->updateTracks(request, columns, items);
    });
}

void PlaylistModel::refreshPlaylistRows(const UId& playlistId, const std::vector<UId>& entryIds)
{
    if(m_currentPlaylist && m_currentPlaylist->id() != playlistId) {
        return;
    }

    if(!m_playlistLoaded) {
        QObject::connect(
            this, &PlaylistModel::playlistLoaded, this,
            [this, playlistId, entryIds] { refreshPlaylistRows(playlistId, entryIds); }, Qt::SingleShotConnection);
        return;
    }

    std::vector<int> indexes;
    if(entryIds.empty()) {
        indexes.reserve(m_trackIndexes.size());
        for(const auto& index : m_trackIndexes | std::views::keys) {
            indexes.emplace_back(index);
        }
    }
    else {
        indexes.reserve(entryIds.size());
        for(const auto& entryId : entryIds) {
            if(const int index = playlistIndexForTrackEntry(entryId); index >= 0) {
                indexes.push_back(index);
            }
        }
        std::ranges::sort(indexes);
        indexes.erase(std::ranges::unique(indexes).begin(), indexes.end());
    }

    if(!m_currentPlaylist) {
        std::erase_if(indexes, [this, &playlistId](int index) {
            const auto& node = m_nodes.at(m_trackIndexes.at(index));
            return std::get<PlaylistTrackItem>(node.data()).track().playlistId != playlistId;
        });
    }

    if(!indexes.empty()) {
        // A source can change its capabilities without changing any displayed field
        m_metadataEditable.clear();
        refreshTracks(indexes);
    }
}

void PlaylistModel::removeTracks(const QModelIndexList& indexes)
{
    tracksAboutToBeChanged();

    const auto indexesToRemove              = optimiseSelection(this, indexes);
    const ParentChildRangesList indexGroups = determineRowGroups(indexesToRemove);
    for(const auto& [parent, groups] : indexGroups) {
        for(const auto& children : groups | std::views::reverse) {
            removePlaylistRows(children.first, children.count(), parent);
        }
    }

    cleanupHeaders();
    updateTrackIndexes();

    tracksChanged();
}

void PlaylistModel::removeTracks(const TrackGroups& groups)
{
    QModelIndexList rows;

    for(const auto& [index, tracks] : groups) {
        int currIndex   = index;
        const int total = index + static_cast<int>(tracks.size()) - 1;

        while(currIndex <= total) {
            auto [trackIndex, _] = trackIndexAtPlaylistIndex(currIndex);
            rows.push_back(trackIndex);
            currIndex++;
        }
    }

    removeTracks(rows);
}

void PlaylistModel::setHeaderText(QString text)
{
    if(std::exchange(m_headerText, std::move(text)) != m_headerText) {
        Q_EMIT headerDataChanged(Qt::Horizontal, 0, std::max(0, columnCount({}) - 1));
    }
}

void PlaylistModel::updateHeader(Playlist* playlist)
{
    if(playlist) {
        setHeaderText(playlist->name() + u" - "_s + tr("%Ln track(s)", nullptr, playlist->trackCount()));
    }
}

bool PlaylistModel::removeColumn(int column)
{
    if(column < 0 || std::cmp_greater_equal(column, m_columns.size())) {
        return false;
    }

    beginRemoveColumns({}, column, column);

    m_columns.erase(m_columns.cbegin() + column);
    if(column < 0 || std::cmp_greater_equal(column, m_columnSizes.size())) {
        m_columnSizes.erase(m_columnSizes.cbegin() + column);
    }
    resetColumnAlignment(column);
    updateScriptDependencies();

    for(auto& node : m_nodes | std::views::values) {
        node.removeColumn(column);
    }

    endRemoveColumns();

    return true;
}

TrackGroups PlaylistModel::saveTrackGroups(const QModelIndexList& indexes)
{
    TrackGroups result;

    const IndexGroupsList indexGroups = determineIndexGroups(indexes);

    for(const auto& group : indexGroups) {
        const int index = group.front().data(PlaylistItem::Role::Index).toInt();
        std::ranges::transform(group, std::back_inserter(result[index]), [](const QModelIndex& trackIndex) {
            return trackIndex.data(PlaylistItem::Role::PersistentItemData).value<PlaylistTrack>();
        });
    }

    return result;
}

void PlaylistModel::tracksAboutToBeChanged()
{
    if(!m_currentPlaylist) {
        return;
    }

    playingTrackChanged(m_playingTrack);
}

void PlaylistModel::tracksChanged()
{
    m_metadataEditable.clear();

    const auto updateIndex = [this](QPersistentModelIndex& indexToUpdate, PlaylistTrack& associatedTrack) {
        const int index = resolveTrackIndex(associatedTrack);
        if(index >= 0) {
            indexToUpdate                   = indexAtPlaylistIndex(index, true);
            associatedTrack.indexInPlaylist = index;
        }
        else {
            indexToUpdate = QPersistentModelIndex{};
        }
        return index;
    };

    const QPersistentModelIndex previousPlayingIndex = m_playingIndex;
    const PlaylistTrack previousPlayingTrack         = m_playingTrack;
    const QPersistentModelIndex previousStopAtIndex  = m_stopAtIndex;
    const PlaylistTrack previousStopAtTrack          = m_stopAtTrack;

    updateIndex(m_playingIndex, m_playingTrack);
    updateIndex(m_stopAtIndex, m_stopAtTrack);

    auto updateTrackRow = [this](const QPersistentModelIndex& index) {
        if(!index.isValid()) {
            return;
        }

        if(const auto bottomRight = rightIndex(index); bottomRight.isValid()) {
            Q_EMIT dataChanged(index, bottomRight,
                               {PlaylistItem::Role::Column, Qt::DecorationRole, Qt::BackgroundRole, Qt::FontRole});
        }
    };

    if(previousPlayingIndex != m_playingIndex) {
        updateTrackRow(previousPlayingIndex);
    }
    updateTrackRow(m_playingIndex);

    if(previousStopAtIndex != m_stopAtIndex) {
        updateTrackRow(previousStopAtIndex);
    }
    updateTrackRow(m_stopAtIndex);

    std::vector<int> indexesToRefresh;
    indexesToRefresh.reserve(4);

    if(m_currentPlaylist && previousPlayingTrack.playlistId == m_currentPlaylist->id()
       && previousPlayingTrack.indexInPlaylist >= 0) {
        indexesToRefresh.push_back(previousPlayingTrack.indexInPlaylist);
    }
    if(m_currentPlaylist && m_playingTrack.playlistId == m_currentPlaylist->id()
       && m_playingTrack.indexInPlaylist >= 0) {
        indexesToRefresh.push_back(m_playingTrack.indexInPlaylist);
    }
    if(m_currentPlaylist && previousStopAtTrack.playlistId == m_currentPlaylist->id()
       && previousStopAtTrack.indexInPlaylist >= 0) {
        indexesToRefresh.push_back(previousStopAtTrack.indexInPlaylist);
    }
    if(m_currentPlaylist && m_stopAtTrack.playlistId == m_currentPlaylist->id() && m_stopAtTrack.indexInPlaylist >= 0) {
        indexesToRefresh.push_back(m_stopAtTrack.indexInPlaylist);
    }

    refreshPlaybackRows(indexesToRefresh);
}

void PlaylistModel::invalidateData()
{
    const int playingIndex = m_playingIndex.isValid() ? m_playingIndex.data(PlaylistItem::Index).toInt() : -1;
    const int stopAtIndex  = m_stopAtIndex.isValid() ? m_stopAtIndex.data(PlaylistItem::Index).toInt() : -1;

    m_dirty = true;
    beginResetModel();
    endResetModel();
    m_dirty = false;

    if(const auto pIndex = indexAtPlaylistIndex(playingIndex); pIndex.isValid()) {
        m_playingIndex = pIndex;
    }
    if(const auto sIndex = indexAtPlaylistIndex(stopAtIndex); sIndex.isValid()) {
        m_stopAtIndex = sIndex;
    }
}

void PlaylistModel::playingTrackChangeRequested(const PlaylistTrack& track)
{
    updatePlayingTrack(track, true);
}

void PlaylistModel::playingTrackChanged(const PlaylistTrack& track)
{
    updatePlayingTrack(track, false);
}

void PlaylistModel::playStateChanged(Player::PlayState state)
{
    const int previousStopIndex = m_stopAtIndex.isValid() ? m_stopAtIndex.data(PlaylistItem::Index).toInt() : -1;

    if(state == Player::PlayState::Stopped) {
        m_stopAtIndex = QPersistentModelIndex{};
    }

    if(std::exchange(m_currentPlayState, state) != state) {
        if(m_playingIndex.isValid()) {
            if(const auto bottomRight = rightIndex(m_playingIndex); bottomRight.isValid()) {
                Q_EMIT dataChanged(m_playingIndex, bottomRight, {Qt::DecorationRole, Qt::BackgroundRole, Qt::FontRole});
            }
        }
    }

    refreshPlaybackRows({m_playingTrack.indexInPlaylist});
    if(state == Player::PlayState::Stopped) {
        refreshPlaybackRows({previousStopIndex});
    }
}

std::optional<PlaylistModel::EditableTrackContext> PlaylistModel::editableTrackContextForColumn(int column) const
{
    if(m_columns.empty() || column < 0 || std::cmp_greater_equal(column, m_columns.size())) {
        return {};
    }

    const PlaylistColumn& playlistColumn = m_columns.at(column);
    if(!isEditablePlaylistColumn(playlistColumn)) {
        return {};
    }

    const QString writeField = normaliseWriteField(playlistColumn.writeField);
    if(writeField.isEmpty()) {
        return {};
    }

    return EditableTrackContext{.column      = column,
                                .writeField  = writeField,
                                .ratingField = isRatingWriteField(writeField),
                                .loveField   = isLoveWriteField(writeField)};
}

std::expected<PlaylistModel::EditableTrackContext, PlaylistModel::BulkEditError>
PlaylistModel::editableTrackContext(const QModelIndex& index) const
{
    if(index.data(PlaylistItem::Type).toInt() != PlaylistItem::Track || m_columns.empty() || index.column() < 0
       || std::cmp_greater_equal(index.column(), m_columns.size())) {
        return std::unexpected{BulkEditError::InvalidRequest};
    }

    if(const auto context = editableTrackContextForColumn(index.column()); context.has_value()) {
        return *context;
    }

    return std::unexpected{BulkEditError::InvalidRequest};
}

MetadataEditDestination PlaylistModel::inlineEditDestination(const Track& track) const
{
    const auto destination = m_audioLoader->metadataEditDestination(track);
    const auto resolved    = track.hasCue() && destination != MetadataEditDestination::Database
                               ? MetadataEditDestination::Unavailable
                               : destination;
    if(track.isInDatabase()) {
        m_metadataEditable.insert_or_assign(track.id(), resolved != MetadataEditDestination::Unavailable);
    }
    return resolved;
}

bool PlaylistModel::metadataEditable(const QModelIndex& index) const
{
    // Opening and committing an editor always resolve the current destination
    const int id = std::get<PlaylistTrackItem>(itemForIndex(index)->data()).track().track.id();
    if(const auto it = m_metadataEditable.find(id); it != m_metadataEditable.end()) {
        return it->second;
    }
    return inlineEditDestination(persistentTrackForIndex(index).track) != MetadataEditDestination::Unavailable;
}

bool PlaylistModel::canEditTrack(const Track& track, const EditableTrackContext& context) const
{
    if(context.ratingField || context.loveField) {
        return !m_library
            || m_library->writableStats(track).testFlag(context.ratingField ? Track::Stat::Rating : Track::Stat::Loved);
    }

    return inlineEditDestination(track) != MetadataEditDestination::Unavailable;
}

std::expected<Track, PlaylistModel::BulkEditError>
PlaylistModel::prepareEditedTrack(const QModelIndex& index, const EditableTrackContext& context, const QVariant& value,
                                  bool restore) const
{
    const auto* item = itemForIndex(index);
    if(!item) {
        return std::unexpected{BulkEditError::InvalidRequest};
    }

    const Track track = persistentTrackForIndex(index).track;

    if(!canEditTrack(track, context)) {
        return std::unexpected{BulkEditError::InvalidRequest};
    }

    if(restore) {
        Track restored{track};
        if(context.ratingField || context.loveField || !MetadataOverrides::restore(restored, context.writeField)) {
            return std::unexpected{BulkEditError::NoChanges};
        }
        return restored;
    }

    if(context.ratingField) {
        const float currentRating = track.rating();
        const float nextRating    = normalisedRatingForEdit(context.writeField, value);
        if(qFuzzyCompare(currentRating + 1.0F, nextRating + 1.0F)) {
            return std::unexpected{BulkEditError::NoChanges};
        }
    }
    else if(context.loveField) {
        const bool currentLoved = track.isLoved();
        const bool nextLoved    = value.canConvert<HeartValue>() ? value.value<HeartValue>().loved() : value.toBool();
        if(currentLoved == nextLoved) {
            return std::unexpected{BulkEditError::NoChanges};
        }
    }
    else if(editStringForTrack(track, context.writeField) == value.toString()) {
        return std::unexpected{BulkEditError::NoChanges};
    }

    Track updatedTrack{track};
    setTrackScriptValue(context.writeField, trackValueForEdit(context.writeField, value), updatedTrack);
    return updatedTrack;
}

QModelIndex PlaylistModel::rightIndex(const QModelIndex& index) const
{
    return index.sibling(index.row(), columnCount({}) - 1);
}

bool PlaylistModel::playingTrackMatchesPlaylistTrack(const PlaylistTrack& track, int index) const
{
    if(m_matchPlayingTrackByIdentity) {
        return index >= 0 && index == m_playingTrack.indexInPlaylist
            && track.track.sameIdentityAs(m_playingTrack.track);
    }

    if(!m_currentPlaylist || !m_playingTrack.playlistId.isValid()
       || m_playingTrack.playlistId != m_currentPlaylist->id() || track.playlistId != m_playingTrack.playlistId
       || index < 0) {
        return false;
    }

    if(m_playingTrack.entryId.isValid() && track.entryId.isValid()) {
        return track.entryId == m_playingTrack.entryId;
    }

    return index == m_playingTrack.indexInPlaylist && track.track.sameIdentityAs(m_playingTrack.track);
}

PlaylistTrackList PlaylistModel::tracksWithPlayingTrackOverlay(const PlaylistTrackList& tracks) const
{
    if(!m_playingTrack.track.isRemote()) {
        return tracks;
    }

    PlaylistTrackList displayTracks{tracks};

    for(size_t i{0}; i < displayTracks.size(); ++i) {
        auto& track = displayTracks.at(i);

        const int index = track.indexInPlaylist >= 0 ? track.indexInPlaylist : static_cast<int>(i);
        if(playingTrackMatchesPlaylistTrack(track, index)) {
            PlaylistTrack playingTrack{m_playingTrack};
            playingTrack.playlistId      = track.playlistId;
            playingTrack.entryId         = track.entryId;
            playingTrack.indexInPlaylist = track.indexInPlaylist;

            track = playingTrack;
        }
    }

    return displayTracks;
}

PlaylistPopulationRequest PlaylistModel::populationRequest()
{
    Q_ASSERT(QThread::currentThread() == thread());

    PlaylistPopulationRequest request;
    request.generation     = m_populationGeneration;
    request.stopToken      = m_populator.prepareWork();
    request.playlistId     = m_currentPlaylist ? m_currentPlaylist->id() : UId{};
    request.trackCount     = m_currentPlaylist ? m_currentPlaylist->trackCount() : 0;
    request.preset         = m_currentPreset;
    request.columns        = m_columns;
    request.font           = playlistFont();
    request.preloadCount   = m_settings->value<Settings::Gui::Internal::PlaylistTrackPreloadCount>();
    request.playingTrack   = m_playerController->currentPlaylistTrack();
    request.stopAfterIndex = m_stopAtIndex.isValid() ? m_stopAtIndex.data(PlaylistItem::Index).toInt() : -1;
    request.queueTotal     = m_playerController->playbackQueue().trackCount();

    const bool showQueueIndexes = m_playerController->playbackQueueMode() == PlaybackQueueMode::PlaylistWithOverrides
                               && m_settings->value<Settings::Gui::PlaylistShowQueueIndexes>();
    if(showQueueIndexes && m_currentPlaylist) {
        request.queueIndexes = m_playerController->playbackQueue().indexesForPlaylist(request.playlistId);
    }

    request.scriptSnapshot                              = m_scriptContext->playbackSnapshot();
    request.scriptSnapshot.data.playlistData.playlistId = request.playlistId;
    request.scriptSnapshot.data.playlistData.name       = m_currentPlaylist ? m_currentPlaylist->name() : QString{};
    request.scriptSnapshot.data.playlistData.trackCount = request.trackCount;
    request.scriptOptions = {.trackListContextPolicy = TrackListContextPolicy::Placeholder,
                             .trackListPlaceholder   = u"|Loading|"_s,
                             .escapeRichText         = true,
                             .useVariousArtists      = m_settings->value<Settings::Core::UseVariousForCompilations>(),
                             .ratingSymbols          = Gui::ratingStarSymbols(*m_settings)};
    request.scriptSnapshot.data.freeze();
    return request;
}

void PlaylistModel::populateModel(PendingData data)
{
    if(data.generation != m_populationGeneration || (m_currentPlaylist && m_currentPlaylist->id() != data.playlistId)) {
        return;
    }

    if(m_resetting) {
        beginResetModel();
        resetRoot();
        m_nodes.clear();
        m_trackParents.clear();
        m_nodes.swap(data.items);
        m_trackParents.swap(data.trackParents);
    }
    else {
        m_nodes.merge(data.items);
        mergeTrackParents(data.trackParents);
    }

    for(const auto& [parentKey, children] : data.nodes) {
        auto* parent = parentKey.isNull() ? itemForIndex({}) : &m_nodes.at(parentKey);

        const int row      = parent->childCount();
        const int rowCount = static_cast<int>(children.size());

        if(!m_resetting) {
            beginInsertRows(indexOfItem(parent), row, row + rowCount - 1);
        }

        for(const auto& childRow : children) {
            PlaylistItem* child = &m_nodes.at(childRow);
            parent->appendChild(child);
        }
        // The populator has already evaluated the header for this batch
        parent->setState(PlaylistItem::State::None);

        if(!m_resetting) {
            endInsertRows();
        }
    }

    for(const auto& [key, item] : data.updatedItems) {
        if(auto nodeIt = m_nodes.find(key); nodeIt != m_nodes.end()) {
            nodeIt->second.setData(item.data());
            if(!m_resetting) {
                const QModelIndex nodeIndex = indexOfItem(&nodeIt->second);
                Q_EMIT dataChanged(nodeIndex, nodeIndex, {});
            }
        }
    }

    if(data.resetIndexes) {
        m_trackIndexes      = std::move(data.resetIndexes->byIndex);
        m_trackEntryIndexes = std::move(data.resetIndexes->byEntry);
    }
    else {
        updateTrackIndexes(false);
    }

    const int clearTrackCount
        = loadingTextClearTrackCount(*m_settings, m_currentPlaylist ? m_currentPlaylist->trackCount() : 0);
    if(m_loadingTextPending && clearTrackCount > 0 && std::cmp_greater_equal(m_trackIndexes.size(), clearTrackCount)) {
        m_loadingTextPending = false;
        Q_EMIT loadingStateChanged();
    }

    if(m_resetting) {
        endResetModel();
        m_resetting = false;
    }
}

void PlaylistModel::populateTrackGroup(PendingData data)
{
    if(data.generation != m_populationGeneration || (m_currentPlaylist && m_currentPlaylist->id() != data.playlistId)) {
        return;
    }

    data.rebindParents(rootItem());
    tracksAboutToBeChanged();

    if(!m_indexesPendingRemoval.empty() && tryUpdateTrackGroupInPlace(data)) {
        m_indexesPendingRemoval.clear();
        tracksChanged();
        Q_EMIT trackGroupApplied();
        return;
    }

    Q_EMIT trackGroupAboutToBeReinserted();

    if(!m_indexesPendingRemoval.empty()) {
        const ParentChildRangesList indexGroups = determineRowGroups(m_indexesPendingRemoval);

        for(const auto& [parent, groups] : indexGroups) {
            for(const auto& children : groups | std::views::reverse) {
                removePlaylistRows(children.first, children.count(), parent);
            }
        }
        m_indexesPendingRemoval.clear();
        updateTrackIndexes();
    }

    if(m_nodes.empty()) {
        m_resetting = true;
        populateModel(std::move(data));
        tracksChanged();
        Q_EMIT trackGroupApplied();
        return;
    }

    handleTrackGroup(data);

    tracksChanged();

    Q_EMIT trackGroupApplied();
}

void PlaylistModel::updateModel(ItemKeyMap data)
{
    if(m_resetting) {
        return;
    }

    for(auto& [key, header] : data) {
        if(!m_nodes.contains(key)) {
            continue;
        }

        auto* node = &m_nodes.at(key);
        node->setState(PlaylistItem::State::None);
        if(sameItemData(node->data(), header.data())) {
            continue;
        }

        node->setData(header.data());

        const QModelIndex headerIndex = indexOfItem(node);
        Q_EMIT dataChanged(headerIndex, headerIndex, {});
    }
}

void PlaylistModel::updateTracks(const ItemList& tracks, const std::set<int>& columnsUpdated)
{
    if(m_resetting) {
        return;
    }

    for(const PlaylistItem& item : tracks) {
        if(m_nodes.contains(item.key())) {
            auto* node = &m_nodes.at(item.key());

            if(node->type() == PlaylistItem::Track && item.type() == PlaylistItem::Track) {
                const auto& currentTrack = std::get<PlaylistTrackItem>(node->data()).track();
                const auto& updatedTrack = std::get<PlaylistTrackItem>(item.data()).track();
                if(currentTrack.entryId.isValid() && updatedTrack.entryId.isValid()
                   && currentTrack.entryId != updatedTrack.entryId) {
                    // An asynchronous refresh completed after this model node changed identity.
                    continue;
                }
                if(!currentTrack.track.sameDataAs(updatedTrack.track)) {
                    m_metadataEditable.erase(updatedTrack.track.id());
                }
            }

            const auto updatedData = mergeUpdatedItemData(node->data(), item.data(), columnsUpdated);
            node->setState(PlaylistItem::State::None);
            if(sameItemData(node->data(), updatedData)) {
                continue;
            }

            node->setData(updatedData);

            const QModelIndex trackIndex = indexOfItem(node);
            if(columnsUpdated.empty()) {
                if(const auto bottomRight = rightIndex(trackIndex); bottomRight.isValid()) {
                    Q_EMIT dataChanged(trackIndex, bottomRight, playlistTrackChangedRoles());
                }
            }
            else {
                const auto [first, last] = std::ranges::minmax_element(columnsUpdated);
                Q_EMIT dataChanged(trackIndex.siblingAtColumn(*first), trackIndex.siblingAtColumn(*last),
                                   playlistTrackChangedRoles());
            }
        }
    }
}

void PlaylistModel::notifyDataChangedForSubtree(const QModelIndex& parent, const QList<int>& roles)
{
    const int rows = rowCount(parent);
    if(rows <= 0) {
        return;
    }

    const int columns = columnCount(parent);
    Q_EMIT dataChanged(index(0, 0, parent), index(rows - 1, columns - 1, parent), roles);

    for(int row{0}; row < rows; ++row) {
        notifyDataChangedForSubtree(index(row, 0, parent), roles);
    }
}

void PlaylistModel::mergeTrackParents(const TrackIdNodeMap& parents)
{
    for(const auto& pair : parents) {
        const auto& [id, nodes] = pair;

        auto trackIt = m_trackParents.find(id);
        if(trackIt != m_trackParents.end()) {
            for(const auto& key : nodes) {
                if(m_nodes.contains(key)) {
                    trackIt->second.emplace_back(key);
                }
            }
        }
        else {
            m_trackParents.emplace(pair);
        }
    }
}

void PlaylistModel::updatePlayingTrack(const PlaylistTrack& track, bool changeRequested)
{
    const QPersistentModelIndex previousPlayingIndex{m_playingIndex};
    const PlaylistTrack previousTrack{m_playingTrack};

    if(changeRequested && !m_preRequestPlayingIndex.isValid()) {
        m_preRequestPlayingIndex = previousPlayingIndex;
    }

    PlaylistTrack updatedTrack{track};
    const auto resolution = resolvePlayingTrackIndex(updatedTrack);
    if(resolution.index >= 0) {
        updatedTrack.indexInPlaylist = resolution.index;
        m_playingIndex               = indexAtPlaylistIndex(resolution.index, true);
    }
    else {
        updatedTrack.indexInPlaylist = -1;
        m_playingIndex               = QPersistentModelIndex{};
    }

    if(std::exchange(m_playingTrack, updatedTrack) != updatedTrack) {
        auto updateTrackRow = [this](const QPersistentModelIndex& index) {
            if(!index.isValid()) {
                return;
            }

            if(const auto bottomRight = rightIndex(index); bottomRight.isValid()) {
                Q_EMIT dataChanged(index, bottomRight,
                                   {PlaylistItem::Role::Column, Qt::DecorationRole, Qt::BackgroundRole, Qt::FontRole});
            }
        };

        // Track playback changes only affect the old and new playing rows
        if(previousTrack.indexInPlaylist != m_playingTrack.indexInPlaylist
           || previousTrack.playlistId != m_playingTrack.playlistId) {
            updateTrackRow(previousPlayingIndex);
        }
        updateTrackRow(m_playingIndex);
    }

    std::vector<int> indexesToRefresh;
    indexesToRefresh.reserve(3);

    const auto addIndexToRefresh = [&indexesToRefresh](const QPersistentModelIndex& index) {
        if(index.isValid()) {
            indexesToRefresh.push_back(index.data(PlaylistItem::Index).toInt());
        }
    };

    addIndexToRefresh(previousPlayingIndex);
    addIndexToRefresh(m_playingIndex);
    if(!changeRequested) {
        addIndexToRefresh(m_preRequestPlayingIndex);
        m_preRequestPlayingIndex = QPersistentModelIndex{};
    }

    const bool removedEntryPatchPending = m_currentPlaylist && previousTrack.playlistId == m_currentPlaylist->id()
                                       && previousTrack.entryId.isValid()
                                       && m_currentPlaylist->indexOfTrackEntry(previousTrack.entryId) < 0;
    if(!resolution.structuralRemapPending && !removedEntryPatchPending) {
        refreshTracks(indexesToRefresh);
    }

    if(m_stopAtIndex.isValid() && m_playingIndex.isValid()
       && m_playingIndex == m_stopAtIndex.sibling(m_stopAtIndex.row(), m_playingIndex.column())) {
        m_settings->set<Settings::Core::StopAfterCurrent>(true);
        m_stopAtIndex = QPersistentModelIndex{};
    }
}

bool PlaylistModel::tryUpdateTrackGroupInPlace(const PendingData& data)
{
    ItemPtrSet headersToUpdate;
    std::vector<std::pair<QModelIndex, Data>> trackUpdates;

    for(const auto& [index, childKeys] : data.indexNodes) {
        for(int offset{0}; const auto& childKey : childKeys) {
            const auto updatedIt = data.items.find(childKey);
            if(updatedIt == data.items.cend() || updatedIt->second.type() != PlaylistItem::Track) {
                return false;
            }

            const int playlistIndex        = index + offset++;
            const auto [currentIndex, end] = trackIndexAtPlaylistIndex(playlistIndex);
            if(end || !currentIndex.isValid()) {
                return false;
            }

            auto* currentItem = itemForIndex(currentIndex);
            if(!currentItem || currentItem->type() != PlaylistItem::Track) {
                return false;
            }

            const auto& currentTrack = std::get<PlaylistTrackItem>(currentItem->data()).track();
            const auto& updatedTrack = std::get<PlaylistTrackItem>(updatedIt->second.data()).track();
            if(currentTrack.playlistId != updatedTrack.playlistId || currentTrack.entryId != updatedTrack.entryId
               || currentTrack.track.id() != updatedTrack.track.id()) {
                return false;
            }

            if(!hasSameParentChain(currentItem, &updatedIt->second)) {
                return false;
            }

            trackUpdates.emplace_back(currentIndex, updatedIt->second.data());

            for(PlaylistItem* parent = currentItem->parent(); parent && parent->type() != PlaylistItem::Root;
                parent               = parent->parent()) {
                if(parent->childCount() > 0) {
                    headersToUpdate.emplace(parent);
                }
            }
        }
    }

    if(trackUpdates.empty()) {
        return false;
    }

    for(const auto& [trackIndex, trackData] : trackUpdates) {
        if(auto* item = itemForIndex(trackIndex)) {
            m_metadataEditable.erase(std::get<PlaylistTrackItem>(trackData).track().track.id());
            const auto updatedData = mergeUpdatedItemData(item->data(), trackData, {});
            item->setState(PlaylistItem::State::None);
            if(sameItemData(item->data(), updatedData)) {
                continue;
            }

            item->setData(updatedData);

            if(const auto bottomRight = rightIndex(trackIndex); bottomRight.isValid()) {
                Q_EMIT dataChanged(trackIndex, bottomRight, playlistTrackChangedRoles());
            }
        }
    }

    for(PlaylistItem* header : headersToUpdate) {
        header->setState(PlaylistItem::State::Update);
    }
    sendHeaderUpdates({headersToUpdate.cbegin(), headersToUpdate.cend()});

    return true;
}

bool PlaylistModel::hasSameParentChain(const PlaylistItem* currentItem, const PlaylistItem* updatedItem) const
{
    auto* currentParent = currentItem ? currentItem->parent() : nullptr;
    auto* updatedParent = updatedItem ? updatedItem->parent() : nullptr;

    while(currentParent && updatedParent && currentParent->type() != PlaylistItem::Root
          && updatedParent->type() != PlaylistItem::Root) {
        if(currentParent->type() != updatedParent->type() || currentParent->baseKey() != updatedParent->baseKey()) {
            return false;
        }

        currentParent = currentParent->parent();
        updatedParent = updatedParent->parent();
    }

    const bool currentAtRoot = !currentParent || currentParent->type() == PlaylistItem::Root;
    const bool updatedAtRoot = !updatedParent || updatedParent->type() == PlaylistItem::Root;
    return currentAtRoot && updatedAtRoot;
}

QFont PlaylistModel::playlistFont() const
{
    return m_styleProvider->font(u"Fooyin::PlaylistView"_s);
}

QVariant PlaylistModel::trackData(PlaylistItem* item, const QModelIndex& index, int role) const
{
    const int column          = index.column();
    const auto& trackItem     = std::get<PlaylistTrackItem>(item->data());
    const auto& playlistTrack = trackItem.track();
    const Track& track        = playlistTrack.track;

    const bool singleColumnMode = m_columns.empty();
    const bool isPlaying        = trackIsPlaying(playlistTrack, item->index());

    const auto ratingForTrack = [this, &track, &index] {
        StarRating rating{track.rating(),
                          5,
                          m_editorAppearance.starRatingSize,
                          m_editorAppearance.ratingStarColours,
                          m_editorAppearance.unratedStarColour,
                          m_editorAppearance.ratingSymbols};
        rating.setRatingSteps(m_inlineEditorSelection.ratingSteps(index, track));
        rating.setSymbolFont(m_editorAppearance.ratingSymbolFont);
        return rating;
    };
    const auto loveForTrack = [this, &track] {
        HeartValue love{track.isLoved(), m_editorAppearance.loveHeartSize, m_editorAppearance.loveHeartColour,
                        m_editorAppearance.unlovedHeartColour, m_editorAppearance.loveSymbols};
        love.setSymbolFont(m_editorAppearance.loveSymbolFont);
        return love;
    };

    const auto getCoverData = [this, &index, column] -> std::optional<std::pair<const Track*, QSize>> {
        if(std::cmp_greater_equal(column, m_columnSizes.size())) {
            return {};
        }

        const QModelIndex first = firstImageColumnTrackIndex(index);
        if(!first.isValid()) {
            return {};
        }

        if(index.row() != first.row() || index.parent() != first.parent()) {
            return {};
        }

        const auto* firstSibling = itemForIndex(first);
        if(!firstSibling) {
            return {};
        }

        const int size         = m_columnSizes.at(column);
        const auto& firstTrack = std::get<PlaylistTrackItem>(firstSibling->data());

        return std::pair{&firstTrack.track().track, QSize{size, size}};
    };

    const auto getCover = [this, &getCoverData](const Track::Cover type) -> QVariant {
        auto data = getCoverData();
        if(!data) {
            return {};
        }
        const auto& [trk, sz] = *data;
        return m_columnCoverProvider->trackCoverThumbnail(*trk, sz, type);
    };

    const auto getCoverKey = [this, &getCoverData](const Track::Cover type) -> QVariant {
        auto data = getCoverData();
        if(!data) {
            return {};
        }
        const auto& [trk, sz] = *data;
        return m_columnCoverProvider->thumbnailCacheKey(*trk, sz, type);
    };

    if(role == Qt::EditRole && !singleColumnMode && column >= 0 && std::cmp_less(column, m_columns.size())) {
        const PlaylistColumn& playlistColumn = m_columns.at(column);
        if(!isEditablePlaylistColumn(playlistColumn)) {
            return {};
        }

        const QString writeField = normaliseWriteField(playlistColumn.writeField);
        if(isLoveWriteField(writeField)) {
            return QVariant::fromValue(loveForTrack());
        }
        if(isRatingWriteField(writeField)) {
            if(playlistColumn.field == QLatin1StringView{Constants::RatingEditor}) {
                return QVariant::fromValue(ratingForTrack());
            }
            if(writeField.compare(QLatin1StringView{Constants::MetaData::RatingEditor}, Qt::CaseInsensitive) == 0) {
                return track.rating() > 0 ? QString::number(track.rating()) : QString{};
            }
            return track.rating() > 0 ? QString::number(track.rating() * 5.0F) : QString{};
        }

        return editStringForTrack(track, writeField);
    }

    if((role == PlaylistItem::Role::Column || role == Qt::ToolTipRole) && !singleColumnMode
       && isListIndexColumn(m_columns.at(column)) && m_currentPlaylist && !m_trackIndexes.empty()
       && std::cmp_equal(m_trackIndexes.size(), m_currentPlaylist->trackCount()) && item->index() >= 0) {
        const auto digits = static_cast<int>(std::log10(m_trackIndexes.size())) + 1;
        auto number       = Utils::addLeadingZero(item->index() + 1, digits);
        if(role == Qt::ToolTipRole) {
            return number;
        }

        auto text = trackItem.column(column);
        if(!text.empty()) {
            text.blocks.front().text = std::move(number);
        }
        return text;
    }

    if(role == Qt::DisplayRole && !m_columns.empty()) {
        if(managedRatingsEnabled() && m_columns.at(column).field == QLatin1StringView{Constants::RatingEditor}) {
            return ratingForTrack();
        }
        if(m_columns.at(column).field == QLatin1StringView{Constants::LoveEditor}) {
            return QVariant::fromValue(loveForTrack());
        }
    }

    switch(role) {
        case Qt::ToolTipRole: {
            if(!singleColumnMode) {
                return trackItem.column(column).joinedText();
            }
            break;
        }
        case PlaylistItem::Role::Index:
            return item->index();
        case PlaylistItem::Role::Column: {
            if(singleColumnMode) {
                break;
            }

            const QString field = m_columns.at(column).field;

            if(field == QLatin1StringView(Constants::FrontCover)) {
                return getCover(Track::Cover::Front);
            }
            if(field == QLatin1StringView(Constants::BackCover)) {
                return getCover(Track::Cover::Back);
            }
            if(field == QLatin1StringView(Constants::ArtistPicture)) {
                return getCover(Track::Cover::Artist);
            }
            return trackItem.column(column);
        }
        case PlaylistItem::Role::TrackId:
            return track.id();
        case PlaylistItem::Role::ImagePadding:
            return m_pixmapPadding;
        case PlaylistItem::Role::ImagePaddingTop:
            return m_pixmapPaddingTop;
        case PlaylistItem::Role::Left:
            return trackItem.left();
        case PlaylistItem::Role::Right:
            return trackItem.right();
        case PlaylistItem::Role::ItemData:
            return trackItem.track();
        case PlaylistItem::Role::PersistentItemData:
            return QVariant::fromValue(persistentTrackForIndex(index));
        case PlaylistItem::Role::RestoreOriginal: {
            const auto field     = index.data(PlaylistItem::EditableWriteField).toString().toUpper();
            const auto originals = MetadataOverrides::originalValues(persistentTrackForIndex(index).track);
            const auto it        = originals.find(field);
            return it == originals.end() ? QVariant{} : QVariant{it->second};
        }
        case PlaylistItem::Role::EditDestination:
            return QVariant::fromValue(inlineEditDestination(persistentTrackForIndex(index).track));
        case PlaylistItem::Role::EditableWriteField: {
            if(singleColumnMode || column < 0 || std::cmp_greater_equal(column, m_columns.size())) {
                return {};
            }

            const PlaylistColumn& playlistColumn = m_columns.at(column);
            if(!isEditablePlaylistColumn(playlistColumn)) {
                return {};
            }

            const QString writeField = normaliseWriteField(playlistColumn.writeField);
            return isRatingWriteField(writeField) ? QVariant{} : writeField;
        }
        case PlaylistItem::Role::UniformHeightKey:
            return uniformHeightKey(
                PlaylistItem::Track,
                trackItem.sizeWithInlineEditors(m_editorAppearance.loveHeartSize, m_editorAppearance.starRatingSize)
                    .height(),
                trackItem.rowHeight() <= 0);
        case PlaylistItem::Role::UsesStyleBaseHeight:
            return trackItem.rowHeight() <= 0;
        case Qt::BackgroundRole: {
            if(!track.isEnabled()) {
                return m_disabledColour;
            }
            if(isPlaying) {
                const auto* colour = std::get_if<QColor>(&m_playingBrush);
                if(!colour || colour->alpha() > 0) {
                    return QVariant::fromValue(m_playingBrush);
                }
            }

            break;
        }
        case Qt::FontRole: {
            if(isPlaying && !m_playingFont.isNull()) {
                return m_playingFont;
            }
            break;
        }
        case PlaylistItem::Role::CoverKey: {
            if(singleColumnMode) {
                break;
            }

            const QString field = m_columns.at(column).field;
            if(field == QLatin1StringView{Constants::FrontCover}) {
                return getCoverKey(Track::Cover::Front);
            }
            if(field == QLatin1StringView{Constants::BackCover}) {
                return getCoverKey(Track::Cover::Back);
            }
            if(field == QLatin1StringView{Constants::ArtistPicture}) {
                return getCoverKey(Track::Cover::Artist);
            }
            break;
        }
        case Qt::SizeHintRole: {
            if(m_columns.empty()) {
                return trackItem.sizeWithInlineEditors(m_editorAppearance.loveHeartSize,
                                                       m_editorAppearance.starRatingSize);
            }
            return trackItem.size(column);
        }
        case PlaylistItem::Role::InlineEditors:
            if(!singleColumnMode
               || (!hasInlineTrackEditors(trackItem.left()) && !hasInlineTrackEditors(trackItem.right()))) {
                return {};
            }
            return QVariant::fromValue(
                InlineTrackEditors{.love            = loveForTrack(),
                                   .rating          = ratingForTrack(),
                                   .canLove         = m_inlineEditorSelection.canLove(index, track),
                                   .hideEmptyLove   = m_editorAppearance.loveEditorOnlyOnHover,
                                   .hideEmptyRating = m_editorAppearance.ratingEditorOnlyOnHover});
        case PlaylistItem::Role::PlayingIcon: {
            switch(trackItem.playingIcon()) {
                case ScriptPlayingIcon::Play:
                    return Gui::pixmapFromTheme(Constants::Icons::Play);
                case ScriptPlayingIcon::Pause:
                    return Gui::pixmapFromTheme(Constants::Icons::Pause);
                case ScriptPlayingIcon::Stop:
                    return Gui::pixmapFromTheme(Constants::Icons::Stop);
                case ScriptPlayingIcon::Disabled:
                    return Gui::pixmapFromTheme(Constants::Icons::Close);
                case ScriptPlayingIcon::None:
                    break;
            }
            break;
        }
        default:
            break;
    }

    return {};
}

QVariant PlaylistModel::headerData(PlaylistItem* item, int column, int role) const
{
    const auto& header = std::get<PlaylistContainerItem>(item->data());

    if(role == Qt::SizeHintRole) {
        return header.size();
    }

    if(column != 0) {
        return {};
    }

    const int coverSize = std::max(0, header.height() - (2 * m_currentPreset.header.artworkPaddingVertical));

    switch(role) {
        case PlaylistItem::Role::UniformHeightKey:
            return uniformHeightKey(PlaylistItem::Header, header.height());
        case PlaylistItem::Role::Title:
            return header.title();
        case PlaylistItem::Role::ImagePadding:
            return m_currentPreset.header.artworkPadding;
        case PlaylistItem::Role::ImagePaddingTop:
            return m_currentPreset.header.artworkPaddingVertical;
        case Qt::DecorationRole: {
            if(!m_currentPreset.header.showCover || coverSize <= 0) {
                return {};
            }
            if(header.coverTrack().has_value()) {
                return m_headerCoverProvider->trackCoverThumbnail(*header.coverTrack(), QSize{coverSize, coverSize},
                                                                  Track::Cover::Front);
            }
            return {};
        }
        case PlaylistItem::Role::CoverKey:
            if(m_currentPreset.header.showCover && coverSize > 0 && header.coverTrack().has_value()) {
                return m_headerCoverProvider->thumbnailCacheKey(*header.coverTrack(), QSize{coverSize, coverSize},
                                                                Track::Cover::Front);
            }
            break;
        default:
            break;
    }

    return {};
}

QVariant PlaylistModel::subheaderData(PlaylistItem* item, int column, int role) const
{
    const auto& header = std::get<PlaylistContainerItem>(item->data());

    if(role == Qt::SizeHintRole) {
        return header.size();
    }

    if(column != 0) {
        return {};
    }

    switch(role) {
        case PlaylistItem::Role::UniformHeightKey:
            return uniformHeightKey(PlaylistItem::Subheader, header.height());
        case PlaylistItem::Role::Title:
            return header.title();
        case PlaylistItem::Role::Subtitle:
            return header.subtitle();
        case PlaylistItem::Role::InsetSubheadersToImageColumns:
            return m_currentPreset.insetSubheadersToImageColumns;
        default:
            break;
    }

    return {};
}

QModelIndex PlaylistModel::findDropTarget(PlaylistItem* source, PlaylistItem* target, int& row)
{
    if(source->baseKey() == target->baseKey()) {
        return indexOfItem(target);
    }

    int targetRow{row};
    PlaylistItemList sourceParents;
    PlaylistItemList targetParents;

    PlaylistItem* currSource{source};
    PlaylistItem* currTarget{target};

    // Find common ancestor
    while(currSource->baseKey() != currTarget->baseKey()) {
        if(currTarget->type() != PlaylistItem::Root) {
            targetParents.push_back(currTarget);
            targetRow  = currTarget->row();
            currTarget = currTarget->parent();
        }

        if(currTarget->baseKey() == currSource->baseKey()) {
            break;
        }

        if(currSource->type() != PlaylistItem::Root) {
            sourceParents.push_back(currSource);
            currSource = currSource->parent();
        }
    }

    std::ranges::reverse(sourceParents);

    const bool targetIsRoot = target->type() == PlaylistItem::Root;
    const bool diffHeader   = std::ranges::any_of(
        targetParents, [](const PlaylistItem* parent) { return (parent->type() == PlaylistItem::Header); });

    const bool canMergeleft
        = targetIsRoot ? row > 0
                       : row == 0 && (!diffHeader || std::ranges::all_of(targetParents, [](PlaylistItem* parent) {
                             return parent->type() == PlaylistItem::Header || parent->row() == 0;
                         }));

    MergeResult mergeResult{MergeResult::None};

    // Check left
    if(canMergeleft) {
        mergeResult = canBeMerged(currTarget, targetRow, sourceParents, -1);
        if(mergeResult == MergeResult::Full) {
            row = targetRow + 1;
            return indexOfItem(currTarget);
        }
        if(mergeResult == MergeResult::Partial) {
            row = targetRow + 1;
        }
    }

    const bool canMergeRight
        = targetIsRoot ? row <= target->childCount() - 1
                       : row == target->childCount()
                             && (!diffHeader || std::ranges::all_of(targetParents, [](const PlaylistItem* parent) {
                                    return parent->type() == PlaylistItem::Header
                                        || parent->row() == parent->parent()->childCount() - 1;
                                }));

    // Check right
    if(canMergeRight && mergeResult != MergeResult::Partial) {
        mergeResult = canBeMerged(currTarget, targetRow, sourceParents, targetIsRoot ? 0 : 1);
        if(mergeResult == MergeResult::Full) {
            row = 0;
            return indexOfItem(currTarget);
        }
        if(mergeResult == MergeResult::Partial) {
            row = 0;
        }
    }

    int newParentRow = targetRow + 1;
    PlaylistItem* prevParentItem{currTarget};

    if(mergeResult != MergeResult::Partial) {
        // Create parents for tracks after drop index (if any)
        std::vector<SplitParent> splitParents;

        for(PlaylistItem* parent : targetParents) {
            const int finalRow = parent->childCount() - 1;
            if(finalRow >= row || !splitParents.empty()) {
                PlaylistItem* newParent = cloneParent(m_nodes, parent);

                PlaylistItemList children = parent->children();
                children.erase(children.begin(), std::ranges::next(children.begin(), row, children.end()));

                splitParents.emplace_back(parent, newParent, row, finalRow, std::move(children));
            }
            row = parent->row() + (row > 0 ? 1 : 0);
        }

        std::ranges::reverse(splitParents);

        // Move tracks after drop index to new parents
        for(const SplitParent& parent : splitParents) {
            const QModelIndex prevParent = indexOfItem(prevParentItem);

            insertPlaylistRows(prevParent, newParentRow, newParentRow, {parent.target});

            const QModelIndex oldParentIndex = indexOfItem(parent.source);
            const QModelIndex newParentIndex = indexOfItem(parent.target);
            movePlaylistRows(oldParentIndex, parent.firstRow, parent.finalRow, newParentIndex, 0, parent.children);

            prevParentItem = parent.target;
            newParentRow   = 0;
        }
    }

    prevParentItem = currTarget;
    newParentRow   = row;

    // Create parents for dropped rows
    for(PlaylistItem* parent : sourceParents) {
        const QModelIndex prevParent = indexOfItem(prevParentItem);
        PlaylistItem* newParent      = parent->pending() ? parent : cloneParent(m_nodes, parent);

        if(!m_nodes.contains(newParent->key())) {
            newParent = &m_nodes.emplace(newParent->key(), *newParent).first->second;
        }

        insertPlaylistRows(prevParent, newParentRow, newParentRow, {newParent});

        prevParentItem = newParent;
        newParentRow   = 0;
    }

    if(!sourceParents.empty()) {
        row = 0;
    }

    return indexOfItem(prevParentItem);
}

PlaylistModel::MergeResult PlaylistModel::canBeMerged(PlaylistItem*& currTarget, int& targetRow,
                                                      PlaylistItemList& sourceParents, int targetOffset)
{
    PlaylistItem* checkItem = currTarget->child(targetRow + targetOffset);

    if(!checkItem) {
        return MergeResult::None;
    }

    if(sourceParents.empty() || sourceParents.front()->baseKey() != checkItem->baseKey()) {
        return MergeResult::None;
    }

    auto firstUnmatched = sourceParents.begin();
    for(; firstUnmatched != sourceParents.end(); ++firstUnmatched) {
        if((*firstUnmatched)->baseKey() != checkItem->baseKey()) {
            break;
        }

        currTarget     = checkItem;
        targetRow      = targetOffset >= 0 ? -1 : currTarget->childCount() - 1;
        auto* nextItem = checkItem->child(targetOffset >= 0 ? 0 : checkItem->childCount() - 1);

        if(nextItem && nextItem->type() != PlaylistItem::Track) {
            checkItem = nextItem;
        }
    }

    if(firstUnmatched == sourceParents.end()) {
        return MergeResult::Full;
    }

    sourceParents.erase(sourceParents.begin(), firstUnmatched);
    return MergeResult::Partial;
}

void PlaylistModel::handleTrackGroup(PendingData& data)
{
    std::unordered_map<UId, size_t, UId::UIdHash> keyPositionMap;
    keyPositionMap.reserve(data.containerOrder.size());
    const size_t containerCount = data.containerOrder.size();
    for(size_t i{0}; i < containerCount; ++i) {
        keyPositionMap[data.containerOrder.at(i)] = i;
    }

    const auto cmpParentKeys = [&keyPositionMap](const UId& key1, const UId& key2) {
        if(key1 == key2) {
            return false;
        }
        return keyPositionMap.at(key1) < keyPositionMap.at(key2);
    };

    using ParentItemMap = std::map<UId, PlaylistItemList, decltype(cmpParentKeys)>;
    std::map<int, ParentItemMap> itemData;

    const auto nodeForKey = [this, &data](const UId& key) -> PlaylistItem* {
        if(key.isNull()) {
            return rootItem();
        }
        if(auto it = data.items.find(key); it != data.items.end()) {
            return &it->second;
        }
        return nullptr;
    };

    for(const auto& [index, childKeys] : data.indexNodes) {
        ParentItemMap childrenMap(cmpParentKeys);
        for(const auto& childKey : childKeys) {
            if(PlaylistItem* child = nodeForKey(childKey)) {
                if(child->parent()) {
                    childrenMap[child->parent()->key()].push_back(child);
                }
            }
        }
        itemData.emplace(index, childrenMap);
    }

    for(const auto& [index, childGroups] : itemData) {
        for(const auto& [sourceParentKey, children] : childGroups | std::views::reverse) {
            auto* sourceParentItem = nodeForKey(sourceParentKey);
            if(!sourceParentItem) {
                continue;
            }

            const auto [beforeIndex, end] = trackIndexAtPlaylistIndex(index);
            QModelIndex targetParent{beforeIndex.parent()};
            int row = beforeIndex.isValid() ? beforeIndex.row() + (end ? 1 : 0) : 0;

            PlaylistItem* targetParentItem = itemForIndex(targetParent);

            targetParent = findDropTarget(sourceParentItem, targetParentItem, row);

            const int total = row + static_cast<int>(children.size()) - 1;

            beginInsertRows(targetParent, row, total);
            dropInsertRows(children, targetParent, row);
            endInsertRows();

            rootItem()->resetChildren();
            updateTrackIndexes();
        }
    }

    mergeTrackParents(data.trackParents);
    cleanupHeaders();
}

int PlaylistModel::dropInsertRows(const PlaylistItemList& rows, const QModelIndex& target, int row)
{
    auto* targetParent = itemForIndex(target);
    if(!targetParent) {
        return row;
    }

    for(PlaylistItem* childItem : rows) {
        childItem->resetRow();
        auto* newChild = &m_nodes.emplace(childItem->key(), *childItem).first->second;

        targetParent->insertChild(row, newChild);
        newChild->setPending(false);
        row++;
    }
    targetParent->resetChildren();

    return row;
}

int PlaylistModel::dropMoveRows(const QModelIndex& source, const PlaylistItemList& rows, const QModelIndex& target,
                                int row)
{
    int currRow{row};
    auto* targetParent = itemForIndex(target);
    if(!targetParent) {
        return currRow;
    }

    auto* sourceParent = itemForIndex(source);
    for(PlaylistItem* childItem : rows) {
        childItem->resetRow();
        const int oldRow = childItem->row();
        if(oldRow < currRow) {
            targetParent->insertChild(currRow, childItem);
            sourceParent->removeChild(oldRow);

            if(source != target) {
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

    return currRow;
}

bool PlaylistModel::insertPlaylistRows(const QModelIndex& target, int firstRow, int lastRow,
                                       const PlaylistItemList& children)
{
    const int diff = firstRow == lastRow ? 1 : lastRow - firstRow + 1;
    if(std::cmp_not_equal(children.size(), diff)) {
        return false;
    }

    auto* parent = itemForIndex(target);

    beginInsertRows(target, firstRow, lastRow);
    for(PlaylistItem* child : children) {
        parent->insertChild(firstRow, child);
        child->setPending(false);
        firstRow += 1;
    }
    endInsertRows();

    return true;
}

bool PlaylistModel::movePlaylistRows(const QModelIndex& source, int firstRow, int lastRow, const QModelIndex& target,
                                     int row, const PlaylistItemList& children)
{
    const int diff = firstRow == lastRow ? 1 : lastRow - firstRow + 1;
    if(std::cmp_not_equal(children.size(), diff)) {
        return false;
    }

    if(beginMoveRows(source, firstRow, lastRow, target, row)) {
        dropMoveRows(source, children, target, row);
        endMoveRows();
        return true;
    }

    return false;
}

bool PlaylistModel::removePlaylistRows(int row, int count, const QModelIndex& parent)
{
    auto* parentItem = itemForIndex(parent);
    if(!parentItem) {
        return false;
    }

    const int numRows = rowCount(parent);
    if(row < 0 || (row + count - 1) >= numRows) {
        return false;
    }

    int lastRow = row + count - 1;
    beginRemoveRows(parent, row, lastRow);
    while(lastRow >= row) {
        auto* childItem = parentItem->child(lastRow);
        parentItem->removeChild(lastRow);
        deleteNodes(childItem);
        --lastRow;
    }
    parentItem->resetChildren();
    endRemoveRows();

    return true;
}

bool PlaylistModel::removePlaylistRows(int row, int count, PlaylistItem* parent)
{
    if(!parent) {
        return false;
    }

    return removePlaylistRows(row, count, indexOfItem(parent));
}

void PlaylistModel::cleanupHeaders()
{
    removeEmptyHeaders();
    mergeHeaders();
    updateHeaders();
}

void PlaylistModel::removeEmptyHeaders()
{
    ItemPtrSet headersToRemove;
    for(auto& node : m_nodes | std::views::values) {
        if(node.state() == PlaylistItem::State::Delete) {
            headersToRemove.emplace(&node);
        }
    }

    if(headersToRemove.empty()) {
        return;
    }

    const ItemPtrSet topLevelHeaders = optimiseSelection(headersToRemove);
    for(const PlaylistItem* item : topLevelHeaders) {
        const QModelIndex index = indexOfItem(item);
        removePlaylistRows(index.row(), 1, index.parent());
    }
}

void PlaylistModel::mergeHeaders()
{
    std::queue<PlaylistItem*> parents;
    parents.push(rootItem());

    while(!parents.empty()) {
        const auto* parent = parents.front();
        parents.pop();

        for(int row{0}; row < parent->childCount(); ++row) {
            auto* left = parent->child(row);
            if(left->type() == PlaylistItem::Track) {
                continue;
            }

            while(const auto* right = parent->child(row + 1)) {
                if(right->type() == PlaylistItem::Track || left->baseKey() != right->baseKey()) {
                    break;
                }

                const auto rightIndex = indexOfItem(right);
                if(!movePlaylistRows(rightIndex, 0, right->childCount() - 1, indexOfItem(left), left->childCount(),
                                     right->children())) {
                    break;
                }
                removePlaylistRows(row + 1, 1, rightIndex.parent());
            }
            parents.push(left);
        }
    }

    rootItem()->resetChildren();
}

TrackList PlaylistModel::collectHeaderTracks(PlaylistItem* header) const
{
    TrackList tracks;

    if(!header) {
        return tracks;
    }

    const auto type = header->type();
    if(type != PlaylistItem::Header && type != PlaylistItem::Subheader) {
        return tracks;
    }

    const auto& children = header->children();
    for(PlaylistItem* child : children) {
        if(child->type() == PlaylistItem::Track) {
            // Header refreshes can run before async row updates reach the model
            tracks.emplace_back(persistentTrackForIndex(indexOfItem(child)).track);
        }
        else {
            const auto childTracks = collectHeaderTracks(child);
            std::ranges::copy(childTracks, std::back_inserter(tracks));
        }
    }

    return tracks;
}

void PlaylistModel::updateHeaders()
{
    ItemPtrSet items;

    for(auto& [_, header] : m_nodes) {
        if(header.state() == PlaylistItem::State::Update) {
            PlaylistItem* currHeader{&header};
            while(currHeader && currHeader->type() != PlaylistItem::Root) {
                if(currHeader->childCount() > 0) {
                    items.emplace(currHeader);
                }
                currHeader = currHeader->parent();
            }
        }
    }

    sendHeaderUpdates({items.cbegin(), items.cend()});
}

void PlaylistModel::sendHeaderUpdates(const std::vector<PlaylistItem*>& headers)
{
    if(headers.empty()) {
        return;
    }

    HeaderUpdateList updatedHeaders;
    updatedHeaders.reserve(headers.size());
    for(PlaylistItem* header : headers) {
        updatedHeaders.emplace_back(*header, collectHeaderTracks(header));
    }

    QMetaObject::invokeMethod(&m_populator, [populator = &m_populator, request = populationRequest(),
                                             updatedHeaders = std::move(updatedHeaders)] {
        populator->updateHeaders(request, updatedHeaders);
    });
}

void PlaylistModel::updateTrackIndexes(bool updateItems)
{
    std::stack<PlaylistItem*> trackNodes;
    trackNodes.push(rootItem());
    int index{0};

    m_trackIndexes.clear();
    m_trackEntryIndexes.clear();

    while(!trackNodes.empty()) {
        PlaylistItem* node = trackNodes.top();
        trackNodes.pop();

        if(!node) {
            continue;
        }

        if(node->type() == PlaylistItem::Track) {
            if(updateItems || node->index() < 0) {
                node->setIndex(index);
                m_trackIndexes.emplace(index, node->key());
            }
            else {
                m_trackIndexes.emplace(node->index(), node->key());
            }

            const auto& track = std::get<PlaylistTrackItem>(node->data()).track();
            if(track.entryId.isValid()) {
                m_trackEntryIndexes[track.entryId] = node->key();
            }
            ++index;
        }

        const auto children = node->children();
        for(PlaylistItem* child : children | std::views::reverse) {
            trackNodes.push(child);
        }
    }
}

void PlaylistModel::deleteNodes(PlaylistItem* node)
{
    if(!node) {
        return;
    }

    const auto children = node->children();
    for(PlaylistItem* child : children) {
        if(child && child->parent() == node) {
            deleteNodes(child);
        }
    }

    m_nodes.erase(node->key());
}

QModelIndex PlaylistModel::topLevelContainerIndex(const QModelIndex& index)
{
    QModelIndex container = index.parent();
    while(container.parent().isValid()) {
        container = container.parent();
    }
    return container;
}

QModelIndex PlaylistModel::firstLeafIndex(const QModelIndex& index) const
{
    if(!index.isValid()) {
        return {};
    }

    QModelIndex leaf = index.siblingAtColumn(0);
    while(hasChildren(leaf)) {
        leaf = this->index(0, 0, leaf);
    }
    return leaf;
}

std::vector<int> PlaylistModel::pixmapColumns() const
{
    std::vector<int> columns;

    for(int i{0}; const auto& column : m_columns) {
        if(column.isPixmap) {
            columns.emplace_back(i);
        }
        ++i;
    }

    return columns;
}

void PlaylistModel::updateScriptDependencies()
{
    m_columnDependencies.clear();
    m_headerDependencies.clear();

    ScriptDependencies dependencies{.unclassified = false};
    ScriptParser parser;

    const auto addScript = [&parser, &dependencies](const QString& script) {
        const auto result = parser.dependencies(parser.parse(script));
        dependencies.merge(result);
        return result;
    };

    if(m_columns.empty()) {
        m_columnDependencies.push_back(addScript(m_currentPreset.track.text.script));
    }
    else {
        for(const auto& column : m_columns) {
            if(isListIndexColumn(column)) {
                m_columnDependencies.push_back({.unclassified = false});
            }
            else {
                m_columnDependencies.push_back(addScript(column.field));
            }
        }
    }

    m_headerDependencies.push_back(addScript(m_currentPreset.header.text.script));
    for(const auto& subheader : m_currentPreset.subHeaders) {
        m_headerDependencies.push_back(addScript(subheader.text.script));
    }
    m_scriptSubscription->setScope({}, m_currentPlaylist ? m_currentPlaylist->id() : UId{});
    m_scriptSubscription->setDependencies(std::move(dependencies));
}

std::set<int> PlaylistModel::scriptColumns(std::span<const ScriptDataSourceId> sources) const
{
    std::set<int> columns;

    for(int i{0}; std::cmp_less(i, m_columnDependencies.size()); ++i) {
        const auto& dependencies = m_columnDependencies[i];
        if(dependencies.unclassified
           || std::ranges::any_of(sources, [&dependencies](auto source) { return dependencies.contains(source); })) {
            columns.insert(i);
        }
    }

    return columns;
}

void PlaylistModel::refreshPlaybackRows(const std::vector<int>& indexes, std::span<const ScriptDataSourceId> sources)
{
    if(!m_playlistLoaded) {
        return;
    }

    static constexpr std::array PlaybackSources{ScriptSources::PlaybackTime, ScriptSources::PlaybackOutput,
                                                ScriptSources::PlaybackTrack};

    const auto columns = scriptColumns(sources.empty() ? std::span{PlaybackSources} : sources);

    std::vector<int> rows;
    std::ranges::copy_if(indexes, std::back_inserter(rows), [](int index) { return index >= 0; });
    std::ranges::sort(rows);
    rows.erase(std::ranges::unique(rows).begin(), rows.end());

    if(!rows.empty() && !columns.empty()) {
        refreshTracks(rows, m_columns.empty() ? std::set<int>{} : columns);
    }
}

void PlaylistModel::flushPendingScriptChanges()
{
    if(m_playlistLoaded && m_pendingTrackGroups == 0 && !m_pendingScriptChanges.empty()) {
        refreshScriptData(std::exchange(m_pendingScriptChanges, {}));
    }
}

void PlaylistModel::refreshScriptData(const ScriptChanges& changes)
{
    if(!m_playlistLoaded || m_pendingTrackGroups > 0) {
        m_pendingScriptChanges.insert(m_pendingScriptChanges.end(), changes.begin(), changes.end());
        return;
    }

    std::map<int, std::set<int>> rowColumns;
    for(const auto& change : changes) {
        if(change.playlistId.isValid() && m_currentPlaylist && change.playlistId != m_currentPlaylist->id()) {
            continue;
        }

        const std::array sources{change.source};
        const auto columns = scriptColumns(sources);
        if(columns.empty()) {
            continue;
        }

        const auto addRow = [&rowColumns, &columns](int row) {
            rowColumns[row].insert(columns.begin(), columns.end());
        };

        if(change.track.isValid() && change.track.id() >= 0) {
            for(const auto& index : indexesOfTrackId(change.track.id())) {
                if(persistentTrackForIndex(index).track.sameIdentityAs(change.track)) {
                    addRow(index.data(PlaylistItem::Index).toInt());
                }
            }
        }
        else {
            for(const auto& [row, key] : m_trackIndexes) {
                if(!change.track.isValid()
                   || std::get<PlaylistTrackItem>(m_nodes.at(key).data()).track().track.sameIdentityAs(change.track)) {
                    addRow(row);
                }
            }
        }
    }

    std::map<std::set<int>, std::vector<int>> groups;
    for(const auto& [row, columns] : rowColumns) {
        groups[columns].push_back(row);
    }
    for(const auto& [columns, rows] : groups) {
        refreshTracks(rows, m_columns.empty() ? std::set<int>{} : columns);
    }

    // pick only group headers relevant for the changed tracks
    std::set<PlaylistItem*> candidates;
    const bool allTrackChanges = std::ranges::all_of(
        changes, [](const ScriptChange& change) { return change.track.isValid() && change.track.id() >= 0; });
    if(allTrackChanges) {
        for(const auto& change : changes) {
            candidates.merge(currentHeadersOfTrack(change.track.id()));
        }
    }
    else {
        for(auto& [_, item] : m_nodes) {
            if(item.type() == PlaylistItem::Header || item.type() == PlaylistItem::Subheader) {
                candidates.insert(&item);
            }
        }
    }

    HeaderUpdateList headers;
    for(PlaylistItem* item : candidates) {
        const auto& header     = std::get<PlaylistContainerItem>(item->data());
        const auto scriptIndex = item->type() == PlaylistItem::Header ? 0 : header.scriptIndex() + 1;
        if(scriptIndex < 0 || std::cmp_greater_equal(scriptIndex, m_headerDependencies.size())) {
            continue;
        }

        const auto& dependencies = m_headerDependencies[scriptIndex];
        const auto matchesSource = [&dependencies](const ScriptChange& change) {
            return dependencies.unclassified || dependencies.contains(change.source);
        };

        if(std::ranges::any_of(changes, matchesSource)) {
            auto tracks = collectHeaderTracks(item);
            if(std::ranges::any_of(changes, [&tracks, &matchesSource](const ScriptChange& change) {
                   return matchesSource(change)
                       && (!change.track.isValid() || std::ranges::any_of(tracks, [&change](const Track& track) {
                              return track.sameIdentityAs(change.track);
                          }));
               })) {
                headers.emplace_back(*item, std::move(tracks));
            }
        }
    }

    if(!headers.empty()) {
        QMetaObject::invokeMethod(&m_populator,
                                  [populator = &m_populator, request = populationRequest(),
                                   headers = std::move(headers)] { populator->updateHeaders(request, headers); });
    }
}

void PlaylistModel::coverUpdated(const Track& track)
{
    for(const PlaylistItem* header : currentHeadersOfTrack(track.id())) {
        if(header->type() == PlaylistItem::Header) {
            const QModelIndex nodeIndex = indexOfItem(header);
            Q_EMIT dataChanged(nodeIndex, nodeIndex.siblingAtColumn(columnCount(nodeIndex) - 1), {Qt::DecorationRole});
        }
    }

    if(m_pixmapColumns.empty()) {
        return;
    }

    for(const PlaylistItem* item : trackItemsForId(track.id())) {
        const QModelIndex nodeIndex = indexOfItem(item);
        for(const int col : m_pixmapColumns) {
            Q_EMIT dataChanged(nodeIndex.siblingAtColumn(col), nodeIndex.sibling(rowCount(nodeIndex.parent()) - 1, col),
                               {PlaylistItem::Column});
        }
    }
}

// which rows show this track?
std::vector<PlaylistItem*> PlaylistModel::trackItemsForId(int trackId)
{
    std::vector<PlaylistItem*> items;

    const auto parents = m_trackParents.find(trackId);
    if(parents == m_trackParents.end()) {
        return items;
    }

    for(const auto& key : parents->second) {
        if(const auto node = m_nodes.find(key); node != m_nodes.end()) {
            items.push_back(&node->second);
        }
    }

    return items;
}

// what are the headers for this row?
std::set<PlaylistItem*> PlaylistModel::currentHeadersOfTrack(int trackId)
{
    std::set<PlaylistItem*> headers;

    for(const PlaylistItem* item : trackItemsForId(trackId)) {
        for(PlaylistItem* parent = item->parent(); parent && parent->type() != PlaylistItem::Root;
            parent               = parent->parent()) {
            headers.insert(parent);
        }
    }

    return headers;
}

PlaylistTrack PlaylistModel::persistentTrackForIndex(const QModelIndex& index) const
{
    const auto* item = itemForIndex(index);
    if(!item || item->type() != PlaylistItem::Track) {
        return {};
    }

    PlaylistTrack playlistTrack = std::get<PlaylistTrackItem>(item->data()).track();
    if(!m_currentPlaylist || playlistTrack.indexInPlaylist < 0) {
        return playlistTrack;
    }

    const auto persistentTrack = m_currentPlaylist->playlistTrack(playlistTrack.indexInPlaylist);
    if(!persistentTrack.has_value()) {
        return playlistTrack;
    }

    if(playlistTrack.entryId.isValid() && persistentTrack->entryId != playlistTrack.entryId) {
        return playlistTrack;
    }

    return *persistentTrack;
}

bool PlaylistModel::playbackTrackMatchesPlaylistIndex(const PlaylistTrack& track, int index) const
{
    if(!m_currentPlaylist || !track.playlistId.isValid() || track.playlistId != m_currentPlaylist->id() || index < 0) {
        return false;
    }

    const QModelIndex playlistIndex = indexAtPlaylistIndex(index, false);
    if(!playlistIndex.isValid()) {
        return false;
    }

    const auto playlistTrack = playlistIndex.data(PlaylistItem::Role::PersistentItemData).value<PlaylistTrack>();
    if(playlistTrack.playlistId != track.playlistId) {
        return false;
    }

    return (track.entryId.isValid() && playlistTrack.entryId == track.entryId)
        || playlistTrack.track.sameIdentityAs(track.track);
}

PlaylistModel::PlayingTrackIndexResolution PlaylistModel::resolvePlayingTrackIndex(const PlaylistTrack& track) const
{
    if(m_matchPlayingTrackByIdentity) {
        if(track.indexInPlaylist >= 0) {
            const QModelIndex preferredIndex = indexAtPlaylistIndex(track.indexInPlaylist, false);
            if(preferredIndex.isValid()) {
                const auto preferredTrack
                    = preferredIndex.data(PlaylistItem::Role::PersistentItemData).value<PlaylistTrack>();
                if(preferredTrack.track.sameIdentityAs(track.track)) {
                    return {.index = track.indexInPlaylist, .structuralRemapPending = false};
                }
            }
        }

        return {.index = trackIndexForIdentity(track.track), .structuralRemapPending = false};
    }

    if(!m_currentPlaylist || track.playlistId != m_currentPlaylist->id()) {
        return {.index = -1, .structuralRemapPending = false};
    }

    const int entryIndex = track.entryId.isValid() ? playlistIndexForTrackEntry(track.entryId) : -1;
    const bool structuralRemapPending
        = track.entryId.isValid() && track.indexInPlaylist >= 0
       && ((entryIndex >= 0 && track.indexInPlaylist != entryIndex)
           || (entryIndex < 0 && !playbackTrackMatchesPlaylistIndex(track, track.indexInPlaylist)));

    return {
        .index                  = entryIndex >= 0 ? entryIndex : (structuralRemapPending ? -1 : track.indexInPlaylist),
        .structuralRemapPending = structuralRemapPending,
    };
}

int PlaylistModel::trackIndexForIdentity(const Track& track) const
{
    if(!track.isValid()) {
        return -1;
    }

    int firstMatchingIndex{-1};
    for(const auto& [index, key] : m_trackIndexes) {
        if(!m_nodes.contains(key)) {
            continue;
        }

        const auto& item = m_nodes.at(key);
        if(item.type() != PlaylistItem::Track) {
            continue;
        }

        const auto& playlistTrack = std::get<PlaylistTrackItem>(item.data()).track();
        if(playlistTrack.track.sameIdentityAs(track) && (firstMatchingIndex < 0 || index < firstMatchingIndex)) {
            firstMatchingIndex = index;
        }
    }

    return firstMatchingIndex;
}

int PlaylistModel::resolveTrackIndex(const PlaylistTrack& track) const
{
    if(m_matchPlayingTrackByIdentity) {
        return resolvePlayingTrackIndex(track).index;
    }

    if(!track.playlistId.isValid() || !m_currentPlaylist || track.playlistId != m_currentPlaylist->id()) {
        return -1;
    }

    if(track.entryId.isValid()) {
        const int entryIndex = playlistIndexForTrackEntry(track.entryId);
        if(entryIndex >= 0) {
            return entryIndex;
        }

        return -1;
    }

    return track.indexInPlaylist;
}

void PlaylistModel::syncPlayingTrackIndex()
{
    const int playingIndex = resolveTrackIndex(m_playingTrack);
    if(playingIndex < 0) {
        m_playingIndex = QPersistentModelIndex{};
        return;
    }

    m_playingTrack.indexInPlaylist = playingIndex;
    m_playingIndex                 = indexAtPlaylistIndex(playingIndex, true);
}

void PlaylistModel::syncStopAtTrackIndex()
{
    if(!m_currentPlaylist || m_stopAtTrack.playlistId != m_currentPlaylist->id()) {
        m_stopAtIndex = QPersistentModelIndex{};
        return;
    }

    const int stopIndex = resolveTrackIndex(m_stopAtTrack);
    if(stopIndex >= 0) {
        m_stopAtTrack.indexInPlaylist = stopIndex;
        m_stopAtIndex                 = indexAtPlaylistIndex(stopIndex, true);
    }
    else {
        m_stopAtTrack = PlaylistTrack{};
        m_stopAtIndex = QPersistentModelIndex{};
        m_settings->set<Settings::Core::StopAfterCurrent>(false);
    }
}

bool PlaylistModel::trackIsPlaying(const PlaylistTrack& track, int index) const
{
    const bool isPlaying = m_currentPlayState != Player::PlayState::Stopped;
    if(m_matchPlayingTrackByIdentity) {
        return isPlaying && index == m_playingTrack.indexInPlaylist && track.track.sameIdentityAs(m_playingTrack.track);
    }

    const bool samePlaylist = m_currentPlaylist && m_playingTrack.playlistId == m_currentPlaylist->id()
                           && track.playlistId == m_currentPlaylist->id();
    const bool sameEntry
        = m_playingTrack.entryId.isValid() && track.entryId.isValid() && m_playingTrack.entryId == track.entryId;
    if(m_playingTrack.entryId.isValid()) {
        return isPlaying && samePlaylist && sameEntry;
    }

    const bool sameTrack = m_playingTrack.track.id() == track.track.id();
    const bool sameIndex = resolveTrackIndex(m_playingTrack) == index;

    return isPlaying && samePlaylist && sameTrack && sameIndex;
}

ParentChildRangesList PlaylistModel::determineRowGroups(const QModelIndexList& indexes)
{
    ParentChildRangesList indexGroups;

    QModelIndexList sortedIndexes{indexes};
    std::ranges::sort(sortedIndexes, Utils::sortModelIndexes);

    auto startOfSequence = sortedIndexes.cbegin();
    while(startOfSequence != sortedIndexes.cend()) {
        auto endOfSequence
            = std::adjacent_find(startOfSequence, sortedIndexes.cend(), [](const auto& lhs, const auto& rhs) {
                  return lhs.parent() != rhs.parent() || rhs.row() != lhs.row() + 1;
              });
        if(endOfSequence != sortedIndexes.cend()) {
            std::advance(endOfSequence, 1);
        }

        TrackIndexRange indexRange;
        indexRange.first = startOfSequence->row();
        indexRange.last  = std::prev(endOfSequence)->row();

        auto* parent = itemForIndex(startOfSequence->parent());
        auto it = std::ranges::find_if(indexGroups, [&parent](const auto& range) { return range.parent == parent; });
        if(it != indexGroups.end()) {
            it->ranges.push_back(indexRange);
        }
        else {
            indexGroups.emplace_back(parent, std::vector<TrackIndexRange>{indexRange});
        }

        startOfSequence = endOfSequence;
    }

    return indexGroups;
}

PlaylistModel::MoveOperationMap PlaylistModel::determineMoveOperationGroups(const MoveOperation& operation, bool merge)
{
    MoveOperationMap result;

    for(const auto& [index, tracks] : operation) {
        for(const auto& range : tracks) {
            PlaylistItemList rows;
            rows.reserve(range.count());

            for(int trackIndex{range.first}; trackIndex <= range.last; ++trackIndex) {
                rows.push_back(itemForTrackIndex(trackIndex).item);
            }

            auto groupIt = std::ranges::find_if(result, [index](const auto& group) { return group.index == index; });
            if(merge && groupIt != result.end()) {
                groupIt->groups.push_back(rows);
            }
            else {
                result.emplace_back(index, MoveOperationItemGroups{rows});
            }
        }
    }

    return result;
}

PlaylistModel::TrackItemResult PlaylistModel::itemForTrackIndex(int index)
{
    if(m_trackIndexes.contains(index)) {
        const auto& key = m_trackIndexes.at(index);
        if(m_nodes.contains(key)) {
            return {.item = &m_nodes.at(key), .endOfPlaylist = false};
        }
    }

    // End of playlist - return last track item
    PlaylistItem* current = itemForIndex({});
    while(current->childCount() > 0) {
        current = current->child(current->childCount() - 1);
    }
    return {.item = current, .endOfPlaylist = true};
}
} // namespace Fooyin

#include "moc_playlistmodel.cpp"
