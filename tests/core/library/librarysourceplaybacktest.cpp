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

#include "core/database/database.h"
#include "core/internalcoresettings.h"
#include "core/library/librarymanager.h"
#include "core/library/librarysourceplaybackreporter.h"

#include <core/library/librarysourceregistry.h>
#include <core/player/playercontroller.h>
#include <utils/database/dbconnectionpool.h>
#include <utils/settings/settingsmanager.h>

#include <QCoreApplication>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <vector>

using namespace Qt::StringLiterals;

namespace Fooyin::Testing {
namespace {
class LibrarySourcePlaybackTest : public ::testing::Test
{
protected:
    using Event = LibrarySourcePlaybackEvent;
    using Type  = Event::Type;

    struct PlaybackSource : LibrarySource
    {
        void shutdown() override { }
        std::unique_ptr<LibrarySourceScan> createScan() override
        {
            return {};
        }

        QFuture<LibrarySourcePage> readTracks(const std::vector<QString>&, std::stop_token) override
        {
            return {};
        }

        QFuture<RemoteMedia> resolveMedia(const QString&, std::stop_token) override
        {
            return {};
        }

        QFuture<RemoteMedia> resolveArtwork(const QString&, std::stop_token) override
        {
            return {};
        }

        void playbackEvent(const QString& id, const Event& event) override
        {
            EXPECT_EQ(id, u"42"_s);
            events.push_back(event);
        }

        std::chrono::milliseconds playbackProgressInterval() const override
        {
            return std::chrono::milliseconds{1000};
        }

        void scrobble(const QString& id, qint64 startedAt) override
        {
            EXPECT_EQ(id, u"42"_s);
            scrobbles.push_back(startedAt);
        }

        std::vector<Event> events;
        std::vector<qint64> scrobbles;
    };

    void SetUp() override
    {
        ASSERT_TRUE(tempDir.isValid());

        DbConnection::DbParams params;
        params.type     = u"QSQLITE"_s;
        params.filePath = tempDir.filePath(u"library.db"_s);
        const auto pool = DbConnectionPool::create(params, u"fooyin-librarysourceplayback-test"_s);
        const Database database{pool};
        ASSERT_EQ(database.status(), Database::Status::Ok);

        manager             = std::make_unique<LibraryManager>(pool, &settings);
        const auto registry = manager->sourceRegistry();
        ASSERT_TRUE(registry->registerProvider(manager.get(), {u"playtest"_s, u"Test"_s},
                                               [source = source](const auto&, const auto&) { return source; }));
        const auto added = registry->addSource(u"Test"_s, u"playtest"_s, {}, {});
        ASSERT_TRUE(QTest::qWaitFor([&] { return added.isFinished(); }));

        const auto info = manager->sourceInfo(added.result());
        ASSERT_TRUE(info);
        track.setFilePath(librarySourceUrl(u"playtest"_s, info->uuid, u"42"_s).toString(QUrl::FullyEncoded));
        track.setDuration(10000);
        reporter = std::make_unique<LibrarySourcePlaybackReporter>(&player, registry);
    }

    void commit(uint64_t itemId)
    {
        reporter->trackCommitted({.track = track, .decoder = {}, .itemId = itemId});
        player.commitCurrentTrack(Player::TrackChangeRequest{
            .track = {.track = track, .playlistId = {}, .entryId = {}}, .context = {}, .itemId = itemId});
    }

    void changeState(Engine::PlaybackState state)
    {
        player.syncPlayStateFromEngine(state == Engine::PlaybackState::Playing  ? Player::PlayState::Playing
                                       : state == Engine::PlaybackState::Paused ? Player::PlayState::Paused
                                                                                : Player::PlayState::Stopped);
        reporter->stateChanged(state);
    }

