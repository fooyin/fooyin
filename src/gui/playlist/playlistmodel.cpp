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
#include "playlistmimedata.h"
#include "playlistpopulator.h"
#include "playlistpreset.h"
#include "scripting/inlinetrackeditors.h"
#include <core/constants.h>
#include <core/coresettings.h>
#include <core/engine/audioloader.h>
#include <core/engine/input/ratingtagpolicy.h>
#include <core/library/musiclibrary.h>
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
#include <utils/heartdelegate.h>
#include <utils/modelutils.h>
#include <utils/settings/settingsmanager.h>
#include <utils/signalthrottler.h>
#include <utils/starrating.h>
#include <utils/stringutils.h>
#include <utils/utils.h>

#include <QLoggingCategory>
#include <QMimeData>
#include <QTimer>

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

constexpr auto PrefetchRadius         = 128;
constexpr auto UniformHeightValueMask = 0xFFFF;

namespace Fooyin {
namespace {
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

QList<int> playlistTrackChangedRoles()
{
    return {PlaylistItem::Role::Column,
            PlaylistItem::Role::Left,
            PlaylistItem::Role::Right,
            Qt::DisplayRole,
            Qt::EditRole,
            Qt::DecorationRole,
            Qt::BackgroundRole,
            Qt::SizeHintRole,
            PlaylistItem::Role::UniformHeightKey};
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

    if(!columnsUpdated.empty() && !currentTrack->text().columns.empty() && !updatedTrack->text().columns.empty()) {
        auto text = currentTrack->text();
        for(const int column : columnsUpdated) {
            if(column >= 0 && std::cmp_less(column, text.columns.size())
               && std::cmp_less(column, updatedTrack->text().columns.size())) {
                text.columns[static_cast<size_t>(column)] = updatedTrack->column(column);
            }
        }
        mergedTrack.setText(std::move(text));
    }
    else {
        mergedTrack.setText(updatedTrack->text());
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

struct ReverseItemOrder
{
    bool operator()(const PlaylistItem* item1, const PlaylistItem* item2) const
    {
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

        return item1->row() > item2->row();
    }
};

using ItemPtrSet = std::set<PlaylistItem*, ReverseItemOrder>;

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
    // Promote a parent once all of its children are selected, including nested groups

    std::set<QModelIndex> selected;
    for(const auto& index : selection) {
        if(index.isValid()) {
            selected.insert(index.siblingAtColumn(0));
        }
    }

    std::map<QModelIndex, int> counts;
    QModelIndexList pending{selected.cbegin(), selected.cend()};
    for(qsizetype i{0}; i < pending.size(); ++i) {
        const auto parent = pending.at(i).parent();
        if(parent.isValid() && !selected.contains(parent) && ++counts[parent] == model->rowCount(parent)) {
            selected.insert(parent);
            pending.append(parent);
        }
    }

    pending.removeIf([&selected](const QModelIndex& index) { return selected.contains(index.parent()); });
    return pending;
}

TrackIndexRangeList determineTrackIndexGroups(const QModelIndexList& indexes, const QModelIndex& target = {},
                                              int row = -1)
{
    TrackIndexRangeList ranges;

    const auto getIndex = [](const QModelIndex& index) {
        return index.data(PlaylistItem::Index).toInt();
    };

    bool crossedParent{false};
    const auto groups = Utils::getIndexRanges(indexes);
    for(const auto& group : groups) {
        const auto& first = group.front();
        const auto& last  = group.back();
        if(crossedParent && first.parent() == target && row > first.row() && row <= last.row()) {
            const int split = row - first.row();
            ranges.emplace_back(getIndex(first), getIndex(group.at(split - 1)));
            ranges.emplace_back(getIndex(group.at(split)), getIndex(last));
        }
        else {
            ranges.emplace_back(getIndex(first), getIndex(last));
        }
        crossedParent |= first.parent() != target;
    }

    return ranges;
}

struct SplitParent
{
    PlaylistItem* source;
    PlaylistItem* target;
    int firstRow{0};
    int finalRow{0};
    std::vector<PlaylistItem*> children;
};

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
                             ScriptContextService* scriptContext, SignalThrottler* resetThrottler, QObject* parent)
    : TreeModelBase{parent}
    , m_root{std::make_unique<PlaylistItem>()}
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
    , m_defaultTrackHeight{0}
    , m_lastDisplayIndex{-1}
    , m_prefetchIndex{-1}
    , m_prefetchStop{std::nostopstate}
    , m_populationGeneration{0}
    , m_playlistLoaded{false}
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
        const auto appearance  = value.value<TrackEditorAppearance>();
        const bool sizeChanged = appearance.loveHeartSize != m_editorAppearance.loveHeartSize
                              || appearance.starRatingSize != m_editorAppearance.starRatingSize;
        m_editorAppearance     = appearance;
        if(sizeChanged && m_columns.empty() && m_currentPreset.track.rowHeight <= 0) {
            clearDeferredTracks();
            m_heightOverrides.clear();
            sampleTrackHeight();
        }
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
        Utils::recursiveDataChanged(this, {}, {Qt::FontRole});
    });
    m_settings->subscribe<Settings::Gui::IconTheme>(
        this, [this] { Utils::recursiveDataChanged(this, {}, {Qt::DecorationRole, Qt::SizeHintRole}); });

    QObject::connect(this, &PlaylistModel::playlistLoaded, this, [this] {
        if(m_currentPlaylist) {
            qCDebug(PLAYLIST_MODEL_TRACE)
                << "Playlist loaded:" << "playlist=" << m_currentPlaylist->name() << "tracks=" << loadedTrackCount()
                << "elapsedMs=" << m_loadTimer.elapsed().count();
        }
    });

    QObject::connect(&m_populator, &PlaylistPopulator::populationFinished, this, [this](uint64_t generation) {
        if(generation != m_populationGeneration) {
            return;
        }
        m_playlistLoaded = true;
        syncPlayingTrackIndex();
        syncStopAtTrackIndex();

        if(m_currentPlaylist && m_playingTrack.playlistId == m_currentPlaylist->id()
           && m_playingTrack.indexInPlaylist >= 0) {
            refreshPlaybackRows({m_playingTrack.indexInPlaylist});
        }

        Q_EMIT playlistLoaded();

        flushPendingScriptChanges();
    });

    QObject::connect(m_scriptSubscription, &ScriptSubscription::changed, this,
                     [this, resetThrottler](const ScriptChanges& changes) {
                         // A queued reset will evaluate the new playlist with a fresh script snapshot
                         if(!resetThrottler->isPending()) {
                             refreshScriptData(changes);
                         }
                     });

    QObject::connect(&m_populator, &PlaylistPopulator::populated, this,
                     [this](PendingDataPtr data) { populateModel(std::move(*data)); });
    QObject::connect(&m_populator, &PlaylistPopulator::populatedTrackGroup, this, [this](PendingDataPtr data) {
        const auto generation = data->generation;
        populateTrackGroup(std::move(*data));
        if(generation == m_populationGeneration) {
            m_pendingTrackGroups.pop_front();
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
    m_prefetchStop.request_stop();
    m_populator.closeThread();
    m_populatorThread.quit();
    m_populatorThread.wait();
}

QModelIndex PlaylistModel::index(int row, int column, const QModelIndex& parent) const
{
    if(!hasIndex(row, column, parent)) {
        return {};
    }
    return createRowIndex(row, column, itemForIndex(parent));
}

QModelIndex PlaylistModel::parent(const QModelIndex& index) const
{
    return indexOfItem(rowParent(index));
}

int PlaylistModel::rowCount(const QModelIndex& parent) const
{
    if(parent.column() > 0) {
        return 0;
    }

    if(!m_virtualTracks.empty() && m_groups.empty()) {
        return parent.isValid() ? 0 : static_cast<int>(m_virtualTracks.size());
    }

    auto* item = itemForIndex(parent);
    if(!item) {
        return 0;
    }
    return m_groups.empty() ? item->childCount() : m_groups.at(item).count;
}

std::vector<TreeLayoutProvider::RowRange> PlaylistModel::treeRowRanges(int heightRole, const RangeStart& start) const
{
    if(heightRole != PlaylistItem::UniformHeightKey || m_virtualTracks.empty()) {
        return {};
    }

    auto* startParent = itemForIndex(start.parent);
    if(!startParent || start.row >= rowCount(start.parent)) {
        return {};
    }

    const bool automatic = m_currentPreset.track.rowHeight <= 0;
    const int key        = uniformHeightKey(PlaylistItem::Track, m_defaultTrackHeight, automatic);

    std::vector<std::pair<int, int>> exceptions;
    for(const auto& [id, measurement] : m_heightOverrides) {
        const int row = measurement.position;
        if(row >= 0 && std::cmp_less(row, m_virtualTracks.size()) && m_virtualTracks[row].entryId == id) {
            exceptions.emplace_back(row, uniformHeightKey(PlaylistItem::Track, measurement.height, automatic));
        }
    }

    for(const auto& [id, item] : m_nodes) {
        if(item.type() != PlaylistItem::Track) {
            continue;
        }

        const auto& track = std::get<PlaylistTrackItem>(item.data());
        if(track.text().deferred()) {
            continue;
        }

        const int trackKey = trackHeightKey(track);
        if(trackKey == key) {
            continue;
        }

        const int row = track.index();
        // A preload batch can have stored items beyond the current insert notification
        if(std::cmp_greater_equal(row, m_virtualTracks.size())) {
            continue;
        }

        if(row < 0 || m_virtualTracks[row].entryId != id) {
            return {};
        }
        exceptions.emplace_back(row, trackKey);
    }
    std::ranges::sort(exceptions);

    auto next = exceptions.begin();

    std::vector<RowRange> ranges;
    ranges.reserve(m_groups.size() + m_runs.size() + (2 * exceptions.size()) + 1);

    int position{start.position};
    const auto appendTracks = [&](PlaylistItem* parent, int parentPosition, int level, int row, int first, int count) {
        const int end = first + count;
        while(next != exceptions.end() && next->first < first) {
            ++next;
        }
        while(first < end) {
            int size{end - first};
            int heightKey{key};
            if(next != exceptions.end() && next->first < end) {
                if(next->first == first) {
                    heightKey = next->second;
                    ++next;
                    size = 1;
                }
                else {
                    size = next->first - first;
                }
            }
            ranges.push_back({.index       = createRowIndex(row, 0, parent),
                              .first       = position,
                              .parent      = parentPosition,
                              .level       = level,
                              .descendants = 0,
                              .heightKey   = heightKey,
                              .count       = size});
            position += size;
            first += size;
            row += size;
        }
    };

    if(m_groups.empty()) {
        appendTracks(rootItem(), -1, 0, start.row, start.row, static_cast<int>(m_virtualTracks.size()) - start.row);
        return ranges;
    }

    const auto appendGroup = [&](auto&& self, PlaylistItem* parent, int parentPosition) -> void {
        const auto& group  = m_groups.at(parent);
        const int firstRow = parent == startParent ? start.row : 0;
        const auto begin   = std::ranges::lower_bound(group.blocks, firstRow, {}, &GroupRows::Block::row);
        for(size_t i = begin - group.blocks.begin(); i < group.blocks.size(); ++i) {
            const auto& block = group.blocks[i];
            if(auto* header = block.header) {
                const auto offset = ranges.size();
                const int branch  = position++;
                const auto& data  = std::get<PlaylistContainerItem>(header->data());
                ranges.push_back({.index       = indexOfItem(header),
                                  .first       = branch,
                                  .parent      = parentPosition,
                                  .level       = group.depth,
                                  .descendants = 0,
                                  .heightKey   = uniformHeightKey(header->type(), data.height()),
                                  .count       = 1});
                self(self, header, branch);
                ranges[offset].descendants = position - branch - 1;
            }
            else {
                const int end = i + 1 < group.blocks.size() ? group.blocks[i + 1].row : group.count;
                appendTracks(parent, parentPosition, group.depth, block.row, block.first, end - block.row);
            }
        }
    };
    appendGroup(appendGroup, startParent, start.parentPosition);
    return ranges;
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

    if(role == Qt::TextAlignmentRole) {
        return QVariant{Qt::AlignVCenter | columnAlignment(index.column())};
    }
    if(role == PlaylistItem::SingleColumnMode) {
        return m_columns.empty();
    }

    if(const int position = virtualPosition(index); position >= 0) {
        const auto& track = m_virtualTracks[position];
        switch(role) {
            case PlaylistItem::Type:
                return PlaylistItem::Track;
            case PlaylistItem::Index:
                return position;
            case PlaylistItem::TrackId:
                return track.track.id();
            case PlaylistItem::ItemData:
                return QVariant::fromValue(track);
            case PlaylistItem::BaseKey:
                return track.entryId.toRfc4122();
            default:
                break;
        }

        if(const auto* item = storedItem(track.entryId)) {
            return trackData(item, index, role);
        }

        switch(role) {
            case PlaylistItem::UniformHeightKey:
                return uniformHeightKey(PlaylistItem::Track, deferredTrackHeight(track.entryId),
                                        m_currentPreset.track.rowHeight <= 0);
            case PlaylistItem::UsesStyleBaseHeight:
                return m_currentPreset.track.rowHeight <= 0;
            case Qt::SizeHintRole:
                return QSize{0, deferredTrackHeight(track.entryId)};
            default:
                break;
        }

        const auto row = createVirtualItem(position);
        return trackData(&row, index, role);
    }

    auto* item                        = itemForIndex(index);
    const PlaylistItem::ItemType type = item->type();
    if(role == PlaylistItem::Type) {
        return type;
    }
    if(role == PlaylistItem::BaseKey) {
        return item->baseKey();
    }

    switch(type) {
        case PlaylistItem::Track:
            return trackData(item, index, role);
        case PlaylistItem::Header:
        case PlaylistItem::Subheader:
            return headerData(item, index.column(), role);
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
    return PlaylistMimeData::create(indexes, m_id, m_currentPlaylist);
}

bool PlaylistModel::dropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column,
                                 const QModelIndex& parent)
{
    if(!canDropMimeData(data, action, row, column, parent)) {
        return false;
    }

    const int dropIndex = determineDropIndex(this, parent, row);
    const auto indexes  = action == Qt::MoveAction
                            ? PlaylistMimeData::restoreIndexes(data, this, m_id, m_currentPlaylist)
                            : std::nullopt;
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
    if(!m_virtualTracks.empty() && operation.size() == 1 && operation.front().tracksToMove.size() == 1) {
        const auto& group = operation.front();
        const auto range  = group.tracksToMove.front();
        const int target  = group.index;
        if(moveVirtualTracks(range, target)) {
            const bool down = target > range.last;
            const int first = down ? target - range.count() : target;
            return {{.index        = down ? range.first : range.last + 1,
                     .tracksToMove = {{.first = first, .last = first + range.count() - 1}}}};
        }
    }

    materialiseVirtualRows();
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
    Utils::recursiveDataChanged(this, {}, {Qt::BackgroundRole});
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

void PlaylistModel::reset(PlaylistTrackList tracks)
{
    m_loadTimer.reset();
    m_populator.stopThread();
    ++m_populationGeneration;
    cancelPrefetch();
    m_textCache.reset(playlistFont());
    m_pendingTrackGroups.clear();
    m_pendingScriptChanges.clear();
    m_metadataEditable.clear();

    m_playlistLoaded = false;
    m_resetting      = true;
    Q_EMIT playlistLoading();

    if(tracks.empty()) {
        beginResetModel();
        clearRows();
        endResetModel();

        m_resetting      = false;
        m_playlistLoaded = true;
        syncPlayingTrackIndex();
        syncStopAtTrackIndex();
        Q_EMIT playlistLoaded();
        return;
    }

    applyPlayingTrackOverlay(tracks);
    QMetaObject::invokeMethod(&m_populator,
                              [populator = &m_populator, request = populationRequest(),
                               tracks = std::move(tracks)] mutable { populator->run(request, std::move(tracks)); });
}

void PlaylistModel::reset(const PlaylistPreset& preset, const PlaylistColumnList& columns, Playlist* playlist,
                          PlaylistTrackList tracks)
{
    // Keep the displayed rows and their layout together until the first batch arrives
    m_pendingLayout   = PendingLayout{.preset = preset.isValid() ? preset : m_currentPreset, .columns = columns};
    m_currentPlaylist = playlist;
    reset(std::move(tracks));
}

void PlaylistModel::reset(const PlaylistPreset& preset, const PlaylistColumnList& columns, Playlist* playlist)
{
    reset(preset, columns, playlist, playlist ? playlist->playlistTracks() : PlaylistTrackList{});
}

void PlaylistModel::prefetchTrackText()
{
    m_displayEvaluator.reset();

    const int index = std::exchange(m_lastDisplayIndex, -1);
    if(index < 0 || m_resetting || (m_prefetchIndex >= 0 && std::abs(index - m_prefetchIndex) < PrefetchRadius / 2)) {
        return;
    }

    m_prefetchStop.request_stop();
    m_prefetchIndex = index;
    std::erase_if(m_displayTracks,
                  [index](const auto& entry) { return std::abs(entry.second.index() - index) > 2 * PrefetchRadius; });

    std::unordered_map<UId, PlaylistTrackItem, UId::UIdHash> tracks;
    const auto addTrack = [&](int row, const UId& key) {
        if(m_displayTracks.contains(key)) {
            return;
        }

        if(const auto* item = storedItem(key)) {
            const auto& track = std::get<PlaylistTrackItem>(item->data());
            if(track.text().deferred()) {
                tracks.emplace(key, track);
            }
        }
        else if(!m_virtualTracks.empty()) {
            tracks.try_emplace(key, m_virtualTracks[row], m_runs.empty() ? 0 : trackRun(row).depth,
                               m_currentPreset.track.rowHeight);
        }
    };

    const int first = std::max(0, index - PrefetchRadius);
    const int last  = index + PrefetchRadius;
    for(int row{first}; row <= last && std::cmp_less(row, m_virtualTracks.size()); ++row) {
        addTrack(row, m_virtualTracks[row].entryId);
    }
    for(auto it = m_trackIndexes.lower_bound(first); it != m_trackIndexes.end() && it->first <= last; ++it) {
        addTrack(it->first, it->second);
    }

    if(tracks.empty()) {
        return;
    }

    m_prefetchStop = std::stop_source{};
    QMetaObject::invokeMethod(&m_populator, [this, token = m_prefetchStop.get_token(), request = scriptRequest(),
                                             tracks = std::move(tracks)] mutable {
        if(token.stop_requested()) {
            return;
        }

        PlaylistTrackEvaluator evaluator;
        evaluator.prepareTrackScripts(request);
        for(auto& track : tracks | std::views::values) {
            if(token.stop_requested()) {
                return;
            }
            evaluator.formatTrack(track, track.index());
        }
        QMetaObject::invokeMethod(this, [this, token, tracks = std::move(tracks)] mutable {
            if(!token.stop_requested()) {
                for(const auto& [key, track] : tracks) {
                    if(!m_displayTracks.contains(key)) {
                        measureDeferredTrack(key, track);
                    }
                }
                m_displayTracks.merge(tracks);
            }
        });
    });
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
    if(!m_virtualTracks.empty()) {
        const int count    = static_cast<int>(m_virtualTracks.size());
        const bool end     = index < 0 || index >= count;
        const int position = end ? count - 1 : index;
        if(!m_runs.empty()) {
            const auto& run = trackRun(position);
            const int row   = run.row + position - run.first;
            return {.index = createRowIndex(row, 0, run.parent), .endOfPlaylist = end};
        }
        return {.index = createRowIndex(position, 0, rootItem()), .endOfPlaylist = end};
    }

    if(m_trackIndexes.empty()) {
        return {};
    }

    if(const auto it = m_trackIndexes.find(index); it != m_trackIndexes.end()) {
        if(const auto* item = storedItem(it->second)) {
            return {.index = indexOfItem(item), .endOfPlaylist = false};
        }
    }

    if(const auto* last = storedItem(m_trackIndexes.rbegin()->second)) {
        return {.index = indexOfItem(last), .endOfPlaylist = true};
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
    if(!m_virtualTracks.empty()) {
        const int row = m_currentPlaylist ? m_currentPlaylist->indexOfTrackEntry(entryId) : -1;
        if(row >= 0 && std::cmp_less(row, m_virtualTracks.size()) && m_virtualTracks[row].entryId == entryId) {
            return row;
        }
        // The playlist can already have changed while the model is applying a patch
        const auto it = std::ranges::find(m_virtualTracks, entryId, &PlaylistTrack::entryId);
        return it == m_virtualTracks.end() ? -1 : static_cast<int>(it - m_virtualTracks.begin());
    }

    const auto* item = storedTrackEntry(entryId);
    return item ? item->index() : -1;
}

QModelIndex PlaylistModel::indexAtTrackEntry(const UId& entryId) const
{
    if(!m_virtualTracks.empty()) {
        return indexAtPlaylistIndex(playlistIndexForTrackEntry(entryId));
    }
    return indexOfItem(storedTrackEntry(entryId));
}

QModelIndexList PlaylistModel::indexesOfTrackId(int id)
{
    if(!m_virtualTracks.empty()) {
        if(m_virtualTrackIds.empty()) {
            for(const auto& track : m_virtualTracks) {
                m_virtualTrackIds[track.track.id()].push_back(track.indexInPlaylist);
            }
        }

        QModelIndexList result;
        if(const auto it = m_virtualTrackIds.find(id); it != m_virtualTrackIds.end()) {
            for(const int row : it->second) {
                result.push_back(indexAtPlaylistIndex(row));
            }
        }
        return result;
    }

    QModelIndexList indexes;
    if(const auto it = m_trackParents.find(id); it != m_trackParents.end()) {
        for(const auto& key : it->second) {
            if(const auto index = indexOfItem(storedItem(key)); index.isValid()) {
                indexes.emplace_back(index);
            }
        }
    }
    return indexes;
}

void PlaylistModel::insertTracks(const TrackGroups& tracks)
{
    if(m_currentPlaylist) {
        queueTrackGroup(tracks, {});
    }
}

void PlaylistModel::updateTracks(const std::vector<int>& indexes)
{
    if(!m_currentPlaylist) {
        return;
    }

    std::vector<int> replacedRows;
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
            if(indexAtPlaylistIndex(*it).isValid()) {
                replacedRows.push_back(*it);
                if(const auto track = m_currentPlaylist->playlistTrack(*it)) {
                    groups[first].emplace_back(track.value());
                }
            }
        }

        startOfSequence = endOfSequence;
    }

    queueTrackGroup(groups, std::move(replacedRows));
}

void PlaylistModel::refreshMovedTracks(std::vector<int> indexes)
{
    // Uncached virtual rows will be evaluated at their new position when needed
    if(!m_virtualTracks.empty()) {
        std::erase_if(indexes, [this](int index) {
            return index >= PlaylistTrackEvaluator::InitialTrackRows && std::cmp_less(index, m_virtualTracks.size())
                && !m_nodes.contains(m_virtualTracks[index].entryId);
        });
    }
    if(!indexes.empty()) {
        std::ranges::sort(indexes);
        indexes.erase(std::ranges::unique(indexes).begin(), indexes.end());
        refreshTracks(indexes);
    }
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
                displayTrack->track = m_playingTrack.track;
            }
            if(m_virtualTracks.empty()) {
                items.emplace(*displayTrack, *itemForIndex(modelIndex));
            }
            else {
                items.emplace(*displayTrack, virtualItem(index));
            }
        }
    }

    QMetaObject::invokeMethod(&m_populator,
                              [populator = &m_populator, request = populationRequest(), columns,
                               items = std::move(items)] { populator->updateTracks(request, columns, items); });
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
        indexes.reserve(loadedTrackCount());
        for(const auto& track : m_virtualTracks) {
            indexes.push_back(track.indexInPlaylist);
        }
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
    materialiseVirtualRows();
    tracksAboutToBeChanged();

    removePlaylistRows(optimiseSelection(this, indexes));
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
    if(std::exchange(m_headerText, std::move(text)) != m_headerText && !m_resetting) {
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

    clearDeferredTracks();
    m_heightOverrides.clear();

    beginRemoveColumns({}, column, column);

    m_columns.erase(m_columns.cbegin() + column);
    if(std::cmp_less(column, m_columnSizes.size())) {
        m_columnSizes.erase(m_columnSizes.cbegin() + column);
    }
    resetColumnAlignment(column);
    updateScriptDependencies();

    for(auto& node : m_nodes | std::views::values) {
        node.removeColumn(column);
    }
    sampleTrackHeight();

    endRemoveColumns();
    return true;
}

