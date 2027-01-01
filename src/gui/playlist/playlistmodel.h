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

#pragma once

#include "playlistcolumn.h"
#include "playlistitem.h"
#include "playlistpopulator.h"
#include "playlistpreset.h"
#include "scripting/inlinetrackeditors.h"
#include "widgets/expandedtreeview/treelayoutprovider.h"

#include <core/player/playerdefs.h>
#include <core/playlist/playlist.h>
#include <core/scripting/scriptcontextservice.h>
#include <gui/brushsource.h>
#include <gui/guisettings.h>
#include <utils/timer.h>
#include <utils/treemodel.h>

#include <QColor>
#include <QFont>
#include <QPixmap>
#include <QThread>

#include <deque>
#include <expected>
#include <memory>
#include <optional>
#include <set>
#include <unordered_map>

namespace Fooyin {
enum class MetadataEditDestination : uint8_t;
class AudioLoader;
class CoverProvider;
class MusicLibrary;
class Playlist;
class GuiStyleProvider;
class PlayerController;
class PlaylistInteractor;
struct PlaylistPreset;
struct PlaylistTrack;
class SettingsManager;
class SignalThrottler;

struct TrackIndexResult
{
    QModelIndex index;
    bool endOfPlaylist{false};
};

using TrackGroups = std::map<int, PlaylistTrackList>;

struct TrackIndexRange
{
    int first{0};
    int last{0};

    [[nodiscard]] int count() const
    {
        return last - first + 1;
    }
};
using TrackIndexRangeList = std::vector<TrackIndexRange>;

struct MoveOperationGroup
{
    int index;
    TrackIndexRangeList tracksToMove;
};
using MoveOperation = std::vector<MoveOperationGroup>;

class PlaylistModel : public TreeModelBase,
                      public TreeLayoutProvider
{
    Q_OBJECT

public:
    PlaylistModel(PlaylistInteractor* playlistInteractor, AudioLoader* audioLoader, CoverProvider* coverProvider,
                  SettingsManager* settings, GuiStyleProvider* styleProvider, ScriptContextService* scriptContext,
                  SignalThrottler* resetThrottler, QObject* parent = nullptr);
    ~PlaylistModel() override;

    [[nodiscard]] QModelIndex index(int row, int column, const QModelIndex& parent) const override;
    [[nodiscard]] QModelIndex parent(const QModelIndex& index) const override;
    [[nodiscard]] int rowCount(const QModelIndex& parent) const override;
    [[nodiscard]] std::vector<RowRange> treeRowRanges(int heightRole, const RangeStart& start) const override;
    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex& index) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    bool setHeaderData(int section, Qt::Orientation orientation, const QVariant& value, int role) override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent) const override;

    [[nodiscard]] QStringList mimeTypes() const override;
    [[nodiscard]] bool canDropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column,
                                       const QModelIndex& parent) const override;
    [[nodiscard]] Qt::DropActions supportedDragActions() const override;
    [[nodiscard]] Qt::DropActions supportedDropActions() const override;
    [[nodiscard]] QMimeData* mimeData(const QModelIndexList& indexes) const override;
    bool dropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column,
                      const QModelIndex& parent) override;

    [[nodiscard]] bool playlistIsLoaded() const;

    enum class BulkEditError : uint8_t
    {
        InvalidRequest = 0,
        NoChanges,
    };
    struct BulkEditResult
    {
        TrackList tracks;
        bool ratingField{false};
        bool loveField{false};
    };
    [[nodiscard]] std::expected<BulkEditResult, BulkEditError> setBulkData(const QModelIndexList& indexes,
                                                                           const QVariant& value, bool restore = false);

    MoveOperation moveTracks(const MoveOperation& operation);

    [[nodiscard]] Qt::Alignment columnAlignment(int column) const;
    void changeColumnAlignment(int column, Qt::Alignment alignment);
    void setInlineEditorSelection(QItemSelectionModel* selection, const TrackList& tracks);
    void resetColumnAlignment(int column);
    void resetColumnAlignments();

    void setPixmapColumnSize(int column, int size);
    void setPixmapColumnSizes(const std::vector<int>& sizes);
    void setPixmapPadding(int padding, int topPadding);
    void updateColours();
    void setMatchPlayingTrackByIdentity(bool enabled);

    [[nodiscard]] QModelIndex imageColumnGroupIndex(const QModelIndex& index) const;
    [[nodiscard]] QModelIndex firstImageColumnTrackIndex(const QModelIndex& index) const;

    void reset(PlaylistTrackList tracks);
    void reset(const PlaylistPreset& preset, const PlaylistColumnList& columns, Playlist* playlist,
               PlaylistTrackList tracks);
    void reset(const PlaylistPreset& preset, const PlaylistColumnList& columns, Playlist* playlist);

    void prefetchTrackText();

    [[nodiscard]] PlaylistTrack playingTrack() const;
    void stopAfterTrack(const QModelIndex& index);
    [[nodiscard]] TrackIndexResult trackIndexAtPlaylistIndex(int index) const;
    [[nodiscard]] QModelIndex indexAtPlaylistIndex(int index, bool includeEnd = false) const;
    [[nodiscard]] int playlistIndexForTrackEntry(const UId& entryId) const;
    QModelIndex indexAtTrackEntry(const UId& entryId) const;
    [[nodiscard]] QModelIndexList indexesOfTrackId(int id);

    void insertTracks(const TrackGroups& tracks);
    void updateTracks(const std::vector<int>& indexes);
    void refreshMovedTracks(std::vector<int> indexes);
    void refreshTracks(const std::vector<int>& indexes);
    void refreshTracks(const std::vector<int>& indexes, const std::set<int>& columns);
    void refreshPlaylistRows(const UId& playlistId, const std::vector<UId>& entryIds);
    void removeTracks(const QModelIndexList& indexes);
    void removeTracks(const TrackGroups& groups);

    void setHeaderText(QString text);
    void updateHeader(Playlist* playlist);

    bool removeColumn(int column);

    static TrackGroups saveTrackGroups(const QModelIndexList& indexes);

    void tracksAboutToBeChanged();
    void tracksChanged();

