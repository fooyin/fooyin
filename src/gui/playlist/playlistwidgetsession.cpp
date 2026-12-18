/*
 * Fooyin
 * Copyright © 2026, Luke Taylor <luket@pm.me>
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

#include "playlistwidgetsession.h"

#include "playlistcontroller.h"
#include "playlistmodel.h"
#include "playlistview.h"

#include <core/library/librarymanager.h>
#include <core/library/musiclibrary.h>
#include <core/player/playercontroller.h>
#include <core/playlist/playlisthandler.h>
#include <core/scripting/trackqueryfilter.h>
#include <gui/guiconstants.h>
#include <gui/guisettings.h>
#include <gui/playlist/playlistinteractor.h>
#include <utils/actions/actioncontainer.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/async.h>
#include <utils/settings/settingsmanager.h>
#include <utils/signalthrottler.h>

#include <QAction>
#include <QItemSelection>
#include <QItemSelectionModel>
#include <QScrollBar>

#include <ranges>
#include <stack>

namespace {
QModelIndexList selectedRowsFromRanges(const QAbstractItemView* view)
{
    if(!view || !view->model() || !view->selectionModel()) {
        return {};
    }

    const QItemSelection selection = view->selectionModel()->selection();

    qsizetype rowCount{0};
    for(const QItemSelectionRange& range : selection) {
        if(range.isValid() && range.left() <= 0 && range.right() >= 0) {
            rowCount += range.bottom() - range.top() + 1;
        }
    }

    QModelIndexList rows;
    rows.reserve(rowCount);

    for(const QItemSelectionRange& range : selection) {
        if(!range.isValid() || range.left() > 0 || range.right() < 0) {
            continue;
        }

        const QModelIndex parent = range.parent();
        for(int row{range.top()}; row <= range.bottom(); ++row) {
            const QModelIndex index = view->model()->index(row, 0, parent);
            if(index.isValid()) {
                rows.append(index);
            }
        }
    }

    return rows;
}
} // namespace

namespace Fooyin {
void PlaylistWidgetSession::setupConnections(PlaylistWidgetSessionHost& /*host*/) { }

void PlaylistWidgetSession::setupActions(PlaylistWidgetSessionHost& /*host*/, ActionContainer* /*editMenu*/,
                                         const QStringList& /*editCategory*/)
{ }