    QTemporaryDir tempDir;
    SettingsManager settings{tempDir.filePath(u"settings.ini"_s)};
    CoreSettings coreSettings{&settings};
    std::unique_ptr<LibraryManager> manager;
    Track track;
    std::shared_ptr<PlaybackSource> source = std::make_shared<PlaybackSource>();
    PlayerController player{&settings, nullptr};
    std::unique_ptr<LibrarySourcePlaybackReporter> reporter;
};
} // namespace

TEST_F(LibrarySourcePlaybackTest, ReportsListeningProgressAndConfirmedSeeks)
{
    const auto& events = source->events;
    commit(11);
    changeState(Engine::PlaybackState::Paused);
    EXPECT_TRUE(events.empty());
    changeState(Engine::PlaybackState::Playing);
    changeState(Engine::PlaybackState::Playing);
    ASSERT_EQ(events.size(), 1);
    EXPECT_EQ(events.front().type, Type::Started);
    EXPECT_EQ(events.front().itemId, 11);
    EXPECT_NE(events.front().occurrenceId, 0);
    EXPECT_GT(events.front().startedAt, 0);
    player.setCurrentPosition(500);
    EXPECT_EQ(events.size(), 1);
    player.setCurrentPosition(1000);
    ASSERT_EQ(events.size(), 2);
    EXPECT_EQ(events.back().type, Type::Progress);
    EXPECT_EQ(events.back().positionMs, 1000);
    EXPECT_EQ(events.back().listeningTimeMs, 1000);
    changeState(Engine::PlaybackState::Paused);
    changeState(Engine::PlaybackState::Playing);
    player.setCurrentTrackSeekable(true);
    player.seek(8000);
    player.setCurrentPosition(8000);
    reporter->seekApplied(11, 8000);
    ASSERT_EQ(events.size(), 5);
    EXPECT_EQ(events[2].type, Type::Paused);
    EXPECT_EQ(events[3].type, Type::Resumed);
    EXPECT_EQ(events[4].type, Type::Seeked);
    EXPECT_EQ(events.back().listeningTimeMs, 1000);
    EXPECT_TRUE(source->scrobbles.empty());

    player.setCurrentPosition(0);
    reporter->finished(11);
    ASSERT_EQ(events.size(), 6);
    EXPECT_EQ(events.back().type, Type::Finished);
    EXPECT_EQ(events.back().positionMs, 8000);
    EXPECT_EQ(events.back().occurrenceId, events.front().occurrenceId);
}

TEST_F(LibrarySourcePlaybackTest, RepeatAndManualReplacementEndEachOccurrenceOnce)
{
    const auto& events = source->events;
    commit(11);
    changeState(Engine::PlaybackState::Playing);
    reporter->finished(11);
    commit(12);
    reporter->finished(11);
    reporter->seekApplied(11, 9000);
    ASSERT_EQ(events.size(), 3);
    EXPECT_EQ(events[1].type, Type::Finished);
    EXPECT_EQ(events[2].type, Type::Started);
    EXPECT_EQ(events[2].itemId, 12);
    player.setCurrentPosition(6000);
    ASSERT_EQ(source->scrobbles.size(), 1);
    EXPECT_EQ(source->scrobbles.front(), events[2].startedAt);
    player.setCurrentPosition(0);
    commit(13);
    ASSERT_EQ(events.size(), 6);
    EXPECT_EQ(events[4].type, Type::Stopped);
    EXPECT_EQ(events[4].itemId, 12);
    EXPECT_EQ(events[4].positionMs, 6000);
    EXPECT_EQ(events[5].type, Type::Started);
    changeState(Engine::PlaybackState::Error);
    ASSERT_EQ(events.size(), 7);
    EXPECT_EQ(events.back().type, Type::Stopped);
}

TEST_F(LibrarySourcePlaybackTest, RestartingAStoppedItemCreatesANewOccurrence)
{
    const auto& events = source->events;
    commit(14);
    changeState(Engine::PlaybackState::Playing);
    changeState(Engine::PlaybackState::Stopped);
    changeState(Engine::PlaybackState::Playing);
    ASSERT_EQ(events.size(), 3);
    EXPECT_EQ(events[1].type, Type::Stopped);
    EXPECT_EQ(events[2].type, Type::Started);
    EXPECT_EQ(events[2].itemId, events[0].itemId);
    EXPECT_NE(events[2].occurrenceId, events[0].occurrenceId);
}

TEST_F(LibrarySourcePlaybackTest, IgnoresFailedLoadsAndRevokedSessions)
{
    changeState(Engine::PlaybackState::Playing);
    player.commitCurrentTrack(track);
    player.stop();
    EXPECT_TRUE(source->events.empty());
    commit(14);
    ASSERT_EQ(source->events.size(), 1);
    manager->sourceRegistry()->cancelOperations();
    reporter->seekApplied(14, 2000);
    player.setCurrentPosition(6000);
    player.stop();
    EXPECT_EQ(source->events.size(), 1);
    EXPECT_TRUE(source->scrobbles.empty());
}
} // namespace Fooyin::Testing

int main(int argc, char* argv[])
{
    QStandardPaths::setTestModeEnabled(true);
    const QCoreApplication application{argc, argv};
    QCoreApplication::setApplicationName(u"fooyin-librarysourceplayback-test"_s);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