Q_SIGNALS:
    void metadataWriteRequested(const Fooyin::TrackList& tracks);
    void tracksLoved(const Fooyin::TrackList& tracks);
    void tracksRated(const Fooyin::TrackList& tracks);
    void playlistLoading();
    void playlistLoaded();
    void filesDropped(const QList<QUrl>& urls, int index);
    void tracksInserted(const Fooyin::TrackGroups& groups);
    void tracksMoved(const Fooyin::MoveOperation& operation);
    void trackGroupAboutToBeReinserted();
    void trackGroupApplied();

protected:
    void invalidateData() override;

public Q_SLOTS:
    void playingTrackChangeRequested(const Fooyin::PlaylistTrack& track);
    void playingTrackChanged(const Fooyin::PlaylistTrack& track);
    void playStateChanged(Fooyin::Player::PlayState state);

private:
    struct PlayingTrackIndexResolution
    {
        int index{-1};
        bool structuralRemapPending{false};
    };

    struct EditableTrackContext
    {
        int column{-1};
        QString writeField;
        bool ratingField{false};
        bool loveField{false};
    };
    [[nodiscard]] std::optional<EditableTrackContext> editableTrackContextForColumn(int column) const;
    [[nodiscard]] std::expected<EditableTrackContext, BulkEditError>
    editableTrackContext(const QModelIndex& index) const;
    [[nodiscard]] MetadataEditDestination inlineEditDestination(const Track& track) const;
    [[nodiscard]] bool metadataEditable(const QModelIndex& index) const;
    [[nodiscard]] bool canEditTrack(const Track& track, const EditableTrackContext& context) const;
    [[nodiscard]] std::expected<Track, BulkEditError> prepareEditedTrack(const QModelIndex& index,
                                                                         const EditableTrackContext& context,
                                                                         const QVariant& value, bool restore) const;

    QModelIndex rightIndex(const QModelIndex& index) const;
    [[nodiscard]] bool playingTrackMatchesPlaylistTrack(const PlaylistTrack& track, int index) const;
    void applyPlayingTrackOverlay(PlaylistTrackList& tracks) const;

    struct PendingLayout
    {
        PlaylistPreset preset;
        PlaylistColumnList columns;
    };

    PlaylistPopulationRequest populationRequest();
    [[nodiscard]] PlaylistPopulationRequest scriptRequest(const PendingLayout* layout = nullptr) const;

    void cancelPrefetch();
    void clearDeferredTracks();
    bool invalidateDeferredTrack(const UId& key);
    void sampleTrackHeight();
    [[nodiscard]] int deferredTrackHeight(const UId& key) const;
    void measureDeferredTrack(const UId& key, const PlaylistTrackItem& track) const;
    void applyPendingHeights();

    [[nodiscard]] const PlaylistTrackItem& displayTrack(const PlaylistItem& item) const;

    struct TrackRun
    {
        PlaylistItem* parent;
        int first{0};
        int row{0};
        int depth{0};
    };

    struct GroupRows
    {
        struct Block
        {
            int row{0};
            int first{0};
            PlaylistItem* header;
        };

        std::vector<Block> blocks;
        int count{0};
        int depth{0};

        [[nodiscard]] const Block& block(int row) const;
    };

    [[nodiscard]] PlaylistItem* rootItem() const;
    [[nodiscard]] QModelIndex createRowIndex(int row, int column, const PlaylistItem* parent) const;
    [[nodiscard]] PlaylistItem* rowParent(const QModelIndex& index) const;
    [[nodiscard]] int virtualPosition(const QModelIndex& index) const;
    [[nodiscard]] const TrackRun& trackRun(int position) const;
    [[nodiscard]] PlaylistItem* itemForIndex(const QModelIndex& index) const;
    [[nodiscard]] QModelIndex indexOfItem(const PlaylistItem* item) const;
    [[nodiscard]] const PlaylistItem* storedItem(const UId& key) const;
    [[nodiscard]] const PlaylistItem* storedTrackEntry(const UId& entryId) const;
    [[nodiscard]] PlaylistItem virtualItem(int row) const;
    [[nodiscard]] PlaylistItem createVirtualItem(int row) const;
    void updateVirtualTrack(const PlaylistItem& item, const std::set<int>& columns);
    [[nodiscard]] size_t loadedTrackCount() const;
    void clearRows();
    void appendGroups(PendingData& data);
    void populateVirtualRows(PendingData data);
    PlaylistItem* insertVirtualHeader(PlaylistItem* original, int row);
    void removeVirtualHeader(PlaylistItem* header);
    void updateVirtualRuns(PlaylistItem* parent, bool emptiedGroup);
    void moveVirtualRows(PlaylistItem* source, int row, int count, PlaylistItem* destination, int drop);
    bool moveVirtualTracks(TrackIndexRange range, int target);
    void materialiseVirtualRows();
    void populateModel(PendingData data);
    void queueTrackGroup(const TrackGroups& tracks, std::vector<int> replacedRows);
    void populateTrackGroup(PendingData data);
    void updateModel(ItemKeyMap data);
    void updateTracks(const ItemList& tracks, const std::set<int>& columnsUpdated);
    void applyTrackUpdate(PlaylistItem* node, const Data& data, const std::set<int>& columns);
    void mergeTrackParents(const TrackIdNodeMap& parents);
    void updatePlayingTrack(const PlaylistTrack& track, bool changeRequested);
    [[nodiscard]] bool tryUpdateTrackGroupInPlace(const PendingData& data);
    [[nodiscard]] bool hasSameParentChain(const PlaylistItem* currentParent, const PlaylistItem* updatedParent) const;

    [[nodiscard]] QFont playlistFont() const;

    [[nodiscard]] int trackHeightKey(const PlaylistTrackItem& track) const;
    QVariant trackData(const PlaylistItem* item, const QModelIndex& index, int role) const;
    QVariant headerData(PlaylistItem* item, int column, int role) const;

    enum class MergeResult : uint8_t
    {
        None = 0,
        Partial,
        Full,
    };

    QModelIndex findDropTarget(PlaylistItem* source, PlaylistItem* target, int& row);
    MergeResult canBeMerged(PlaylistItem*& currTarget, int& targetRow, PlaylistItemList& sourceParents,
                            int targetOffset);
    void handleTrackGroup(PendingData& data);

    int dropInsertRows(const PlaylistItemList& rows, const QModelIndex& target, int row);
    int dropMoveRows(const QModelIndex& source, const PlaylistItemList& rows, const QModelIndex& target, int row);

    bool insertPlaylistRows(const QModelIndex& target, int firstRow, int lastRow, const PlaylistItemList& children);
    bool movePlaylistRows(const QModelIndex& source, int firstRow, int lastRow, const QModelIndex& target, int row,
                          const PlaylistItemList& children);
    bool removePlaylistRows(int row, int count, const QModelIndex& parent);
    bool removePlaylistRows(int row, int count, PlaylistItem* parent);

    void removePlaylistRows(const QModelIndexList& indexes);

    void cleanupHeaders();
    void removeEmptyHeaders();
    void mergeHeaders();
    [[nodiscard]] TrackList collectHeaderTracks(PlaylistItem* header) const;
    [[nodiscard]] std::set<PlaylistItem*> currentHeadersOfTrack(int trackId);
    void updateHeaders();
    void sendHeaderUpdates(const std::vector<PlaylistItem*>& headers);
    void updateTrackIndexes(bool updateItems = true);
    void deleteNodes(PlaylistItem* node);

    [[nodiscard]] static QModelIndex topLevelContainerIndex(const QModelIndex& index);
    [[nodiscard]] QModelIndex firstLeafIndex(const QModelIndex& index) const;
    void updateScriptDependencies();
    void flushPendingScriptChanges();
    void refreshScriptData(const ScriptChanges& changes);
    void refreshPlaybackRows(const std::vector<int>& indexes, std::span<const ScriptDataSourceId> sources = {});
    [[nodiscard]] std::set<int> scriptColumns(std::span<const ScriptDataSourceId> sources) const;
    void coverUpdated(const Track& track);
    [[nodiscard]] PlaylistTrack persistentTrackForIndex(const QModelIndex& index) const;
    [[nodiscard]] bool playbackTrackMatchesPlaylistIndex(const PlaylistTrack& track, int index) const;
    [[nodiscard]] PlayingTrackIndexResolution resolvePlayingTrackIndex(const PlaylistTrack& track) const;
    [[nodiscard]] int trackIndexForIdentity(const Track& track) const;
    [[nodiscard]] int resolveTrackIndex(const PlaylistTrack& track) const;
    void syncPlayingTrackIndex();
    void syncStopAtTrackIndex();
    bool trackIsPlaying(const PlaylistTrack& track, int index) const;

    using MoveOperationItemGroups = std::vector<PlaylistItemList>;

    struct MoveOperationTargetGroups
    {
        int index;
        MoveOperationItemGroups groups;
    };
    using MoveOperationMap = std::vector<MoveOperationTargetGroups>;

    MoveOperationMap determineMoveOperationGroups(const MoveOperation& operation, bool merge = true);

    struct TrackItemResult
    {
        PlaylistItem* item;
        bool endOfPlaylist{false};
    };

    TrackItemResult itemForTrackIndex(int index);

    std::unique_ptr<PlaylistItem> m_root;
    AudioLoader* m_audioLoader;
    MusicLibrary* m_library;
    InlineEditorSelection m_inlineEditorSelection;
    PlayerController* m_playerController;
    ScriptContextService* m_scriptContext;
    SettingsManager* m_settings;
    GuiStyleProvider* m_styleProvider;
    CoverProvider* m_columnCoverProvider;
    CoverProvider* m_headerCoverProvider;

    UId m_id;
    bool m_resetting;
    QString m_headerText;

    BrushSource m_playingBrush;
    QVariant m_playingFont;
    QColor m_disabledColour;

    QThread m_populatorThread;
    PlaylistPopulator m_populator;
    Timer m_loadTimer;

    mutable PlaylistTextCache m_textCache;
    mutable std::optional<PlaylistTrackEvaluator> m_displayEvaluator;
    mutable std::unordered_map<UId, PlaylistTrackItem, UId::UIdHash> m_displayTracks;

    struct RowHeight
    {
        int position{-1};
        int height{0};
    };
    using RowHeights = std::unordered_map<UId, RowHeight, UId::UIdHash>;

    int m_defaultTrackHeight;
    RowHeights m_heightOverrides;
    mutable RowHeights m_pendingHeights;

    mutable int m_lastDisplayIndex;
    int m_prefetchIndex;
    std::stop_source m_prefetchStop;
    uint64_t m_populationGeneration;
    std::deque<std::vector<int>> m_pendingTrackGroups;

    bool m_playlistLoaded;
    std::unordered_map<PlaylistItem*, GroupRows> m_groups;
    std::vector<TrackRun> m_runs;
    PlaylistTrackList m_virtualTracks;
    std::unordered_map<int, std::vector<int>> m_virtualTrackIds;
    ItemKeyMap m_nodes;
    TrackIdNodeMap m_trackParents;
    std::map<int, UId> m_trackIndexes;
    mutable std::unordered_map<int, bool> m_metadataEditable;
    std::unordered_map<UId, UId, UId::UIdHash> m_trackEntryIndexes;

    std::optional<PendingLayout> m_pendingLayout;
    PlaylistPreset m_currentPreset;
    PlaylistColumnList m_columns;
    std::vector<Qt::Alignment> m_columnAlignments;
    std::vector<int> m_columnSizes;
    std::vector<int> m_pixmapColumns;
    int m_pixmapPadding;
    int m_pixmapPaddingTop;
    TrackEditorAppearance m_editorAppearance;

    ScriptSubscription* m_scriptSubscription;
    std::vector<ScriptDependencies> m_columnDependencies;
    std::vector<ScriptDependencies> m_headerDependencies;
    ScriptChanges m_pendingScriptChanges;

    Playlist* m_currentPlaylist;
    bool m_matchPlayingTrackByIdentity;
    Player::PlayState m_currentPlayState;
    PlaylistTrack m_playingTrack;
    PlaylistTrack m_stopAtTrack;
    QPersistentModelIndex m_playingIndex;
    QPersistentModelIndex m_preRequestPlayingIndex;
    QPersistentModelIndex m_stopAtIndex;
};
} // namespace Fooyin