void PlaylistWidgetSession::selectionChanged(PlaylistWidgetSessionHost& host)
{
    const auto modeCaps = capabilities();

    if(modeCaps.editablePlaylist && !host.playlistController()->currentPlaylist()) {
        return;
    }

    TrackList tracks;
    std::set<int> trackIndexes;
    std::set<Track> selectedTracks;
    PlaylistTrack firstTrack;

    const QModelIndexList indexes = filterSelectedIndexes(host.playlistView());
    tracks.reserve(indexes.size());

    for(const QModelIndex& index : std::as_const(indexes)) {
        if(index.data(PlaylistItem::Type).toInt() != PlaylistItem::Track) {
            continue;
        }

        const auto track = index.data(PlaylistItem::Role::PersistentItemData).value<PlaylistTrack>();
        tracks.push_back(track.track);
        if(!modeCaps.playlistBackedSelection) {
            selectedTracks.emplace(track.track);
        }
        const int trackIndex = index.data(PlaylistItem::Role::Index).toInt();
        trackIndexes.emplace(trackIndex);

        if(modeCaps.playlistBackedSelection) {
            if(!firstTrack.isValid() || trackIndex < firstTrack.indexInPlaylist) {
                firstTrack = track;
            }
        }
    }

    host.playlistModel()->setInlineEditorSelection(host.playlistView()->selectionModel(), tracks);
    auto selection = this->selection(host.playlistController()->currentPlaylist(), tracks, trackIndexes, firstTrack);
    if(firstTrack.isValid()) {
        const auto primaryIndex = std::ranges::find_if(indexes, [&firstTrack](const QModelIndex& index) {
            return index.data(PlaylistItem::Role::Type).toInt() == PlaylistItem::Track
                && index.data(PlaylistItem::Role::Index).toInt() == firstTrack.indexInPlaylist;
        });
        if(primaryIndex != indexes.end()) {
            const QModelIndex groupIndex = primaryIndex->parent();
            if(groupIndex.isValid()) {
                QModelIndexList groupTrackIndexes;
                getAllTrackIndexes(host.playlistView()->model(), groupIndex, groupTrackIndexes);
                selection.playbackGroupTracks.reserve(groupTrackIndexes.size());
                std::ranges::transform(groupTrackIndexes, std::back_inserter(selection.playbackGroupTracks),
                                       [](const QModelIndex& index) {
                                           return index.data(PlaylistItem::PersistentItemData).value<PlaylistTrack>();
                                       });
                const auto primaryGroupTrack
                    = std::ranges::find(groupTrackIndexes, firstTrack.indexInPlaylist, [](const QModelIndex& index) {
                          return index.data(PlaylistItem::Role::Index).toInt();
                      });
                if(primaryGroupTrack != groupTrackIndexes.end()) {
                    selection.playbackGroupCurrentIndex
                        = static_cast<int>(std::distance(groupTrackIndexes.begin(), primaryGroupTrack));
                }
            }
        }
    }

    if(hasSearch()) {
        selection.playbackViewTracks = filteredTracks();
        const auto currentTrack      = std::ranges::find_if(selection.playbackViewTracks, [&](const auto& track) {
            if(firstTrack.entryId.isValid()) {
                return track.entryId == firstTrack.entryId;
            }
            return !selection.tracks.empty() && track.track == selection.tracks.front();
        });
        if(currentTrack != selection.playbackViewTracks.end()) {
            selection.playbackViewCurrentIndex
                = static_cast<int>(std::distance(selection.playbackViewTracks.begin(), currentTrack));
        }
    }
    host.selectionController()->changeSelectedTracks(host.playlistContext(), selection);

    if(tracks.empty()) {
        if(auto* action = removeTrackAction()) {
            action->setEnabled(false);
        }
        if(auto* action = addToQueueAction()) {
            action->setEnabled(false);
        }
        if(auto* action = queueNextAction()) {
            action->setEnabled(false);
        }
        if(auto* action = sendToQueueAction()) {
            action->setEnabled(false);
        }
        if(auto* action = removeFromQueueAction()) {
            action->setVisible(false);
        }
        return;
    }

    updateSelectionState(host, trackIndexes, selectedTracks, firstTrack);
}

void PlaylistWidgetSession::requestPlaylistFocus(PlaylistWidgetSessionHost& /*host*/) { }

void PlaylistWidgetSession::changePlaylist(PlaylistWidgetSessionHost& /*host*/, Playlist* /*prevPlaylist*/,
                                           Playlist* /*playlist*/)
{ }

void PlaylistWidgetSession::destroy(PlaylistWidgetSessionHost& /*host*/) { }

void PlaylistWidgetSession::handleAboutToBeReset(PlaylistWidgetSessionHost& /*host*/) { }

void PlaylistWidgetSession::resetTree(PlaylistWidgetSessionHost& /*host*/) { }

void PlaylistWidgetSession::handleTracksChanged(PlaylistWidgetSessionHost& /*host*/,
                                                const std::vector<int>& /*indexes*/, bool /*allNew*/)
{ }

bool PlaylistWidgetSession::replaceTracks(PlaylistWidgetSessionHost& /*host*/, const TrackList& /*tracks*/)
{
    return false;
}

void PlaylistWidgetSession::startPlayback(PlaylistWidgetSessionHost& host) const
{
    host.selectionController()->executeAction(TrackAction::Play, playbackOptions());
}

