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

constexpr auto ChunkSize = 1024;

namespace Fooyin {
class PlaylistPopulatorPrivate
{
public:
    explicit PlaylistPopulatorPrivate(PlaylistPopulator* self)
        : m_self{self}
    { }

    struct ContainerState
    {
        PlaylistItem* item;
        TrackList tracks;
        bool emitted{false};
        bool dirty{false};
    };

    struct ActiveGroup
    {
        QString value;
        ContainerState* state{nullptr};
    };

    struct Chunk;

    struct EvaluatedTrack
    {
        QString header;
        std::vector<std::optional<QString>> subheaders;
        std::optional<PlaylistTrackItem> item;
        UId key;
    };

    [[nodiscard]] bool mayRun() const;

    void resetState();

    void prepareScripts(const PlaylistPopulationRequest& request);
    bool prepareRequest(const PlaylistPopulationRequest& request);

    PlaylistItem* getOrInsertItem(const UId& key, PlaylistItem::ItemType type, Data item, PlaylistItem* parent,
                                  const Md5Hash& baseKey);

    RichText evaluateTrackScript(const Track& track, const ScriptContext& context);
    RichText evaluateGroupScript(const ParsedScript& parsedScript, const TrackList& tracks,
                                 const ScriptContext& context);
    ScriptContext makeContext(int index = -1, int depth = 0, const Track* track = nullptr);
    PendingData takeBatchData(bool moreTracks);
    void updateContainerText(PlaylistContainerItem& container, PlaylistItem::ItemType type, int scriptIndex,
                             const TrackList& tracks);

    void evaluateContainer(ContainerState& state);
    void updateContainers(std::deque<Chunk>& chunks);

    void addToGroup(ActiveGroup& group, const QString& value, const Track& track, PlaylistItem*& parent, int index,
                    int scriptIndex);
    EvaluatedTrack evaluateTrack(const PlaylistTrack& track, int index);
    PlaylistItem* appendTrack(const PlaylistTrack& track, int index, EvaluatedTrack&& row);
    void evaluateChunks(std::span<const PlaylistTrack> tracks, int index, std::deque<Chunk>& chunks);

    void runBatch(int size, int index);
    void runTracksGroup(const std::map<int, PlaylistTrackList>& tracks);

    PlaylistPopulator* m_self;
    PlaylistPopulationRequest m_request;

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

    struct ParsedTrackRow
    {
        std::vector<ParsedScript> columns;
        ParsedScript text;
        bool hasEditors{false};
    };
    ParsedTrackRow m_parsedTrack;

    ScriptParser m_parser;
    ScriptFormatter m_formatter;

    int m_prevIndex{0};
    PlaylistItem m_root;
    PendingData m_data;
    ItemKeyMap m_preloadItems;

