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

#include "librarysourceplaybackreporter.h"

#include <core/library/librarysourceregistry.h>
#include <core/player/playbacklisteningtracker.h>
#include <core/player/playercontroller.h>

namespace Fooyin {
LibrarySourcePlaybackReporter::LibrarySourcePlaybackReporter(PlayerController* player,
                                                             std::shared_ptr<LibrarySourceRegistry> registry)
    : m_player{player}
    , m_registry{std::move(registry)}
    , m_committedItemId{0}
    , m_nextOccurrenceId{1}
    , m_state{Engine::PlaybackState::Stopped}
{
    const auto* tracker = player->listeningTracker();
    QObject::connect(tracker, &PlaybackListeningTracker::sessionStarted, this,
                     &LibrarySourcePlaybackReporter::sessionStarted);
    QObject::connect(tracker, &PlaybackListeningTracker::sessionEnded, this, [this](const ListeningSession& session) {
        if(m_playback && m_playback->event.itemId == session.itemId) {
            stop();
        }
    });
    QObject::connect(tracker, &PlaybackListeningTracker::listeningTimeChanged, this,
                     &LibrarySourcePlaybackReporter::listeningTimeChanged);

    QObject::connect(player, &PlayerController::trackPlayed, this, [this](const Track& track) {
        if(m_playback && m_playback->started() && track.sameIdentityAs(m_playback->track)) {
            if(const auto item = currentItem()) {
                item->source->scrobble(item->id, m_playback->event.startedAt);
            }
        }
    });
}

void LibrarySourcePlaybackReporter::trackCommitted(const Engine::TrackCommitContext& context)
{
    m_committedItemId = context.itemId;
    startIfReady();
}

void LibrarySourcePlaybackReporter::stateChanged(Engine::PlaybackState state)
{
    if(std::exchange(m_state, state) == state) {
        return;
    }

    if(state == Engine::PlaybackState::Stopped || state == Engine::PlaybackState::Error) {
        stop();
    }
    else if(!m_playback || !m_playback->started()) {
        startIfReady();
    }
    else {
        report(state == Engine::PlaybackState::Paused ? Type::Paused : Type::Resumed);
    }
}

void LibrarySourcePlaybackReporter::seekApplied(uint64_t itemId, uint64_t positionMs)
{
    if(m_playback && m_playback->event.itemId == itemId) {
        m_playback->event.positionMs = positionMs;
        if(m_playback->started()) {
            report(Type::Seeked);
        }
    }
}

void LibrarySourcePlaybackReporter::finished(uint64_t itemId)
{
    if(m_playback && m_playback->event.itemId == itemId) {
        end(Type::Finished);
    }
}

void LibrarySourcePlaybackReporter::stop()
{
    end(Type::Stopped);
}

void LibrarySourcePlaybackReporter::sessionStarted(const ListeningSession& session)
{
    const auto item = m_registry->item(session.track);
    if(!item) {
        return;
    }

    const auto interval = item->source->playbackProgressInterval();
    m_playback = Playback{.track        = session.track,
                          .cancellation = item->cancellation,
                          .event = {.type = Type::Started, .itemId = session.itemId, .startedAt = session.startedAt},
                          .intervalMs = interval.count() > 0 ? static_cast<uint64_t>(interval.count()) : 0};
    startIfReady();
}

void LibrarySourcePlaybackReporter::startIfReady()
{
    // A failed load can still commit a controller session to clear its pending request
    if(m_playback && !m_playback->started() && m_state == Engine::PlaybackState::Playing
       && m_playback->event.itemId == m_committedItemId && m_committedItemId != 0) {
        m_playback->event.occurrenceId = m_nextOccurrenceId++;
        m_playback->event.positionMs   = m_player->currentPosition();
        report(Type::Started);
    }
}

void LibrarySourcePlaybackReporter::listeningTimeChanged(uint64_t itemId, uint64_t deltaMs)
{
    if(!m_playback || m_playback->event.itemId != itemId) {
        return;
    }

    auto& playback = *m_playback;
    // A position reset may belong to the incoming track before its commit
    playback.event.positionMs = m_player->currentPosition();
    playback.event.listeningTimeMs += deltaMs;
    if(playback.started() && m_state == Engine::PlaybackState::Playing && playback.intervalMs > 0
       && playback.event.listeningTimeMs - playback.lastReportMs >= playback.intervalMs) {
        report(Type::Progress);
    }
}

void LibrarySourcePlaybackReporter::report(Type type)
{
    const auto item = currentItem();
    if(!item) {
        m_playback.reset();
        return;
    }

    auto event{m_playback->event};
    event.type = type;

    if(type == Type::Stopped || type == Type::Finished) {
        m_playback.reset();
    }
    else {
        m_playback->lastReportMs = event.listeningTimeMs;
    }
    item->source->playbackEvent(item->id, event);
}

void LibrarySourcePlaybackReporter::end(Type type)
{
    if(m_playback && m_playback->started()) {
        report(type);
    }
    else {
        m_playback.reset();
    }
}

std::optional<LibrarySourceItem> LibrarySourcePlaybackReporter::currentItem() const
{
    if(m_playback->cancellation.stop_requested()) {
        return {};
    }

    auto item = m_registry->item(m_playback->track);
    if(!item || item->cancellation != m_playback->cancellation) {
        return {};
    }
    return item;
}
} // namespace Fooyin