void PlaylistWidgetSession::searchEvent(PlaylistWidgetSessionHost& host, const SearchRequest& request)
{
    const uint64_t requestToken = ++m_searchRequestToken;

    setEmptyMode(request.emptyMode);
    handleSearchChanged(host, request.text);

    if(request.text.isEmpty()) {
        setSearch(request.text);

        if(request.emptyMode == EmptySearchMode::ShowAll) {
            setFilteredTracks(searchSourceTracks(host.playlistController(), host.musicLibrary()));
        }
        else {
            clearSearch();
        }

        host.resetModelThrottled();
        return;
    }

    setSearch(request.text);

    const PlaylistTrackList sourceTracks = searchSourceTracks(host.playlistController(), host.musicLibrary());

    if(sourceTracks.empty()) {
        setFilteredTracks({});
        host.resetModelThrottled();
        return;
    }

    auto* receiver = host.sessionWidget();

    Utils::asyncExec([search = request.text, sourceTracks, libraries = host.libraryManager()->allLibraries()]() {
        TrackQueryFilter filter;
        return filter.filter(search, sourceTracks, ScriptContext{.libraries = &libraries});
    })
        .then(receiver,
              [this, search = request.text, requestToken, hostPtr = &host](const PlaylistTrackList& filteredTracks) {
                  if(requestToken != m_searchRequestToken || this->search() != search) {
                      return;
                  }

                  setFilteredTracks(filteredTracks);
                  hostPtr->resetModelThrottled();
              });
}

void PlaylistWidgetSession::handleSearchChanged(PlaylistWidgetSessionHost& /*host*/, const QString& /*search*/) { }

void PlaylistWidgetSession::finalise(PlaylistWidgetSessionHost& /*host*/) { }

void PlaylistWidgetSession::applyReadOnlyState(PlaylistWidgetSessionHost& /*host*/, bool /*readOnly*/) { }

void PlaylistWidgetSession::deferFollowCurrentTrack(PlaylistWidgetSessionHost& /*host*/) { }

void PlaylistWidgetSession::handleRestoredState(PlaylistWidgetSessionHost& /*host*/) { }

void PlaylistWidgetSession::handleDeferredFollowTrack(PlaylistWidgetSessionHost& /*host*/) { }

void PlaylistWidgetSession::followCurrentTrack(PlaylistWidgetSessionHost& /*host*/) { }

void PlaylistWidgetSession::updateContextMenuState(PlaylistWidgetSessionHost& /*host*/,
                                                   const PlaylistWidget::ContextMenuRequest& /*request*/,
                                                   PlaylistWidget::ContextMenuState& /*state*/)
{ }

void PlaylistWidgetSession::updateSelectionState(PlaylistWidgetSessionHost& host, const std::set<int>& trackIndexes,
                                                 const std::set<Track>& selectedTracks,
                                                 const PlaylistTrack& /*firstTrack*/)
{
    if(auto* action = removeFromQueueAction()) {
        action->setVisible(canDequeue(host.playerController(), host.playlistController()->currentPlaylist(),
                                      trackIndexes, selectedTracks));
    }
}

void PlaylistWidgetSession::queueSelectedTracks(PlaylistWidgetSessionHost& /*host*/, TrackAction /*action*/) { }

void PlaylistWidgetSession::dequeueSelectedTracks(PlaylistWidgetSessionHost& /*host*/) { }

void PlaylistWidgetSession::removeDuplicates(PlaylistWidgetSessionHost& /*host*/) { }

void PlaylistWidgetSession::removeDeadTracks(PlaylistWidgetSessionHost& /*host*/) { }

void PlaylistWidgetSession::scanDroppedTracks(PlaylistWidgetSessionHost& /*host*/, const QList<QUrl>& /*urls*/,
                                              int /*index*/)
{ }

void PlaylistWidgetSession::tracksInserted(PlaylistWidgetSessionHost& /*host*/, const TrackGroups& /*tracks*/) { }

void PlaylistWidgetSession::tracksRemoved(PlaylistWidgetSessionHost& /*host*/, const std::vector<int>& /*indexes*/) { }

void PlaylistWidgetSession::tracksMoved(PlaylistWidgetSessionHost& /*host*/, const MoveOperation& /*operation*/) { }

void PlaylistWidgetSession::clearTracks(PlaylistWidgetSessionHost& /*host*/) { }

void PlaylistWidgetSession::cutTracks(PlaylistWidgetSessionHost& /*host*/) { }

void PlaylistWidgetSession::copyTracks(PlaylistWidgetSessionHost& /*host*/) { }

void PlaylistWidgetSession::pasteTracks(PlaylistWidgetSessionHost& /*host*/) { }

void PlaylistWidgetSession::cropSelection(PlaylistWidgetSessionHost& /*host*/) { }