    // Active groups keep pointers to these states across insertions and preload batches
    std::deque<ContainerState> m_headers;
    PlaylistTrackList m_tracks;
    qsizetype m_nextTrack{0};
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

bool PlaylistPopulatorPrivate::mayRun() const
{
    return m_self->mayRun();
}

void PlaylistPopulatorPrivate::resetState()
{
    m_data.clear();
    m_preloadItems.clear();
    m_headers.clear();
    m_tracks.clear();
    m_nextTrack    = 0;
    m_parsedHeader = {};
    m_parsedSubheaders.clear();
    m_parsedTrack = {};
}

void PlaylistPopulatorPrivate::prepareScripts(const PlaylistPopulationRequest& request)
{
    m_request = request;
    m_formatter.setBaseFont(request.font);

    m_parsedHeader.grouping = m_parser.parse(m_request.preset.header.grouping);
    m_parsedHeader.text     = m_parser.parse(m_request.preset.header.text.script);

    m_parsedSubheaders.clear();
    m_parsedSubheaders.reserve(m_request.preset.subHeaders.size());
    for(const auto& subheader : std::as_const(m_request.preset.subHeaders)) {
        m_parsedSubheaders.emplace_back(m_parser.parse(subheader.grouping), m_parser.parse(subheader.text.script));
    }

    m_parsedTrack = {};
    if(!m_request.columns.empty()) {
        m_parsedTrack.columns.reserve(m_request.columns.size());
        for(const auto& column : m_request.columns) {
            m_parsedTrack.columns.push_back(m_parser.parse(column.field));
        }
    }
    else {
        m_parsedTrack.text       = m_parser.parse(m_request.preset.track.text.script);
        m_parsedTrack.hasEditors = hasInlineTrackEditors(m_parsedTrack.text);
    }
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
        if(m_data.resetIndexes && parent != &m_root) {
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

RichText PlaylistPopulatorPrivate::evaluateTrackScript(const Track& track, const ScriptContext& context)
{
    return evaluateInlineTrackScript(m_parser, m_formatter, m_parsedTrack.text, track, context, m_request.scriptOptions,
                                     m_parsedTrack.hasEditors);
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

ScriptContext PlaylistPopulatorPrivate::makeContext(int index, int depth, const Track* track)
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

    return batch;
}

void PlaylistPopulatorPrivate::updateContainerText(PlaylistContainerItem& container, PlaylistItem::ItemType type,
                                                   int scriptIndex, const TrackList& tracks)
{
    if(tracks.empty()) {
        container.setTitle({});
        container.setSubtitle({});
        container.clearCoverTrack();
        container.calculateSize();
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
    container.calculateSize();
}

void PlaylistPopulatorPrivate::evaluateContainer(ContainerState& state)
{
    const auto& item = *state.item;
    auto& container  = std::get<PlaylistContainerItem>(item.data());
    updateContainerText(container, item.type(), container.scriptIndex(), state.tracks);
}

void PlaylistPopulatorPrivate::updateContainers(std::deque<Chunk>& chunks)
{
    static constexpr size_t BlockSize = 64;

    const bool parallel = !chunks.empty() && m_headers.size() >= chunks.size() * BlockSize;
    if(parallel) {
        std::atomic_size_t next{0};
        QtConcurrent::blockingMap(chunks, [&](Chunk& chunk) {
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
                        local.evaluateContainer(m_headers[i]);
                    }
                }
            }
        });
    }

    for(auto& state : m_headers) {
        if(!mayRun()) {
            return;
        }
        if(!state.dirty) {
            continue;
        }
        if(!parallel) {
            evaluateContainer(state);
        }
        auto& item = *state.item;
        if(state.emitted) {
            m_data.updatedItems.insert_or_assign(item.key(), item);
        }
        state.emitted = true;
        state.dirty   = false;
    }
}

void PlaylistPopulatorPrivate::addToGroup(ActiveGroup& group, const QString& value, const Track& track,
                                          PlaylistItem*& parent, int index, int scriptIndex)
{
    if(!group.state || index != m_prevIndex + 1 || group.state->item->parent() != parent || group.value != value) {
        const bool header  = scriptIndex < 0;
        const auto baseKey = header ? Utils::generateMd5Hash(value) : Utils::generateMd5Hash(parent->baseKey(), value);

        PlaylistContainerItem container{header ? PlaylistContainerItem::LayoutKind::Header
                                               : PlaylistContainerItem::LayoutKind::Subheader};
        container.setRowHeight(header ? m_request.preset.header.rowHeight
                                      : m_request.preset.subHeaders.at(scriptIndex).rowHeight);
        container.setScriptIndex(scriptIndex);

        auto* item  = getOrInsertItem(UId::create(), header ? PlaylistItem::Header : PlaylistItem::Subheader, container,
                                      parent, baseKey);
        group.value = value;
        group.state = &m_headers.emplace_back(item);
    }

    group.state->tracks.emplace_back(track);
    group.state->dirty = true;
    parent             = group.state->item;
}

PlaylistPopulatorPrivate::EvaluatedTrack PlaylistPopulatorPrivate::evaluateTrack(const PlaylistTrack& track, int index)
{
    auto& playlist      = m_request.scriptSnapshot.data.playlistData;
    playlist.playlistId = track.playlistId.isValid() ? track.playlistId : m_request.playlistId;
    playlist.entryId    = track.entryId;

    EvaluatedTrack row;
    int depth{0};

    if(m_request.preset.header.isValid()) {
        const auto& grouping
            = m_request.preset.header.grouping.isEmpty() ? m_parsedHeader.text : m_parsedHeader.grouping;
        row.header = m_parser.evaluate(grouping, track.track, makeContext(index, depth), m_request.scriptOptions);
        ++depth;
    }

    row.subheaders.resize(m_parsedSubheaders.size());
    for(int i{0}; std::cmp_less(i, m_parsedSubheaders.size()); ++i) {
        auto& parsed       = m_parsedSubheaders[i];
        const auto context = makeContext(index, depth);
        const auto text    = m_parser.evaluate(parsed.text, track.track, context, m_request.scriptOptions);
        if(text != parsed.lastText) {
            parsed.lastText      = text;
            const auto formatted = m_formatter.evaluate(text);
            parsed.hasText
                = std::ranges::any_of(formatted.blocks, [](const auto& block) { return !block.text.isEmpty(); });
        }

        if(parsed.hasText) {
            row.subheaders[i] = m_request.preset.subHeaders.at(i).grouping.isEmpty()
                                  ? text
                                  : m_parser.evaluate(parsed.grouping, track.track, context, m_request.scriptOptions);
            ++depth;
        }
    }

    if(!m_request.preset.track.isValid()) {
        return row;
    }

    const auto& context = makeContext(index, depth, &track.track);

    PlaylistTrackItem playlistTrack = [&] {
        if(!m_request.columns.empty()) {
            std::vector<RichText> trackColumns;
            trackColumns.reserve(m_request.columns.size());
            for(size_t i{0}; i < m_request.columns.size(); ++i) {
                const auto evalScript
                    = m_parser.evaluate(m_parsedTrack.columns.at(i), track.track, context, m_request.scriptOptions);
                trackColumns.emplace_back(m_formatter.evaluate(evalScript));
            }
            return PlaylistTrackItem{std::move(trackColumns), track};
        }

        const auto text = evaluateTrackScript(track.track, context);
        return PlaylistTrackItem{richTextForAlignment(text, RichAlignment::Left),
                                 richTextForAlignment(text, RichAlignment::Right), track};
    }();

    playlistTrack.setPlayingIcon(context.playlistData->playingIcon);
    playlistTrack.setRowHeight(m_request.preset.track.rowHeight);
    playlistTrack.setDepth(depth);
    playlistTrack.calculateHeight();

    row.item.emplace(std::move(playlistTrack));
    row.key = UId::create();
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
                chunk.rows.push_back(chunk.evaluator.evaluateTrack(tracks[i], index + i));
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

void PlaylistPopulatorPrivate::runBatch(int size, int index)
{
    if(size <= 0 || std::cmp_greater_equal(m_nextTrack, m_tracks.size())) {
        return;
    }

    const auto remainingTracks = static_cast<qsizetype>(m_tracks.size()) - m_nextTrack;
    const int batchSize        = std::min(size, static_cast<int>(remainingTracks));
    const auto tracksBatch     = std::span<const PlaylistTrack>{m_tracks}.subspan(m_nextTrack, batchSize);

    // Leave room for group nodes so they don't force a rehash near the end of the batch
    const auto count   = tracksBatch.size();
    const bool grouped = m_request.preset.header.isValid() || !m_parsedSubheaders.empty();
    m_data.items.reserve(grouped ? count + (count / 4) : count);
    m_data.trackParents.reserve(count);
    // A complete reset owns the entire tree except the root
    // Incremental batches need the model's existing parents and row insertion signals
    if(count == m_tracks.size()) {
        m_data.resetIndexes.emplace().byEntry.reserve(count);
    }
    if(!grouped && m_request.preset.track.isValid()) {
        m_data.nodes[m_root.key()].reserve(count);
    }

    const int poolSize = QThreadPool::globalInstance()->maxThreadCount();
    const int workers  = std::min({std::clamp(poolSize / 2, 4, 8), batchSize / ChunkSize, poolSize});

    std::deque<Chunk> chunks;
    if(workers > 1) {
        for(int i{0}; i < workers; ++i) {
            auto& chunk = chunks.emplace_back(m_self);
            chunk.evaluator.prepareScripts(m_request);
            chunk.rows.reserve(ChunkSize);
        }

        evaluateChunks(tracksBatch, index, chunks);

        if(!mayRun()) {
            return;
        }
    }
    else {
        int i{index};
        for(const PlaylistTrack& track : tracksBatch) {
            if(!mayRun()) {
                return;
            }
            appendTrack(track, i, evaluateTrack(track, i));
            ++i;
        }
    }

    updateContainers(chunks);

    if(!mayRun()) {
        return;
    }

    auto data = std::make_shared<PendingData>(takeBatchData(batchSize < remainingTracks));
    Q_EMIT m_self->populated(std::move(data));

    m_nextTrack += batchSize;

    const auto remaining = static_cast<int>(m_tracks.size() - m_nextTrack);
    runBatch(remaining, index + batchSize);
}

void PlaylistPopulatorPrivate::runTracksGroup(const std::map<int, PlaylistTrackList>& tracks)
{
    int nextIndex = m_request.trackCount;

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
    updateContainers(chunks);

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

void PlaylistPopulator::run(const PlaylistPopulationRequest& request, const PlaylistTrackList& tracks)
{
    if(request.stopToken.stop_requested()) {
        return;
    }

    p->resetState();

    if(!p->prepareRequest(request)) {
        return;
    }

    p->m_tracks = tracks;

    const int preloadCount = request.preloadCount > 0 ? request.preloadCount : static_cast<int>(tracks.size());
    p->runBatch(preloadCount, 0);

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

    const auto& columns = request.columns;

    ItemList updatedTracks;

    for(const auto& [track, item] : tracks) {
        if(!p->mayRun()) {
            setState(Idle);
            return;
        }

        PlaylistTrackItem& trackData = std::get<0>(item.data());

        trackData.setTrack(track);
        p->m_request.scriptSnapshot.data.playlistData.playlistId
            = track.playlistId.isValid() ? track.playlistId : p->m_request.playlistId;
        p->m_request.scriptSnapshot.data.playlistData.entryId = track.entryId;
        const auto& context
            = p->makeContext(trackData.track().indexInPlaylist, trackData.depth(), &trackData.track().track);
        trackData.setPlayingIcon(context.playlistData->playingIcon);

        if(!columnsToUpdate.empty()) {
            std::vector<RichText> trackColumns;
            trackColumns.reserve(columns.size());
            for(size_t i{0}; i < columns.size(); ++i) {
                const int columnIndex = static_cast<int>(i);
                if(columnsToUpdate.contains(columnIndex)) {
                    const auto evalScript = p->m_parser.evaluate(p->m_parsedTrack.columns.at(i), track.track, context,
                                                                 p->m_request.scriptOptions);
                    trackColumns.emplace_back(p->m_formatter.evaluate(evalScript));
                }
                else {
                    trackColumns.emplace_back(trackData.column(columnIndex));
                }
            }
            trackData.setColumns(trackColumns);
        }
        else {
            const auto text = p->evaluateTrackScript(track.track, context);
            trackData.setLeftRight(richTextForAlignment(text, RichAlignment::Left),
                                   richTextForAlignment(text, RichAlignment::Right));
        }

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
