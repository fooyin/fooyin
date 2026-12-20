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

#pragma once

#include "fycore_export.h"

#include <core/engine/enginedefs.h>
#include <core/library/librarysource.h>

#include <QObject>

namespace Fooyin {
class LibrarySourceRegistry;
class PlayerController;
struct ListeningSession;

class FYCORE_EXPORT LibrarySourcePlaybackReporter : public QObject
{
public:
    LibrarySourcePlaybackReporter(PlayerController* player, std::shared_ptr<LibrarySourceRegistry> registry);

    void trackCommitted(const Engine::TrackCommitContext& context);
    void stateChanged(Engine::PlaybackState state);
    void seekApplied(uint64_t itemId, uint64_t positionMs);
    void finished(uint64_t itemId);

    void stop();

private:
    using Type = LibrarySourcePlaybackEvent::Type;

    struct Playback
    {
        Track track;
        std::stop_token cancellation;
        LibrarySourcePlaybackEvent event;
        uint64_t intervalMs{0};
        uint64_t lastReportMs{0};

        [[nodiscard]] bool started() const
        {
            return event.occurrenceId != 0;
        }
    };

    void sessionStarted(const ListeningSession& session);
    void startIfReady();
    void listeningTimeChanged(uint64_t itemId, uint64_t deltaMs);
    void report(Type type);
    void end(Type type);
    [[nodiscard]] std::optional<LibrarySourceItem> currentItem() const;

    PlayerController* m_player;
    std::shared_ptr<LibrarySourceRegistry> m_registry;

    std::optional<Playback> m_playback;
    uint64_t m_committedItemId;
    uint64_t m_nextOccurrenceId;
    Engine::PlaybackState m_state;
};
} // namespace Fooyin