void PlaylistWidgetSession::sortTracks(PlaylistWidgetSessionHost& /*host*/, const QString& /*script*/,
                                       SortScope /*scope*/)
{ }

void PlaylistWidgetSession::randomiseTracks(PlaylistWidgetSessionHost& /*host*/, SortScope /*scope*/) { }

void PlaylistWidgetSession::reverseTracks(PlaylistWidgetSessionHost& /*host*/, SortScope /*scope*/) { }

void PlaylistWidgetSession::sortColumn(PlaylistWidgetSessionHost& /*host*/, int /*column*/, Qt::SortOrder /*order*/) { }

QAction* PlaylistWidgetSession::cropAction() const
{
    return nullptr;
}

QAction* PlaylistWidgetSession::stopAfterAction() const
{
    return nullptr;
}

QAction* PlaylistWidgetSession::cutAction() const
{
    return nullptr;
}

QAction* PlaylistWidgetSession::copyAction() const
{
    return nullptr;
}

QAction* PlaylistWidgetSession::pasteAction() const
{
    return nullptr;
}

QAction* PlaylistWidgetSession::removeTrackAction() const
{
    return nullptr;
}

QAction* PlaylistWidgetSession::addToQueueAction() const
{
    return nullptr;
}

QAction* PlaylistWidgetSession::queueNextAction() const
{
    return nullptr;
}

QAction* PlaylistWidgetSession::sendToQueueAction() const
{
    return nullptr;
}

QAction* PlaylistWidgetSession::removeFromQueueAction() const
{
    return nullptr;
}

QAction* PlaylistWidgetSession::randomiseAction() const
{
    return nullptr;
}

QAction* PlaylistWidgetSession::reverseAction() const
{
    return nullptr;
}

bool PlaylistWidgetSession::isSorting() const
{
    return m_state.sorting;
}

bool PlaylistWidgetSession::isSortingColumn() const
{
    return m_state.sortingColumn;
}

bool PlaylistWidgetSession::hasSearch() const
{
    return !m_state.search.isEmpty();
}

const QString& PlaylistWidgetSession::search() const
{
    return m_state.search;
}

EmptySearchMode PlaylistWidgetSession::emptyMode() const
{
    return m_state.emptyMode;
}

const PlaylistTrackList& PlaylistWidgetSession::filteredTracks() const
{
    return m_state.filteredTracks;
}

void PlaylistWidgetSession::setSorting(bool sorting)
{
    m_state.sorting = sorting;
}

void PlaylistWidgetSession::setSortingColumn(bool sortingColumn)
{
    m_state.sortingColumn = sortingColumn;
}

void PlaylistWidgetSession::resetSortState(bool force)
{
    if(force) {
        m_state.sorting = false;
    }
}

void PlaylistWidgetSession::setEmptyMode(EmptySearchMode emptyMode)
{
    m_state.emptyMode = emptyMode;
}

void PlaylistWidgetSession::setSearch(QString search)
{
    m_state.search = std::move(search);
}

void PlaylistWidgetSession::clearSearch()
{
    m_state.search.clear();
    m_state.emptyMode = EmptySearchMode::Clear;
    m_state.filteredTracks.clear();
}

void PlaylistWidgetSession::setFilteredTracks(PlaylistTrackList filteredTracks)
{
    m_state.filteredTracks = std::move(filteredTracks);
}

TrackList PlaylistWidgetSession::getTracks(const QModelIndexList& indexes)
{
    TrackList tracks;

    for(const QModelIndex& index : indexes) {
        if(index.isValid() && index.data(PlaylistItem::Type).toInt() == PlaylistItem::Track) {
            auto track = index.data(PlaylistItem::PersistentItemData).value<PlaylistTrack>();
            if(track.isValid()) {
                tracks.push_back(track.track);
            }
        }
    }

    return tracks;
}

void PlaylistWidgetSession::getAllTrackIndexes(QAbstractItemModel* model, const QModelIndex& parent,
                                               QModelIndexList& indexList)
{
    const int rowCount = model->rowCount(parent);
    for(int row{0}; row < rowCount; ++row) {
        const QModelIndex index = model->index(row, 0, parent);
        if(index.data(PlaylistItem::Role::Type).toInt() == PlaylistItem::Track) {
            indexList.append(index);
        }
        else if(model->hasChildren(index)) {
            getAllTrackIndexes(model, index, indexList);
        }
    }
}

