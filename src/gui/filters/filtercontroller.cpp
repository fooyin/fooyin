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

#include "filtercontroller.h"

#include "filtercolumnregistry.h"
#include "filtercontextmenu.h"
#include "filtermanager.h"
#include "filterpipeline.h"
#include "filterrows.h"
#include "filterwidget.h"
#include "guistyleutils.h"
#include "tracklistwidget.h"

#include <core/coresettings.h>
#include <core/library/librarymanager.h>
#include <core/library/musiclibrary.h>
#include <core/playlist/playlisthandler.h>
#include <core/plugins/coreplugincontext.h>
#include <core/scripting/trackqueryfilter.h>
#include <gui/contextmenuutils.h>
#include <gui/coverprovider.h>
#include <gui/coverrepository.h>
#include <gui/guiconstants.h>
#include <gui/guisettings.h>
#include <gui/guistyleprovider.h>
#include <gui/guiutils.h>
#include <gui/layout/editablelayout.h>
#include <gui/playlist/currentplaylistcontroller.h>
#include <gui/trackselectioncontroller.h>
#include <gui/widgetcontainer.h>
#include <gui/widgets/autoheaderview.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/async.h>
#include <utils/crypto.h>
#include <utils/settings/settingsmanager.h>

#include <QAction>
#include <QFuture>
#include <QLoggingCategory>
#include <QMenu>
#include <QPointer>
#include <QScopedValueRollback>

#include <ranges>
#include <stop_token>
#include <unordered_map>
#include <unordered_set>
#include <utility>

Q_LOGGING_CATEGORY(FILTER_CONTROLLER_TRACE, "fy.trace.filters.controller", QtInfoMsg)

using namespace Qt::StringLiterals;

namespace Fooyin::Filters {
namespace {
std::vector<FilterWidget*> dedupeFilters(const std::vector<FilterWidget*>& filters)
{
    std::vector<FilterWidget*> uniqueFilters;
    uniqueFilters.reserve(filters.size());

    std::unordered_set<FilterWidget*> seen;
    seen.reserve(filters.size());

    for(FilterWidget* filter : filters) {
        if(!filter || seen.contains(filter)) {
            continue;
        }

        seen.emplace(filter);
        uniqueFilters.push_back(filter);
    }

    return uniqueFilters;
}

void filterHeaderContextMenu(FilterWidget* widget, AutoHeaderView* header, const QPoint& pos)
{
    if(!header) {
        return;
    }

    auto* menu = new QMenu(widget);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    widget->addFilterHeaderMenu(menu, pos);
    menu->popup(header->mapToGlobal(pos));
}

Id makeUngroupedGroupId(const FyWidget* widget)
{
    return Id{"Fooyin.Filters.Ungrouped."}.append(widget ? widget->id() : Id{});
}

bool isUngroupedGroupId(const Id& groupId)
{
    return groupId.name().startsWith(QStringLiteral("Fooyin.Filters.Ungrouped."));
}

FyWidget* groupingScope(FyWidget* widget, const FyWidget* root)
{
    auto* current = widget;
    while(current && current != root) {
        auto* parent = current->findParent();
        if(const auto* container = qobject_cast<WidgetContainer*>(parent);
           container && container->hasIndependentChildren()) {
            return current;
        }
        current = parent;
    }
    return current;
}

bool containsSummaryKey(const std::vector<RowKey>& keys)
{
    return std::ranges::any_of(keys, [](const RowKey& key) { return key.isEmpty(); });
}

struct FilterPatchStage
{
    Id widgetId;
    FilterColumnList columns;
    TrackList inputTracks;
    FilterRowList rows;
    std::optional<FilterRowList> searchedRows;
    FilterRowLookup rowLookup;
    std::vector<RowKey> selectedKeys;
    TrackList selectedTracks;
    QString searchText;
    bool selectionRestorePending{false};
    bool isActive{false};
};

struct FilterPatchResult
{
    std::vector<FilterPatchStage> stages;
    TrackList filteredTracks;
    bool hasActiveStages{false};
    bool cancelled{false};
};

FilterPatchResult calculateGroupPatch(FilterPatchResult snapshot, TrackList tracks, const TrackIds& changedTrackIds,
                                      const LibraryInfoMap& libraries, const FilterRowBuildContext& context,
                                      const ScriptSearchOptions& searchOptions, std::stop_token token)
{
    TrackList currentTracks = std::move(tracks);

    for(auto& stage : snapshot.stages) {
        if(token.stop_requested()) {
            snapshot.cancelled = true;
            break;
        }

        stage.rows        = patchFilterRows(libraries, stage.columns, stage.rows, stage.inputTracks, currentTracks,
                                            changedTrackIds, context);
        stage.inputTracks = std::move(currentTracks);

        if(!stage.searchText.isEmpty()) {
            stage.searchedRows = filterRowsBySearch(stage.searchText, stage.rows, stage.inputTracks, searchOptions,
                                                    libraries, stage.columns, context);
        }

        const auto& rows = stage.searchedRows ? *stage.searchedRows : stage.rows;
        stage.rowLookup.rebuildRows(rows);

        if(stage.selectionRestorePending && stage.inputTracks.empty()) {
            stage.isActive = !stage.selectedKeys.empty();
        }
        else {
            auto selection       = resolveFilterSelection(rows, stage.inputTracks, stage.selectedKeys, stage.rowLookup);
            stage.selectedKeys   = std::move(selection.selectedKeys);
            stage.selectedTracks = std::move(selection.selectedTracks);
            stage.isActive       = selection.isActive;
            stage.selectionRestorePending = false;
        }

        currentTracks            = stage.isActive ? stage.selectedTracks : stage.inputTracks;
        snapshot.hasActiveStages = snapshot.hasActiveStages || stage.isActive;
    }

    snapshot.cancelled = snapshot.cancelled || token.stop_requested();
    if(snapshot.hasActiveStages && !snapshot.cancelled) {
        snapshot.filteredTracks = std::move(currentTracks);
    }

    return snapshot;
}
} // namespace

class FilterControllerPrivate
{
public:
    struct WidgetLocation
    {
        Id groupId;
        int stageIndex{-1};
    };

    struct FilterStageState
    {
        Id widgetId;
        QPointer<FilterWidget> widget;

        TrackList inputTracks;
        TrackList selectedTracks;

        FilterRowList rows;
        std::optional<FilterRowList> searchedRows;
        FilterRowLookup rowLookup;

        std::vector<RowKey> selectedKeys;
        QString searchText;

        bool isActive{false};
        bool selectionRestorePending{false};
        FilterScrollPolicy scrollPolicy{FilterScrollPolicy::Preserve};
        uint64_t revision{0};
        uint64_t searchRevision{0};
    };

    struct FilterGroupState
    {
        Id id;
        std::vector<FilterWidget*> filters;
        std::vector<TrackListWidget*> viewers;
        std::vector<FilterStageState> stages;

        TrackList sourceTracks;
        TrackList finalFilteredTracks;
        bool hasActiveStages{false};
        uint64_t revision{0};
        bool recomputePending{false};
        bool recomputing{false};
        bool patchPending{false};
        bool patchRunning{false};
        uint64_t patchToken{0};
        std::unordered_set<int> pendingPatchIds;
        std::stop_source patchStop;
        QFuture<FilterPatchResult> patchFuture;
    };

    explicit FilterControllerPrivate(FilterController* self, ActionManager* actionManager,
                                     const CorePluginContext& core, CurrentPlaylistController* playlistController,
                                     TrackSelectionController* trackSelection, EditableLayout* editableLayout,
                                     CoverRepository* coverRepository, SettingsManager* settings,
                                     GuiStyleProvider* styleProvider);

    void handleAction(FilterWidget* filter, const TrackAction& action,
                      PlaylistAction::ActionOptions options = {}) const;
    void filterContextMenu(FilterWidget* widget, const QPoint& pos, WidgetContext* context, bool hasSelection) const;

    [[nodiscard]] FilterRowBuildContext rowBuildContext() const;
    [[nodiscard]] std::optional<WidgetLocation> widgetLocation(FilterWidget* widget) const;
    [[nodiscard]] std::optional<Id> widgetGroupId(FilterWidget* widget) const;
    FilterGroupState* groupState(FilterWidget* widget);
    FilterStageState* stageState(FilterWidget* widget);

