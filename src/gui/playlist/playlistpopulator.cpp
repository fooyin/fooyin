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

#include "playlistpopulator.h"

#include "playlistitemmodels.h"
#include "playlistpreset.h"
#include "scripting/inlinetrackeditors.h"
#include "scripting/richtextlayout.h"

#include <core/scripting/scripttypes.h>
#include <gui/scripting/richtextutils.h>
#include <utils/async.h>
#include <utils/scopeguard.h>

#include <QThreadPool>
#include <QtConcurrentMap>

#include <algorithm>
#include <atomic>
#include <deque>
#include <optional>
#include <span>
#include <utility>

constexpr auto ChunkSize = 1024;

namespace Fooyin {
namespace {
bool hasLineBreaks(const QString& value)
{
    return std::ranges::any_of(
        value, [](QChar ch) { return ch == u'\n' || ch == QChar::LineSeparator || ch == QChar::ParagraphSeparator; });
}
} // namespace

class PlaylistPopulatorPrivate : public PlaylistTrackEvaluator
{
public:
    explicit PlaylistPopulatorPrivate(PlaylistPopulator* self)
        : m_self{self}
    { }

    struct ContainerState
    {
        PlaylistItem* item;
        int first;
        int count{0};
        TrackList insertedTracks;
        bool emitted{false};
        bool dirty{false};
    };

    struct ActiveGroup
    {
        QString value;
        ContainerState* state{nullptr};
    };

    struct Chunk;

    struct GroupValue
    {
        QString value;
        UId key;
    };

    struct EvaluatedTrack
    {
        GroupValue header;
        std::vector<std::optional<GroupValue>> subheaders;
        std::optional<PlaylistTrackItem> item;
        UId key;
    };

    [[nodiscard]] bool mayRun() const;

    void resetState();

    void prepareScripts(const PlaylistPopulationRequest& request);
    [[nodiscard]] bool canUseVirtualRows(std::span<const PlaylistTrack> tracks) const;
    [[nodiscard]] bool needsVirtualItem(const Track& track, int index) const;
    void prepareTrack(PlaylistTrackItem& item, int row, const std::set<int>& columnsToUpdate = {});
    bool prepareRequest(const PlaylistPopulationRequest& request);

    PlaylistItem* getOrInsertItem(const UId& key, PlaylistItem::ItemType type, Data item, PlaylistItem* parent,
                                  const Md5Hash& baseKey);

    RichText evaluateGroupScript(const ParsedScript& parsedScript, const TrackList& tracks,
                                 const ScriptContext& context);
    PendingData takeBatchData(bool moreTracks);
    void updateContainerText(PlaylistContainerItem& container, PlaylistItem::ItemType type, int scriptIndex,
                             const TrackList& tracks);

    void evaluateContainer(ContainerState& state, std::span<const PlaylistTrack> rows, TrackList& tracks);
    void updateContainers(std::deque<Chunk>& chunks, std::span<const PlaylistTrack> rows);

    void addToGroup(ActiveGroup& group, const GroupValue& groupValue, const Track& track, PlaylistItem*& parent,
                    int index, int scriptIndex);
    EvaluatedTrack evaluateTrack(const PlaylistTrack& track, int index, const EvaluatedTrack* previous = nullptr);
    PlaylistItem* appendTrack(const PlaylistTrack& track, int index, EvaluatedTrack&& row);
    void evaluateChunks(std::span<const PlaylistTrack> tracks, int index, std::deque<Chunk>& chunks);

    void evaluateFlatRows(std::span<const PlaylistTrack> tracks);
    void runBatch(PlaylistTrackList& playlist, int index, int end);
    void runTracksGroup(const std::map<int, PlaylistTrackList>& tracks);

    PlaylistPopulator* m_self;

    RichTextHeightCache m_headerHeights;
    bool m_virtualRows{false};
    bool m_collectInsertedTracks{false};

    struct ParsedHeaderRow
    {
        ParsedScript grouping;
        ParsedScript text;
        ActiveGroup group;
    };
    ParsedHeaderRow m_parsedHeader;

    struct ParsedSubheaderRow
    {
        ParsedScript grouping;
        ParsedScript text;
        ActiveGroup group{};
        QString lastText{};
        bool hasText{false};
    };
    std::vector<ParsedSubheaderRow> m_parsedSubheaders;

    int m_prevIndex{0};
    PlaylistItem m_root;
    PendingData m_data;
    ItemKeyMap m_preloadItems;