QModelIndexList PlaylistWidgetSession::filterSelectedIndexes(const QAbstractItemView* view)
{
    return selectedRowsFromRanges(view);
}

TrackSelection PlaylistWidgetSession::makeTrackSelection(const TrackList& tracks,
                                                         const std::vector<int>& playlistIndexes,
                                                         const Playlist* playlist)
{
    TrackSelection selection;
    selection.tracks          = tracks;
    selection.playlistIndexes = playlistIndexes;
    selection.playlistBacked  = playlist && !playlistIndexes.empty();

    if(playlist) {
        selection.playlistId = playlist->id();
        selection.playlistEntryIds.reserve(playlistIndexes.size());
        for(const int index : playlistIndexes) {
            if(const auto playlistTrack = playlist->playlistTrack(index)) {
                selection.playlistEntryIds.emplace_back(playlistTrack->entryId);
            }
            else {
                selection.playlistEntryIds.emplace_back(UId{});
            }
        }
    }

    if(!playlistIndexes.empty()) {
        selection.primaryPlaylistIndex = playlistIndexes.front();
    }

    return selection;
}

TrackList PlaylistWidgetSession::getAllTracks(QAbstractItemModel* model, const QModelIndexList& indexes)
{
    TrackList tracks;

    std::stack<QModelIndex> indexStack;
    for(const QModelIndex& index : indexes | std::views::reverse) {
        indexStack.push(index);
    }

    while(!indexStack.empty()) {
        const QModelIndex currentIndex = indexStack.top();
        indexStack.pop();

        const int rowCount = model->rowCount(currentIndex);
        if(rowCount == 0 && currentIndex.data(PlaylistItem::Role::Type).toInt() == PlaylistItem::Track) {
            auto track = currentIndex.data(PlaylistItem::PersistentItemData).value<PlaylistTrack>();
            if(track.isValid()) {
                tracks.push_back(track.track);
            }
        }
        else {
            for(int row{rowCount - 1}; row >= 0; --row) {
                const QModelIndex childIndex = model->index(row, 0, currentIndex);
                indexStack.push(childIndex);
            }
        }
    }
    return tracks;
}

PlaylistViewState PlaylistWidgetSession::playlistViewState(const PlaylistWidgetSessionHost& host, Playlist* playlist)
{
    if(!playlist) {
        return {};
    }

    PlaylistViewState state;

    if(playlist->trackCount() > 0) {
        QModelIndex topTrackIndex = host.playlistView()->findIndexAt({0, 0}, true).siblingAtColumn(0);

        while(topTrackIndex.isValid() && host.playlistModel()->hasChildren(topTrackIndex)) {
            topTrackIndex = host.playlistView()->indexBelow(topTrackIndex);
        }

        if(topTrackIndex.isValid()) {
            state.topIndex  = topTrackIndex.data(PlaylistItem::Index).toInt();
            state.scrollPos = host.playlistView()->verticalScrollBar()->value();
        }
    }

    return state;
}

void PlaylistWidgetSession::savePlaylistViewState(const PlaylistWidgetSessionHost& host, Playlist* playlist,
                                                  bool requireVisible)
{
    if(!playlist || (requireVisible && !host.sessionVisible())) {
        return;
    }

    const auto state = playlistViewState(host, playlist);
    // Don't save state if still populating model
    if(playlist->trackCount() == 0 || (playlist->trackCount() > 0 && state.topIndex >= 0)) {
        host.playlistController()->savePlaylistState(playlist, state);
    }
}

