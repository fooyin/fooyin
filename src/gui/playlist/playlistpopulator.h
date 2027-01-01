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

#pragma once

#include "playlistcolumn.h"
#include "playlistitem.h"
#include "playlistpreset.h"

#include <core/player/playbackqueue.h>
#include <core/scripting/scriptcontextservice.h>

#include <core/track.h>
#include <utils/crypto.h>
#include <utils/id.h>
#include <utils/worker.h>

#include <memory>
#include <optional>
#include <ranges>
#include <stop_token>

namespace Fooyin {
class PlaylistPopulatorPrivate;

using ItemList       = std::vector<PlaylistItem>;
using TrackItemMap   = std::unordered_map<PlaylistTrack, PlaylistItem, PlaylistTrack::PlaylistTrackHash>;
using ItemKeyMap     = std::unordered_map<UId, PlaylistItem, UId::UIdHash>;
using NodeKeyMap     = std::unordered_map<UId, std::vector<UId>, UId::UIdHash>;
using TrackIdNodeMap = std::unordered_map<int, std::vector<UId>>;
using IndexGroupMap  = std::map<int, std::vector<UId>>;

struct PlaylistPopulationRequest
{
    uint64_t generation{0};
    std::stop_token stopToken;
    UId playlistId;
    int trackCount{0};
    PlaylistPreset preset;
    PlaylistColumnList columns;
    QFont font;
    int preloadCount{2000};
    ScriptSnapshot scriptSnapshot;
    ScriptEvaluationOptions scriptOptions;
    PlaylistTrack playingTrack;
    int stopAfterIndex{-1};
    PlaylistTrackIndexes queueIndexes;
    int queueTotal{0};
};

// Each evaluator owns its parser and mutable copy of the frozen script context
class PlaylistTrackEvaluator
{
public:
    static constexpr int InitialTrackRows = 128;

    void prepareTrackScripts(const PlaylistPopulationRequest& request);
    void formatTrack(PlaylistTrackItem& item, int index, const std::set<int>& columnsToUpdate = {});

protected:
    void setTrackContext(const PlaylistTrack& track);
    ScriptContext makeContext(int index = -1, int depth = 0, const Track* track = nullptr);

    PlaylistPopulationRequest m_request;

    struct ParsedTrackRow
    {
        std::vector<ParsedScript> columns;
        ParsedScript text;
        bool hasEditors{false};
    };
    ParsedTrackRow m_parsedTrack;

    ScriptParser m_parser;
    ScriptFormatter m_formatter;
};

struct HeaderUpdateRequest
{
    PlaylistItem item;
    TrackList tracks;
};
using HeaderUpdateList = std::vector<HeaderUpdateRequest>;

struct PendingData
{
    struct ResetIndexes
    {
        std::map<int, UId> byIndex;
        std::unordered_map<UId, UId, UId::UIdHash> byEntry;
    };

    uint64_t generation{0};
    UId playlistId;

    // In playlist order, each block adds one header or a consecutive run of tracks
    struct ChildBlock
    {
        UId parent;
        UId header;
        int first{0};
        int count{0};
    };

    // Includes the preloaded prefix so block offsets always refer to playlist positions
    PlaylistTrackList virtualTracks;
    std::vector<ChildBlock> blocks;
    ItemKeyMap items;
    ItemKeyMap updatedItems;
    NodeKeyMap nodes;
    std::vector<UId> containerOrder;
    TrackIdNodeMap trackParents;
    std::optional<ResetIndexes> resetIndexes;

    QString parent;
    int row{-1};

    IndexGroupMap indexNodes;

    void rebindParents(PlaylistItem* root = nullptr)
    {
        for(const auto& [parentKey, children] : nodes) {
            PlaylistItem* parentItem{nullptr};
            if(parentKey.isNull()) {
                parentItem = root;
            }
            else if(const auto it = items.find(parentKey); it != items.end()) {
                parentItem = &it->second;
            }
            for(const auto& childKey : children) {
                items.at(childKey).setParent(parentItem);
            }
        }
        for(auto& item : updatedItems | std::views::values) {
            item.setParent(nullptr);
        }
    }

    void clear()
    {
        generation = 0;
        playlistId = {};
        virtualTracks.clear();
        blocks.clear();
        items.clear();
        updatedItems.clear();
        nodes.clear();
        containerOrder.clear();
        trackParents.clear();
        resetIndexes.reset();
        row = -1;
        indexNodes.clear();
    }
};
using PendingDataPtr = std::shared_ptr<PendingData>;

class PlaylistPopulator : public Worker
{
    Q_OBJECT

public:
    explicit PlaylistPopulator(QObject* parent = nullptr);
    ~PlaylistPopulator() override;

    void run(const PlaylistPopulationRequest& request, PlaylistTrackList tracks);
    void runTracks(const PlaylistPopulationRequest& request, const std::map<int, PlaylistTrackList>& tracks);
    void updateTracks(const PlaylistPopulationRequest& request, const std::set<int>& columnsToUpdate,
                      const TrackItemMap& tracks);
    void updateHeaders(const PlaylistPopulationRequest& request, const HeaderUpdateList& headers);

Q_SIGNALS:
    void populationFinished(uint64_t generation);
    void populated(Fooyin::PendingDataPtr data);
    void populatedTrackGroup(Fooyin::PendingDataPtr data);
    void tracksUpdated(uint64_t generation, const Fooyin::ScriptContextData& context, const Fooyin::ItemList& tracks,
                       const std::set<int>& columnsUpdated);
    void headersUpdated(uint64_t generation, const Fooyin::ScriptContextData& context,
                        const Fooyin::ItemKeyMap& headers);

private:
    std::unique_ptr<PlaylistPopulatorPrivate> p;
};
} // namespace Fooyin

Q_DECLARE_METATYPE(Fooyin::PendingDataPtr)
