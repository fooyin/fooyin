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

#include "playlistuicontroller.h"

#include "playlistcontroller.h"

#include <core/player/playercontroller.h>
#include <core/playlist/playlisthandler.h>
#include <gui/contextmenuutils.h>
#include <gui/trackselectioncontroller.h>
#include <utils/stringutils.h>

#include <QAction>
#include <QMenu>

namespace Fooyin {
PlaylistUiController::PlaylistUiController(PlaylistController* playlistController, QObject* parent)
    : QObject{parent}
    , m_playlistController{playlistController}
{ }

void PlaylistUiController::addPlaylistMenu(QMenu* menu) const
{
    if(!menu || !m_playlistController) {
        return;
    }

    auto* currentPlaylist = m_playlistController->currentPlaylist();
    if(!currentPlaylist) {
        return;
    }

    auto* playlistMenu = new QMenu(tr("Playlists"), menu);

    for(const auto& playlist : m_playlistController->playlists()) {
        if(playlist != currentPlaylist) {
            auto* switchPlaylist = new QAction(playlist->name(), playlistMenu);
            const UId id         = playlist->id();
            QObject::connect(switchPlaylist, &QAction::triggered, playlistMenu,
                             [controller = m_playlistController, id] { controller->changeCurrentPlaylist(id); });
            playlistMenu->addAction(switchPlaylist);
        }
    }

    menu->addMenu(playlistMenu);
}

void PlaylistUiController::addPlaybackActions(QMenu* menu, const Playlist& playlist) const
{
    auto* player  = m_playlistController->playerController();
    const auto id = playlist.id();
    auto* play    = menu->addAction(tr("Play"), this, [this, player, id] {
        if(auto* target = m_playlistController->playlistHandler()->playlistById(id);
           target && target->trackCount() > 0) {
            target->changeCurrentIndex(0);
            player->startPlayback(target);
        }
    });
    play->setEnabled(playlist.trackCount() > 0);

    if(const auto point = player->playlistResumePoint(id)) {
        auto* resume = menu->addAction(tr("Resume playback"), player, [player, id] { player->resumePlaylist(id); });
        resume->setEnabled(player->playState() != Player::PlayState::Playing
                           || !point->track.sameOccurrenceAs(player->currentPlaylistTrack()));
        const auto title = point->track.track.effectiveTitle();
        const auto tip   = point->positionMs > 0
                             ? tr("Resume ‘%1’ at %2").arg(title, Utils::msToString(point->positionMs))
                             : tr("Resume ‘%1’").arg(title);
        resume->setStatusTip(tip);
        menu->addAction(tr("Clear playback position"), player, [player, id] { player->clearPlaylistResumePoint(id); });
    }

    menu->addSeparator();

    if(playlist.isRemote()) {
        auto* handler = m_playlistController->playlistHandler();

        menu->addAction(tr("Refresh playlist"), handler, [handler, id] { handler->refreshRemotePlaylist(id); });
        menu->addAction(tr("Create local copy"), this, [this, handler, id] {
            if(const auto* target = handler->playlistById(id)) {
                if(auto* copy = handler->createNewPlaylist(target->name(), target->tracks())) {
                    m_playlistController->changeCurrentPlaylist(copy);
                }
            }
        });
        auto* stop
            = menu->addAction(tr("Stop synchronising"), handler, [handler, id] { handler->stopPlaylistSync(id); });
        stop->setStatusTip(tr("Keep this playlist as an editable local copy"));
        menu->addSeparator();
    }
}

void PlaylistUiController::setupContentsMenu(QMenu* menu, const UId& id,
                                             TrackSelectionController* selectionController) const
{
    const auto populate = [this, menu, id, selectionController] {
        const auto* playlist = m_playlistController->playlistHandler()->playlistById(id);
        if(!playlist || playlist->trackCount() == 0) {
            return;
        }

        const auto tracks = playlist->playlistTracks();

        TrackSelection selection;
        selection.playlistId     = id;
        selection.playlistBacked = true;
        selection.tracks.reserve(tracks.size());
        selection.playlistIndexes.reserve(tracks.size());
        selection.playlistEntryIds.reserve(tracks.size());

        for(const auto& track : tracks) {
            selection.tracks.push_back(track.track);
            selection.playlistIndexes.push_back(track.indexInPlaylist);
            selection.playlistEntryIds.push_back(track.entryId);
        }
        selectionController->addTrackContextMenu(menu, selection);
    };

    if(ContextMenuUtils::showAllActions()) {
        populate();
    }
    else {
        QObject::connect(menu, &QMenu::aboutToShow, this, populate, Qt::SingleShotConnection);
    }
}

void PlaylistUiController::showNowPlaying()
{
    Q_EMIT showCurrentTrack();
}

void PlaylistUiController::selectTrackIds(const TrackIds& ids)
{
    Q_EMIT selectTracks(ids);
}

void PlaylistUiController::selectPlaylistTracks(const TrackList& tracks)
{
    Q_EMIT selectMatchingTracks(tracks);
}

void PlaylistUiController::focusPlaylist()
{
    Q_EMIT requestPlaylistFocus();
}

void PlaylistUiController::filterCurrentPlaylist(const PlaylistTrackList& tracks)
{
    if(m_playlistController && m_playlistController->currentPlaylist()) {
        Q_EMIT filterTracks(tracks);
    }
}
} // namespace Fooyin