void PlaylistWidgetSession::restorePlaylistViewState(PlaylistWidgetSessionHost& host, Playlist* playlist)
{
    if(!playlist) {
        return;
    }

    auto restoreDefaultState = [&host]() {
        host.playlistView()->playlistReset();
        host.playlistView()->scrollToTop();
        host.sessionHandleRestoredState();
    };

    if(playlist->trackCount() == 0) {
        restoreDefaultState();
        return;
    }

    const auto state = host.playlistController()->playlistState(playlist);

    if(!state) {
        restoreDefaultState();
        return;
    }

    auto loadState = [hostPtr = &host, state]() {
        const auto index = hostPtr->playlistModel()->indexAtPlaylistIndex(state->topIndex, false);

        if(!index.isValid()) {
            return false;
        }

        hostPtr->playlistView()->scrollTo(index, PlaylistView::PositionAtTop);
        hostPtr->playlistView()->verticalScrollBar()->setValue(state->scrollPos);
        hostPtr->playlistView()->playlistReset();
        hostPtr->sessionHandleRestoredState();
        return true;
    };

    if(!loadState()) {
        host.setDelayedStateLoad(QObject::connect(
            host.playlistModel(), &PlaylistModel::playlistLoaded, host.sessionWidget(), [loadState]() { loadState(); },
            Qt::SingleShotConnection));
    }
}

std::vector<int> PlaylistWidgetSession::selectedPlaylistIndexes(const PlaylistWidgetSessionHost& host)
{
    std::vector<int> indexes;

    const auto selected = filterSelectedIndexes(host.playlistView());
    for(const QModelIndex& index : selected) {
        if(index.data(PlaylistItem::Type).toInt() == PlaylistItem::Track) {
            indexes.emplace_back(index.data(PlaylistItem::Index).toInt());
        }
    }

    return indexes;
}

void PlaylistWidgetSession::restoreSelectedPlaylistIndexes(const PlaylistWidgetSessionHost& host,
                                                           const std::vector<int>& indexes)
{
    if(indexes.empty()) {
        return;
    }

    const int columnCount = static_cast<int>(host.layoutState().columns.size());

    QItemSelection indexesToSelect;
    indexesToSelect.reserve(static_cast<qsizetype>(indexes.size()));

    for(const int selectedIndex : indexes) {
        const QModelIndex index = host.playlistModel()->indexAtPlaylistIndex(selectedIndex, true);
        if(index.isValid()) {
            const QModelIndex last = index.siblingAtColumn(columnCount - 1);
            indexesToSelect.append({index, last.isValid() ? last : index});
        }
    }

    host.playlistView()->selectionModel()->select(indexesToSelect, QItemSelectionModel::ClearAndSelect);
}

PlaylistWidgetSession::EntrySelection
PlaylistWidgetSession::selectedPlaylistEntries(const PlaylistWidgetSessionHost& host)
{
    const auto entryAt = [](const QModelIndex& index) {
        if(!index.isValid() || index.data(PlaylistItem::Type).toInt() != PlaylistItem::Track) {
            return UId{};
        }
        return index.data(PlaylistItem::Role::PersistentItemData).value<PlaylistTrack>().entryId;
    };

    EntrySelection selection;
    const auto selected = filterSelectedIndexes(host.playlistView());
    for(const QModelIndex& index : selected) {
        if(const UId entry = entryAt(index); entry.isValid()) {
            selection.selected.push_back(entry);
        }
    }
    selection.current = entryAt(host.playlistView()->currentIndex());

    return selection;
}

void PlaylistWidgetSession::restoreSelectedPlaylistEntries(const PlaylistWidgetSessionHost& host,
                                                           const EntrySelection& selection)
{
    auto* selectionModel = host.playlistView()->selectionModel();
    if(const QModelIndex current = host.playlistModel()->indexAtTrackEntry(selection.current); current.isValid()) {
        selectionModel->setCurrentIndex(current, QItemSelectionModel::NoUpdate);
    }

    if(selection.selected.empty()) {
        return;
    }

    const int columnCount = static_cast<int>(host.layoutState().columns.size());

    QItemSelection indexesToSelect;
    indexesToSelect.reserve(static_cast<qsizetype>(selection.selected.size()));

    for(const UId& entry : selection.selected) {
        const QModelIndex index = host.playlistModel()->indexAtTrackEntry(entry);
        if(index.isValid()) {
            const QModelIndex last = index.siblingAtColumn(columnCount - 1);
            indexesToSelect.append({index, last.isValid() ? last : index});
        }
    }

    selectionModel->select(indexesToSelect, QItemSelectionModel::ClearAndSelect);
}
} // namespace Fooyin