    // Active groups keep pointers to these states across insertions and preload batches
    std::deque<ContainerState> m_headers;
};

// Keep the parser, mutable script context and scratch space private to each task
// Only the playlist worker attaches rows, so groups can span chunks and preload batches
struct PlaylistPopulatorPrivate::Chunk
{
    explicit Chunk(PlaylistPopulator* self)
        : evaluator{self}
    { }

    PlaylistPopulatorPrivate evaluator;
    QFuture<void> pending;
    std::vector<EvaluatedTrack> rows;
};

void PlaylistTrackEvaluator::prepareTrackScripts(const PlaylistPopulationRequest& request)
{
    m_request = request;
    m_formatter.setBaseFont(request.font);

    m_parsedTrack = {};
    if(!m_request.columns.empty()) {
        m_parsedTrack.columns.reserve(m_request.columns.size());
        for(const auto& column : m_request.columns) {
            m_parsedTrack.columns.push_back(column.isArtwork() ? ParsedScript{} : m_parser.parse(column.field));
        }
    }
    else {
        m_parsedTrack.text       = m_parser.parse(m_request.preset.track.text.script);
        m_parsedTrack.hasEditors = hasInlineTrackEditors(m_parsedTrack.text);
    }
}

void PlaylistTrackEvaluator::formatTrack(PlaylistTrackItem& item, int index, const std::set<int>& columnsToUpdate)
{
    setTrackContext(item.track());

    const auto& track  = item.track().track;
    const auto context = makeContext(index, item.depth(), &track);
    item.setPlayingIcon(context.playlistData->playingIcon);

    PlaylistTrackText text;
    if(m_parsedTrack.columns.empty()) {
        if(m_parsedTrack.hasEditors) {
            text.row = alignPlaylistText(evaluateInlineTrackScript(m_parser, m_formatter, m_parsedTrack.text, track,
                                                                   context, m_request.scriptOptions, true));
        }
        else {
            auto value = m_parser.evaluate(m_parsedTrack.text, track, context, m_request.scriptOptions);
            if(item.rowHeight() <= 0 && hasLineBreaks(value)) {
                text.row = alignPlaylistText(m_formatter.evaluate(value));
            }
            else {
                text.row = std::move(value);
            }
        }
    }
    else {
        text.columns.reserve(m_parsedTrack.columns.size());
        for(size_t i{0}; i < m_parsedTrack.columns.size(); ++i) {
            const int column = static_cast<int>(i);
            if(!item.text().deferred() && !columnsToUpdate.empty() && !columnsToUpdate.contains(column)) {
                text.columns.push_back(item.column(column));
                continue;
            }
            if(m_request.columns[i].isArtwork()) {
                // Artwork is supplied by the model, independently of formatted track text
                text.columns.emplace_back();
                continue;
            }

            auto value = m_parser.evaluate(m_parsedTrack.columns[i], track, context, m_request.scriptOptions);
            if(item.rowHeight() <= 0 && hasLineBreaks(value)) {
                text.columns.emplace_back(m_formatter.evaluate(value));
            }
            else {
                text.columns.emplace_back(std::move(value));
            }
        }
    }

    item.setText(std::move(text));
}

void PlaylistTrackEvaluator::setTrackContext(const PlaylistTrack& track)
{
    auto& playlist      = m_request.scriptSnapshot.data.playlistData;
    playlist.playlistId = track.playlistId.isValid() ? track.playlistId : m_request.playlistId;
    playlist.entryId    = track.entryId;
}

ScriptContext PlaylistTrackEvaluator::makeContext(int index, int depth, const Track* track)
{
    int currentPlayingTrackIndex{-1};
    int currentPlayingTrackId{-1};

    const auto& playingTrack = m_request.playingTrack;
    if(m_request.playlistId.isValid() && playingTrack.playlistId == m_request.playlistId) {
        currentPlayingTrackIndex = playingTrack.indexInPlaylist;
        currentPlayingTrackId    = playingTrack.track.id();
    }
    else if(!m_request.playlistId.isValid() && track && track->sameIdentityAs(playingTrack.track)) {
        currentPlayingTrackIndex = index;
        currentPlayingTrackId    = track->id();
    }

    if(const auto queueIndexes = m_request.queueIndexes.find(index); queueIndexes != m_request.queueIndexes.cend()) {
        m_request.scriptSnapshot.data.playlistData.queueIndexes = queueIndexes->second;
    }
    else {
        m_request.scriptSnapshot.data.playlistData.queueIndexes.clear();
    }

    auto& row             = m_request.scriptSnapshot.data.playlistData;
    row.trackIndex        = index;
    row.playingTrackIndex = currentPlayingTrackIndex;
    row.playingTrackId    = currentPlayingTrackId;
    row.depth             = depth;
    row.queueTotal        = m_request.queueTotal;
    row.playingIcon       = ScriptPlayingIcon::None;
    if(track && index >= 0) {
        const auto playState = m_request.scriptSnapshot.data.playback.playState;
        if(!track->isEnabled()) {
            row.playingIcon = ScriptPlayingIcon::Disabled;
        }
        else if(index == currentPlayingTrackIndex && playState == Player::PlayState::Playing) {
            row.playingIcon = ScriptPlayingIcon::Play;
        }
        else if(index == currentPlayingTrackIndex && playState == Player::PlayState::Paused) {
            row.playingIcon = ScriptPlayingIcon::Pause;
        }
        else if(index == m_request.stopAfterIndex) {
            row.playingIcon = ScriptPlayingIcon::Stop;
        }
    }
    if(index < 0) {
        row.entryId = {};
    }
    return m_request.scriptSnapshot.context();
}

bool PlaylistPopulatorPrivate::mayRun() const
{
    return m_self->mayRun();
}

void PlaylistPopulatorPrivate::resetState()
{
    m_data.clear();
    m_virtualRows           = false;
    m_collectInsertedTracks = false;
    m_preloadItems.clear();
    m_headers.clear();
    m_parsedHeader = {};
    m_parsedSubheaders.clear();
    m_parsedTrack = {};
}

void PlaylistPopulatorPrivate::prepareScripts(const PlaylistPopulationRequest& request)
{
    prepareTrackScripts(request);
    m_headerHeights = {};

    const auto& header      = m_request.preset.header;
    m_parsedHeader.text     = m_parser.parse(header.text.script);
    m_parsedHeader.grouping = header.grouping.isEmpty() ? m_parsedHeader.text : m_parser.parse(header.grouping);

    m_parsedSubheaders.clear();
    m_parsedSubheaders.reserve(m_request.preset.subHeaders.size());
    for(const auto& subheader : std::as_const(m_request.preset.subHeaders)) {
        m_parsedSubheaders.emplace_back(m_parser.parse(subheader.grouping), m_parser.parse(subheader.text.script));
    }
}

bool PlaylistPopulatorPrivate::canUseVirtualRows(std::span<const PlaylistTrack> tracks) const
{
    // Filtered lists can have gaps in playlist positions
    // Only a complete playlist can use row addressing
    if(!m_request.preset.track.isValid() || !m_request.playlistId.isValid()
       || std::cmp_not_equal(tracks.size(), m_request.trackCount)) {
        return false;
    }

    for(int row{0}; row < m_request.trackCount; ++row) {
        const auto& track = tracks[row];
        if(track.indexInPlaylist != row || track.playlistId != m_request.playlistId || !track.entryId.isValid()) {
            return false;
        }
    }

    return true;
}

bool PlaylistPopulatorPrivate::needsVirtualItem(const Track& track, int index) const
{
    return index < InitialTrackRows || !track.isEnabled() || index == m_request.playingTrack.indexInPlaylist
        || index == m_request.stopAfterIndex;
}

void PlaylistPopulatorPrivate::prepareTrack(PlaylistTrackItem& item, int row, const std::set<int>& columnsToUpdate)
{
    // Filtered rows retain their playlist positions for scripts and playback
    const int index = item.index() >= 0 ? item.index() : row;
    if(row >= InitialTrackRows) {
        setTrackContext(item.track());
        item.setPlayingIcon(makeContext(index, item.depth(), &item.track().track).playlistData->playingIcon);
        item.setText(PlaylistTrackText::deferredText());
        return;
    }
    formatTrack(item, index, columnsToUpdate);
}

bool PlaylistPopulatorPrivate::prepareRequest(const PlaylistPopulationRequest& request)
{
    if(!m_self->startWork(request.stopToken)) {
        return false;
    }

    prepareScripts(request);
    return true;
}

PlaylistItem* PlaylistPopulatorPrivate::getOrInsertItem(const UId& key, PlaylistItem::ItemType type, Data item,
                                                        PlaylistItem* parent, const Md5Hash& baseKey)
{
    auto [node, inserted] = m_data.items.try_emplace(key, type, std::move(item), parent);
    auto* child           = &node->second;
    if(inserted) {
        child->setBaseKey(baseKey);
        child->setKey(key);
        if(m_virtualRows) {
            m_data.blocks.push_back({.parent = parent->key(), .header = key, .first = -1, .count = 1});
        }
        else if(m_data.resetIndexes && parent != &m_root) {
            parent->appendChild(child);
            parent->setState(PlaylistItem::State::None);
        }
        else {
            child->setPending(true);
            m_data.nodes[parent->key()].push_back(key);
        }

        if(type != PlaylistItem::Track) {
            m_data.containerOrder.push_back(key);
        }
    }
    return child;
}

RichText PlaylistPopulatorPrivate::evaluateGroupScript(const ParsedScript& parsedScript, const TrackList& tracks,
                                                       const ScriptContext& context)
{
    const auto evalScript = m_parser.evaluate(parsedScript, tracks, context, m_request.scriptOptions);
    if(evalScript.isEmpty()) {
        return {};
    }
    return m_formatter.evaluate(evalScript);
}

PendingData PlaylistPopulatorPrivate::takeBatchData(bool moreTracks)
{
    auto batch       = std::exchange(m_data, {});
    batch.generation = m_request.generation;
    batch.playlistId = m_request.playlistId;

    if(moreTracks) {
        // Active groups point into the original nodes
        // Keep those stable and send copies with the preload
        m_preloadItems.reserve(batch.containerOrder.size());
        for(const auto& key : batch.containerOrder) {
            m_preloadItems.insert(batch.items.extract(key));
            batch.items.emplace(key, m_preloadItems.at(key));
        }
        batch.rebindParents();
    }
    else {
        for(const auto& [parent, children] : batch.nodes) {
            if(parent.isNull() || m_preloadItems.contains(parent)) {
                for(const auto& key : children) {
                    batch.items.at(key).setParent(nullptr);
                }
            }
        }
        for(auto& item : batch.updatedItems | std::views::values) {
            item.setParent(nullptr);
        }
    }

    if(!batch.blocks.empty()) {
        // The worker retains its own parents for groups crossing the preload boundary
        for(const auto& key : batch.containerOrder) {
            batch.items.at(key).setParent(nullptr);
        }
    }
    return batch;
}

void PlaylistPopulatorPrivate::updateContainerText(PlaylistContainerItem& container, PlaylistItem::ItemType type,
                                                   int scriptIndex, const TrackList& tracks)
{
    if(tracks.empty()) {
        container.setTitle({});
        container.setSubtitle({});
        container.clearCoverTrack();
        container.calculateSize(m_headerHeights);
        return;
    }

    if(type == PlaylistItem::Header) {
        const auto& context = makeContext();

        container.setTitle(evaluateGroupScript(m_parsedHeader.text, tracks, context));
        container.setSubtitle({});
        container.setShowCover(m_request.preset.header.showCover);
    }
    else if(type == PlaylistItem::Subheader && scriptIndex >= 0
            && std::cmp_less(scriptIndex, m_parsedSubheaders.size())) {
        const auto& parsedSubheader = m_parsedSubheaders.at(scriptIndex);

        const auto& context = makeContext();

        const auto text = evaluateGroupScript(parsedSubheader.text, tracks, context);
        container.setTitle(text);
        container.setSubtitle({});
    }

    container.setCoverTrack(tracks.front());
    container.calculateSize(m_headerHeights);
}

void PlaylistPopulatorPrivate::evaluateContainer(ContainerState& state, std::span<const PlaylistTrack> rows,
                                                 TrackList& tracks)
{
    const auto& item = *state.item;
    auto& container  = std::get<PlaylistContainerItem>(item.data());
    if(rows.empty()) {
        updateContainerText(container, item.type(), container.scriptIndex(), state.insertedTracks);
        return;
    }

    // The input spans both preload batches
    // Reuse one track list per worker
    tracks.clear();
    tracks.reserve(state.count);
    std::ranges::transform(rows.subspan(state.first, state.count), std::back_inserter(tracks), &PlaylistTrack::track);
    updateContainerText(container, item.type(), container.scriptIndex(), tracks);
}

void PlaylistPopulatorPrivate::updateContainers(std::deque<Chunk>& chunks, std::span<const PlaylistTrack> rows)
{
    static constexpr size_t BlockSize = 64;

    const bool parallel = !chunks.empty() && m_headers.size() >= chunks.size() * BlockSize;
    if(parallel) {
        std::atomic_size_t next{0};
        QtConcurrent::blockingMap(chunks, [&](Chunk& chunk) {
            TrackList tracks;
            auto& local{chunk.evaluator};
            local.m_request.scriptSnapshot.data.playlistData.playlistId
                = m_request.scriptSnapshot.data.playlistData.playlistId;

            while(!m_request.stopToken.stop_requested()) {
                const auto begin = next.fetch_add(BlockSize, std::memory_order_relaxed);
                if(begin >= m_headers.size()) {
                    return;
                }
                const auto end = std::min(begin + BlockSize, m_headers.size());
                for(auto i{begin}; i < end; ++i) {
                    if(m_headers[i].dirty) {
                        local.evaluateContainer(m_headers[i], rows, tracks);
                    }
                }
            }
        });
    }

    TrackList tracks;
    for(auto& state : m_headers) {
        if(!mayRun()) {
            return;
        }
        if(!state.dirty) {
            continue;
        }
        if(!parallel) {
            evaluateContainer(state, rows, tracks);
        }
        auto& item = *state.item;
        if(state.emitted) {
            m_data.updatedItems.insert_or_assign(item.key(), item);
        }
        state.emitted = true;
        state.dirty   = false;
    }
}

void PlaylistPopulatorPrivate::addToGroup(ActiveGroup& group, const GroupValue& groupValue, const Track& track,
                                          PlaylistItem*& parent, int index, int scriptIndex)
{
    const auto& value = groupValue.value;
    if(!group.state || index != m_prevIndex + 1 || group.state->item->parent() != parent || group.value != value) {
        const bool header  = scriptIndex < 0;
        const auto baseKey = header ? Utils::generateMd5Hash(value) : Utils::generateMd5Hash(parent->baseKey(), value);

        PlaylistContainerItem container{header ? PlaylistContainerItem::LayoutKind::Header
                                               : PlaylistContainerItem::LayoutKind::Subheader};
        container.setRowHeight(header ? m_request.preset.header.rowHeight
                                      : m_request.preset.subHeaders.at(scriptIndex).rowHeight);
        container.setScriptIndex(scriptIndex);

        const auto key = groupValue.key.isValid() ? groupValue.key : UId::create();
        auto* item = getOrInsertItem(key, header ? PlaylistItem::Header : PlaylistItem::Subheader, std::move(container),
                                     parent, baseKey);
        group.value = value;
        group.state = &m_headers.emplace_back(item, index);
    }

    // Insertions can come from disjoint lists with unrelated playlist positions.
    if(m_collectInsertedTracks) {
        group.state->insertedTracks.emplace_back(track);
    }
    ++group.state->count;
    group.state->dirty = true;
    parent             = group.state->item;
}

PlaylistPopulatorPrivate::EvaluatedTrack PlaylistPopulatorPrivate::evaluateTrack(const PlaylistTrack& track, int index,
                                                                                 const EvaluatedTrack* previous)
{
    if(m_request.preset.header.isValid() || !m_parsedSubheaders.empty()) {
        setTrackContext(track);
    }

    const int scriptIndex = track.indexInPlaylist >= 0 ? track.indexInPlaylist : index;
    EvaluatedTrack row;
    int depth{0};

    if(m_request.preset.header.isValid()) {
        row.header.value = m_parser.evaluate(m_parsedHeader.grouping, track.track, makeContext(scriptIndex, depth),
                                             m_request.scriptOptions);
        // Workers prepare IDs for local changes. The ordered pass resolves chunk
        // boundaries and parent changes that also start a new subheader.
        if(previous && previous->header.value != row.header.value) {
            row.header.key = UId::create();
        }
        ++depth;
    }

    row.subheaders.resize(m_parsedSubheaders.size());
    for(int i{0}; std::cmp_less(i, m_parsedSubheaders.size()); ++i) {
        auto& parsed       = m_parsedSubheaders[i];
        const auto context = makeContext(scriptIndex, depth);
        const auto text    = m_parser.evaluate(parsed.text, track.track, context, m_request.scriptOptions);
        if(text != parsed.lastText) {
            parsed.lastText      = text;
            const auto formatted = m_formatter.evaluate(text);
            parsed.hasText
                = std::ranges::any_of(formatted.blocks, [](const auto& block) { return !block.text.isEmpty(); });
        }

        if(parsed.hasText) {
            auto& group = row.subheaders[i].emplace();
            group.value = m_request.preset.subHeaders.at(i).grouping.isEmpty()
                            ? text
                            : m_parser.evaluate(parsed.grouping, track.track, context, m_request.scriptOptions);
            if(previous && (!previous->subheaders[i] || previous->subheaders[i]->value != group.value)) {
                group.key = UId::create();
            }
            ++depth;
        }
    }

    if(!m_request.preset.track.isValid()) {
        return row;
    }

    if(m_virtualRows && !needsVirtualItem(track.track, index)) {
        return row;
    }

    row.item.emplace(track, depth, m_request.preset.track.rowHeight);
    prepareTrack(*row.item, index);
    row.item->calculateHeight();
    row.key = m_virtualRows ? track.entryId : UId::create();
    return row;
}

PlaylistItem* PlaylistPopulatorPrivate::appendTrack(const PlaylistTrack& track, int index, EvaluatedTrack&& row)
{
    PlaylistItem* parent{&m_root};

    if(m_request.preset.header.isValid()) {
        addToGroup(m_parsedHeader.group, row.header, track.track, parent, index, -1);
    }

    for(int i{0}; std::cmp_less(i, row.subheaders.size()); ++i) {
        auto& group = m_parsedSubheaders[i].group;
        if(row.subheaders[i]) {
            addToGroup(group, *row.subheaders[i], track.track, parent, index, i);
        }
        else {
            group = {};
        }
    }

    if(m_virtualRows) {
        auto& blocks = m_data.blocks;
        if(!blocks.empty() && blocks.back().header.isNull() && blocks.back().parent == parent->key()) {
            ++blocks.back().count;
        }
        else {
            blocks.push_back({.parent = parent->key(), .header = {}, .first = index, .count = 1});
        }
        if(row.item) {
            auto& item
                = m_data.items.try_emplace(row.key, PlaylistItem::Track, std::move(*row.item), nullptr).first->second;
            item.setKey(row.key);
            item.setBaseKey(row.key.toRfc4122());
        }
        m_prevIndex = index;
        return nullptr;
    }

    if(!row.item) {
        return nullptr;
    }

    auto* trackItem = getOrInsertItem(row.key, PlaylistItem::Track, std::move(*row.item), parent, row.key.toRfc4122());
    m_data.trackParents[track.track.id()].push_back(row.key);
    if(auto& indexes = m_data.resetIndexes) {
        if(trackItem->index() < 0) {
            trackItem->setIndex(index);
        }
        indexes->byIndex.emplace_hint(indexes->byIndex.end(), trackItem->index(), row.key);
        if(track.entryId.isValid()) {
            indexes->byEntry.insert_or_assign(track.entryId, row.key);
        }
    }
    m_prevIndex = index;
    return trackItem;
}

void PlaylistPopulatorPrivate::evaluateChunks(std::span<const PlaylistTrack> tracks, int index,
                                              std::deque<Chunk>& chunks)
{
    const int count = static_cast<int>(tracks.size());
    // Join outstanding tasks before their input goes out of scope on cancellation
    const auto finish = scopeGuard([&] {
        for(auto& chunk : chunks) {
            chunk.pending.waitForFinished();
        }
    });

    int next{0};
    const auto dispatch = [&](Chunk& chunk) {
        const int begin{next};
        next += std::min(count - begin, ChunkSize);
        chunk.pending = Utils::asyncExec([&chunk, tracks, index, begin, end = next] {
            chunk.rows.clear();
            for(int i{begin}; i < end; ++i) {
                if(chunk.evaluator.m_request.stopToken.stop_requested()) {
                    return;
                }
                const auto* previous = chunk.rows.empty() ? nullptr : &chunk.rows.back();
                chunk.rows.push_back(chunk.evaluator.evaluateTrack(tracks[i], index + i, previous));
            }
        });
    };

    for(auto& chunk : chunks) {
        dispatch(chunk);
    }

    // Consume in playlist order
    std::vector<EvaluatedTrack> ready;
    ready.reserve(ChunkSize);
    int consumed{0};
    for(size_t slot{0}; consumed < count; slot = (slot + 1) % chunks.size()) {
        auto& chunk = chunks[slot];
        chunk.pending.waitForFinished();
        if(!mayRun()) {
            return;
        }

        ready.swap(chunk.rows);
        if(next < count) {
            dispatch(chunk);
        }

        for(auto& row : ready) {
            if(!mayRun()) {
                return;
            }
            appendTrack(tracks[consumed], index + consumed, std::move(row));
            ++consumed;
        }
    }

    const auto& last = tracks.back();
    m_request.scriptSnapshot.data.playlistData.playlistId
        = last.playlistId.isValid() ? last.playlistId : m_request.playlistId;
}

void PlaylistPopulatorPrivate::evaluateFlatRows(std::span<const PlaylistTrack> tracks)
{
    for(const auto& track : tracks) {
        if(m_request.stopToken.stop_requested()) {
            return;
        }
        const int index = track.indexInPlaylist;
        if(!needsVirtualItem(track.track, index)) {
            continue;
        }
        PlaylistTrackItem row{track, 0, m_request.preset.track.rowHeight};
        prepareTrack(row, index);
        row.calculateHeight();
        auto& item
            = m_data.items.try_emplace(track.entryId, PlaylistItem::Track, std::move(row), nullptr).first->second;
        item.setKey(track.entryId);
        item.setBaseKey(track.entryId.toRfc4122());
    }
}

void PlaylistPopulatorPrivate::runBatch(PlaylistTrackList& playlist, int index, int end)
{
    const auto rows       = std::span<const PlaylistTrack>{playlist}.first(end);
    const auto tracks     = rows.subspan(index);
    const bool moreTracks = rows.size() < playlist.size();

    const int batchSize = static_cast<int>(tracks.size());
    const int poolSize  = QThreadPool::globalInstance()->maxThreadCount();
    const int workers   = std::min({4, batchSize / ChunkSize, poolSize});

    std::deque<Chunk> chunks;
    if(workers > 1) {
        for(int i{0}; i < workers; ++i) {
            auto& chunk = chunks.emplace_back(m_self);
            chunk.evaluator.prepareScripts(m_request);
            chunk.evaluator.m_virtualRows = m_virtualRows;
        }
    }

    const bool grouped = m_request.preset.header.isValid() || !m_parsedSubheaders.empty();
    if(m_virtualRows && !grouped) {
        if(chunks.empty()) {
            evaluateFlatRows(tracks);
        }
        else {
            std::atomic_size_t next{0};
            QtConcurrent::blockingMap(chunks, [&](Chunk& chunk) {
                while(!m_request.stopToken.stop_requested()) {
                    const size_t first = next.fetch_add(ChunkSize, std::memory_order_relaxed);
                    if(first >= tracks.size()) {
                        return;
                    }
                    chunk.evaluator.evaluateFlatRows(
                        tracks.subspan(first, std::min<size_t>(ChunkSize, tracks.size() - first)));
                }
            });
            for(auto& chunk : chunks) {
                m_data.items.merge(chunk.evaluator.m_data.items);
            }
        }
    }
    else {
        // Leave room for group nodes so they don't force a rehash near the end of the batch
        const auto count = tracks.size();
        if(m_virtualRows) {
            m_data.items.reserve(count / 4);
            m_data.blocks.reserve(count / 2);
        }
        else {
            m_data.items.reserve(grouped ? count + (count / 4) : count);
            m_data.trackParents.reserve(count);
            // Incremental batches need the model's existing parents and row insertion signals
            if(index == 0 && !moreTracks) {
                m_data.resetIndexes.emplace().byEntry.reserve(count);
            }
            if(!grouped && m_request.preset.track.isValid()) {
                m_data.nodes[m_root.key()].reserve(count);
            }
        }

        if(!chunks.empty()) {
            for(auto& chunk : chunks) {
                chunk.rows.reserve(ChunkSize);
            }
            evaluateChunks(tracks, index, chunks);
        }
        else {
            for(const PlaylistTrack& track : tracks) {
                if(!mayRun()) {
                    return;
                }
                appendTrack(track, index, evaluateTrack(track, index));
                ++index;
            }
        }
        if(!mayRun()) {
            return;
        }
        updateContainers(chunks, rows);
    }

    if(!mayRun()) {
        return;
    }

    if(m_virtualRows) {
        // The worker still needs the preloaded rows to finish groups across the batch boundary
        if(moreTracks) {
            m_data.virtualTracks.assign(rows.begin(), rows.end());
        }
        else {
            m_data.virtualTracks = std::move(playlist);
        }
    }
    Q_EMIT m_self->populated(std::make_shared<PendingData>(takeBatchData(moreTracks)));
}

void PlaylistPopulatorPrivate::runTracksGroup(const std::map<int, PlaylistTrackList>& tracks)
{
    m_collectInsertedTracks = true;

    int nextIndex{m_request.trackCount};
    for(const auto& [index, trackGroup] : tracks) {
        std::vector<UId> trackKeys;

        int trackIndex = index >= 0 ? index : nextIndex;

        for(const PlaylistTrack& track : trackGroup) {
            if(!mayRun()) {
                return;
            }
            if(const auto* trackItem = appendTrack(track, trackIndex, evaluateTrack(track, trackIndex))) {
                trackKeys.push_back(trackItem->key());
            }
            ++trackIndex;
        }

        nextIndex = trackIndex;
        m_data.indexNodes.emplace(index, trackKeys);
    }

    std::deque<Chunk> chunks;
    updateContainers(chunks, {});

    if(!mayRun()) {
        return;
    }

    Q_EMIT m_self->populatedTrackGroup(std::make_shared<PendingData>(takeBatchData(false)));
}

PlaylistPopulator::PlaylistPopulator(QObject* parent)
    : Worker{parent}
    , p{std::make_unique<PlaylistPopulatorPrivate>(this)}
{
    qRegisterMetaType<PendingDataPtr>("Fooyin::PendingDataPtr");
}

PlaylistPopulator::~PlaylistPopulator() = default;

void PlaylistPopulator::run(const PlaylistPopulationRequest& request, PlaylistTrackList tracks)
{
    if(request.stopToken.stop_requested()) {
        return;
    }

    p->resetState();

    if(!p->prepareRequest(request)) {
        return;
    }

    const int count        = static_cast<int>(tracks.size());
    const int preloadCount = request.preloadCount > 0 ? std::min(request.preloadCount, count) : count;
    p->m_virtualRows       = p->canUseVirtualRows(tracks);
    if(count > 0) {
        p->runBatch(tracks, 0, preloadCount);
    }
    if(preloadCount < count && p->mayRun()) {
        p->runBatch(tracks, preloadCount, count);
    }

    p->resetState();
    if(p->mayRun()) {
        Q_EMIT populationFinished(request.generation);
    }

    setState(Idle);
}

void PlaylistPopulator::runTracks(const PlaylistPopulationRequest& request,
                                  const std::map<int, PlaylistTrackList>& tracks)
{
    if(request.stopToken.stop_requested()) {
        return;
    }

    p->resetState();
    if(!p->prepareRequest(request)) {
        return;
    }

    p->runTracksGroup(tracks);
    setState(Idle);
}

void PlaylistPopulator::updateTracks(const PlaylistPopulationRequest& request, const std::set<int>& columnsToUpdate,
                                     const TrackItemMap& tracks)
{
    if(!p->prepareRequest(request)) {
        return;
    }

    ItemList updatedTracks;

    for(const auto& [track, item] : tracks) {
        if(!p->mayRun()) {
            setState(Idle);
            return;
        }

        PlaylistTrackItem& trackData = std::get<0>(item.data());

        trackData.setTrack(track);
        p->prepareTrack(trackData, track.indexInPlaylist, columnsToUpdate);
        updatedTracks.push_back(item);
    }

    if(p->mayRun()) {
        Q_EMIT tracksUpdated(request.generation, request.scriptSnapshot.data, updatedTracks, columnsToUpdate);
    }

    setState(Idle);
}

void PlaylistPopulator::updateHeaders(const PlaylistPopulationRequest& request, const HeaderUpdateList& headers)
{
    if(!p->prepareRequest(request)) {
        return;
    }

    ItemKeyMap updatedHeaders;

    for(const auto& headerRequest : headers) {
        if(!p->mayRun()) {
            setState(Idle);
            return;
        }

        PlaylistItem item = headerRequest.item;
        auto& header      = std::get<PlaylistContainerItem>(item.data());
        p->updateContainerText(header, item.type(), header.scriptIndex(), headerRequest.tracks);
        updatedHeaders.emplace(item.key(), std::move(item));
    }

    if(p->mayRun()) {
        Q_EMIT headersUpdated(request.generation, request.scriptSnapshot.data, updatedHeaders);
    }

    setState(Idle);
}
} // namespace Fooyin

#include "moc_playlistpopulator.cpp"