    void updateFilterPlaylistActions(FilterWidget* filterWidget) const;
    void updateAllPlaylistActions();
    TrackList updateWidgetSelection(FilterStageState& stage) const;
    static const FilterRowList& rowsForSelection(const FilterStageState& stage);
    static void markStagesCurrent(FilterGroupState& group, int lastStageIndex);
    static void requestScrollReset(FilterGroupState& group, int firstStageIndex);
    void handleSelectionChanged(FilterWidget* filter, const std::vector<RowKey>& keys);
    void handleSearchChanged(FilterWidget* filter, const QString& search);

    void syncStages(FilterGroupState& group);
    void rebuildWidgetLocations(const FilterGroupState& group);
    void sortGroupedFilters(FilterGroupState& group);
    void scheduleRecompute(const Id& groupId, FilterScrollPolicy scrollPolicy = FilterScrollPolicy::Preserve);
    void scheduleAllRecomputes();
    void schedulePlaylistRecomputes(FilterScrollPolicy scrollPolicy = FilterScrollPolicy::Preserve);
    [[nodiscard]] bool usesCurrentPlaylist(const FilterGroupState& group) const;
    [[nodiscard]] TrackList sourceTracks(const FilterGroupState& group) const;
    void publishCurrentPlaylistSelection(const FilterGroupState& group) const;
    void publishGroupResult(const Id& groupId) const;
    void handleLibraryTracksPatched(const TrackList& changedTracks);
    bool patchGroup(const Id& groupId, const TrackList& sourceTracks, const TrackIds& changedTrackIds);
    void startGroupPatch(const Id& groupId);
    void applyGroupPatch(const Id& groupId, uint64_t revision, FilterPatchResult result);
    void recomputeGroup(const Id& groupId);
    void recomputeStage(const Id& groupId, int stageIndex, uint64_t revision, TrackList currentTracks, bool constrained,
                        QFuture<FilterRowList> pendingRows = {});
    void refreshStageSearch(const Id& groupId, int stageIndex, uint64_t revision);
    void publishStage(const Id& groupId, int stageIndex);

    void handleFilterUpdated(FilterWidget* widget);
    void handleConfigChanged(FilterWidget* widget);

    [[nodiscard]] Id initialGroup(FyWidget* widget) const;

    void attachWidget(FilterWidget* widget, const Id& publicGroupId);
    std::optional<Id> detachWidget(FilterWidget* widget);
    void attachViewer(TrackListWidget* widget, const Id& publicGroupId);
    std::optional<Id> detachViewer(TrackListWidget* widget);

    void recalculateIndexesOfGroup(const Id& groupId);
    [[nodiscard]] FilterGroups publicGroups() const;
    [[nodiscard]] std::optional<FilterGroup> publicGroup(const Id& id) const;

    FilterController* m_self;

    ActionManager* m_actionManager;
    CorePluginContext m_coreContext;
    PlayerController* m_player;
    MusicLibrary* m_library;
    LibraryManager* m_libraryManager;
    PlaylistHandler* m_playlistHandler;
    CurrentPlaylistController* m_playlistController;
    TrackSelectionController* m_trackSelection;
    std::shared_ptr<AudioLoader> m_audioLoader;
    CoverRepository* m_coverRepository;
    EditableLayout* m_editableLayout;
    SettingsManager* m_settings;
    GuiStyleProvider* m_styleProvider;

    FilterManager* m_manager;
    FilterColumnRegistry* m_columnRegistry;

