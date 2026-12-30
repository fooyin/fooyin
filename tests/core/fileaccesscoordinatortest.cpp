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

#include "core/fileaccesscoordinator.h"

#include <QSignalSpy>

#include <gtest/gtest.h>

#include <chrono>
#include <thread>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace Fooyin::Testing {
namespace {
using Access = FileAccessCoordinator::Access;

TEST(FileAccessCoordinatorTest, SharedReadsExclusiveWrites)
{
    FileAccessCoordinator coordinator;
    const auto key = u"track.flac"_s;
    auto first     = coordinator.acquire(key, Access::Read);
    auto second    = coordinator.acquire(key, Access::Read);
    ASSERT_TRUE(first);
    ASSERT_TRUE(second);
    first.reset();
    EXPECT_FALSE(coordinator.acquire(key, Access::Write));
    second.reset();

    const auto writer = coordinator.acquire(key, Access::Write);
    ASSERT_TRUE(writer);
    EXPECT_FALSE(coordinator.acquire(key, Access::Read));
    EXPECT_FALSE(coordinator.acquire(key, Access::Playback));
    EXPECT_FALSE(coordinator.acquire(key, Access::Write));
    EXPECT_TRUE(coordinator.acquire(u"other.flac"_s, Access::Write));
}

TEST(FileAccessCoordinatorTest, CancellingWriterUnblocksReaders)
{
    FileAccessCoordinator coordinator;
    const auto key = u"track.flac"_s;
    auto reader    = coordinator.acquire(key, Access::Read);
    ASSERT_TRUE(reader);

    std::jthread writer{[&](std::stop_token token) {
        EXPECT_FALSE(coordinator.acquire(key, Access::Write, token));
        EXPECT_TRUE(token.stop_requested());
    }};

    const auto deadline = std::chrono::steady_clock::now() + 1s;
    while(coordinator.acquire(key, Access::Read)) {
        ASSERT_LT(std::chrono::steady_clock::now(), deadline);
        std::this_thread::yield();
    }
    writer.request_stop();
    writer.join();
    EXPECT_TRUE(coordinator.acquire(key, Access::Read));
    reader.reset();
    EXPECT_TRUE(coordinator.acquire(key, Access::Write));
}

TEST(FileAccessCoordinatorTest, ReadersDelayPlaybackSuspension)
{
    FileAccessCoordinator coordinator;
    const auto key = u"track.flac"_s;
    EXPECT_FALSE(coordinator.canSuspendPlayback());
    const QSignalSpy suspend{&coordinator, &FileAccessCoordinator::suspendRequested};
    const QSignalSpy granted{&coordinator, &FileAccessCoordinator::writeGranted};
    const QSignalSpy resume{&coordinator, &FileAccessCoordinator::resumeRequested};
    const QSignalSpy released{&coordinator, &FileAccessCoordinator::writeReleased};
    ASSERT_TRUE(coordinator.canSuspendPlayback());

    auto playback = coordinator.acquire(key, Access::Playback);
    auto reader   = coordinator.acquire(key, Access::Read);
    ASSERT_TRUE(playback);
    ASSERT_TRUE(reader);
    coordinator.requestWrite(key);
    EXPECT_TRUE(suspend.isEmpty());
    EXPECT_FALSE(coordinator.acquire(key, Access::Read));
    reader.reset();
    ASSERT_EQ(suspend.size(), 1);
    EXPECT_EQ(suspend.front().front().toString(), key);
    EXPECT_TRUE(granted.isEmpty());

    playback.reset();
    coordinator.playbackSuspended();
    ASSERT_EQ(granted.size(), 1);
    EXPECT_FALSE(coordinator.acquire(key, Access::Playback));
    EXPECT_TRUE(coordinator.acquire(key, Access::Write));
    EXPECT_TRUE(coordinator.acquire(key, Access::Read));
    coordinator.finishWrite();
    ASSERT_EQ(resume.size(), 1);
    EXPECT_FALSE(coordinator.acquire(key, Access::Write));
    EXPECT_TRUE(released.isEmpty());
    playback = coordinator.acquire(key, Access::Playback);
    ASSERT_TRUE(playback);
    coordinator.playbackReleased();
    EXPECT_EQ(released.size(), 1);
    EXPECT_TRUE(coordinator.acquire(key, Access::Read));
    EXPECT_FALSE(coordinator.acquire(key, Access::Write));
}

TEST(FileAccessCoordinatorTest, SecondDecoderBlocksWrite)
{
    FileAccessCoordinator coordinator;
    const auto key = u"track.flac"_s;
    const QSignalSpy granted{&coordinator, &FileAccessCoordinator::writeGranted};
    const QSignalSpy resume{&coordinator, &FileAccessCoordinator::resumeRequested};
    auto playback = coordinator.acquire(key, Access::Playback);
    auto prepared = coordinator.acquire(key, Access::Playback);
    ASSERT_TRUE(playback);
    ASSERT_TRUE(prepared);
    coordinator.requestWrite(key);
    playback.reset();
    coordinator.playbackSuspended();
    EXPECT_TRUE(granted.isEmpty());
    EXPECT_EQ(resume.size(), 1);
    coordinator.playbackReleased();

    coordinator.requestWrite(key);
    prepared.reset();
    coordinator.playbackSuspended();
    EXPECT_EQ(granted.size(), 1);
    coordinator.finishWrite();
    coordinator.playbackReleased();
    EXPECT_TRUE(coordinator.acquire(key, Access::Write));
}

TEST(FileAccessCoordinatorTest, StoppingPlaybackUnblocksWrites)
{
    FileAccessCoordinator coordinator;
    const auto key = u"track.flac"_s;
    const QSignalSpy suspend{&coordinator, &FileAccessCoordinator::suspendRequested};
    auto reader   = coordinator.acquire(key, Access::Read);
    auto playback = coordinator.acquire(key, Access::Playback);
    coordinator.requestWrite(key);
    playback.reset();
    EXPECT_TRUE(suspend.isEmpty());
    reader.reset();
    ASSERT_EQ(suspend.size(), 1);
    // The engine no longer has a matching stream and declines the interruption
    coordinator.playbackReleased();
    EXPECT_TRUE(coordinator.acquire(key, Access::Write));
}
} // namespace
} // namespace Fooyin::Testing