TrackGroups PlaylistModel::saveTrackGroups(const QModelIndexList& indexes)
{
    TrackGroups result;

    const auto groups = Utils::getIndexRanges(indexes);
    for(const auto& group : groups) {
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

    TreeModelBase::invalidateData();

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
    if(playlistColumn.isArtwork() || playlistColumn.field == QLatin1StringView{Constants::PlayingIcon}) {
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
    if(index.data(PlaylistItem::Type).toInt() != PlaylistItem::Track) {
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
    const int id = index.data(PlaylistItem::TrackId).toInt();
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
    if(!index.isValid()) {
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

void PlaylistModel::applyPlayingTrackOverlay(PlaylistTrackList& tracks) const
{
    if(!m_playingTrack.track.isRemote()) {
        return;
    }

    for(size_t i{0}; i < tracks.size(); ++i) {
        auto& track = tracks.at(i);

        const int index = track.indexInPlaylist >= 0 ? track.indexInPlaylist : static_cast<int>(i);
        if(playingTrackMatchesPlaylistTrack(track, index)) {
            track.track = m_playingTrack.track;
        }
    }
}

PlaylistPopulationRequest PlaylistModel::populationRequest()
{
    auto request{scriptRequest(m_pendingLayout ? &*m_pendingLayout : nullptr)};
    request.stopToken = m_populator.prepareWork();
    return request;
}

PlaylistPopulationRequest PlaylistModel::scriptRequest(const PendingLayout* layout) const
{
    Q_ASSERT(QThread::currentThread() == thread());

    PlaylistPopulationRequest request;
    request.generation     = m_populationGeneration;
    request.playlistId     = m_currentPlaylist ? m_currentPlaylist->id() : UId{};
    request.trackCount     = m_currentPlaylist ? m_currentPlaylist->trackCount() : 0;
    request.preset         = layout ? layout->preset : m_currentPreset;
    request.columns        = layout ? layout->columns : m_columns;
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

void PlaylistModel::cancelPrefetch()
{
    m_prefetchStop.request_stop();
    m_prefetchIndex    = -1;
    m_lastDisplayIndex = -1;
    m_displayEvaluator.reset();
}

void PlaylistModel::clearDeferredTracks()
{
    cancelPrefetch();
    m_displayTracks.clear();
    m_pendingHeights.clear();
}

bool PlaylistModel::invalidateDeferredTrack(const UId& key)
{
    m_pendingHeights.erase(key);
    const bool measured = m_heightOverrides.erase(key) > 0;
    return m_displayTracks.erase(key) > 0 || measured;
}

void PlaylistModel::sampleTrackHeight()
{
    // Automatic heights are offsets from the style's single-line height
    m_defaultTrackHeight = std::max(0, m_currentPreset.track.rowHeight);
    if(m_defaultTrackHeight > 0) {
        return;
    }

    std::map<int, int> counts;
    int mostCommon{0};
    const int count = std::min(PlaylistTrackEvaluator::InitialTrackRows, static_cast<int>(loadedTrackCount()));
    auto index      = m_trackIndexes.cbegin();
    for(int row{0}; row < count; ++row) {
        const auto& key  = m_virtualTracks.empty() ? (index++)->second : m_virtualTracks[row].entryId;
        const auto* item = storedItem(key);
        if(!item) {
            continue;
        }

        const auto& track = std::get<PlaylistTrackItem>(item->data());
        if(track.text().deferred()) {
            continue;
        }

        const int height
            = track.heightWithInlineEditors(m_editorAppearance.loveHeartSize, m_editorAppearance.starRatingSize);
        if(const int frequency = ++counts[height]; frequency > mostCommon) {
            mostCommon           = frequency;
            m_defaultTrackHeight = height;
        }
    }
}

int PlaylistModel::deferredTrackHeight(const UId& key) const
{
    if(const auto it = m_heightOverrides.find(key); it != m_heightOverrides.end()) {
        return it->second.height;
    }
    return m_defaultTrackHeight;
}

void PlaylistModel::measureDeferredTrack(const UId& key, const PlaylistTrackItem& track) const
{
    if(track.rowHeight() > 0 || m_resetting) {
        return;
    }

    const int height
        = track.heightWithInlineEditors(m_editorAppearance.loveHeartSize, m_editorAppearance.starRatingSize);
    if(height == deferredTrackHeight(key)) {
        m_pendingHeights.erase(key);
        return;
    }

    // A display role lookup may be inside paintEvent: publish corrections together afterwards
    if(m_pendingHeights.empty()) {
        QTimer::singleShot(0, this, &PlaylistModel::applyPendingHeights);
    }
    m_pendingHeights.insert_or_assign(key, RowHeight{.position = track.index(), .height = height});
}

void PlaylistModel::applyPendingHeights()
{
    QModelIndexList changed;
    for(const auto& [key, measurement] : m_pendingHeights) {
        QModelIndex index;
        if(!m_virtualTracks.empty()) {
            const int row = measurement.position;
            if(row < 0 || std::cmp_greater_equal(row, m_virtualTracks.size()) || m_virtualTracks[row].entryId != key) {
                continue;
            }
            index = indexAtPlaylistIndex(row);
        }
        else {
            index = indexOfItem(storedItem(key));
        }
        if(!index.isValid()) {
            continue;
        }

        if(measurement.height == m_defaultTrackHeight) {
            m_heightOverrides.erase(key);
        }
        else {
            m_heightOverrides.insert_or_assign(key, measurement);
        }
        changed.push_back(index);
    }

    m_pendingHeights.clear();

    const auto groups = Utils::getIndexRanges(changed);
    for(const auto& group : groups) {
        Q_EMIT dataChanged(group.front(), rightIndex(group.back()), {Qt::SizeHintRole, PlaylistItem::UniformHeightKey});
    }
}

const PlaylistTrackItem& PlaylistModel::displayTrack(const PlaylistItem& item) const
{
    const auto& track = std::get<PlaylistTrackItem>(item.data());
    if(track.rowHeight() > 0 || track.text().deferred()) {
        m_lastDisplayIndex = item.index();
    }
    if(!track.text().deferred()) {
        return track;
    }

    if(const auto it = m_displayTracks.find(item.key()); it != m_displayTracks.end()) {
        return it->second;
    }

    // A jump can outrun prefetch
    // Share one snapshot and parser across misses in this paint
    if(!m_displayEvaluator) {
        m_displayEvaluator.emplace().prepareTrackScripts(scriptRequest());
    }
    // Tooltips and other model clients can request text without a subsequent paint
    if(m_displayTracks.size() >= 8UL * PrefetchRadius) {
        m_displayTracks.clear();
    }
    auto& result = m_displayTracks.emplace(item.key(), track).first->second;
    m_displayEvaluator->formatTrack(result, item.index());
    measureDeferredTrack(item.key(), result);
    return result;
}

const PlaylistModel::GroupRows::Block& PlaylistModel::GroupRows::block(int row) const
{
    if(blocks.size() == 1) {
        return blocks.front();
    }
    return *std::prev(std::ranges::upper_bound(blocks, row, {}, &Block::row));
}

PlaylistItem* PlaylistModel::rootItem() const
{
    return m_root.get();
}

QModelIndex PlaylistModel::createRowIndex(int row, int column, const PlaylistItem* parent) const
{
    // A row keeps the same index when an edit materialises its item
    return createIndex(row, column, parent == rootItem() ? nullptr : parent);
}

PlaylistItem* PlaylistModel::rowParent(const QModelIndex& index) const
{
    return index.internalPointer() ? static_cast<PlaylistItem*>(index.internalPointer()) : rootItem();
}

int PlaylistModel::virtualPosition(const QModelIndex& index) const
{
    if(m_virtualTracks.empty() || !index.isValid()) {
        return -1;
    }
    if(m_groups.empty()) {
        return index.row();
    }
    const auto& block = m_groups.at(rowParent(index)).block(index.row());
    return block.header ? -1 : block.first + index.row() - block.row;
}

const PlaylistModel::TrackRun& PlaylistModel::trackRun(int position) const
{
    return *std::prev(std::ranges::upper_bound(m_runs, position, {}, &TrackRun::first));
}

PlaylistItem* PlaylistModel::itemForIndex(const QModelIndex& index) const
{
    if(!index.isValid()) {
        return rootItem();
    }
    auto* parent = rowParent(index);
    return m_groups.empty() ? parent->child(index.row()) : m_groups.at(parent).block(index.row()).header;
}

QModelIndex PlaylistModel::indexOfItem(const PlaylistItem* item) const
{
    if(!item || item == rootItem()) {
        return {};
    }
    return createRowIndex(item->row(), 0, item->parent());
}

const PlaylistItem* PlaylistModel::storedItem(const UId& key) const
{
    const auto it = m_nodes.find(key);
    return it == m_nodes.end() ? nullptr : &it->second;
}

const PlaylistItem* PlaylistModel::storedTrackEntry(const UId& entryId) const
{
    const auto it = m_trackEntryIndexes.find(entryId);
    return it == m_trackEntryIndexes.end() ? nullptr : storedItem(it->second);
}

PlaylistItem PlaylistModel::virtualItem(int row) const
{
    if(const auto* item = storedItem(m_virtualTracks[row].entryId)) {
        return *item;
    }
    return createVirtualItem(row);
}

PlaylistItem PlaylistModel::createVirtualItem(int row) const
{
    const auto& track = m_virtualTracks[row];
    PlaylistTrackItem deferred{track, m_runs.empty() ? 0 : trackRun(row).depth, m_currentPreset.track.rowHeight};
    deferred.setText(PlaylistTrackText::deferredText());

    PlaylistItem item{PlaylistItem::Track, std::move(deferred), nullptr};
    item.setKey(track.entryId);
    item.setBaseKey(track.entryId.toRfc4122());
    return item;
}

void PlaylistModel::updateVirtualTrack(const PlaylistItem& item, const std::set<int>& columns)
{
    const int row = item.index();
    if(row < 0 || std::cmp_greater_equal(row, m_virtualTracks.size())) {
        return;
    }

    auto& track = m_virtualTracks[row];
    if(track.entryId != item.key()) {
        return;
    }

    auto current = virtualItem(row);
    auto merged  = mergeUpdatedItemData(current.data(), item.data(), columns);
    if(!invalidateDeferredTrack(item.key()) && sameItemData(current.data(), merged)) {
        return;
    }

    const auto& updated = std::get<PlaylistTrackItem>(merged);
    if(track.track.id() != updated.track().track.id()) {
        m_virtualTrackIds.clear();
    }
    m_metadataEditable.erase(track.track.id());
    track.track = updated.track().track;

    if(updated.text().deferred() && updated.playingIcon() == ScriptPlayingIcon::None) {
        m_nodes.erase(item.key());
    }
    else {
        current.data() = std::move(merged);
        m_nodes.insert_or_assign(item.key(), std::move(current));
    }

    const auto index = indexAtPlaylistIndex(row);
    Q_EMIT dataChanged(index, rightIndex(index), playlistTrackChangedRoles());
}

size_t PlaylistModel::loadedTrackCount() const
{
    return m_virtualTracks.empty() ? m_trackIndexes.size() : m_virtualTracks.size();
}

void PlaylistModel::clearRows()
{
    if(m_pendingLayout) {
        m_currentPreset = std::move(m_pendingLayout->preset);
        m_columns       = std::move(m_pendingLayout->columns);
        m_pendingLayout.reset();
        m_headerCoverProvider->setSourcePreference(m_currentPreset.header.coverSource);
        m_columnCoverProvider->setSourcePreference(m_currentPreset.columnCoverSource);
        updateScriptDependencies();
        updateHeader(m_currentPlaylist);
    }

    clearDeferredTracks();
    m_root               = std::make_unique<PlaylistItem>();
    m_defaultTrackHeight = std::max(0, m_currentPreset.track.rowHeight);
    m_heightOverrides.clear();
    m_groups.clear();
    m_runs.clear();
    m_virtualTracks = {};
    m_virtualTrackIds.clear();
    m_nodes.clear();
    m_trackParents.clear();
    m_trackIndexes.clear();
    m_trackEntryIndexes.clear();
}

void PlaylistModel::appendGroups(PendingData& data)
{
    m_groups.reserve(m_groups.size() + data.containerOrder.size());
    m_runs.reserve(m_runs.size() + data.containerOrder.size());

    std::unordered_map<UId, int, UId::UIdHash> additions;
    if(!m_resetting) {
        for(const auto* parent = m_runs.back().parent; parent; parent = parent->parent()) {
            additions.emplace(parent->key(), 0);
        }
        for(const auto& block : data.blocks) {
            if(const auto it = additions.find(block.parent); it != additions.end()) {
                it->second += block.count;
            }
        }
        m_virtualTracks.reserve(data.virtualTracks.size());
    }

    bool inserting{false};
    for(const auto& block : data.blocks) {
        auto* parent = block.parent.isNull() ? rootItem() : &m_nodes.at(block.parent);
        auto& group  = m_groups.at(parent);
        if(const auto it = additions.find(block.parent); it != additions.end()) {
            if(inserting) {
                m_virtualTrackIds.clear();
                endInsertRows();
            }
            beginInsertRows(indexOfItem(parent), group.count, group.count + it->second - 1);
            inserting = true;
            additions.erase(it);
        }

        if(block.header.isValid()) {
            auto* header = &m_nodes.at(block.header);
            header->setParent(parent, group.count);
            group.blocks.push_back({group.count, -1, header});
            m_groups[header].depth = group.depth + 1;
        }
        else {
            group.blocks.push_back({.row = group.count, .first = block.first, .header = nullptr});
            m_runs.push_back({.parent = parent, .first = block.first, .row = group.count, .depth = group.depth});
            if(!m_resetting) {
                const auto first = std::make_move_iterator(data.virtualTracks.begin() + block.first);
                m_virtualTracks.insert(m_virtualTracks.end(), first, first + block.count);
            }
        }
        group.count += block.count;
    }

    if(inserting) {
        m_virtualTrackIds.clear();
        endInsertRows();
    }
}

void PlaylistModel::populateVirtualRows(PendingData data)
{
    const bool grouped = !data.blocks.empty();
    if(m_resetting) {
        beginResetModel();
        clearRows();
        m_virtualTracks = std::move(data.virtualTracks);
        m_nodes         = std::move(data.items);
        sampleTrackHeight();
        if(grouped) {
            m_groups.try_emplace(rootItem());
        }
    }
    else {
        if(m_virtualTracks.empty()) {
            reset(m_currentPlaylist->playlistTracks());
            return;
        }
        if(!grouped) {
            const int first = rowCount({});
            beginInsertRows({}, first, static_cast<int>(data.virtualTracks.size()) - 1);
        }

        m_nodes.merge(data.items);

        if(!grouped) {
            std::ranges::move(m_virtualTracks, data.virtualTracks.begin());
            m_virtualTracks = std::move(data.virtualTracks);
        }
    }

    m_virtualTrackIds.clear();

    if(grouped) {
        appendGroups(data);
    }

    if(m_resetting) {
        endResetModel();
        m_resetting = false;
    }
    else if(!grouped) {
        endInsertRows();
    }

    updateModel(std::move(data.updatedItems));
}

PlaylistItem* PlaylistModel::insertVirtualHeader(PlaylistItem* original, int row)
{
    auto* parent = original->parent();
    auto& group  = m_groups.at(parent);

    beginInsertRows(indexOfItem(parent), row, row);

    auto* header           = cloneParent(m_nodes, original);
    m_groups[header].depth = group.depth + 1;
    group.blocks.insert(group.blocks.begin() + row, {.row = row, .first = -1, .header = header});
    ++group.count;
    for(int i{row}; i < group.count; ++i) {
        group.blocks[i].row = i;
        group.blocks[i].header->setParent(parent, i);
    }

    endInsertRows();
    return header;
}

void PlaylistModel::removeVirtualHeader(PlaylistItem* header)
{
    auto* parent = header->parent();
    auto& group  = m_groups.at(parent);

    const int row = header->row();
    beginRemoveRows(indexOfItem(parent), row, row);

    group.blocks.erase(group.blocks.begin() + row);
    --group.count;
    for(int i{row}; i < group.count; ++i) {
        group.blocks[i].row = i;
        group.blocks[i].header->setParent(parent, i);
    }
    m_groups.erase(header);
    m_nodes.erase(header->key());

    endRemoveRows();
}

void PlaylistModel::updateVirtualRuns(PlaylistItem* parent, bool emptiedGroup)
{
    const auto& siblings = m_groups.at(parent);
    const auto start
        = std::ranges::find_if(m_runs, [parent](const auto& run) { return run.parent->parent() == parent; });
    const auto end
        = std::find_if(start, m_runs.end(), [parent](const auto& run) { return run.parent->parent() != parent; });

    int position{start->first};
    const auto offset   = start - m_runs.begin();
    const auto oldCount = end - start;
    const int newCount  = siblings.count - (emptiedGroup ? 1 : 0);
    if(oldCount < newCount) {
        m_runs.insert(end, newCount - oldCount, TrackRun{});
    }
    else if(oldCount > newCount) {
        m_runs.erase(start + newCount, end);
    }

    auto run = m_runs.begin() + offset;
    for(const auto& block : siblings.blocks) {
        auto& group = m_groups.at(block.header);
        if(group.count == 0) {
            group.blocks.clear();
            continue;
        }
        group.blocks.resize(1);
        group.blocks.front() = {.row = 0, .first = position, .header = nullptr};
        *run++               = {.parent = block.header, .first = position, .row = 0, .depth = group.depth};
        position += group.count;
    }
}

void PlaylistModel::moveVirtualRows(PlaylistItem* source, int row, int count, PlaylistItem* destination, int drop)
{
    if(!beginMoveRows(indexOfItem(source), row, row + count - 1, indexOfItem(destination), drop)) {
        return;
    }

    const int first = virtualPosition(createRowIndex(row, 0, source));
    int finalIndex  = first + (drop - row) - (drop > row ? count : 0);
    if(source != destination) {
        auto& from = m_groups.at(source);
        auto& to   = m_groups.at(destination);
        from.count -= count;
        to.count += count;

        updateVirtualRuns(source->parent(), from.count == 0);
        finalIndex = to.blocks.front().first + drop;
    }

    if(first != finalIndex) {
        const int begin  = std::min(first, finalIndex);
        const int end    = std::max(first, finalIndex) + count;
        const int middle = first < finalIndex ? first + count : first;
        std::rotate(m_virtualTracks.begin() + begin, m_virtualTracks.begin() + middle, m_virtualTracks.begin() + end);

        m_virtualTrackIds.clear();
        cancelPrefetch();

        for(int index{begin}; index < end; ++index) {
            auto& track           = m_virtualTracks[index];
            track.indexInPlaylist = index;
            invalidateDeferredTrack(track.entryId);
            if(const auto it = m_nodes.find(track.entryId); it != m_nodes.end()) {
                it->second.setIndex(index);
            }
        }
    }

    endMoveRows();
}

bool PlaylistModel::moveVirtualTracks(TrackIndexRange range, int target)
{
    if(target < 0 || std::cmp_greater(target, m_virtualTracks.size()) || range.first < 0 || range.last < range.first
       || std::cmp_greater_equal(range.last, m_virtualTracks.size())
       || (target >= range.first && target <= range.last + 1)) {
        return false;
    }

    const auto sourceIndex = indexAtPlaylistIndex(range.first);
    auto* source           = rowParent(sourceIndex);
    const int adjacent     = target < range.first ? target : target - 1;
    const auto targetIndex = indexAtPlaylistIndex(adjacent);
    auto* destination      = rowParent(targetIndex);
    int drop               = targetIndex.row() + (target > range.last ? 1 : 0);

    std::vector<PlaylistItem*> headers;
    if(source != destination) {
        if(!m_playlistLoaded || source == rootItem() || source->parent() != destination->parent()
           || trackRun(range.last).parent != source) {
            return false;
        }

        const auto& siblings = m_groups.at(source->parent());
        for(const auto& block : siblings.blocks) {
            if(!block.header || std::ranges::any_of(m_groups.at(block.header).blocks, &GroupRows::Block::header)) {
                return false;
            }
        }
    }
    else if(!m_runs.empty()
            && (trackRun(range.first).first != trackRun(range.last).first
                || trackRun(range.first).first != trackRun(adjacent).first)) {
        return false;
    }

    tracksAboutToBeChanged();
    if(source != destination && source->baseKey() != destination->baseKey()) {
        const auto& siblings = m_groups.at(source->parent());
        int row              = destination->row();
        if(drop > 0) {
            ++row;
            if(drop < m_groups.at(destination).count) {
                auto* tail = insertVirtualHeader(destination, row);
                moveVirtualRows(destination, drop, m_groups.at(destination).count - drop, tail, 0);
                headers.push_back(destination);
                headers.push_back(tail);
            }
        }

        auto* left  = row > 0 ? siblings.blocks[row - 1].header : nullptr;
        auto* right = row < siblings.count ? siblings.blocks[row].header : nullptr;
        if(left && left->baseKey() == source->baseKey()) {
            destination = left;
            drop        = m_groups.at(left).count;
        }
        else {
            destination = right && right->baseKey() == source->baseKey() ? right : insertVirtualHeader(source, row);
            drop        = 0;
        }
    }

    moveVirtualRows(source, sourceIndex.row(), range.count(), destination, drop);
    if(destination != rootItem()) {
        headers.push_back(destination);

        if(source != destination) {
            if(m_groups.at(source).count > 0) {
                headers.push_back(source);
            }
            else {
                const auto& siblings = m_groups.at(source->parent());
                const int row        = source->row();
                removeVirtualHeader(source);

                if(row > 0 && row < siblings.count) {
                    auto* left  = siblings.blocks[row - 1].header;
                    auto* right = siblings.blocks[row].header;
                    if(left->baseKey() == right->baseKey()) {
                        moveVirtualRows(right, 0, m_groups.at(right).count, left, m_groups.at(left).count);
                        std::erase(headers, right);
                        removeVirtualHeader(right);
                        headers.push_back(left);
                    }
                }
            }
        }

        for(auto* header = headers.front()->parent(); header != rootItem(); header = header->parent()) {
            headers.push_back(header);
        }
    }

    for(auto* header : headers) {
        header->setState(PlaylistItem::State::Update);
    }

    sendHeaderUpdates(headers);
    tracksChanged();
    return true;
}

void PlaylistModel::materialiseVirtualRows()
{
    if(m_virtualTracks.empty()) {
        return;
    }
    // Keep the same parent and row in each Qt index so persistent indexes survive the transition
    m_nodes.reserve(m_nodes.size() + m_virtualTracks.size());
    const auto appendTrack = [this](PlaylistItem* parent, int position) {
        const auto& track = m_virtualTracks[position];
        auto it           = m_nodes.find(track.entryId);
        if(it == m_nodes.end()) {
            it = m_nodes.emplace(track.entryId, createVirtualItem(position)).first;
        }
        parent->appendChild(&it->second);
        m_trackParents[track.track.id()].push_back(track.entryId);
    };

    if(m_groups.empty()) {
        for(int row{0}; std::cmp_less(row, m_virtualTracks.size()); ++row) {
            appendTrack(rootItem(), row);
        }
    }

    for(const auto& [parent, group] : m_groups) {
        for(size_t i{0}; i < group.blocks.size(); ++i) {
            const auto& block = group.blocks[i];
            if(block.header) {
                parent->appendChild(block.header);
            }
            else {
                const int end = i + 1 < group.blocks.size() ? group.blocks[i + 1].row : group.count;
                for(int row{block.row}; row < end; ++row) {
                    appendTrack(parent, block.first + row - block.row);
                }
            }
        }
        parent->setState(PlaylistItem::State::None);
    }

    m_groups.clear();
    m_runs.clear();
    m_virtualTracks = {};
    m_virtualTrackIds.clear();
    updateTrackIndexes(false);
}

void PlaylistModel::populateModel(PendingData data)
{
    if(data.generation != m_populationGeneration || (m_currentPlaylist && m_currentPlaylist->id() != data.playlistId)) {
        return;
    }
    if(!data.virtualTracks.empty()) {
        populateVirtualRows(std::move(data));
        return;
    }

    if(m_resetting) {
        beginResetModel();
        clearRows();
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

    if(m_resetting) {
        sampleTrackHeight();
        endResetModel();
        m_resetting = false;
    }
}

void PlaylistModel::queueTrackGroup(const TrackGroups& tracks, std::vector<int> replacedRows)
{
    // The worker delivers groups in order.
    // Each reply must replace only its own rows, and earlier replies can invalidate the model indexes before this one
    // arrives.
    m_pendingTrackGroups.push_back(std::move(replacedRows));
    QMetaObject::invokeMethod(&m_populator, [populator = &m_populator, request = populationRequest(), tracks] {
        populator->runTracks(request, tracks);
    });
}

void PlaylistModel::populateTrackGroup(PendingData data)
{
    if(data.generation != m_populationGeneration || (m_currentPlaylist && m_currentPlaylist->id() != data.playlistId)) {
        return;
    }

    const auto replacedRows = std::move(m_pendingTrackGroups.front());
    data.rebindParents(rootItem());
    tracksAboutToBeChanged();

    if(!replacedRows.empty() && tryUpdateTrackGroupInPlace(data)) {
        tracksChanged();
        Q_EMIT trackGroupApplied();
        return;
    }

    materialiseVirtualRows();
    Q_EMIT trackGroupAboutToBeReinserted();

    if(!replacedRows.empty()) {
        QModelIndexList indexes;
        for(const int row : replacedRows) {
            if(const auto index = indexAtPlaylistIndex(row); index.isValid()) {
                indexes.push_back(index);
            }
        }
        removePlaylistRows(indexes);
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

    cancelPrefetch();

    for(const PlaylistItem& item : tracks) {
        if(!m_virtualTracks.empty()) {
            updateVirtualTrack(item, columnsUpdated);
            continue;
        }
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

            applyTrackUpdate(node, item.data(), columnsUpdated);
        }
    }
}

void PlaylistModel::applyTrackUpdate(PlaylistItem* node, const Data& data, const std::set<int>& columns)
{
    const auto updated = mergeUpdatedItemData(node->data(), data, columns);
    node->setState(PlaylistItem::State::None);
    if(!invalidateDeferredTrack(node->key()) && sameItemData(node->data(), updated)) {
        return;
    }
    node->setData(updated);

    const QModelIndex index = indexOfItem(node);
    if(columns.empty()) {
        if(const auto last = rightIndex(index); last.isValid()) {
            Q_EMIT dataChanged(index, last, playlistTrackChangedRoles());
        }
    }
    else {
        Q_EMIT dataChanged(index.siblingAtColumn(*columns.begin()), index.siblingAtColumn(*columns.rbegin()),
                           playlistTrackChangedRoles());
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

            const auto current  = currentIndex.data(PlaylistItem::ItemData).value<PlaylistTrack>();
            const auto& updated = std::get<PlaylistTrackItem>(updatedIt->second.data()).track();
            if(current.playlistId != updated.playlistId || current.entryId != updated.entryId
               || current.track.id() != updated.track.id()) {
                return false;
            }

            auto* parent = rowParent(currentIndex);
            if(!hasSameParentChain(parent, updatedIt->second.parent())) {
                return false;
            }

            trackUpdates.emplace_back(currentIndex, updatedIt->second.data());
            for(; parent && parent != rootItem(); parent = parent->parent()) {
                headersToUpdate.emplace(parent);
            }
        }
    }

    if(trackUpdates.empty()) {
        return false;
    }

    cancelPrefetch();

    for(const auto& [trackIndex, trackData] : trackUpdates) {
        if(!m_virtualTracks.empty()) {
            PlaylistItem item{PlaylistItem::Track, trackData, nullptr};
            item.setKey(m_virtualTracks[item.index()].entryId);
            updateVirtualTrack(item, {});
            continue;
        }
        if(auto* item = itemForIndex(trackIndex)) {
            m_metadataEditable.erase(std::get<PlaylistTrackItem>(trackData).track().track.id());
            applyTrackUpdate(item, trackData, {});
        }
    }

    for(PlaylistItem* header : headersToUpdate) {
        header->setState(PlaylistItem::State::Update);
    }
    sendHeaderUpdates({headersToUpdate.cbegin(), headersToUpdate.cend()});

    return true;
}

bool PlaylistModel::hasSameParentChain(const PlaylistItem* currentParent, const PlaylistItem* updatedParent) const
{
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

int PlaylistModel::trackHeightKey(const PlaylistTrackItem& track) const
{
    const int height
        = track.heightWithInlineEditors(m_editorAppearance.loveHeartSize, m_editorAppearance.starRatingSize);
    return uniformHeightKey(PlaylistItem::Track, height, track.rowHeight() <= 0);
}

QVariant PlaylistModel::trackData(const PlaylistItem* item, const QModelIndex& index, int role) const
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

    if(role == Qt::EditRole) {
        const auto context = editableTrackContextForColumn(column);
        if(!context) {
            return {};
        }
        const auto& writeField = context->writeField;
        if(context->loveField) {
            return QVariant::fromValue(loveForTrack());
        }
        if(context->ratingField) {
            if(m_columns.at(column).field == QLatin1StringView{Constants::RatingEditor}) {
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
       && m_columns.at(column).isListIndex() && m_currentPlaylist && loadedTrackCount() > 0
       && std::cmp_equal(loadedTrackCount(), m_currentPlaylist->trackCount()) && item->index() >= 0) {
        const auto digits = static_cast<int>(std::log10(loadedTrackCount())) + 1;
        auto number       = Utils::addLeadingZero(item->index() + 1, digits);
        if(role == Qt::ToolTipRole) {
            return number;
        }

        auto text = m_textCache.column(displayTrack(*item).column(column));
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
                return m_textCache.column(displayTrack(*item).column(column)).joinedText();
            }
            break;
        }
        case PlaylistItem::Role::Index:
            return item->index();
        case PlaylistItem::Role::Column:
        case PlaylistItem::Role::CoverKey: {
            if(singleColumnMode) {
                return {};
            }

            const auto type = m_columns.at(column).artworkType();
            if(!type) {
                if(role == PlaylistItem::Role::Column) {
                    return m_textCache.column(displayTrack(*item).column(column));
                }
                return {};
            }

            if(std::cmp_greater_equal(column, m_columnSizes.size())
               || index.siblingAtColumn(0) != firstImageColumnTrackIndex(index).siblingAtColumn(0)) {
                return {};
            }

            const int size = m_columnSizes.at(column);
            if(role == PlaylistItem::Role::CoverKey) {
                return m_columnCoverProvider->thumbnailCacheKey(track, QSize{size, size}, *type);
            }
            return m_columnCoverProvider->trackCoverThumbnail(track, QSize{size, size}, *type);
        }
        case PlaylistItem::Role::TrackId:
            return track.id();
        case PlaylistItem::Role::ImagePadding:
            return m_pixmapPadding;
        case PlaylistItem::Role::ImagePaddingTop:
            return m_pixmapPaddingTop;
        case PlaylistItem::Role::Left:
            return m_textCache.row(displayTrack(*item).text().row).left;
        case PlaylistItem::Role::Right:
            return m_textCache.row(displayTrack(*item).text().row).right;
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
            const auto context = editableTrackContextForColumn(column);
            return context && !context->ratingField ? QVariant{context->writeField} : QVariant{};
        }
        case PlaylistItem::Role::UniformHeightKey:
            if(trackItem.text().deferred()) {
                return uniformHeightKey(PlaylistItem::Track, deferredTrackHeight(item->key()),
                                        trackItem.rowHeight() <= 0);
            }
            return trackHeightKey(trackItem);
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
        case Qt::SizeHintRole: {
            if(trackItem.text().deferred()) {
                return QSize{0, deferredTrackHeight(item->key())};
            }
            auto size = trackItem.size(m_textCache, column);
            if(singleColumnMode && trackItem.hasInlineEditors()) {
                size.setHeight(trackItem.heightWithInlineEditors(m_editorAppearance.loveHeartSize,
                                                                 m_editorAppearance.starRatingSize));
            }
            return size;
        }
        case PlaylistItem::Role::InlineEditors:
            if(!singleColumnMode || !displayTrack(*item).hasInlineEditors()) {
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

    if(role == PlaylistItem::UniformHeightKey) {
        return uniformHeightKey(item->type(), header.height());
    }
    if(role == PlaylistItem::Title) {
        return header.title();
    }

    if(item->type() == PlaylistItem::Subheader) {
        if(role == PlaylistItem::Subtitle) {
            return header.subtitle();
        }
        if(role == PlaylistItem::InsetSubheadersToImageColumns) {
            return m_currentPreset.insetSubheadersToImageColumns;
        }
        return {};
    }

    const auto& preset = m_currentPreset.header;
    if(role == PlaylistItem::ImagePadding) {
        return preset.artworkPadding;
    }
    if(role == PlaylistItem::ImagePaddingTop) {
        return preset.artworkPaddingVertical;
    }

    const int size = header.height() - (2 * preset.artworkPaddingVertical);
    if(!preset.showCover || size <= 0 || !header.coverTrack()) {
        return {};
    }

    if(role == Qt::DecorationRole) {
        return m_headerCoverProvider->trackCoverThumbnail(*header.coverTrack(), QSize{size, size}, Track::Cover::Front);
    }
    if(role == PlaylistItem::CoverKey) {
        return m_headerCoverProvider->thumbnailCacheKey(*header.coverTrack(), QSize{size, size}, Track::Cover::Front);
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

void PlaylistModel::removePlaylistRows(const QModelIndexList& indexes)
{
    struct Removal
    {
        PlaylistItem* parent{nullptr};
        int row{0};
        int count{0};
    };

    // Resolve every parent before removals change the row numbers in the supplied indexes
    std::vector<Removal> removals;
    for(const auto& group : Utils::getIndexRanges(indexes)) {
        removals.emplace_back(rowParent(group.front()), group.front().row(), static_cast<int>(group.size()));
    }

    for(const auto& removal : removals | std::views::reverse) {
        removePlaylistRows(removal.row, removal.count, removal.parent);
    }
}

void PlaylistModel::cleanupHeaders()
{
    removeEmptyHeaders();
    mergeHeaders();
    updateHeaders();
}

void PlaylistModel::removeEmptyHeaders()
{
    QModelIndexList headersToRemove;
    for(const auto& node : m_nodes | std::views::values) {
        if(node.state() == PlaylistItem::State::Delete) {
            headersToRemove.append(indexOfItem(&node));
        }
    }

    if(!headersToRemove.empty()) {
        removePlaylistRows(optimiseSelection(this, headersToRemove));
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
    if(!header) {
        return {};
    }

    const auto type = header->type();
    if(type != PlaylistItem::Header && type != PlaylistItem::Subheader) {
        return {};
    }

    TrackList tracks;

    const auto parent = indexOfItem(header);
    const int count   = rowCount(parent);
    for(int row{0}; row < count; ++row) {
        const auto child = index(row, 0, parent);
        if(auto* item = itemForIndex(child); item && item->type() != PlaylistItem::Track) {
            const auto childTracks = collectHeaderTracks(item);
            std::ranges::copy(childTracks, std::back_inserter(tracks));
        }
        else {
            // Header refreshes can run before async row updates reach the model
            tracks.emplace_back(persistentTrackForIndex(child).track);
        }
    }

    return tracks;
}

void PlaylistModel::updateHeaders()
{
    ItemPtrSet items;

    for(auto& header : m_nodes | std::views::values) {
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
    clearDeferredTracks();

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

    invalidateDeferredTrack(node->key());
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

void PlaylistModel::updateScriptDependencies()
{
    m_pixmapColumns.clear();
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
        for(int i{0}; std::cmp_less(i, m_columns.size()); ++i) {
            const auto& column = m_columns[i];
            const bool artwork = column.isArtwork();
            if(artwork) {
                m_pixmapColumns.push_back(i);
            }
            if(column.isListIndex() || artwork) {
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
    if(m_playlistLoaded && m_pendingTrackGroups.empty() && !m_pendingScriptChanges.empty()) {
        refreshScriptData(std::exchange(m_pendingScriptChanges, {}));
    }
}

void PlaylistModel::refreshScriptData(const ScriptChanges& changes)
{
    if(!m_playlistLoaded || !m_pendingTrackGroups.empty()) {
        m_pendingScriptChanges.insert(m_pendingScriptChanges.end(), changes.begin(), changes.end());
        return;
    }

    std::map<int, std::set<int>> rowColumns;
    std::set<int> displayColumns;
    const auto addRow = [&rowColumns](int row, const std::set<int>& columns) {
        rowColumns[row].insert(columns.begin(), columns.end());
    };

    for(const auto& change : changes) {
        if(change.playlistId.isValid() && m_currentPlaylist && change.playlistId != m_currentPlaylist->id()) {
            continue;
        }

        const std::array sources{change.source};
        const auto columns = scriptColumns(sources);
        if(columns.empty()) {
            continue;
        }

        if(!change.track.isValid() && change.source != ScriptSources::TrackMetadata) {
            displayColumns.insert(columns.begin(), columns.end());
            continue;
        }

        if(change.track.isValid() && change.track.id() >= 0) {
            for(const auto& index : indexesOfTrackId(change.track.id())) {
                if(persistentTrackForIndex(index).track.sameIdentityAs(change.track)) {
                    addRow(index.data(PlaylistItem::Index).toInt(), columns);
                }
            }
        }
        else {
            for(const auto& track : m_virtualTracks) {
                if(!change.track.isValid() || track.track.sameIdentityAs(change.track)) {
                    addRow(track.indexInPlaylist, columns);
                }
            }
            for(const auto& [row, key] : m_trackIndexes) {
                if(!change.track.isValid()
                   || std::get<PlaylistTrackItem>(m_nodes.at(key).data()).track().track.sameIdentityAs(change.track)) {
                    addRow(row, columns);
                }
            }
        }
    }

    if(!displayColumns.empty()) {
        // Unseen deferred rows will use the new snapshot on their first display
        cancelPrefetch();
        for(const auto& [key, item] : m_nodes) {
            if(item.type() != PlaylistItem::Track) {
                continue;
            }

            const auto& track = std::get<PlaylistTrackItem>(item.data());
            if(!track.text().deferred() || track.playingIcon() != ScriptPlayingIcon::None
               || m_heightOverrides.contains(key)) {
                addRow(track.index(), displayColumns);
            }
        }

        for(const auto& track : m_displayTracks | std::views::values) {
            addRow(track.index(), displayColumns);
        }

        if(!m_virtualTracks.empty()) {
            for(const auto& height : m_heightOverrides | std::views::values) {
                addRow(height.position, displayColumns);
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

    const auto matchesSource = [](const ScriptDependencies& dependencies, const ScriptChange& change) {
        return dependencies.unclassified || dependencies.contains(change.source);
    };
    const auto matchesChanges = [&](const ScriptDependencies& dependencies) {
        return std::ranges::any_of(changes, [&](const auto& change) { return matchesSource(dependencies, change); });
    };
    if(std::ranges::none_of(m_headerDependencies, matchesChanges)) {
        return;
    }

    std::set<PlaylistItem*> candidates;
    const bool allTrackChanges = std::ranges::all_of(
        changes, [](const ScriptChange& change) { return change.track.isValid() && change.track.id() >= 0; });
    if(allTrackChanges) {
        for(const auto& change : changes) {
            candidates.merge(currentHeadersOfTrack(change.track.id()));
        }
    }
    else {
        for(auto& item : m_nodes | std::views::values) {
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
        if(matchesChanges(dependencies)) {
            auto tracks = collectHeaderTracks(item);
            if(std::ranges::any_of(changes, [&](const ScriptChange& change) {
                   return matchesSource(dependencies, change)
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

    for(const auto& nodeIndex : indexesOfTrackId(track.id())) {
        for(const int col : m_pixmapColumns) {
            Q_EMIT dataChanged(nodeIndex.siblingAtColumn(col), nodeIndex.sibling(rowCount(nodeIndex.parent()) - 1, col),
                               {PlaylistItem::Column});
        }
    }
}

std::set<PlaylistItem*> PlaylistModel::currentHeadersOfTrack(int trackId)
{
    if(!m_virtualTracks.empty() && m_groups.empty()) {
        return {};
    }

    std::set<PlaylistItem*> headers;
    const auto indexes = indexesOfTrackId(trackId);
    for(const auto& index : indexes) {
        for(auto parent = index.parent(); parent.isValid(); parent = parent.parent()) {
            headers.insert(itemForIndex(parent));
        }
    }
    return headers;
}

PlaylistTrack PlaylistModel::persistentTrackForIndex(const QModelIndex& index) const
{
    if(!index.isValid()) {
        return {};
    }

    PlaylistTrack playlistTrack;
    if(!m_virtualTracks.empty()) {
        const int position = virtualPosition(index);
        if(position < 0) {
            return {};
        }
        playlistTrack = m_virtualTracks[position];
    }
    else {
        const auto* item = itemForIndex(index);
        if(!item || item->type() != PlaylistItem::Track) {
            return {};
        }
        playlistTrack = std::get<PlaylistTrackItem>(item->data()).track();
    }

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

    for(const auto& row : m_virtualTracks) {
        if(row.track.sameIdentityAs(track)) {
            return row.indexInPlaylist;
        }
    }

    for(const auto& [index, key] : m_trackIndexes) {
        const auto* item = storedItem(key);
        if(item && item->type() == PlaylistItem::Track
           && std::get<PlaylistTrackItem>(item->data()).track().track.sameIdentityAs(track)) {
            return index;
        }
    }
    return -1;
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
        if(const int entryIndex = playlistIndexForTrackEntry(track.entryId); entryIndex >= 0) {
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

    if(const int stopIndex = resolveTrackIndex(m_stopAtTrack); stopIndex >= 0) {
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

            const auto groupIt
                = std::ranges::find_if(result, [index](const auto& group) { return group.index == index; });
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
    if(const auto it = m_trackIndexes.find(index); it != m_trackIndexes.end()) {
        if(const auto node = m_nodes.find(it->second); node != m_nodes.end()) {
            return {.item = &node->second, .endOfPlaylist = false};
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