    std::unordered_map<Id, FilterGroupState, Id::IdHash> m_groups;
    std::unordered_map<FilterWidget*, WidgetLocation> m_widgetLocations;
    std::unordered_set<FilterWidget*> m_ungrouped;
    std::unordered_map<TrackListWidget*, Id> m_viewerGroups;
    std::unordered_set<TrackListWidget*> m_ungroupedViewers;
    std::optional<Id> m_playlistSelectionGroup;
    bool m_selectPlaylistMatches{false};
    bool m_syncingSource{false};
    uint64_t m_nextPatchToken{0};
};

FilterControllerPrivate::FilterControllerPrivate(FilterController* self, ActionManager* actionManager,
                                                 const CorePluginContext& core,
                                                 CurrentPlaylistController* playlistController,
                                                 TrackSelectionController* trackSelection,
                                                 EditableLayout* editableLayout, CoverRepository* coverRepository,
                                                 SettingsManager* settings, GuiStyleProvider* styleProvider)
    : m_self{self}
    , m_actionManager{actionManager}
    , m_coreContext{core}
    , m_player{core.playerController}
    , m_library{core.library}
    , m_libraryManager{core.libraryManager}
    , m_playlistHandler{core.playlistHandler}
    , m_playlistController{playlistController}
    , m_trackSelection{trackSelection}
    , m_audioLoader{core.audioLoader}
    , m_coverRepository{coverRepository}
    , m_editableLayout{editableLayout}
    , m_settings{settings}
    , m_styleProvider{styleProvider}
    , m_manager{new FilterManager(m_self, m_editableLayout, m_self)}
    , m_columnRegistry{new FilterColumnRegistry(settings, m_self)}
{
    m_settings->subscribe<Settings::Core::UseVariousForCompilations>(m_self, [this] { scheduleAllRecomputes(); });
    m_styleProvider->subscribe(m_self,
                               [this, tracker = Gui::StyleChangeTracker{}](const ResolvedAppStyle& style) mutable {
                                   if(tracker.update(style, {u"Fooyin::Filters::FilterView"_s}).fonts) {
                                       scheduleAllRecomputes();
                                   }
                               });

    if(m_libraryManager) {
        QObject::connect(m_libraryManager, &LibraryManager::librariesChanged, m_self,
                         [this] { scheduleAllRecomputes(); });
    }
}

void FilterControllerPrivate::handleAction(FilterWidget* filter, const TrackAction& action,
                                           PlaylistAction::ActionOptions options) const
{
    if(!filter || action == TrackAction::None || !m_trackSelection) {
        return;
    }

    if(action == TrackAction::Play && filter->source() == FilterSource::CurrentPlaylist) {
        if(filter->sendPlayback()) {
            options |= PlaylistAction::StartPlayback;
        }
        m_trackSelection->executeAction(action, options);
        return;
    }

    auto request = m_trackSelection->prepareBrowsingAction(
        action, filter->sendPlayback(),
        {.name             = filter->source() == FilterSource::Library ? filter->playlistName() : QString{},
         .show             = filter->autoSwitch(),
         .preservePlayback = filter->preservePlaybackPlaylist()});
    request.options |= options;

    if(options.testFlag(PlaylistAction::TempPlaylist)) {
        if(const auto* selection = m_trackSelection->selectedSelection()) {
            const TrackSelection snapshot{*selection};
            m_trackSelection->executeAction(request, snapshot);
        }
    }
    else {
        m_trackSelection->executeAction(request, filter->widgetContext());
    }
}

void FilterControllerPrivate::filterContextMenu(FilterWidget* widget, const QPoint& pos, WidgetContext* context,
                                                bool hasSelection) const
{
    auto* menu = new QMenu(widget);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    if(m_trackSelection) {
        m_trackSelection->changePlaybackOnSend(context, widget->sendPlayback());
    }

    ContextMenuUtils::renderStaticContextMenu(
        menu, FilterContextMenu::DefaultItems,
        m_settings->fileValue(FilterContextMenu::LayoutKey, QStringList{}).toStringList(),
        m_settings->fileValue(FilterContextMenu::DisabledSectionsKey, FilterContextMenu::defaultDisabledSections())
            .toStringList(),
        [&](const auto& id, QMenu* targetMenu, const auto& sectionEnabled) {
            if(id == QLatin1StringView{Constants::Actions::AddToCurrent}) {
                if(!hasSelection || !m_trackSelection || !sectionEnabled(Constants::Actions::AddToCurrent)) {
                    return;
                }

                if(auto* addCurrentCmd = m_actionManager->command(Constants::Actions::AddToCurrent)) {
                    targetMenu->addAction(addCurrentCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::AddToActive}) {
                if(!hasSelection || !m_trackSelection || !sectionEnabled(Constants::Actions::AddToActive)) {
                    return;
                }

                if(auto* addActiveCmd = m_actionManager->command(Constants::Actions::AddToActive)) {
                    targetMenu->addAction(addActiveCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::SendToCurrent}) {
                if(!hasSelection || !m_trackSelection || !sectionEnabled(Constants::Actions::SendToCurrent)) {
                    return;
                }

                if(auto* sendCurrentCmd = m_actionManager->command(Constants::Actions::SendToCurrent)) {
                    targetMenu->addAction(sendCurrentCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::SendToNew}) {
                if(!hasSelection || !m_trackSelection || !sectionEnabled(Constants::Actions::SendToNew)) {
                    return;
                }

                if(auto* sendNewCmd = m_actionManager->command(Constants::Actions::SendToNew)) {
                    targetMenu->addAction(sendNewCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::AddToPlaylist}) {
                if(hasSelection && m_trackSelection && sectionEnabled(Constants::Actions::AddToPlaylist)) {
                    auto* playlistMenu = new QMenu(FilterWidget::tr("Add to playlist"), targetMenu);
                    m_trackSelection->addTrackAddToPlaylistContextMenu(playlistMenu, context);
                    targetMenu->addMenu(playlistMenu);
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::AddToQueue}) {
                if(!hasSelection || !m_trackSelection || !sectionEnabled(Constants::Actions::AddToQueue)) {
                    return;
                }

                if(auto* addQueueCmd = m_actionManager->command(Constants::Actions::AddToQueue)) {
                    targetMenu->addAction(addQueueCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::QueueNext}) {
                if(!hasSelection || !m_trackSelection || !sectionEnabled(Constants::Actions::QueueNext)) {
                    return;
                }

                if(auto* queueNextCmd = m_actionManager->command(Constants::Actions::QueueNext)) {
                    targetMenu->addAction(queueNextCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::SendToQueue}) {
                if(!hasSelection || !m_trackSelection || !sectionEnabled(Constants::Actions::SendToQueue)) {
                    return;
                }

                if(auto* sendToQueueCmd = m_actionManager->command(Constants::Actions::SendToQueue)) {
                    targetMenu->addAction(sendToQueueCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::RemoveFromQueue}) {
                if(!hasSelection || !m_trackSelection || !sectionEnabled(Constants::Actions::RemoveFromQueue)) {
                    return;
                }

                if(auto* removeQueueCmd = m_actionManager->command(Constants::Actions::RemoveFromQueue)) {
                    targetMenu->addAction(removeQueueCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{FilterContextMenu::FilterOptions}) {
                if(sectionEnabled(FilterContextMenu::FilterOptions)) {
                    auto* headerMenu = new QMenu(FilterWidget::tr("Filter options"), targetMenu);
                    targetMenu->addMenu(headerMenu);
                    widget->addFilterHeaderMenu(headerMenu, pos, false);
                }
                return;
            }
            if(id == QLatin1StringView{FilterContextMenu::Configure}) {
                if(sectionEnabled(FilterContextMenu::Configure)) {
                    auto* configure = new QAction(FilterWidget::tr("Configure…"), targetMenu);
                    QObject::connect(configure, &QAction::triggered, widget, [widget] { widget->openConfigDialog(); });
                    targetMenu->addAction(configure);
                }
                return;
            }
            if(id == QLatin1StringView{FilterContextMenu::TrackActions}) {
                if(hasSelection && m_trackSelection && sectionEnabled(FilterContextMenu::TrackActions)) {
                    m_trackSelection->addTrackContextMenu(targetMenu, context);
                }
            }
        });

    menu->popup(pos);
}

FilterRowBuildContext FilterControllerPrivate::rowBuildContext() const
{
    return {
        .font          = m_styleProvider->font(u"Fooyin::Filters::FilterView"_s),
        .ratingSymbols = Gui::ratingStarSymbols(*m_settings),
        .useVarious    = m_settings->value<Settings::Core::UseVariousForCompilations>(),
    };
}

std::optional<FilterControllerPrivate::WidgetLocation>
FilterControllerPrivate::widgetLocation(FilterWidget* widget) const
{
    if(!widget || !m_widgetLocations.contains(widget)) {
        return {};
    }

    return m_widgetLocations.at(widget);
}

std::optional<Id> FilterControllerPrivate::widgetGroupId(FilterWidget* widget) const
{
    const auto location = widgetLocation(widget);
    if(!location) {
        return {};
    }

    return location->groupId;
}

FilterControllerPrivate::FilterGroupState* FilterControllerPrivate::groupState(FilterWidget* widget)
{
    const auto location = widgetLocation(widget);
    if(!location || !m_groups.contains(location->groupId)) {
        return nullptr;
    }

    return &m_groups.at(location->groupId);
}

FilterControllerPrivate::FilterStageState* FilterControllerPrivate::stageState(FilterWidget* widget)
{
    const auto location = widgetLocation(widget);
    if(!location || !m_groups.contains(location->groupId)) {
        return nullptr;
    }

    auto& group = m_groups.at(location->groupId);
    if(location->stageIndex < 0 || std::cmp_greater_equal(location->stageIndex, group.stages.size())) {
        return nullptr;
    }

    auto& stage = group.stages.at(location->stageIndex);
    if(stage.widget != widget) {
        return nullptr;
    }

    return &stage;
}

void FilterControllerPrivate::updateFilterPlaylistActions(FilterWidget* filterWidget) const
{
    if(!filterWidget || !m_trackSelection) {
        return;
    }

    m_trackSelection->changePlaybackOnSend(filterWidget->widgetContext(), filterWidget->sendPlayback());
}

void FilterControllerPrivate::updateAllPlaylistActions()
{
    for(auto& [_, group] : m_groups) {
        for(FilterWidget* filterWidget : group.filters) {
            updateFilterPlaylistActions(filterWidget);
        }
    }
}

TrackList FilterControllerPrivate::updateWidgetSelection(FilterStageState& stage) const
{
    if(!stage.widget || !m_trackSelection) {
        return {};
    }

    TrackSelection selection;
    selection.tracks = Gui::sortTracksForLibraryViewerPlaylist(m_settings, stage.selectedTracks);

    if(stage.widget->source() == FilterSource::CurrentPlaylist) {
        if(const Playlist* playlist = m_playlistController->currentPlaylist()) {
            const std::set<Track> matchingTracks{stage.selectedTracks.cbegin(), stage.selectedTracks.cend()};
            const auto playlistTracks = playlist->playlistTracks();
            for(const PlaylistTrack& playlistTrack : playlistTracks) {
                if(!matchingTracks.contains(playlistTrack.track)) {
                    continue;
                }

                selection.playlistIndexes.push_back(playlistTrack.indexInPlaylist);
                selection.playlistEntryIds.push_back(playlistTrack.entryId);
            }

            selection.playlistId     = playlist->id();
            selection.playlistBacked = true;
            if(!selection.playlistIndexes.empty()) {
                selection.primaryPlaylistIndex = selection.playlistIndexes.front();
            }
        }
    }

    m_trackSelection->changeSelectedTracks(stage.widget->widgetContext(), selection);
    return std::move(selection.tracks);
}

const FilterRowList& FilterControllerPrivate::rowsForSelection(const FilterStageState& stage)
{
    return stage.searchedRows ? *stage.searchedRows : stage.rows;
}

void FilterControllerPrivate::markStagesCurrent(FilterGroupState& group, int lastStageIndex)
{
    if(lastStageIndex < 0) {
        return;
    }

    const int stageCount = std::min(lastStageIndex + 1, static_cast<int>(group.stages.size()));
    for(auto& state : group.stages | std::views::take(stageCount)) {
        state.revision = group.revision;
    }
}

void FilterControllerPrivate::requestScrollReset(FilterGroupState& group, int firstStageIndex)
{
    // Keep requests until publication so queued refreshes and async work can't discard them
    for(auto& stage : group.stages | std::views::drop(firstStageIndex)) {
        stage.scrollPolicy = FilterScrollPolicy::ResetIfChanged;
    }
}

void FilterControllerPrivate::handleSelectionChanged(FilterWidget* filter, const std::vector<RowKey>& keys)
{
    const auto location = widgetLocation(filter);
    auto* group         = groupState(filter);
    auto* stage         = stageState(filter);
    if(!location || !group || !stage) {
        return;
    }

    auto selection      = resolveFilterSelection(rowsForSelection(*stage), stage->inputTracks, keys, stage->rowLookup);
    stage->selectedKeys = std::move(selection.selectedKeys);
    stage->selectedTracks          = std::move(selection.selectedTracks);
    stage->isActive                = selection.isActive;
    stage->selectionRestorePending = false;
    const auto sortedTracks        = updateWidgetSelection(*stage);

    qCDebug(FILTER_CONTROLLER_TRACE) << "Filter selection changed:" << "group=" << group->id.name()
                                     << "filter=" << stage->widgetId.name() << "stage=" << location->stageIndex
                                     << "revisionBefore=" << group->revision
                                     << "selectedKeys=" << stage->selectedKeys.size()
                                     << "selectedTracks=" << stage->selectedTracks.size();

    if(filter->source() == FilterSource::Library && filter->playlistEnabled() && m_trackSelection) {
        m_trackSelection->updateResultsPlaylist(sortedTracks, {.name             = filter->playlistName(),
                                                               .show             = filter->autoSwitch(),
                                                               .preservePlayback = filter->preservePlaybackPlaylist()});
    }

    const int stageIndex      = location->stageIndex;
    const bool hasPriorActive = std::ranges::any_of(group->stages | std::views::take(stageIndex),
                                                    [](const FilterStageState& state) { return state.isActive; });

    if(usesCurrentPlaylist(*group)) {
        m_playlistSelectionGroup = group->id;
        m_selectPlaylistMatches  = std::ranges::any_of(keys, [](const RowKey& key) { return !key.isEmpty(); });
    }

    if(stage->searchText.isEmpty()) {
        stage->searchedRows.reset();
    }

    ++group->revision;
    markStagesCurrent(*group, stageIndex);

    if(group->patchRunning || group->patchPending) {
        requestScrollReset(*group, stageIndex + 1);
        scheduleRecompute(group->id);
        return;
    }

    TrackList nextTracks       = stage->isActive ? stage->selectedTracks : stage->inputTracks;
    const bool nextConstrained = hasPriorActive || stage->isActive;

    requestScrollReset(*group, stageIndex + 1);
    recomputeStage(group->id, stageIndex + 1, group->revision, std::move(nextTracks), nextConstrained);
}

void FilterControllerPrivate::handleSearchChanged(FilterWidget* filter, const QString& search)
{
    const auto location = widgetLocation(filter);
    auto* group         = groupState(filter);
    auto* stage         = stageState(filter);
    if(!location || !group || !stage) {
        return;
    }

    if(std::exchange(stage->searchText, search) == search) {
        return;
    }

    if(group->patchRunning || group->patchPending) {
        stage->selectedKeys.clear();
        stage->selectedTracks.clear();
        stage->isActive                = false;
        stage->selectionRestorePending = false;
        updateWidgetSelection(*stage);
        requestScrollReset(*group, location->stageIndex);
        scheduleRecompute(group->id);
        return;
    }

    if(!stage->selectedKeys.empty()) {
        stage->selectedKeys.clear();
        stage->selectedTracks.clear();
        stage->isActive                = false;
        stage->selectionRestorePending = false;
        updateWidgetSelection(*stage);

        ++group->revision;
        markStagesCurrent(*group, location->stageIndex);

        publishStage(group->id, location->stageIndex);
        requestScrollReset(*group, location->stageIndex);
        scheduleRecompute(group->id);
        return;
    }

    stage->scrollPolicy = FilterScrollPolicy::ResetIfChanged;

    if(group->recomputePending) {
        return;
    }

    refreshStageSearch(group->id, location->stageIndex, group->revision);
}

void FilterControllerPrivate::syncStages(FilterGroupState& group)
{
    group.filters = dedupeFilters(group.filters);

    if(!isUngroupedGroupId(group.id)) {
        sortGroupedFilters(group);
    }

    std::unordered_map<Id, FilterStageState, Id::IdHash> existing;
    for(auto& stage : group.stages) {
        existing.emplace(stage.widgetId, std::move(stage));
    }

    std::vector<FilterStageState> stages;
    stages.reserve(group.filters.size());

    for(FilterWidget* filter : group.filters) {
        FilterStageState stage;
        if(existing.contains(filter->id())) {
            stage = std::move(existing.at(filter->id()));
        }

        stage.widgetId = filter->id();
        stage.widget   = filter;

        if(stage.searchText.isNull()) {
            stage.searchText = filter->searchText();
        }
        if(stage.selectedKeys.empty()) {
            stage.selectedKeys            = filter->selectedKeys();
            stage.selectionRestorePending = filter->selectionRestorePending();
        }

        stages.push_back(std::move(stage));
    }

    group.stages = std::move(stages);
    rebuildWidgetLocations(group);
}

void FilterControllerPrivate::rebuildWidgetLocations(const FilterGroupState& group)
{
    for(int stageIndex{0}; std::cmp_less(stageIndex, group.stages.size()); ++stageIndex) {
        if(FilterWidget* widget = group.stages.at(stageIndex).widget) {
            m_widgetLocations[widget] = WidgetLocation{
                .groupId    = group.id,
                .stageIndex = stageIndex,
            };
        }
    }
}

void FilterControllerPrivate::sortGroupedFilters(FilterGroupState& group)
{
    std::ranges::stable_sort(group.filters, [](const FilterWidget* left, const FilterWidget* right) {
        return left->index() < right->index();
    });
}

void FilterControllerPrivate::scheduleRecompute(const Id& groupId, FilterScrollPolicy scrollPolicy)
{
    if(!m_styleProvider->isResolved()) {
        return;
    }

    if(!m_groups.contains(groupId)) {
        return;
    }

    auto& group        = m_groups.at(groupId);
    group.patchPending = false;
    group.pendingPatchIds.clear();
    group.patchStop.request_stop();

    if(scrollPolicy == FilterScrollPolicy::ResetIfChanged) {
        requestScrollReset(group, 0);
    }
    if(std::exchange(group.recomputePending, true)) {
        return;
    }
    ++group.revision;

    QMetaObject::invokeMethod(
        m_self,
        [this, groupId] {
            if(!m_groups.contains(groupId)) {
                return;
            }

            auto& currentGroup = m_groups.at(groupId);
            if(!currentGroup.recomputePending || currentGroup.patchRunning) {
                return;
            }
            currentGroup.recomputePending = false;
            recomputeGroup(groupId);
        },
        Qt::QueuedConnection);
}

void FilterControllerPrivate::scheduleAllRecomputes()
{
    for(const auto& groupId : m_groups | std::views::keys) {
        scheduleRecompute(groupId);
    }
}

void FilterControllerPrivate::schedulePlaylistRecomputes(FilterScrollPolicy scrollPolicy)
{
    for(const auto& [groupId, group] : m_groups) {
        if(usesCurrentPlaylist(group)) {
            scheduleRecompute(groupId, scrollPolicy);
        }
    }
}

bool FilterControllerPrivate::usesCurrentPlaylist(const FilterGroupState& group) const
{
    return !group.filters.empty() && group.filters.front()
        && group.filters.front()->source() == FilterSource::CurrentPlaylist;
}

TrackList FilterControllerPrivate::sourceTracks(const FilterGroupState& group) const
{
    if(usesCurrentPlaylist(group)) {
        if(const auto* playlist = m_playlistController->currentPlaylist()) {
            return playlist->tracks();
        }
        return {};
    }

    return m_library->visibleLibraryTracks();
}

void FilterControllerPrivate::publishCurrentPlaylistSelection(const FilterGroupState& group) const
{
    if(!m_playlistSelectionGroup || *m_playlistSelectionGroup != group.id || !usesCurrentPlaylist(group)) {
        return;
    }

    m_playlistController->selectTracks(m_selectPlaylistMatches ? group.finalFilteredTracks : TrackList{});
}

void FilterControllerPrivate::publishGroupResult(const Id& groupId) const
{
    if(!m_groups.contains(groupId) || isUngroupedGroupId(groupId)) {
        return;
    }

    const auto& group = m_groups.at(groupId);
    Q_EMIT m_self->filterGroupChanged(group.id, group.finalFilteredTracks, group.hasActiveStages);
}

void FilterControllerPrivate::handleLibraryTracksPatched(const TrackList& changedTracks)
{
    if(!m_styleProvider->isResolved()) {
        return;
    }

    if(changedTracks.empty()) {
        return;
    }

    const TrackList sourceTracks = m_library->visibleLibraryTracks();

    TrackIds changedTrackIds;
    changedTrackIds.reserve(changedTracks.size());
    for(const Track& track : changedTracks) {
        changedTrackIds.push_back(track.id());
    }

    for(const auto& groupId : m_groups | std::views::keys) {
        const auto& group = m_groups.at(groupId);
        if(usesCurrentPlaylist(group) || group.recomputePending || group.recomputing
           || std::ranges::any_of(group.stages, [](const FilterStageState& stage) {
                  return stage.scrollPolicy == FilterScrollPolicy::ResetIfChanged;
              })) {
            scheduleRecompute(groupId);
            continue;
        }
        if(!patchGroup(groupId, sourceTracks, changedTrackIds)) {
            scheduleRecompute(groupId);
        }
    }
}

bool FilterControllerPrivate::patchGroup(const Id& groupId, const TrackList& sourceTracks,
                                         const TrackIds& changedTrackIds)
{
    if(!m_groups.contains(groupId)) {
        return false;
    }

    auto& group = m_groups.at(groupId);
    ++group.revision;
    group.sourceTracks = sourceTracks;
    group.pendingPatchIds.insert(changedTrackIds.begin(), changedTrackIds.end());
    group.patchPending = true;
    group.patchStop.request_stop();

    if(!group.patchRunning) {
        QMetaObject::invokeMethod(m_self, [this, groupId] { startGroupPatch(groupId); }, Qt::QueuedConnection);
    }
    return true;
}

void FilterControllerPrivate::startGroupPatch(const Id& groupId)
{
    if(!m_groups.contains(groupId)) {
        return;
    }

    auto& group = m_groups.at(groupId);
    if(!group.patchPending || group.patchRunning || group.recomputePending) {
        return;
    }

    FilterPatchResult snapshot;
    snapshot.stages.reserve(group.stages.size());

    for(const auto& stage : group.stages) {
        FilterPatchStage patch;
        patch.widgetId                = stage.widgetId;
        patch.columns                 = stage.widget ? stage.widget->columns() : FilterColumnList{};
        patch.inputTracks             = stage.inputTracks;
        patch.rows                    = stage.rows;
        patch.selectedKeys            = stage.selectedKeys;
        patch.searchText              = stage.searchText;
        patch.selectionRestorePending = stage.selectionRestorePending;
        snapshot.stages.push_back(std::move(patch));
    }

    const auto revision      = group.revision;
    const auto patchToken    = ++m_nextPatchToken;
    const auto searchOptions = TrackQueryFilter::defaultSearchOptions();

    group.patchToken   = patchToken;
    group.patchStop    = std::stop_source{};
    group.patchRunning = true;
    group.patchPending = false;

    group.patchFuture
        = Utils::asyncExec([snapshot = std::move(snapshot), tracks = group.sourceTracks,
                            changedTrackIds = TrackIds{group.pendingPatchIds.cbegin(), group.pendingPatchIds.cend()},
                            libraries       = m_libraryManager ? m_libraryManager->allLibraries() : LibraryInfoMap{},
                            context = rowBuildContext(), searchOptions, token = group.patchStop.get_token()] mutable {
              return calculateGroupPatch(std::move(snapshot), std::move(tracks), changedTrackIds, libraries, context,
                                         searchOptions, token);
          });

    group.patchFuture.then(
        m_self, [this, groupId, revision, patchToken, searchOptions](QFuture<FilterPatchResult> future) {
            auto result = future.takeResult();
            if(!m_groups.contains(groupId)) {
                return;
            }

            auto& currentGroup = m_groups.at(groupId);
            if(currentGroup.patchToken != patchToken) {
                return;
            }

            currentGroup.patchRunning       = false;
            const auto currentSearchOptions = TrackQueryFilter::defaultSearchOptions();
            if(searchOptions.script != currentSearchOptions.script || searchOptions.mode != currentSearchOptions.mode) {
                scheduleRecompute(groupId);
            }
            if(currentGroup.recomputePending) {
                currentGroup.recomputePending = false;
                recomputeGroup(groupId);
                return;
            }
            if(currentGroup.revision != revision || result.cancelled) {
                startGroupPatch(groupId);
                return;
            }
            applyGroupPatch(groupId, revision, std::move(result));
        });
}

void FilterControllerPrivate::applyGroupPatch(const Id& groupId, uint64_t revision, FilterPatchResult result)
{
    auto& currentGroup = m_groups.at(groupId);
    if(result.stages.size() != currentGroup.stages.size()) {
        scheduleRecompute(groupId);
        return;
    }

    for(size_t i{0}; i < result.stages.size(); ++i) {
        if(result.stages[i].widgetId != currentGroup.stages[i].widgetId) {
            scheduleRecompute(groupId);
            return;
        }
    }

    currentGroup.pendingPatchIds.clear();
    for(size_t i{0}; i < result.stages.size(); ++i) {
        auto& stage                   = currentGroup.stages[i];
        auto& patch                   = result.stages[i];
        stage.inputTracks             = std::move(patch.inputTracks);
        stage.rows                    = std::move(patch.rows);
        stage.searchedRows            = std::move(patch.searchedRows);
        stage.rowLookup               = std::move(patch.rowLookup);
        stage.selectedKeys            = std::move(patch.selectedKeys);
        stage.selectedTracks          = std::move(patch.selectedTracks);
        stage.selectionRestorePending = patch.selectionRestorePending;
        stage.isActive                = patch.isActive;
        stage.revision                = revision;
        ++stage.searchRevision;
    }

    currentGroup.finalFilteredTracks = std::move(result.filteredTracks);
    currentGroup.hasActiveStages     = result.hasActiveStages;

    for(int i{0}; std::cmp_less(i, result.stages.size()); ++i) {
        if(!m_groups.contains(groupId) || m_groups.at(groupId).revision != revision) {
            return;
        }
        publishStage(groupId, i);
    }

    if(!m_groups.contains(groupId) || m_groups.at(groupId).revision != revision) {
        return;
    }

    publishCurrentPlaylistSelection(m_groups.at(groupId));
    publishGroupResult(groupId);
}

void FilterControllerPrivate::recomputeGroup(const Id& groupId)
{
    if(!m_groups.contains(groupId)) {
        return;
    }

    auto& group        = m_groups.at(groupId);
    group.recomputing  = true;
    group.sourceTracks = sourceTracks(group);
    group.finalFilteredTracks.clear();
    group.hasActiveStages = false;
    ++group.revision;

    syncStages(group);
    recomputeStage(groupId, 0, group.revision, group.sourceTracks, false);
}

void FilterControllerPrivate::recomputeStage(const Id& groupId, int stageIndex, uint64_t revision,
                                             TrackList currentTracks, bool constrained,
                                             QFuture<FilterRowList> pendingRows)
{
    if(!m_groups.contains(groupId)) {
        return;
    }

    auto& group = m_groups.at(groupId);
    if(group.revision != revision) {
        return;
    }

    if(std::cmp_greater_equal(stageIndex, group.stages.size())) {
        group.recomputing         = false;
        group.finalFilteredTracks = constrained ? std::move(currentTracks) : TrackList{};
        group.hasActiveStages     = constrained;
        publishCurrentPlaylistSelection(group);
        publishGroupResult(group.id);
        return;
    }

    auto& stage                = group.stages.at(stageIndex);
    group.recomputing          = true;
    const bool hadSearchedRows = stage.searchedRows.has_value();

    stage.inputTracks = currentTracks;
    stage.selectedTracks.clear();
    stage.searchedRows.reset();
    if(hadSearchedRows) {
        stage.rowLookup.rebuildRows(stage.rows);
    }
    stage.isActive = false;
    stage.revision = revision;

    const auto startBuild = [this, &currentTracks](const FilterStageState& target) {
        return Utils::asyncExec(
            [libraries = m_libraryManager ? m_libraryManager->allLibraries() : LibraryInfoMap{},
             columns = target.widget ? target.widget->columns() : FilterColumnList{}, tracks = currentTracks,
             context = rowBuildContext()] { return buildFilterRows(libraries, columns, tracks, context); });
    };

    if(!pendingRows.isValid()) {
        pendingRows = startBuild(stage);
    }

    // An unselected stage passes its input through unchanged.
    // Start the next build early, but publish in order so the usual revision checks still apply.
    QFuture<FilterRowList> nextRows;
    if(stage.selectedKeys.empty() && std::cmp_less(stageIndex + 1, group.stages.size())) {
        nextRows = startBuild(group.stages.at(stageIndex + 1));
    }

    qCDebug(FILTER_CONTROLLER_TRACE) << "Building filter rows:" << "group=" << groupId.name()
                                     << "filter=" << stage.widgetId.name() << "stage=" << stageIndex
                                     << "revision=" << revision << "tracks=" << stage.inputTracks.size()
                                     << "constrained=" << constrained;

    pendingRows.then(m_self, [this, groupId, stageIndex, revision, currentTracks = std::move(currentTracks),
                              constrained, nextRows = std::move(nextRows)](const FilterRowList& rows) mutable {
        if(!m_groups.contains(groupId)) {
            return;
        }

        auto& currentGroup = m_groups.at(groupId);
        if(currentGroup.revision != revision || std::cmp_greater_equal(stageIndex, currentGroup.stages.size())) {
            qCDebug(FILTER_CONTROLLER_TRACE)
                << "Discarding stale filter rows:" << "group=" << groupId.name() << "stage=" << stageIndex
                << "revision=" << revision << "currentRevision=" << currentGroup.revision;
            return;
        }

        auto& currentStage = currentGroup.stages.at(stageIndex);
        if(currentStage.revision != revision) {
            qCDebug(FILTER_CONTROLLER_TRACE)
                << "Discarding stale stage rows:" << "group=" << groupId.name() << "stage=" << stageIndex
                << "revision=" << revision << "currentRevision=" << currentStage.revision;
            return;
        }

        currentStage.rows = rows;
        currentStage.rowLookup.rebuildRows(currentStage.rows);

        if(currentStage.selectionRestorePending && currentStage.inputTracks.empty()) {
            currentStage.selectedTracks.clear();
            currentStage.isActive = !currentStage.selectedKeys.empty();
        }
        else {
            const FilterSelectionResolution selection = resolveFilterSelection(
                currentStage.rows, currentStage.inputTracks, currentStage.selectedKeys, currentStage.rowLookup);
            currentStage.selectedKeys            = selection.selectedKeys;
            currentStage.selectedTracks          = selection.selectedTracks;
            currentStage.isActive                = selection.isActive;
            currentStage.selectionRestorePending = false;
        }

        refreshStageSearch(groupId, stageIndex, revision);

        TrackList nextTracks = std::move(currentTracks);
        bool nextConstrained = constrained;

        if(currentStage.isActive) {
            nextTracks      = currentStage.selectedTracks;
            nextConstrained = true;
        }

        recomputeStage(groupId, stageIndex + 1, revision, std::move(nextTracks), nextConstrained, std::move(nextRows));
    });
}

void FilterControllerPrivate::refreshStageSearch(const Id& groupId, int stageIndex, uint64_t revision)
{
    if(!m_groups.contains(groupId)) {
        return;
    }

    auto& group = m_groups.at(groupId);
    if(group.revision != revision || stageIndex < 0 || std::cmp_greater_equal(stageIndex, group.stages.size())) {
        return;
    }

    auto& stage                = group.stages.at(stageIndex);
    const bool hadSearchedRows = stage.searchedRows.has_value();
    stage.searchedRows.reset();
    if(hadSearchedRows) {
        stage.rowLookup.rebuildRows(stage.rows);
    }
    const uint64_t searchRevision = ++stage.searchRevision;

    if(stage.searchText.isEmpty()) {
        publishStage(groupId, stageIndex);
        return;
    }

    const QString searchText       = stage.searchText;
    const auto searchOptions       = TrackQueryFilter::defaultSearchOptions();
    const auto libraries           = m_libraryManager ? m_libraryManager->allLibraries() : LibraryInfoMap{};
    const FilterColumnList columns = stage.widget ? stage.widget->columns() : FilterColumnList{};
    const auto context             = rowBuildContext();

    Utils::asyncExec(
        [rows = stage.rows, tracks = stage.inputTracks, searchText, searchOptions, libraries, columns, context] {
            return filterRowsBySearch(searchText, rows, tracks, searchOptions, libraries, columns, context);
        })
        .then(m_self,
              [this, groupId, stageIndex, revision, searchRevision, searchText](const FilterRowList& searchedRows) {
                  if(!m_groups.contains(groupId)) {
                      return;
                  }

                  auto& currentGroup = m_groups.at(groupId);
                  if(currentGroup.revision != revision || stageIndex < 0
                     || std::cmp_greater_equal(stageIndex, currentGroup.stages.size())) {
                      return;
                  }

                  auto& currentStage = currentGroup.stages.at(stageIndex);
                  if(currentStage.revision != revision || currentStage.searchRevision != searchRevision
                     || currentStage.searchText != searchText) {
                      return;
                  }

                  currentStage.searchedRows = searchedRows;
                  currentStage.rowLookup.rebuildRows(*currentStage.searchedRows);

                  if(containsSummaryKey(currentStage.selectedKeys)) {
                      const FilterSelectionResolution selection
                          = resolveFilterSelection(*currentStage.searchedRows, currentStage.inputTracks,
                                                   currentStage.selectedKeys, currentStage.rowLookup);
                      currentStage.selectedKeys   = selection.selectedKeys;
                      currentStage.selectedTracks = selection.selectedTracks;
                      currentStage.isActive       = selection.isActive;

                      const bool hasPriorActive = std::ranges::any_of(
                          currentGroup.stages | std::views::take(stageIndex), &FilterStageState::isActive);
                      const TrackList nextTracks
                          = currentStage.isActive ? currentStage.selectedTracks : currentStage.inputTracks;
                      const bool nextConstrained = hasPriorActive || currentStage.isActive;

                      if(currentStage.scrollPolicy == FilterScrollPolicy::ResetIfChanged) {
                          requestScrollReset(currentGroup, stageIndex + 1);
                      }
                      recomputeStage(groupId, stageIndex + 1, revision, nextTracks, nextConstrained);
                  }

                  publishStage(groupId, stageIndex);
              });
}

void FilterControllerPrivate::publishStage(const Id& groupId, int stageIndex)
{
    if(!m_groups.contains(groupId)) {
        return;
    }

    auto& group = m_groups.at(groupId);
    if(stageIndex < 0 || std::cmp_greater_equal(stageIndex, group.stages.size())) {
        return;
    }

    auto& stage = group.stages.at(stageIndex);
    if(!stage.widget) {
        return;
    }

    FilterWidget::FilterViewState viewState;
    viewState.rows                    = stage.searchedRows.value_or(stage.rows);
    viewState.selectedKeys            = stage.selectedKeys;
    viewState.searchText              = stage.searchText;
    viewState.selectionRestorePending = stage.selectionRestorePending;
    viewState.scrollPolicy            = std::exchange(stage.scrollPolicy, FilterScrollPolicy::Preserve);

    qCDebug(FILTER_CONTROLLER_TRACE) << "Publishing filter rows:" << "group=" << groupId.name()
                                     << "filter=" << stage.widgetId.name() << "stage=" << stageIndex
                                     << "revision=" << stage.revision << "rows=" << viewState.rows.size()
                                     << "searchRevision=" << stage.searchRevision;

    stage.widget->setViewState(viewState);
    updateWidgetSelection(stage);
}

void FilterControllerPrivate::handleFilterUpdated(FilterWidget* widget)
{
    const Id newPublicGroup = widget->group();
    const Id newGroupId     = newPublicGroup.isValid() ? newPublicGroup : makeUngroupedGroupId(widget);
    const auto oldGroupId   = widgetGroupId(widget);

    if(oldGroupId && oldGroupId.value() == newGroupId) {
        if(m_groups.contains(newGroupId)) {
            auto& group = m_groups.at(newGroupId);
            if(newPublicGroup.isValid() && widget->index() < 0) {
                widget->setIndex(static_cast<int>(group.filters.size()) - 1);
            }
            syncStages(group);
            scheduleRecompute(newGroupId, FilterScrollPolicy::ResetIfChanged);
        }
        return;
    }

    const auto removedGroupId = detachWidget(widget);
    attachWidget(widget, newPublicGroup);

    if(removedGroupId) {
        scheduleRecompute(removedGroupId.value(), FilterScrollPolicy::ResetIfChanged);
    }
    scheduleRecompute(newGroupId, FilterScrollPolicy::ResetIfChanged);
}

void FilterControllerPrivate::handleConfigChanged(FilterWidget* widget)
{
    updateFilterPlaylistActions(widget);

    const auto groupId = widgetGroupId(widget);
    if(!groupId || !m_groups.contains(*groupId)) {
        return;
    }

    auto& group = m_groups.at(*groupId);
    if(!m_syncingSource) {
        const QScopedValueRollback syncing{m_syncingSource, true};
        for(FilterWidget* other : group.filters) {
            if(!other || other == widget || other->source() == widget->source()) {
                continue;
            }

            auto config   = other->currentConfig();
            config.source = widget->source();
            other->applyConfig(config);
        }
    }

    if(usesCurrentPlaylist(group)) {
        if(!m_playlistSelectionGroup || *m_playlistSelectionGroup != group.id) {
            m_selectPlaylistMatches = false;
        }
        m_playlistSelectionGroup = group.id;
    }
    else if(m_playlistSelectionGroup && *m_playlistSelectionGroup == group.id) {
        m_playlistController->selectTracks({});
        m_playlistSelectionGroup.reset();
        m_selectPlaylistMatches = false;
    }

    scheduleRecompute(*groupId, FilterScrollPolicy::ResetIfChanged);
}

Id FilterControllerPrivate::initialGroup(FyWidget* widget) const
{
    std::optional<Id> group;

    const auto* root  = m_editableLayout->root();
    const auto* scope = groupingScope(widget, root);
    if(scope) {
        const auto allWidgets = m_editableLayout->allWidgets();
        for(auto* other : allWidgets) {
            if(other == widget || groupingScope(other, root) != scope) {
                continue;
            }

            Id candidate{};
            if(const auto* filter = qobject_cast<FilterWidget*>(other)) {
                candidate = filter->group();
            }
            else if(const auto* viewer = qobject_cast<TrackListWidget*>(other)) {
                candidate = viewer->group();
            }

            if(!candidate.isValid()) {
                continue;
            }
            if(group && *group != candidate) {
                return {};
            }
            group = candidate;
        }
    }

    return group ? *group : Id{Utils::generateUniqueHash()};
}

void FilterControllerPrivate::attachWidget(FilterWidget* widget, const Id& publicGroupId)
{
    if(!widget) {
        return;
    }

    const Id groupId = publicGroupId.isValid() ? publicGroupId : makeUngroupedGroupId(widget);
    auto& group      = m_groups[groupId];
    group.id         = groupId;

    if(publicGroupId.isValid()) {
        m_ungrouped.erase(widget);
    }
    else {
        m_ungrouped.emplace(widget);
    }

    if(publicGroupId.isValid() && widget->index() < 0) {
        widget->setIndex(static_cast<int>(group.filters.size()));
    }

    const std::optional<FilterSource> groupSource = group.filters.empty() || !group.filters.front()
                                                      ? std::nullopt
                                                      : std::optional{group.filters.front()->source()};

    group.filters.push_back(widget);

    if(groupSource && widget->source() != *groupSource) {
        const QScopedValueRollback syncing{m_syncingSource, true};
        auto config   = widget->currentConfig();
        config.source = *groupSource;
        widget->applyConfig(config);
    }

    // Initial registration as ungrouped should leave auto assignment pending
    if(widget->group() != publicGroupId) {
        widget->setGroup(publicGroupId);
    }

    if(publicGroupId.isValid()) {
        sortGroupedFilters(group);
    }
    else {
        widget->setIndex(-1);
    }

    syncStages(group);
}

std::optional<Id> FilterControllerPrivate::detachWidget(FilterWidget* widget)
{
    auto groupId = widgetGroupId(widget);
    if(!groupId || !m_groups.contains(groupId.value())) {
        return {};
    }

    auto& group = m_groups.at(groupId.value());
    std::erase(group.filters, widget);
    m_widgetLocations.erase(widget);
    m_ungrouped.erase(widget);

    if(group.filters.empty()) {
        if(m_playlistSelectionGroup && *m_playlistSelectionGroup == *groupId) {
            m_playlistController->selectTracks({});
            m_playlistSelectionGroup.reset();
            m_selectPlaylistMatches = false;
        }
        if(group.viewers.empty()) {
            group.patchStop.request_stop();
            m_groups.erase(groupId.value());
            Q_EMIT m_self->filterGroupRemoved(groupId.value());
            return groupId;
        }
    }

    syncStages(group);
    if(!isUngroupedGroupId(groupId.value())) {
        recalculateIndexesOfGroup(groupId.value());
    }

    return groupId;
}

void FilterControllerPrivate::attachViewer(TrackListWidget* widget, const Id& publicGroupId)
{
    const Id groupId = publicGroupId.isValid() ? publicGroupId : makeUngroupedGroupId(widget);
    if(const auto current = m_viewerGroups.find(widget); current != m_viewerGroups.cend()) {
        if(current->second == groupId) {
            return;
        }
        detachViewer(widget);
    }

    auto& group = m_groups[groupId];
    group.id    = groupId;
    group.viewers.push_back(widget);
    m_viewerGroups[widget] = groupId;

    if(publicGroupId.isValid()) {
        m_ungroupedViewers.erase(widget);
    }
    else {
        m_ungroupedViewers.emplace(widget);
    }
}

std::optional<Id> FilterControllerPrivate::detachViewer(TrackListWidget* widget)
{
    if(!m_viewerGroups.contains(widget)) {
        return {};
    }

    Id groupId = m_viewerGroups.at(widget);
    m_viewerGroups.erase(widget);
    m_ungroupedViewers.erase(widget);

    if(!m_groups.contains(groupId)) {
        return {};
    }

    auto& group = m_groups.at(groupId);
    std::erase(group.viewers, widget);

    if(group.filters.empty() && group.viewers.empty()) {
        group.patchStop.request_stop();
        m_groups.erase(groupId);
        Q_EMIT m_self->filterGroupRemoved(groupId);
    }

    return groupId;
}

void FilterControllerPrivate::recalculateIndexesOfGroup(const Id& groupId)
{
    if(!m_groups.contains(groupId)) {
        return;
    }

    if(isUngroupedGroupId(groupId)) {
        return;
    }

    int index = 0;
    for(FilterWidget* filter : m_groups.at(groupId).filters) {
        filter->setIndex(index++);
    }
}

FilterGroups FilterControllerPrivate::publicGroups() const
{
    FilterGroups groups;

    for(const auto& [groupId, group] : m_groups) {
        if(isUngroupedGroupId(groupId)) {
            continue;
        }

        FilterGroup publicGroup;
        publicGroup.id               = groupId;
        publicGroup.filters          = group.filters;
        publicGroup.viewers          = group.viewers;
        publicGroup.filteredTracks   = group.finalFilteredTracks;
        publicGroup.hasActiveFilters = group.hasActiveStages;

        groups.emplace(groupId, std::move(publicGroup));
    }

    return groups;
}

std::optional<FilterGroup> FilterControllerPrivate::publicGroup(const Id& id) const
{
    if(!m_groups.contains(id) || isUngroupedGroupId(id)) {
        return {};
    }

    FilterGroup group;
    group.id               = id;
    group.filters          = m_groups.at(id).filters;
    group.viewers          = m_groups.at(id).viewers;
    group.filteredTracks   = m_groups.at(id).finalFilteredTracks;
    group.hasActiveFilters = m_groups.at(id).hasActiveStages;
    return group;
}

FilterController::FilterController(ActionManager* actionManager, const CorePluginContext& core,
                                   CurrentPlaylistController* playlistController,
                                   TrackSelectionController* trackSelection, EditableLayout* editableLayout,
                                   CoverRepository* coverRepository, SettingsManager* settings,
                                   GuiStyleProvider* styleProvider, QObject* parent)
    : QObject{parent}
    , p{std::make_unique<FilterControllerPrivate>(this, actionManager, core, playlistController, trackSelection,
                                                  editableLayout, coverRepository, settings, styleProvider)}
{
    QObject::connect(p->m_library, &MusicLibrary::visibleLibraryTracksChanged, this,
                     [this] { p->scheduleAllRecomputes(); });
    QObject::connect(p->m_library, &MusicLibrary::tracksAdded, this, [this](const TrackList& tracks) {
        if(!p->m_library->hasActiveLibraryRestrictions()) {
            p->handleLibraryTracksPatched(tracks);
        }
    });
    QObject::connect(p->m_library, &MusicLibrary::tracksScanned, this, [this] {
        if(!p->m_library->hasActiveLibraryRestrictions()) {
            p->scheduleAllRecomputes();
        }
    });
    QObject::connect(p->m_library, &MusicLibrary::tracksMetadataChanged, this, [this](const TrackList& tracks) {
        if(!p->m_library->hasActiveLibraryRestrictions()) {
            p->handleLibraryTracksPatched(tracks);
        }
    });
    QObject::connect(p->m_library, &MusicLibrary::tracksUpdated, this, [this](const TrackList& tracks) {
        if(!p->m_library->hasActiveLibraryRestrictions()) {
            p->handleLibraryTracksPatched(tracks);
        }
    });
    QObject::connect(p->m_library, &MusicLibrary::tracksDeleted, this, [this](const TrackList& tracks) {
        if(!p->m_library->hasActiveLibraryRestrictions()) {
            p->handleLibraryTracksPatched(tracks);
        }
    });
    QObject::connect(p->m_library, &MusicLibrary::tracksLoaded, this, [this] {
        if(!p->m_library->hasActiveLibraryRestrictions()) {
            p->scheduleAllRecomputes();
        }
    });
    QObject::connect(p->m_library, &MusicLibrary::tracksSorted, this, [this] {
        if(!p->m_library->hasActiveLibraryRestrictions()) {
            p->scheduleAllRecomputes();
        }
    });
    QObject::connect(p->m_playlistController, &CurrentPlaylistController::currentPlaylistChanged, this,
                     [this] { p->schedulePlaylistRecomputes(FilterScrollPolicy::ResetIfChanged); });

    const auto currentPlaylistChanged = [this](const Playlist* playlist) {
        if(p->m_playlistController && playlist == p->m_playlistController->currentPlaylist()) {
            p->schedulePlaylistRecomputes();
        }
    };
    QObject::connect(p->m_playlistHandler, &PlaylistHandler::tracksAdded, this,
                     [currentPlaylistChanged](const Playlist* playlist) { currentPlaylistChanged(playlist); });
    QObject::connect(p->m_playlistHandler, &PlaylistHandler::tracksPatched, this,
                     [currentPlaylistChanged](const Playlist* playlist) { currentPlaylistChanged(playlist); });
    QObject::connect(p->m_playlistHandler, &PlaylistHandler::tracksChanged, this,
                     [currentPlaylistChanged](const Playlist* playlist) { currentPlaylistChanged(playlist); });
    QObject::connect(p->m_playlistHandler, &PlaylistHandler::tracksUpdated, this,
                     [currentPlaylistChanged](const Playlist* playlist) { currentPlaylistChanged(playlist); });
    QObject::connect(p->m_playlistHandler, &PlaylistHandler::tracksRemoved, this,
                     [currentPlaylistChanged](const Playlist* playlist) { currentPlaylistChanged(playlist); });
}

FilterController::~FilterController()
{
    for(auto& group : p->m_groups | std::views::values) {
        group.patchStop.request_stop();
    }
}

FilterColumnRegistry* FilterController::columnRegistry() const
{
    return p->m_columnRegistry;
}

QString FilterController::defaultPlaylistName()
{
    return tr("Filter Results");
}

FilterWidget* FilterController::createFilter(FilterWidgetType type)
{
    auto* widget = new FilterWidget(p->m_actionManager, p->m_columnRegistry, p->m_coreContext, p->m_coverRepository,
                                    p->m_trackSelection, type);
    p->attachWidget(widget, {});

    QObject::connect(widget, &FilterWidget::requestInitialGroup, this, [this, widget] {
        const Id group = p->initialGroup(widget);
        removeFilter(widget);
        addFilterToGroup(widget, group);
    });
    QObject::connect(widget, &FilterWidget::doubleClicked, this,
                     [this, widget] { p->handleAction(widget, widget->doubleClickAction()); });
    QObject::connect(widget, &FilterWidget::middleClicked, this,
                     [this, widget] { p->handleAction(widget, widget->middleClickAction()); });
    QObject::connect(widget, &FilterWidget::actionRequested, this, [this, widget](TrackAction action) {
        // The expansion is a detached track view regardless of the filter's source
        p->handleAction(widget, action, PlaylistAction::TempPlaylist);
    });
    QObject::connect(widget, &FilterWidget::searchTextChanged, this,
                     [this, widget](const QString& search) { p->handleSearchChanged(widget, search); });
    QObject::connect(
        widget, &FilterWidget::requestHeaderMenu, this,
        [widget](AutoHeaderView* header, const QPoint& pos) { filterHeaderContextMenu(widget, header, pos); });
    QObject::connect(widget, &FilterWidget::requestContextMenu, this,
                     [this, widget](const QPoint& pos, WidgetContext* context, bool hasSelection) {
                         p->filterContextMenu(widget, pos, context, hasSelection);
                     });
    QObject::connect(widget, &FilterWidget::selectionKeysChanged, this,
                     [this, widget](const std::vector<RowKey>& keys) { p->handleSelectionChanged(widget, keys); });
    QObject::connect(widget, &FilterWidget::filterUpdated, this, [this, widget] { p->handleFilterUpdated(widget); });
    QObject::connect(widget, &FilterWidget::filterDeleted, this, [this, widget] { removeFilter(widget); });
    QObject::connect(widget, &FilterWidget::configChanged, this, [this, widget] { p->handleConfigChanged(widget); });
    QObject::connect(widget, &FilterWidget::requestEditConnections, this,
                     [this] { p->m_manager->setupWidgetConnections(); });

    p->updateFilterPlaylistActions(widget);

    if(const auto group = p->widgetGroupId(widget)) {
        p->scheduleRecompute(group.value(), FilterScrollPolicy::ResetIfChanged);
    }

    return widget;
}

TrackListWidget* FilterController::createTrackList(PlaylistWidget* playlistWidget)
{
    auto* widget = new TrackListWidget(this, playlistWidget);
    p->attachViewer(widget, {});

    QObject::connect(widget, &TrackListWidget::requestInitialGroup, this,
                     [this, widget] { addViewerToGroup(widget, p->initialGroup(widget)); });
    QObject::connect(widget, &TrackListWidget::groupChanged, this, [this, widget] {
        const auto oldGroup = p->detachViewer(widget);
        p->attachViewer(widget, widget->group());
        if(oldGroup) {
            p->publishGroupResult(*oldGroup);
        }
        if(const auto group = p->m_viewerGroups.find(widget); group != p->m_viewerGroups.cend()) {
            p->publishGroupResult(group->second);
        }
    });
    QObject::connect(widget, &TrackListWidget::viewerDeleted, this, [this, widget] { removeViewer(widget); });
    QObject::connect(widget, &TrackListWidget::requestEditConnections, p->m_manager,
                     &FilterManager::setupWidgetConnections);

    if(const auto group = p->m_viewerGroups.find(widget); group != p->m_viewerGroups.cend()) {
        p->publishGroupResult(group->second);
    }

    return widget;
}

bool FilterController::haveUngroupedFilters() const
{
    return !p->m_ungrouped.empty() || !p->m_ungroupedViewers.empty();
}

bool FilterController::filterIsUngrouped(const Id& id) const
{
    return std::ranges::any_of(p->m_ungrouped,
                               [&id](const FilterWidget* widget) { return widget && widget->id() == id; });
}

bool FilterController::viewerIsUngrouped(const Id& id) const
{
    return std::ranges::any_of(p->m_ungroupedViewers,
                               [&id](const TrackListWidget* widget) { return widget && widget->id() == id; });
}

FilterGroups FilterController::filterGroups() const
{
    return p->publicGroups();
}

std::optional<FilterGroup> FilterController::groupById(const Id& id) const
{
    return p->publicGroup(id);
}

UngroupedFilters FilterController::ungroupedFilters() const
{
    UngroupedFilters ungrouped;

    for(FilterWidget* widget : p->m_ungrouped) {
        if(widget) {
            ungrouped.emplace(widget->id(), widget);
        }
    }

    return ungrouped;
}

UngroupedViewers FilterController::ungroupedViewers() const
{
    UngroupedViewers ungrouped;
    for(TrackListWidget* widget : p->m_ungroupedViewers) {
        if(widget) {
            ungrouped.emplace(widget->id(), widget);
        }
    }
    return ungrouped;
}

void FilterController::addFilterToGroup(FilterWidget* widget, const Id& groupId)
{
    p->attachWidget(widget, groupId);

    widget->setGroup(groupId);
    if(const auto group = p->widgetGroupId(widget)) {
        p->scheduleRecompute(group.value(), FilterScrollPolicy::ResetIfChanged);
    }
}

bool FilterController::removeFilter(FilterWidget* widget)
{
    const auto groupId = p->detachWidget(widget);
    if(!groupId) {
        return false;
    }

    if(p->m_groups.contains(groupId.value())) {
        p->scheduleRecompute(groupId.value(), FilterScrollPolicy::ResetIfChanged);
    }
    return true;
}

void FilterController::addViewerToGroup(TrackListWidget* widget, const Id& groupId)
{
    const Id previousGroup = widget->group();
    widget->setGroup(groupId);
    if(previousGroup != groupId) {
        return;
    }

    p->attachViewer(widget, groupId);
    if(const auto group = p->m_viewerGroups.find(widget); group != p->m_viewerGroups.cend()) {
        p->publishGroupResult(group->second);
    }
}

bool FilterController::removeViewer(TrackListWidget* widget)
{
    return p->detachViewer(widget).has_value();
}
} // namespace Fooyin::Filters

#include "moc_filtercontroller.cpp"
