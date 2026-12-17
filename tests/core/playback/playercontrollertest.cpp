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

#include "testutils.h"

#include <core/player/playercontroller.h>

#include <core/coresettings.h>
#include <core/database/dbschema.h>
#include <core/database/playbackhistorydatabase.h>
#include <core/engine/audioloader.h>
#include <core/internalcoresettings.h>
#include <core/playback/playbackqueuestore.h>
#include <core/player/playbackhistoryservice.h>
#include <core/player/playerdefs.h>
#include <core/playlist/playlisthandler.h>
#include <core/scripting/scriptcontextservice.h>
#include <core/scripting/scriptparser.h>
#include <core/scripting/scripttypes.h>
#include <core/track.h>
#include <utils/database/dbconnectionhandler.h>
#include <utils/database/dbconnectionpool.h>
#include <utils/database/dbconnectionprovider.h>
#include <utils/database/dbexecutor.h>
#include <utils/database/dbquery.h>
#include <utils/enum.h>
#include <utils/settings/settingsmanager.h>

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <gtest/gtest.h>

using namespace Qt::StringLiterals;

namespace Fooyin::Testing {
namespace {
constexpr auto ActiveTrackIndexKey      = "Playlist/ActiveTrackIndex"_L1;
constexpr auto LastPlaybackPosition     = "Player/LastPosition"_L1;
constexpr auto LastPlaybackTimeListened = "Player/LastTimeListened"_L1;
constexpr auto LastPlaybackState        = "Player/LastState"_L1;

DbConnectionPoolPtr createHistoryPool(const QString& path)
{
    DbConnection::DbParams params;
    params.type     = u"QSQLITE"_s;
    params.filePath = path;
    auto pool       = DbConnectionPool::create(params, u"playback_history_test"_s);
    DbExecutor setup{pool};
    const auto upgraded = setup
                              .submit([](const DbConnectionProvider& provider) {
                                  DbSchema schema{provider};
                                  return schema.upgradeDatabase(25, u"://dbschema.xml"_s);
                              })
                              .result();
    EXPECT_EQ(upgraded, DbSchema::UpgradeResult::Success);
    return pool;
}

void registerControllerSettings(SettingsManager& settings)
{
    settings.createSetting<Settings::Core::PlayMode>(0, QString::fromLatin1(Settings::Core::PlayModeKey));
    settings.createSetting<Settings::Core::StopAfterCurrent>(false, u"Playback/StopAfterCurrent"_s);
    settings.createSetting<Settings::Core::ABRepeatEnabled>(true, u"Playback/ABRepeatEnabled"_s);
    settings.createSetting<Settings::Core::ResetStopAfterCurrent>(false, u"Playback/ResetStopAfterCurrent"_s);
    settings.createSetting<Settings::Core::PlayedThreshold>(0.5, u"Playback/PlayedThreshold"_s);
    settings.createSetting<Settings::Core::PlayedThresholdTime>(240000, u"Playback/PlayedThresholdTime"_s);
    settings.createSetting<Settings::Core::RewindPreviousTrack>(false, u"Playlist/RewindPreviousTrack"_s);
    settings.createSetting<Settings::Core::PlaybackQueueStopWhenFinished>(false,
                                                                          u"Playback/PlaybackQueueStopWhenFinished"_s);
    settings.createSetting<Settings::Core::FollowPlaybackQueue>(false, u"Playback/FollowPlaybackQueue"_s);
    settings.createSetting<Settings::Core::PlaybackQueueMode>(
        static_cast<int>(PlaybackQueueMode::PlaylistWithOverrides), u"Playback/PlaybackQueueMode"_s);
    settings.createSetting<Settings::Core::PlaybackQueueHistoryLimit>(-1, u"Playback/PlaybackQueueHistoryLimit"_s);
    settings.createSetting<Settings::Core::ClearPlaybackQueueOnStartup>(false,
                                                                        u"Playback/ClearPlaybackQueueOnStartup"_s);
    settings.createSetting<Settings::Core::ShuffleAlbumsGroupScript>(u"%album%"_s,
                                                                     u"Playback/ShuffleAlbumsGroupScript"_s);
    settings.createSetting<Settings::Core::ShuffleAlbumsSortScript>(u"%track%"_s,
                                                                    u"Playback/ShuffleAlbumsSortScript"_s);
    settings.createTempSetting<Settings::Core::ActiveTrack>(QVariant{});
    settings.createTempSetting<Settings::Core::ActiveTrackId>(-2);
}

Track makeTrack(const QString& path, int id, uint64_t durationMs)
{
    Track track{path, 0};
    track.setId(id);
    track.setDuration(durationMs);
    track.generateHash();
    return track;
}

Track makeAlbumTrack(const QString& path, int id, uint64_t durationMs, const QString& album, const QString& trackNumber)
{
    Track track = makeTrack(path, id, durationMs);
    track.setAlbum(album);
    track.setTrackNumber(trackNumber);
    return track;
}

bool createPlaylistTables(const DbConnectionPoolPtr& dbPool)
{
    const DbConnectionProvider dbProvider{dbPool};

    DbQuery createPlaylists{dbProvider.db(), u"CREATE TABLE IF NOT EXISTS Playlists ("
                                             "PlaylistID INTEGER PRIMARY KEY AUTOINCREMENT, "
                                             "Name TEXT NOT NULL UNIQUE, "
                                             "PlaylistIndex INTEGER, "
                                             "IsAutoPlaylist INTEGER DEFAULT 0, "
                                             "Query TEXT, "
                                             "SortQuery TEXT, "
                                             "ForceSorted INTEGER DEFAULT 1, "
                                             "ExtraProperties BLOB);"_s};
    if(!createPlaylists.exec()) {
        return false;
    }

    DbQuery createPlaylistTracks{dbProvider.db(), u"CREATE TABLE IF NOT EXISTS PlaylistTracks ("
                                                  "PlaylistID INTEGER NOT NULL, "
                                                  "TrackID INTEGER NOT NULL, "
                                                  "TrackIndex INTEGER NOT NULL);"_s};
    return createPlaylistTracks.exec();
}

bool createPlaybackQueueTable(const DbConnectionPoolPtr& dbPool)
{
    DbQuery query{DbConnectionProvider{dbPool}.db(),
                  u"CREATE TABLE PlaybackQueue ("
                  "QueueIndex INTEGER PRIMARY KEY, TrackID INTEGER NOT NULL, PlaylistID INTEGER, "
                  "PlaylistTrackIndex INTEGER, Origin INTEGER, SourceOrder INTEGER, IsCurrent INTEGER);"_s};
    return query.exec();
}

struct PlaylistHandlerHarness
{
    explicit PlaylistHandlerHarness(SettingsManager& settings)
        : dbPool{[this]() {
            EXPECT_TRUE(dbDir.isValid());

            DbConnection::DbParams params;
            params.type     = u"QSQLITE"_s;
            params.filePath = dbDir.filePath(u"playercontroller.sqlite"_s);

            auto pool = DbConnectionPool::create(params, u"playercontroller_test"_s);
            EXPECT_TRUE(pool);
            return pool;
        }()}
        , dbConnectionHandler{dbPool}
        , dbInitialised{dbConnectionHandler.hasConnection() && createPlaylistTables(dbPool)}
        , audioLoader{std::make_shared<AudioLoader>()}
        , handler{dbPool, audioLoader, &library, &settings}
    { }

    QTemporaryDir dbDir;
    DbConnectionPoolPtr dbPool;
    DbConnectionHandler dbConnectionHandler;
    bool dbInitialised;
    std::shared_ptr<AudioLoader> audioLoader;
    StubMusicLibrary library;
    PlaylistHandler handler;
};
} // namespace

TEST(PlayerControllerTest, PlaybackSnapshotsKeepLibraryFieldsAtTheCapturedRevision)
{
    QTemporaryDir dir;
    SettingsManager settings{dir.filePath(u"settings.ini"_s)};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    PlayerController controller{&settings, &harness.handler};
    ScriptContextService contexts{&controller, &harness.handler};

    auto track = makeTrack(u"testsource://home/42"_s, 42, 1000);
    track.setLibraryId(7);
    LibraryInfoMap libraries{{7,
                              {.name           = u"Books"_s,
                               .path           = u"testsource://home"_s,
                               .id             = 7,
                               .providerId     = u"testsource"_s,
                               .connectionName = u"Home"_s}}};
    contexts.publishLibraries(libraries);
    auto snapshot = contexts.playbackSnapshot();
    snapshot.data.freeze();

    ScriptParser parser;
    const auto script       = parser.parse(u"%libraryname%|%librarypath%|%libraryprovider%|%libraryconnection%"_s);
    const auto dependencies = parser.dependencies(parser.parse(u"%libraryconnection%"_s));
    EXPECT_TRUE(contexts.isCurrent(snapshot.data, dependencies));

    libraries.at(7).connectionName = u"Office"_s;
    contexts.publishLibraries(libraries);
    const auto current = contexts.playbackSnapshot();
    EXPECT_FALSE(contexts.isCurrent(snapshot.data, dependencies));
    EXPECT_EQ(parser.evaluate(script, track, snapshot.context()), u"Books|testsource://home|testsource|Home"_s);
    EXPECT_EQ(parser.evaluate(script, track, current.context()), u"Books|testsource://home|testsource|Office"_s);
}

TEST(PlayerControllerTest, ChangeAndCommitTrackUpdatePublicState)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_change_commit_test.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};

    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};

    const Track track = makeTrack(u"/tmp/controller.flac"_s, 11, 2000);
    controller.changeCurrentTrack(
        PlaylistTrack{.track = track, .playlistId = UId::create(), .entryId = UId::create(), .indexInPlaylist = 0},
        {.reason = Player::AdvanceReason::ManualSelection, .userInitiated = true});

    ASSERT_EQ(requestSpy.count(), 1);
    const QVariantList requestArgs = requestSpy.takeFirst();
    ASSERT_EQ(requestArgs.size(), 1);
    const auto lastRequest = requestArgs.front().value<Player::TrackChangeRequest>();
    EXPECT_EQ(lastRequest.track.track, track);
    EXPECT_GT(lastRequest.itemId, 0);
    EXPECT_EQ(lastRequest.context.reason, Player::AdvanceReason::ManualSelection);
    EXPECT_TRUE(lastRequest.context.userInitiated);

    controller.commitCurrentTrack(lastRequest);

    EXPECT_EQ(controller.currentTrack(), track);
    EXPECT_EQ(controller.currentTrackId(), track.id());
    EXPECT_EQ(controller.currentPlaylistTrack().track, track);
    EXPECT_EQ(controller.lastTrackChangeContext().reason, Player::AdvanceReason::ManualSelection);
    EXPECT_TRUE(controller.lastTrackChangeContext().userInitiated);
}

TEST(PlayerControllerTest, PlayAndPauseEmitTransportStateChanges)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_play_pause_test.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};

    QSignalSpy transportPlaySpy{&controller, &PlayerController::transportPlayRequested};
    QSignalSpy transportPauseSpy{&controller, &PlayerController::transportPauseRequested};
    QSignalSpy playStateSpy{&controller, &PlayerController::playStateChanged};

    EXPECT_FALSE(controller.playbackStarted());

    controller.changeCurrentTrack(makeTrack(u"/tmp/pending.flac"_s, 12, 1500));
    controller.play();

    EXPECT_EQ(controller.playState(), Player::PlayState::Playing);
    EXPECT_TRUE(controller.playbackStarted());
    EXPECT_EQ(transportPlaySpy.count(), 1);
    EXPECT_EQ(playStateSpy.count(), 1);

    controller.pause();

    EXPECT_EQ(controller.playState(), Player::PlayState::Paused);
    EXPECT_TRUE(controller.playbackStarted());
    EXPECT_EQ(transportPauseSpy.count(), 1);
    EXPECT_EQ(playStateSpy.count(), 2);

    controller.syncPlayStateFromEngine(Player::PlayState::Stopped);

    EXPECT_EQ(controller.playState(), Player::PlayState::Stopped);
    EXPECT_TRUE(controller.playbackStarted());
}

TEST(PlayerControllerTest, StopAfterQueueItemArmsWhenSelectedItemCommits)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_stop_after_queue_item_test.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};

    const QueueTracks tracks{
        PlaylistTrack{
            .track = makeTrack(u"/tmp/stop-after-queue-a.flac"_s, 101, 1000), .playlistId = {}, .entryId = {}},
        PlaylistTrack{
            .track = makeTrack(u"/tmp/stop-after-queue-b.flac"_s, 102, 1000), .playlistId = {}, .entryId = {}},
    };
    controller.queueTracks(tracks);
    const auto targetId = controller.playbackQueue().item(1)->id;

    controller.stopAfterQueueItem(targetId);

    EXPECT_EQ(controller.stopAfterQueueItemId(), targetId);
    EXPECT_FALSE(settings.value<Settings::Core::StopAfterCurrent>());

    controller.commitCurrentTrack(Player::TrackChangeRequest{
        .track = tracks[1], .context = {}, .isQueueTrack = true, .queueItemId = targetId, .itemId = 1});

    EXPECT_EQ(controller.stopAfterQueueItemId(), 0);
    EXPECT_TRUE(settings.value<Settings::Core::StopAfterCurrent>());
}

TEST(PlayerControllerTest, RemovingStopAfterQueueItemClearsSelection)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_remove_stop_after_queue_item_test.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};

    controller.queueTracks({
        PlaylistTrack{
            .track = makeTrack(u"/tmp/remove-stop-after-queue-a.flac"_s, 103, 1000), .playlistId = {}, .entryId = {}},
        PlaylistTrack{
            .track = makeTrack(u"/tmp/remove-stop-after-queue-b.flac"_s, 104, 1000), .playlistId = {}, .entryId = {}},
    });
    const auto targetId = controller.playbackQueue().item(1)->id;
    controller.stopAfterQueueItem(targetId);

    controller.dequeueQueueItems({targetId});

    EXPECT_EQ(controller.stopAfterQueueItemId(), 0);
    EXPECT_FALSE(settings.value<Settings::Core::StopAfterCurrent>());
}

TEST(PlayerControllerTest, TrackPlayedEmitsOnceAfterCrossingThreshold)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_track_played_test.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};

    QSignalSpy playedSpy{&controller, &PlayerController::trackPlayed};

    controller.commitCurrentTrack(makeTrack(u"/tmp/played.flac"_s, 13, 1000));
    controller.setCurrentPosition(100);
    controller.setCurrentPosition(500);
    controller.setCurrentPosition(800);

    ASSERT_EQ(playedSpy.count(), 1);
    const QVariantList playedArgs = playedSpy.takeFirst();
    ASSERT_EQ(playedArgs.size(), 1);
    EXPECT_EQ(playedArgs.front().value<Track>(), makeTrack(u"/tmp/played.flac"_s, 13, 1000));
}

TEST(PlayerControllerTest, TrackPlayedUsesEarlierElapsedThreshold)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_elapsed_track_played_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::PlayedThreshold>(0.9);
    settings.set<Settings::Core::PlayedThresholdTime>(30000);
    PlayerController controller{&settings, nullptr};

    QSignalSpy playedSpy{&controller, &PlayerController::trackPlayed};

    controller.commitCurrentTrack(makeTrack(u"/tmp/elapsed-played.flac"_s, 23, 120000));
    controller.setCurrentPosition(29000);
    EXPECT_EQ(playedSpy.count(), 0);

    controller.setCurrentPosition(30000);

    ASSERT_EQ(playedSpy.count(), 1);
    const QVariantList playedArgs = playedSpy.takeFirst();
    ASSERT_EQ(playedArgs.size(), 1);
    EXPECT_EQ(playedArgs.front().value<Track>(), makeTrack(u"/tmp/elapsed-played.flac"_s, 23, 120000));
}

TEST(PlayerControllerTest, RestartingCurrentTrackAfterStoppedCountsListenedTime)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_stopped_restart_progress_test.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};

    const QSignalSpy playedSpy{&controller, &PlayerController::trackPlayed};

    controller.commitCurrentTrack(makeTrack(u"/tmp/stopped-restart.flac"_s, 19, 1000));
    controller.syncPlayStateFromEngine(Player::PlayState::Playing);
    controller.setCurrentPosition(100);

    controller.syncPlayStateFromEngine(Player::PlayState::Stopped);
    controller.syncPlayStateFromEngine(Player::PlayState::Playing);
    controller.setCurrentPosition(100);
    controller.setCurrentPosition(500);

    EXPECT_EQ(playedSpy.count(), 1);
}

TEST(PlayerControllerTest, StoppedTrackRemainsSeekable)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_stopped_seek_test.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};

    controller.commitCurrentTrack(makeTrack(u"/tmp/stopped-seek.flac"_s, 24, 10000));
    controller.setCurrentTrackSeekable(true);
    controller.syncPlayStateFromEngine(Player::PlayState::Playing);
    controller.syncPlayStateFromEngine(Player::PlayState::Stopped);

    EXPECT_TRUE(controller.currentTrackSeekable());

    const QSignalSpy positionMovedSpy{&controller, &PlayerController::positionMoved};
    controller.seek(5000);

    ASSERT_EQ(positionMovedSpy.count(), 1);
    EXPECT_EQ(positionMovedSpy.constFirst().constFirst().toULongLong(), 5000);

    controller.reset();
    EXPECT_FALSE(controller.currentTrackSeekable());
}

TEST(PlayerControllerTest, RuntimeDurationEnablesSeekingWithoutResettingProgress)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_remote_seek_test.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};

    Track track = makeTrack(u"https://example.com/track.mp3"_s, 24, 0);
    controller.commitCurrentTrack(track);
    controller.setCurrentTrackSeekable(true);
    controller.syncPlayStateFromEngine(Player::PlayState::Playing);
    controller.setCurrentPosition(1000);

    const QSignalSpy positionMovedSpy{&controller, &PlayerController::positionMoved};
    const QSignalSpy snapshotSpy{&controller, &PlayerController::playbackSnapshotChanged};
    controller.seek(180000);
    EXPECT_EQ(positionMovedSpy.count(), 0);

    track.setDuration(398000);
    controller.updateCurrentTrack(track);
    EXPECT_EQ(controller.currentPosition(), 1000);
    EXPECT_EQ(controller.currentTimeListened(), 1000);
    EXPECT_EQ(controller.playbackSnapshot().durationMs, 398000);
    EXPECT_EQ(snapshotSpy.count(), 1);

    controller.seek(180000);
    ASSERT_EQ(positionMovedSpy.count(), 1);
    EXPECT_EQ(positionMovedSpy.constFirst().constFirst().toULongLong(), 180000);
}

TEST(PlayerControllerTest, RestartingCurrentTrackWithPendingRequestCountsListenedTime)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_pending_restart_progress_test.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};

    const QSignalSpy playedSpy{&controller, &PlayerController::trackPlayed};
    const Track track = makeTrack(u"/tmp/pending-restart.flac"_s, 22, 1000);

    controller.commitCurrentTrack(track);
    controller.syncPlayStateFromEngine(Player::PlayState::Playing);
    controller.setCurrentPosition(100);
    controller.syncPlayStateFromEngine(Player::PlayState::Stopped);

    const QSignalSpy currentTrackChangedSpy{&controller, &PlayerController::currentTrackChanged};

    controller.changeCurrentTrack(track);
    controller.play();
    controller.syncPlayStateFromEngine(Player::PlayState::Playing);
    controller.setCurrentPosition(100);
    controller.setCurrentPosition(500);

    EXPECT_EQ(currentTrackChangedSpy.count(), 0);
    EXPECT_EQ(playedSpy.count(), 1);
}

TEST(PlayerControllerTest, PendingTrackChangeDoesNotRestartPreviousTrackProgress)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_pending_change_progress_test.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};

    const QSignalSpy playedSpy{&controller, &PlayerController::trackPlayed};

    controller.commitCurrentTrack(makeTrack(u"/tmp/previous-current.flac"_s, 20, 1000));
    controller.syncPlayStateFromEngine(Player::PlayState::Playing);
    controller.setCurrentPosition(100);
    controller.syncPlayStateFromEngine(Player::PlayState::Stopped);

    controller.changeCurrentTrack(makeTrack(u"/tmp/pending-current.flac"_s, 21, 1000));
    controller.play();
    controller.syncPlayStateFromEngine(Player::PlayState::Playing);
    controller.setCurrentPosition(500);

    EXPECT_EQ(playedSpy.count(), 0);
}

TEST(PlayerControllerTest, StartingAnotherTrackAfterStoppingDoesNotReportPreviousTrackAsPlaying)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_stopped_track_indicator_test.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};

    const auto playlistId = UId::create();
    const PlaylistTrack previousTrack{.track           = makeTrack(u"/tmp/previous-playing.flac"_s, 25, 1000),
                                      .playlistId      = playlistId,
                                      .entryId         = UId::create(),
                                      .indexInPlaylist = 0};
    const PlaylistTrack nextTrack{.track           = makeTrack(u"/tmp/next-playing.flac"_s, 26, 1000),
                                  .playlistId      = playlistId,
                                  .entryId         = UId::create(),
                                  .indexInPlaylist = 1};
    controller.commitCurrentTrack(previousTrack);
    controller.syncPlayStateFromEngine(Player::PlayState::Playing);
    controller.stop();

    std::vector<Player::PlaybackSnapshot> playbackStarts;
    ScriptContextData startContext;
    QObject::connect(&controller, &PlayerController::playStateChanged, &controller,
                     [&controller, &playbackStarts, &startContext](Player::PlayState state) {
                         if(state == Player::PlayState::Playing) {
                             playbackStarts.push_back(controller.playbackSnapshot());
                             startContext = makePlaybackScriptData(&controller);
                         }
                     });
    const QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};
    controller.changeCurrentTrack(nextTrack, {.reason = Player::AdvanceReason::ManualSelection, .userInitiated = true});
    controller.play();

    ASSERT_EQ(playbackStarts.size(), 1);
    EXPECT_EQ(playbackStarts.front().playState, Player::PlayState::Playing);
    EXPECT_FALSE(playbackStarts.front().track.isValid());
    EXPECT_FALSE(startContext.playback.track.isValid());

    controller.syncPlayStateFromEngine(Player::PlayState::Playing);
    EXPECT_FALSE(makePlaybackScriptData(&controller).playback.track.isValid());

    ASSERT_EQ(requestSpy.count(), 1);
    controller.commitCurrentTrack(requestSpy.constFirst().constFirst().value<Player::TrackChangeRequest>());
    EXPECT_EQ(controller.currentPlaylistTrack(), nextTrack);
    EXPECT_EQ(controller.playbackSnapshot().track, nextTrack.track);
    EXPECT_EQ(makePlaybackScriptData(&controller).playback.track, nextTrack.track);
}

TEST(PlayerControllerTest, RestoringPastThresholdDoesNotEmitTrackPlayed)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_restore_threshold_test.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};

    const QSignalSpy playedSpy{&controller, &PlayerController::trackPlayed};

    controller.commitCurrentTrack(makeTrack(u"/tmp/restored-played.flac"_s, 14, 1000));
    controller.restoreCurrentPosition(500);
    controller.setCurrentPosition(550);

    EXPECT_EQ(playedSpy.count(), 0);
}

TEST(PlayerControllerTest, RestoringPartialPlaybackProgressCountsOnlyRemainingListenedTime)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_restore_progress_test.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};

    QSignalSpy playedSpy{&controller, &PlayerController::trackPlayed};

    controller.commitCurrentTrack(makeTrack(u"/tmp/restored-progress.flac"_s, 18, 1000));
    controller.restorePlaybackProgress(500, 350);
    controller.setCurrentPosition(540);
    EXPECT_EQ(playedSpy.count(), 0);

    controller.setCurrentPosition(560);
    EXPECT_EQ(playedSpy.count(), 1);
}

TEST(PlayerControllerTest, RestoringStartupTrackRequestsEngineLoadWithoutPrecommit)
{
    {
        FyStateSettings stateSettings;
        stateSettings.remove(ActiveTrackIndexKey);
        stateSettings.remove(LastPlaybackPosition);
        stateSettings.remove(LastPlaybackTimeListened);
        stateSettings.remove(LastPlaybackState);
    }

    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_startup_restore_request_test.ini"_s};
    registerControllerSettings(settings);
    settings.fileSet(Settings::Core::Internal::SaveActivePlaylistState, true);

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    auto* playlist
        = harness.handler.createPlaylist(u"StartupRestore"_s, {makeTrack(u"/tmp/startup-a.flac"_s, 201, 1000),
                                                               makeTrack(u"/tmp/startup-b.flac"_s, 202, 1000)});
    ASSERT_NE(playlist, nullptr);
    harness.handler.changeActivePlaylist(playlist);

    {
        FyStateSettings stateSettings;
        stateSettings.setValue(ActiveTrackIndexKey, 1);
        stateSettings.setValue(LastPlaybackPosition, QVariant::fromValue(uint64_t{450}));
        stateSettings.setValue(LastPlaybackTimeListened, QVariant::fromValue(uint64_t{320}));
        stateSettings.setValue(LastPlaybackState, Utils::Enum::toString(Player::PlayState::Paused));
    }

    const PlayerController controller{&settings, &harness.handler};
    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};

    ASSERT_TRUE(QMetaObject::invokeMethod(&harness.handler, "playlistsPopulated", Qt::DirectConnection));

    ASSERT_EQ(requestSpy.count(), 1);
    const auto request = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_EQ(request.context.reason, Player::AdvanceReason::StartupRestore);
    EXPECT_FALSE(request.context.userInitiated);
    EXPECT_EQ(request.track.indexInPlaylist, 1);
    EXPECT_EQ(request.track.track.id(), 202);
    EXPECT_FALSE(controller.currentTrack().isValid());
    EXPECT_EQ(playlist->currentTrackIndex(), 1);

    {
        FyStateSettings stateSettings;
        stateSettings.remove(ActiveTrackIndexKey);
        stateSettings.remove(LastPlaybackPosition);
        stateSettings.remove(LastPlaybackTimeListened);
        stateSettings.remove(LastPlaybackState);
    }
}

TEST(PlayerControllerTest, NextClearsStopAfterCurrentWhenResetEnabled)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_next_clears_stop_current_test.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};

    settings.set<Settings::Core::StopAfterCurrent>(true);
    settings.set<Settings::Core::ResetStopAfterCurrent>(true);

    controller.next();

    EXPECT_FALSE(settings.value<Settings::Core::StopAfterCurrent>());
    EXPECT_TRUE(controller.trackEndAutoTransitionsEnabled());
}

TEST(PlayerControllerTest, PreviousClearsStopAfterCurrentWhenResetEnabled)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_prev_clears_stop_current_test.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};

    settings.set<Settings::Core::StopAfterCurrent>(true);
    settings.set<Settings::Core::ResetStopAfterCurrent>(true);
    settings.set<Settings::Core::RewindPreviousTrack>(true);

    controller.commitCurrentTrack(makeTrack(u"/tmp/prev-stop-current.flac"_s, 15, 10000));
    controller.setCurrentPosition(6000);
    controller.previous();

    EXPECT_FALSE(settings.value<Settings::Core::StopAfterCurrent>());
    EXPECT_TRUE(controller.trackEndAutoTransitionsEnabled());
}

TEST(PlayerControllerTest, PreviousCapabilityIncludesRewindingCurrentTrack)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_prev_capability_rewind_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::RewindPreviousTrack>(true);

    PlayerController controller{&settings, nullptr};
    controller.commitCurrentTrack(makeTrack(u"/tmp/prev-capability.flac"_s, 17, 10000));

    EXPECT_FALSE(controller.hasPreviousTrack());

    controller.setCurrentPosition(6000);

    EXPECT_TRUE(controller.hasPreviousTrack());
}

TEST(PlayerControllerTest, RandomTrackRequestsDifferentTrackWhenPossible)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_random_track_test.ini"_s};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    auto* playlist
        = harness.handler.createPlaylist(u"RandomTrack"_s, {makeTrack(u"/tmp/random-track-a.flac"_s, 31, 1000),
                                                            makeTrack(u"/tmp/random-track-b.flac"_s, 32, 1000)});
    ASSERT_NE(playlist, nullptr);

    harness.handler.changeActivePlaylist(playlist);
    playlist->changeCurrentIndex(0);

    PlayerController controller{&settings, &harness.handler};
    const auto committedTrack = playlist->playlistTrack(0);
    ASSERT_TRUE(committedTrack.has_value());
    controller.commitCurrentTrack(*committedTrack);

    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};

    controller.randomTrack();

    ASSERT_EQ(requestSpy.count(), 1);
    const auto request = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_EQ(request.track.indexInPlaylist, 1);
    EXPECT_EQ(request.context.reason, Player::AdvanceReason::ManualSelection);
    EXPECT_TRUE(request.context.userInitiated);
}

TEST(PlayerControllerTest, RepeatTrackPublishesFreshUpcomingOccurrenceAfterEachCommit)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_repeat_occurrence_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::PlayMode>(static_cast<int>(Playlist::RepeatTrack));

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    auto* playlist = harness.handler.createPlaylist(u"RepeatOccurrence"_s,
                                                    {makeTrack(u"/tmp/repeat-occurrence.flac"_s, 35, 1000)});
    ASSERT_NE(playlist, nullptr);

    harness.handler.changeActivePlaylist(playlist);
    playlist->changeCurrentIndex(0);

    PlayerController controller{&settings, &harness.handler};
    const auto track = playlist->playlistTrack(0);
    ASSERT_TRUE(track.has_value());

    QSignalSpy upcomingSpy{&controller, &PlayerController::upcomingTrackChanged};

    controller.commitCurrentTrack(Player::TrackChangeRequest{
        .track        = *track,
        .context      = {.reason = Player::AdvanceReason::ManualSelection, .userInitiated = true},
        .isQueueTrack = false,
        .itemId       = 101,
    });

    ASSERT_EQ(upcomingSpy.count(), 1);
    const auto firstUpcoming = upcomingSpy.takeFirst().constFirst().value<Player::UpcomingTrack>();
    EXPECT_EQ(firstUpcoming.track, *track);
    EXPECT_NE(firstUpcoming.itemId, 0);
    EXPECT_NE(firstUpcoming.itemId, 101);

    controller.commitCurrentTrack(Player::TrackChangeRequest{
        .track        = firstUpcoming.track,
        .context      = {.reason = Player::AdvanceReason::NaturalEnd, .userInitiated = false},
        .isQueueTrack = false,
        .itemId       = firstUpcoming.itemId,
    });

    ASSERT_EQ(upcomingSpy.count(), 1);
    const auto secondUpcoming = upcomingSpy.takeFirst().constFirst().value<Player::UpcomingTrack>();
    EXPECT_EQ(secondUpcoming.track, *track);
    EXPECT_NE(secondUpcoming.itemId, 0);
    EXPECT_NE(secondUpcoming.itemId, firstUpcoming.itemId);
}

TEST(PlayerControllerTest, RandomAlbumRequestsDifferentAlbumWhenPossible)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_random_album_test.ini"_s};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    auto* playlist = harness.handler.createPlaylist(
        u"RandomAlbum"_s, {makeAlbumTrack(u"/tmp/random-album-a1.flac"_s, 41, 1000, u"Album A"_s, u"1"_s),
                           makeAlbumTrack(u"/tmp/random-album-a2.flac"_s, 42, 1000, u"Album A"_s, u"2"_s),
                           makeAlbumTrack(u"/tmp/random-album-b1.flac"_s, 43, 1000, u"Album B"_s, u"1"_s)});
    ASSERT_NE(playlist, nullptr);

    harness.handler.changeActivePlaylist(playlist);
    playlist->changeCurrentIndex(1);

    PlayerController controller{&settings, &harness.handler};
    const auto committedTrack = playlist->playlistTrack(1);
    ASSERT_TRUE(committedTrack.has_value());
    controller.commitCurrentTrack(*committedTrack);

    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};

    controller.randomAlbum();

    ASSERT_EQ(requestSpy.count(), 1);
    const auto request = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_EQ(request.track.indexInPlaylist, 2);
    EXPECT_EQ(request.context.reason, Player::AdvanceReason::ManualSelection);
    EXPECT_TRUE(request.context.userInitiated);
}

TEST(PlayerControllerTest, PreviousAlbumRequestsFirstTrackOfPreviousAlbum)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_previous_album_test.ini"_s};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    auto* playlist = harness.handler.createPlaylist(
        u"PreviousAlbum"_s, {makeAlbumTrack(u"/tmp/previous-album-a1.flac"_s, 51, 1000, u"Album A"_s, u"1"_s),
                             makeAlbumTrack(u"/tmp/previous-album-a2.flac"_s, 52, 1000, u"Album A"_s, u"2"_s),
                             makeAlbumTrack(u"/tmp/previous-album-b1.flac"_s, 53, 1000, u"Album B"_s, u"1"_s),
                             makeAlbumTrack(u"/tmp/previous-album-b2.flac"_s, 54, 1000, u"Album B"_s, u"2"_s)});
    ASSERT_NE(playlist, nullptr);

    harness.handler.changeActivePlaylist(playlist);
    playlist->changeCurrentIndex(3);

    PlayerController controller{&settings, &harness.handler};
    const auto committedTrack = playlist->playlistTrack(3);
    ASSERT_TRUE(committedTrack.has_value());
    controller.commitCurrentTrack(*committedTrack);

    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};

    controller.previousAlbum();

    ASSERT_EQ(requestSpy.count(), 1);
    const auto request = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_EQ(request.track.indexInPlaylist, 0);
    EXPECT_EQ(request.context.reason, Player::AdvanceReason::ManualPrevious);
    EXPECT_TRUE(request.context.userInitiated);
}

TEST(PlayerControllerTest, NextAlbumRequestsFirstTrackOfNextAlbum)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_next_album_test.ini"_s};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    auto* playlist = harness.handler.createPlaylist(
        u"NextAlbum"_s, {makeAlbumTrack(u"/tmp/next-album-a1.flac"_s, 61, 1000, u"Album A"_s, u"1"_s),
                         makeAlbumTrack(u"/tmp/next-album-a2.flac"_s, 62, 1000, u"Album A"_s, u"2"_s),
                         makeAlbumTrack(u"/tmp/next-album-b1.flac"_s, 63, 1000, u"Album B"_s, u"1"_s),
                         makeAlbumTrack(u"/tmp/next-album-b2.flac"_s, 64, 1000, u"Album B"_s, u"2"_s)});
    ASSERT_NE(playlist, nullptr);

    harness.handler.changeActivePlaylist(playlist);
    playlist->changeCurrentIndex(1);

    PlayerController controller{&settings, &harness.handler};
    const auto committedTrack = playlist->playlistTrack(1);
    ASSERT_TRUE(committedTrack.has_value());
    controller.commitCurrentTrack(*committedTrack);

    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};

    controller.nextAlbum();

    ASSERT_EQ(requestSpy.count(), 1);
    const auto request = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_EQ(request.track.indexInPlaylist, 2);
    EXPECT_EQ(request.context.reason, Player::AdvanceReason::ManualNext);
    EXPECT_TRUE(request.context.userInitiated);
}

TEST(PlayerControllerTest, CommittingQueueTrackOnlyRemovesFirstDuplicateQueueEntry)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_queue_duplicate_commit_test.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};

    const Track track = makeTrack(u"/tmp/queue-duplicate.flac"_s, 16, 1000);
    const PlaylistTrack queuedTrack{.track = track, .playlistId = {}, .entryId = {}};

    QSignalSpy dequeuedSpy{&controller, &PlayerController::tracksDequeued};

    controller.queueTracks({queuedTrack, queuedTrack});
    controller.commitCurrentTrack(Player::TrackChangeRequest{
        .track        = queuedTrack,
        .context      = {.reason = Player::AdvanceReason::NaturalEnd, .userInitiated = false},
        .isQueueTrack = true,
        .itemId       = 102,
    });

    ASSERT_EQ(dequeuedSpy.count(), 1);
    const QVariantList dequeuedArgs = dequeuedSpy.takeFirst();
    ASSERT_EQ(dequeuedArgs.size(), 1);
    const auto dequeuedTracks = dequeuedArgs.front().value<QueueTracks>();
    ASSERT_EQ(dequeuedTracks.size(), 1);
    EXPECT_EQ(dequeuedTracks.front(), queuedTrack);
    EXPECT_EQ(controller.queuedTracksCount(), 1);
    EXPECT_EQ(controller.playbackQueue().track(0), queuedTrack);
}

TEST(PlayerControllerTest, StopAfterCurrentResetWaitsForEngineStoppedState)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_deferred_stop_current_reset_test.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};

    settings.set<Settings::Core::StopAfterCurrent>(true);
    settings.set<Settings::Core::ResetStopAfterCurrent>(true);

    EXPECT_TRUE(settings.value<Settings::Core::StopAfterCurrent>());
    EXPECT_FALSE(controller.trackEndAutoTransitionsEnabled());

    controller.commitCurrentTrack(makeTrack(u"/tmp/stop-current.flac"_s, 14, 1000));
    controller.play();
    controller.advance(Player::AdvanceReason::NaturalEnd);

    EXPECT_TRUE(settings.value<Settings::Core::StopAfterCurrent>());
    EXPECT_FALSE(controller.trackEndAutoTransitionsEnabled());

    controller.syncPlayStateFromEngine(Player::PlayState::Stopped);

    EXPECT_FALSE(settings.value<Settings::Core::StopAfterCurrent>());
    EXPECT_TRUE(controller.trackEndAutoTransitionsEnabled());
}

TEST(PlayerControllerTest, StopAfterCurrentNaturalEndAdvancesPlaylistPositionBeforeStopping)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_stop_current_advances_test.ini"_s};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    auto* playlist = harness.handler.createPlaylist(u"StopAfterCurrent"_s,
                                                    {makeTrack(u"/tmp/stop-after-current-a.flac"_s, 71, 1000),
                                                     makeTrack(u"/tmp/stop-after-current-b.flac"_s, 72, 1000)});
    ASSERT_NE(playlist, nullptr);

    harness.handler.changeActivePlaylist(playlist);
    playlist->changeCurrentIndex(0);

    PlayerController controller{&settings, &harness.handler};
    const auto committedTrack = playlist->playlistTrack(0);
    ASSERT_TRUE(committedTrack.has_value());
    controller.commitCurrentTrack(*committedTrack);

    settings.set<Settings::Core::StopAfterCurrent>(true);
    settings.set<Settings::Core::ResetStopAfterCurrent>(true);

    controller.play();
    controller.advance(Player::AdvanceReason::NaturalEnd);
    controller.syncPlayStateFromEngine(Player::PlayState::Stopped);

    EXPECT_EQ(playlist->currentTrackIndex(), 1);
    EXPECT_FALSE(settings.value<Settings::Core::StopAfterCurrent>());
    EXPECT_FALSE(controller.currentPlaylistTrack().track.isValid());

    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};

    controller.play();

    ASSERT_EQ(requestSpy.count(), 1);
    const auto request = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_EQ(request.track.indexInPlaylist, 1);
    EXPECT_EQ(request.track.track.id(), 72);
}

TEST(PlayerControllerTest, NextAfterStopAfterCurrentAdvancesPastResumeTrack)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_stop_current_next_test.ini"_s};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    auto* playlist = harness.handler.createPlaylist(u"StopAfterCurrentNext"_s,
                                                    {makeTrack(u"/tmp/stop-after-current-next-a.flac"_s, 73, 1000),
                                                     makeTrack(u"/tmp/stop-after-current-next-b.flac"_s, 74, 1000),
                                                     makeTrack(u"/tmp/stop-after-current-next-c.flac"_s, 75, 1000)});
    ASSERT_NE(playlist, nullptr);

    harness.handler.changeActivePlaylist(playlist);
    playlist->changeCurrentIndex(0);

    PlayerController controller{&settings, &harness.handler};
    const auto committedTrack = playlist->playlistTrack(0);
    ASSERT_TRUE(committedTrack.has_value());
    controller.commitCurrentTrack(*committedTrack);

    settings.set<Settings::Core::StopAfterCurrent>(true);
    settings.set<Settings::Core::ResetStopAfterCurrent>(true);

    controller.play();
    controller.advance(Player::AdvanceReason::NaturalEnd);
    controller.syncPlayStateFromEngine(Player::PlayState::Stopped);

    ASSERT_EQ(playlist->currentTrackIndex(), 1);

    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};

    controller.next();

    ASSERT_EQ(requestSpy.count(), 1);
    const auto request = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_EQ(request.track.indexInPlaylist, 2);
    EXPECT_EQ(request.track.track.id(), 75);
}

TEST(PlayerControllerTest, QueueAddedAfterStopAfterCurrentTakesPrecedenceOnPlay)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_stop_current_queue_test.ini"_s};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    auto* playlist = harness.handler.createPlaylist(u"StopAfterCurrentQueue"_s,
                                                    {makeTrack(u"/tmp/stop-after-current-queue-a.flac"_s, 76, 1000),
                                                     makeTrack(u"/tmp/stop-after-current-queue-b.flac"_s, 77, 1000),
                                                     makeTrack(u"/tmp/stop-after-current-queue-c.flac"_s, 78, 1000)});
    ASSERT_NE(playlist, nullptr);

    harness.handler.changeActivePlaylist(playlist);
    playlist->changeCurrentIndex(0);

    PlayerController controller{&settings, &harness.handler};
    const auto committedTrack = playlist->playlistTrack(0);
    const auto queuedTrack    = playlist->playlistTrack(2);
    ASSERT_TRUE(committedTrack.has_value());
    ASSERT_TRUE(queuedTrack.has_value());
    controller.commitCurrentTrack(*committedTrack);

    settings.set<Settings::Core::StopAfterCurrent>(true);
    settings.set<Settings::Core::ResetStopAfterCurrent>(true);

    controller.play();
    controller.advance(Player::AdvanceReason::NaturalEnd);
    controller.syncPlayStateFromEngine(Player::PlayState::Stopped);

    ASSERT_EQ(playlist->currentTrackIndex(), 1);

    controller.queueTrack(*queuedTrack);

    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};

    controller.play();

    ASSERT_EQ(requestSpy.count(), 1);
    const auto request = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_EQ(request.track, *queuedTrack);
    EXPECT_TRUE(request.isQueueTrack);
}

TEST(PlayerControllerTest, NormalScheduleSupersedesStopAfterCurrentResumeAndQueue)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_stop_current_schedule_test.ini"_s};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    auto* playlist = harness.handler.createPlaylist(
        u"StopAfterCurrentSchedule"_s, {makeTrack(u"/tmp/stop-after-current-schedule-a.flac"_s, 79, 1000),
                                        makeTrack(u"/tmp/stop-after-current-schedule-b.flac"_s, 80, 1000),
                                        makeTrack(u"/tmp/stop-after-current-schedule-c.flac"_s, 81, 1000)});
    ASSERT_NE(playlist, nullptr);

    harness.handler.changeActivePlaylist(playlist);
    playlist->changeCurrentIndex(0);

    PlayerController controller{&settings, &harness.handler};
    const auto committedTrack = playlist->playlistTrack(0);
    const auto resumeTrack    = playlist->playlistTrack(1);
    const auto scheduledTrack = playlist->playlistTrack(2);
    ASSERT_TRUE(committedTrack.has_value());
    ASSERT_TRUE(resumeTrack.has_value());
    ASSERT_TRUE(scheduledTrack.has_value());
    controller.commitCurrentTrack(*committedTrack);

    settings.set<Settings::Core::StopAfterCurrent>(true);
    settings.set<Settings::Core::ResetStopAfterCurrent>(true);

    controller.play();
    controller.advance(Player::AdvanceReason::NaturalEnd);
    controller.syncPlayStateFromEngine(Player::PlayState::Stopped);

    controller.scheduleNextTrack(*scheduledTrack);
    controller.queueTrack(*resumeTrack);

    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};

    controller.play();

    ASSERT_EQ(requestSpy.count(), 1);
    const auto request = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_EQ(request.track, *scheduledTrack);
    EXPECT_FALSE(request.isQueueTrack);
}

TEST(PlayerControllerTest, CommitingPlaylistTrackSyncsActivePlaylistIndex)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_sync_active_playlist_test.ini"_s};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    auto* playlist = harness.handler.createPlaylist(
        u"Active"_s, {makeTrack(u"/tmp/active-a.flac"_s, 21, 1000), makeTrack(u"/tmp/active-b.flac"_s, 22, 1000)});
    ASSERT_NE(playlist, nullptr);

    harness.handler.changeActivePlaylist(playlist);
    playlist->changeCurrentIndex(0);

    PlayerController controller{&settings, &harness.handler};
    const auto committedTrack = playlist->playlistTrack(1);
    ASSERT_TRUE(committedTrack.has_value());

    controller.commitCurrentTrack(Player::TrackChangeRequest{
        .track        = *committedTrack,
        .context      = {.reason = Player::AdvanceReason::NaturalEnd, .userInitiated = false},
        .isQueueTrack = false,
        .itemId       = 99,
    });

    EXPECT_EQ(controller.currentPlaylistTrack(), *committedTrack);
    EXPECT_EQ(playlist->currentTrackIndex(), 1);
}

TEST(PlayerControllerTest, SyncPlaylistTrackStateEmitsCurrentTrackUpdatedForMetadataChanges)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_sync_metadata_update_test.ini"_s};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    auto* playlist = harness.handler.createPlaylist(u"Metadata"_s, {makeTrack(u"/tmp/metadata-a.flac"_s, 121, 1000),
                                                                    makeTrack(u"/tmp/metadata-b.flac"_s, 122, 1000)});
    ASSERT_NE(playlist, nullptr);

    harness.handler.changeActivePlaylist(playlist);
    playlist->changeCurrentIndex(0);

    PlayerController controller{&settings, &harness.handler};
    const auto committedTrack = playlist->playlistTrack(1);
    ASSERT_TRUE(committedTrack.has_value());

    controller.commitCurrentTrack(Player::TrackChangeRequest{
        .track        = *committedTrack,
        .context      = {.reason = Player::AdvanceReason::NaturalEnd, .userInitiated = false},
        .isQueueTrack = false,
        .itemId       = 99,
    });

    QSignalSpy currentTrackUpdatedSpy{&controller, &PlayerController::currentTrackUpdated};
    QSignalSpy playlistTrackUpdatedSpy{&controller, &PlayerController::playlistTrackUpdated};

    PlaylistTrackList updatedTracks = playlist->playlistTracks();
    ASSERT_EQ(updatedTracks.size(), 2);
    updatedTracks[1].track.setTitle(u"Updated Title"_s);

    harness.handler.replacePlaylistTracks(playlist->id(), updatedTracks);

    ASSERT_EQ(currentTrackUpdatedSpy.count(), 1);
    EXPECT_EQ(currentTrackUpdatedSpy.at(0).at(0).value<Track>().title(), u"Updated Title"_s);
    EXPECT_EQ(controller.currentTrack().title(), u"Updated Title"_s);
    EXPECT_EQ(playlistTrackUpdatedSpy.count(), 0);
}

TEST(PlayerControllerTest, PlayFromIdleUsesActivePlaylistCurrentTrack)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_play_from_idle_current_track_test.ini"_s};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    auto* playlist = harness.handler.createPlaylist(
        u"Idle"_s, {makeTrack(u"/tmp/idle-a.flac"_s, 41, 1000), makeTrack(u"/tmp/idle-b.flac"_s, 42, 1000)});
    ASSERT_NE(playlist, nullptr);

    harness.handler.changeActivePlaylist(playlist);
    playlist->changeCurrentIndex(0);

    PlayerController controller{&settings, &harness.handler};
    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};

    controller.play();

    ASSERT_EQ(requestSpy.count(), 1);
    const QVariantList requestArgs = requestSpy.takeFirst();
    ASSERT_EQ(requestArgs.size(), 1);
    const auto request = requestArgs.front().value<Player::TrackChangeRequest>();

    EXPECT_EQ(request.track.indexInPlaylist, 0);
    EXPECT_EQ(request.track.track.id(), 41);
    EXPECT_EQ(playlist->currentTrackIndex(), 0);
}

TEST(PlayerControllerTest, CommitingQueueTrackDoesNotSyncActivePlaylistIndex)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_queue_sync_test.ini"_s};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    auto* playlist = harness.handler.createPlaylist(
        u"QueueSource"_s, {makeTrack(u"/tmp/queue-a.flac"_s, 31, 1000), makeTrack(u"/tmp/queue-b.flac"_s, 32, 1000)});
    ASSERT_NE(playlist, nullptr);

    harness.handler.changeActivePlaylist(playlist);
    playlist->changeCurrentIndex(0);

    PlayerController controller{&settings, &harness.handler};
    const auto queuedTrack = playlist->playlistTrack(1);
    ASSERT_TRUE(queuedTrack.has_value());

    controller.commitCurrentTrack(Player::TrackChangeRequest{
        .track        = *queuedTrack,
        .context      = {.reason = Player::AdvanceReason::NaturalEnd, .userInitiated = false},
        .isQueueTrack = true,
        .itemId       = 100,
    });

    EXPECT_EQ(controller.currentPlaylistTrack(), *queuedTrack);
    EXPECT_EQ(playlist->currentTrackIndex(), 0);
}

TEST(PlayerControllerTest, CommitingNonActivePlaylistTrackDoesNotSyncPlaylistIndex)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_non_active_sync_test.ini"_s};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    auto* activePlaylist
        = harness.handler.createPlaylist(u"Active"_s, {makeTrack(u"/tmp/nonactive-a.flac"_s, 41, 1000),
                                                       makeTrack(u"/tmp/nonactive-b.flac"_s, 42, 1000)});
    auto* otherPlaylist = harness.handler.createPlaylist(
        u"Other"_s, {makeTrack(u"/tmp/other-a.flac"_s, 51, 1000), makeTrack(u"/tmp/other-b.flac"_s, 52, 1000)});
    ASSERT_NE(activePlaylist, nullptr);
    ASSERT_NE(otherPlaylist, nullptr);

    harness.handler.changeActivePlaylist(activePlaylist);
    activePlaylist->changeCurrentIndex(0);
    otherPlaylist->changeCurrentIndex(0);

    PlayerController controller{&settings, &harness.handler};
    const auto otherTrack = otherPlaylist->playlistTrack(1);
    ASSERT_TRUE(otherTrack.has_value());

    controller.commitCurrentTrack(Player::TrackChangeRequest{
        .track        = *otherTrack,
        .context      = {.reason = Player::AdvanceReason::NaturalEnd, .userInitiated = false},
        .isQueueTrack = false,
        .itemId       = 101,
    });

    EXPECT_EQ(controller.currentPlaylistTrack(), *otherTrack);
    EXPECT_EQ(activePlaylist->currentTrackIndex(), 0);
    EXPECT_EQ(otherPlaylist->currentTrackIndex(), 0);
}

TEST(PlayerControllerTest, FollowPlaybackQueueContinuesFromQueuedTrackPlaylist)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_follow_queue_playlist_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::FollowPlaybackQueue>(true);

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    auto* firstPlaylist  = harness.handler.createPlaylist(u"First"_s, {makeTrack(u"/tmp/first-a.flac"_s, 61, 1000),
                                                                       makeTrack(u"/tmp/first-b.flac"_s, 62, 1000),
                                                                       makeTrack(u"/tmp/first-c.flac"_s, 63, 1000)});
    auto* secondPlaylist = harness.handler.createPlaylist(u"Second"_s, {makeTrack(u"/tmp/second-a.flac"_s, 71, 1000),
                                                                        makeTrack(u"/tmp/second-b.flac"_s, 72, 1000),
                                                                        makeTrack(u"/tmp/second-c.flac"_s, 73, 1000)});
    ASSERT_NE(firstPlaylist, nullptr);
    ASSERT_NE(secondPlaylist, nullptr);

    harness.handler.changeActivePlaylist(firstPlaylist);
    firstPlaylist->changeCurrentIndex(0);
    secondPlaylist->changeCurrentIndex(0);

    PlayerController controller{&settings, &harness.handler};

    const auto firstTrack    = firstPlaylist->playlistTrack(0);
    const auto queuedTrack   = secondPlaylist->playlistTrack(1);
    const auto followedTrack = secondPlaylist->playlistTrack(2);
    ASSERT_TRUE(firstTrack.has_value());
    ASSERT_TRUE(queuedTrack.has_value());
    ASSERT_TRUE(followedTrack.has_value());

    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};

    controller.commitCurrentTrack(Player::TrackChangeRequest{
        .track        = *firstTrack,
        .context      = {.reason = Player::AdvanceReason::ManualSelection, .userInitiated = true},
        .isQueueTrack = false,
        .itemId       = 201,
    });
    controller.queueTrack(*queuedTrack);

    controller.advance(Player::AdvanceReason::NaturalEnd);

    ASSERT_EQ(requestSpy.count(), 1);
    const auto queuedRequest = requestSpy.at(0).at(0).value<Player::TrackChangeRequest>();
    EXPECT_EQ(queuedRequest.track, *queuedTrack);
    EXPECT_TRUE(queuedRequest.isQueueTrack);

    controller.commitCurrentTrack(queuedRequest);

    EXPECT_EQ(controller.currentPlaylistTrack(), *queuedTrack);
    EXPECT_TRUE(controller.currentIsQueueTrack());
    EXPECT_EQ(controller.upcomingPlaylistTrack(), *followedTrack);

    controller.advance(Player::AdvanceReason::NaturalEnd);

    ASSERT_EQ(requestSpy.count(), 2);
    const auto followedRequest = requestSpy.at(1).at(0).value<Player::TrackChangeRequest>();
    EXPECT_EQ(followedRequest.track, *followedTrack);
    EXPECT_FALSE(followedRequest.isQueueTrack);
    EXPECT_EQ(harness.handler.activePlaylist(), secondPlaylist);
    EXPECT_EQ(secondPlaylist->currentTrackIndex(), 2);
}

TEST(PlayerControllerTest, FollowPlaybackQueuePreviousUsesQueuedTrackPlaylist)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_follow_queue_previous_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::FollowPlaybackQueue>(true);

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    auto* firstPlaylist
        = harness.handler.createPlaylist(u"FirstPrev"_s, {makeTrack(u"/tmp/first-prev-a.flac"_s, 81, 1000),
                                                          makeTrack(u"/tmp/first-prev-b.flac"_s, 82, 1000),
                                                          makeTrack(u"/tmp/first-prev-c.flac"_s, 83, 1000)});
    auto* secondPlaylist
        = harness.handler.createPlaylist(u"SecondPrev"_s, {makeTrack(u"/tmp/second-prev-a.flac"_s, 91, 1000),
                                                           makeTrack(u"/tmp/second-prev-b.flac"_s, 92, 1000),
                                                           makeTrack(u"/tmp/second-prev-c.flac"_s, 93, 1000)});
    ASSERT_NE(firstPlaylist, nullptr);
    ASSERT_NE(secondPlaylist, nullptr);

    harness.handler.changeActivePlaylist(firstPlaylist);
    firstPlaylist->changeCurrentIndex(1);
    secondPlaylist->changeCurrentIndex(0);

    PlayerController controller{&settings, &harness.handler};

    const auto firstTrack       = firstPlaylist->playlistTrack(1);
    const auto queuedTrack      = secondPlaylist->playlistTrack(1);
    const auto previousToQueued = secondPlaylist->playlistTrack(0);
    ASSERT_TRUE(firstTrack.has_value());
    ASSERT_TRUE(queuedTrack.has_value());
    ASSERT_TRUE(previousToQueued.has_value());

    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};

    controller.commitCurrentTrack(Player::TrackChangeRequest{
        .track        = *firstTrack,
        .context      = {.reason = Player::AdvanceReason::ManualSelection, .userInitiated = true},
        .isQueueTrack = false,
        .itemId       = 301,
    });
    controller.queueTrack(*queuedTrack);

    controller.advance(Player::AdvanceReason::NaturalEnd);

    ASSERT_EQ(requestSpy.count(), 1);
    const auto queuedRequest = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_EQ(queuedRequest.track, *queuedTrack);
    EXPECT_TRUE(queuedRequest.isQueueTrack);

    controller.commitCurrentTrack(queuedRequest);

    EXPECT_TRUE(controller.currentIsQueueTrack());
    EXPECT_TRUE(controller.hasPreviousTrack());

    controller.previous();

    ASSERT_EQ(requestSpy.count(), 1);
    const auto previousRequest = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_EQ(previousRequest.track, *previousToQueued);
    EXPECT_FALSE(previousRequest.isQueueTrack);
    EXPECT_EQ(previousRequest.context.reason, Player::AdvanceReason::ManualPrevious);
    EXPECT_TRUE(previousRequest.context.userInitiated);
    EXPECT_EQ(harness.handler.activePlaylist(), secondPlaylist);
    EXPECT_EQ(secondPlaylist->currentTrackIndex(), 0);
}

TEST(PlayerControllerTest, FollowPlaybackQueueDoesNotFallBackAtQueuedTrackBoundaries)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_follow_queue_boundary_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::FollowPlaybackQueue>(true);

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    auto* firstPlaylist
        = harness.handler.createPlaylist(u"FirstBoundary"_s, {makeTrack(u"/tmp/first-boundary-a.flac"_s, 101, 1000),
                                                              makeTrack(u"/tmp/first-boundary-b.flac"_s, 102, 1000),
                                                              makeTrack(u"/tmp/first-boundary-c.flac"_s, 103, 1000)});
    auto* secondPlaylist
        = harness.handler.createPlaylist(u"SecondBoundary"_s, {makeTrack(u"/tmp/second-boundary-a.flac"_s, 111, 1000),
                                                               makeTrack(u"/tmp/second-boundary-b.flac"_s, 112, 1000),
                                                               makeTrack(u"/tmp/second-boundary-c.flac"_s, 113, 1000)});
    ASSERT_NE(firstPlaylist, nullptr);
    ASSERT_NE(secondPlaylist, nullptr);

    harness.handler.changeActivePlaylist(firstPlaylist);
    firstPlaylist->changeCurrentIndex(1);
    secondPlaylist->changeCurrentIndex(1);

    PlayerController controller{&settings, &harness.handler};

    const auto activeTrack     = firstPlaylist->playlistTrack(1);
    const auto firstQueueTrack = secondPlaylist->playlistTrack(0);
    const auto lastQueueTrack  = secondPlaylist->playlistTrack(2);
    ASSERT_TRUE(activeTrack.has_value());
    ASSERT_TRUE(firstQueueTrack.has_value());
    ASSERT_TRUE(lastQueueTrack.has_value());

    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};

    controller.commitCurrentTrack(Player::TrackChangeRequest{
        .track        = *activeTrack,
        .context      = {.reason = Player::AdvanceReason::ManualSelection, .userInitiated = true},
        .isQueueTrack = false,
        .itemId       = 401,
    });
    controller.queueTrack(*firstQueueTrack);
    controller.advance(Player::AdvanceReason::NaturalEnd);

    ASSERT_EQ(requestSpy.count(), 1);
    controller.commitCurrentTrack(requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>());

    EXPECT_FALSE(controller.hasPreviousTrack());

    controller.previous();

    EXPECT_EQ(requestSpy.count(), 0);
    EXPECT_EQ(firstPlaylist->currentTrackIndex(), 1);

    controller.commitCurrentTrack(Player::TrackChangeRequest{
        .track        = *activeTrack,
        .context      = {.reason = Player::AdvanceReason::ManualSelection, .userInitiated = true},
        .isQueueTrack = false,
        .itemId       = 402,
    });
    controller.queueTrack(*lastQueueTrack);
    controller.advance(Player::AdvanceReason::NaturalEnd);

    ASSERT_EQ(requestSpy.count(), 1);
    controller.commitCurrentTrack(requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>());

    EXPECT_FALSE(controller.hasNextTrack());

    controller.next();

    EXPECT_EQ(requestSpy.count(), 0);
    EXPECT_EQ(firstPlaylist->currentTrackIndex(), 1);
}

TEST(PlayerControllerTest, LibraryTrackUpdatesPreserveShuffleHistory)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_preserve_shuffle_history_test.ini"_s};
    registerControllerSettings(settings);

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    const TrackList tracks{
        makeTrack(u"/tmp/shuffle-a.flac"_s, 81, 1000), makeTrack(u"/tmp/shuffle-b.flac"_s, 82, 1000),
        makeTrack(u"/tmp/shuffle-c.flac"_s, 83, 1000), makeTrack(u"/tmp/shuffle-d.flac"_s, 84, 1000),
        makeTrack(u"/tmp/shuffle-e.flac"_s, 85, 1000),
    };

    auto* playlist = harness.handler.createPlaylist(u"Shuffle"_s, tracks);
    ASSERT_NE(playlist, nullptr);

    harness.handler.changeActivePlaylist(playlist);
    playlist->changeCurrentIndex(0);

    const auto mode = Playlist::PlayModes(Playlist::ShuffleTracks);

    const Track advancedTrack = playlist->nextTrackChange(1, mode);
    ASSERT_TRUE(advancedTrack.isValid());

    const int currentIndex = playlist->currentTrackIndex();
    ASSERT_GT(currentIndex, 0);

    const int previousIndex = playlist->nextIndexFrom(currentIndex, -1, mode);
    ASSERT_EQ(previousIndex, 0);

    Track updatedTrack = playlist->currentTrack();
    updatedTrack.setPlayCount(updatedTrack.playCount() + 1);

    harness.library.emitTracksUpdatedForTests({updatedTrack});

    EXPECT_EQ(playlist->currentTrackIndex(), currentIndex);
    EXPECT_EQ(playlist->nextIndexFrom(currentIndex, -1, mode), previousIndex);
}

TEST(PlayerControllerTest, ReplacingPlayingPlaylistTracksPreservesCurrentEntryAcrossInsertedRows)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_replace_tracks_preserves_entry_test.ini"_s};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    const TrackList tracks{
        makeTrack(u"/tmp/replace-a.flac"_s, 91, 1000), makeTrack(u"/tmp/replace-b.flac"_s, 92, 1000),
        makeTrack(u"/tmp/replace-c.flac"_s, 93, 1000), makeTrack(u"/tmp/replace-d.flac"_s, 94, 1000),
        makeTrack(u"/tmp/replace-e.flac"_s, 95, 1000), makeTrack(u"/tmp/replace-f.flac"_s, 96, 1000),
        makeTrack(u"/tmp/replace-g.flac"_s, 97, 1000),
    };

    auto* playlist = harness.handler.createPlaylist(u"Replace"_s, tracks);
    ASSERT_NE(playlist, nullptr);

    harness.handler.changeActivePlaylist(playlist);

    PlayerController controller{&settings, &harness.handler};
    const auto currentTrack = playlist->playlistTrack(3);
    ASSERT_TRUE(currentTrack.has_value());

    controller.commitCurrentTrack(Player::TrackChangeRequest{
        .track        = *currentTrack,
        .context      = {.reason = Player::AdvanceReason::ManualSelection, .userInitiated = true},
        .isQueueTrack = false,
        .itemId       = 301,
    });

    PlaylistTrackList updatedTracks = playlist->playlistTracks();
    PlaylistTrack duplicatedTrack   = updatedTracks.at(4);
    duplicatedTrack.entryId         = UId::create();
    updatedTracks.insert(updatedTracks.begin() + 2, duplicatedTrack);

    harness.handler.replacePlaylistTracks(playlist->id(), updatedTracks);

    const auto remappedTrack = controller.currentPlaylistTrack();
    EXPECT_EQ(remappedTrack.entryId, currentTrack->entryId);
    EXPECT_EQ(remappedTrack.track.id(), currentTrack->track.id());
    EXPECT_EQ(remappedTrack.indexInPlaylist, 4);
    EXPECT_EQ(playlist->currentTrackIndex(), 4);
}

TEST(PlayerControllerTest, ReplacingOtherPlaylistTracksDoesNotAffectCurrentPlaybackEntry)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_other_playlist_replace_test.ini"_s};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    auto* firstPlaylist = harness.handler.createPlaylist(
        u"First"_s,
        {makeTrack(u"/tmp/other-first-a.flac"_s, 101, 1000), makeTrack(u"/tmp/other-first-b.flac"_s, 102, 1000),
         makeTrack(u"/tmp/other-first-c.flac"_s, 103, 1000), makeTrack(u"/tmp/other-first-d.flac"_s, 104, 1000),
         makeTrack(u"/tmp/other-first-e.flac"_s, 105, 1000), makeTrack(u"/tmp/other-first-f.flac"_s, 106, 1000),
         makeTrack(u"/tmp/other-first-g.flac"_s, 107, 1000)});
    auto* secondPlaylist = harness.handler.createPlaylist(u"Second"_s, {});
    ASSERT_NE(firstPlaylist, nullptr);
    ASSERT_NE(secondPlaylist, nullptr);

    harness.handler.changeActivePlaylist(firstPlaylist);

    PlayerController controller{&settings, &harness.handler};
    const auto currentTrack = firstPlaylist->playlistTrack(3);
    const auto nextTrack    = firstPlaylist->playlistTrack(4);
    ASSERT_TRUE(currentTrack.has_value());
    ASSERT_TRUE(nextTrack.has_value());

    controller.commitCurrentTrack(Player::TrackChangeRequest{
        .track        = *currentTrack,
        .context      = {.reason = Player::AdvanceReason::ManualSelection, .userInitiated = true},
        .isQueueTrack = false,
        .itemId       = 302,
    });

    const TrackList pastedTracks{nextTrack->track, nextTrack->track};
    harness.handler.replacePlaylistTracks(secondPlaylist->id(),
                                          PlaylistTrack::fromTracks(pastedTracks, secondPlaylist->id()));

    EXPECT_EQ(controller.currentPlaylistTrack().entryId, currentTrack->entryId);
    EXPECT_EQ(controller.currentPlaylistTrack().indexInPlaylist, 3);
    EXPECT_EQ(firstPlaylist->currentTrackIndex(), 3);

    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};
    controller.next();

    ASSERT_EQ(requestSpy.count(), 1);
    const auto nextRequest = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_EQ(nextRequest.track.entryId, nextTrack->entryId);
    EXPECT_EQ(nextRequest.track.playlistId, firstPlaylist->id());
    EXPECT_EQ(nextRequest.track.indexInPlaylist, 4);
}

TEST(PlayerControllerTest, ReplacingPlaylistTracksBackToOriginalRestoresCurrentEntryIndex)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_replace_tracks_restore_index_test.ini"_s};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    const TrackList tracks{
        makeTrack(u"/tmp/restore-a.flac"_s, 111, 1000), makeTrack(u"/tmp/restore-b.flac"_s, 112, 1000),
        makeTrack(u"/tmp/restore-c.flac"_s, 113, 1000), makeTrack(u"/tmp/restore-d.flac"_s, 114, 1000),
        makeTrack(u"/tmp/restore-e.flac"_s, 115, 1000),
    };

    auto* playlist = harness.handler.createPlaylist(u"Restore"_s, tracks);
    ASSERT_NE(playlist, nullptr);

    harness.handler.changeActivePlaylist(playlist);

    PlayerController controller{&settings, &harness.handler};
    const auto currentTrack = playlist->playlistTrack(3);
    ASSERT_TRUE(currentTrack.has_value());

    controller.commitCurrentTrack(Player::TrackChangeRequest{
        .track        = *currentTrack,
        .context      = {.reason = Player::AdvanceReason::ManualSelection, .userInitiated = true},
        .isQueueTrack = false,
        .itemId       = 303,
    });

    const PlaylistTrackList originalTracks = playlist->playlistTracks();
    PlaylistTrackList updatedTracks        = originalTracks;
    PlaylistTrack insertedTrack            = updatedTracks.at(4);
    insertedTrack.entryId                  = UId::create();
    updatedTracks.insert(updatedTracks.begin() + 2, insertedTrack);

    harness.handler.replacePlaylistTracks(playlist->id(), updatedTracks);
    ASSERT_EQ(controller.currentPlaylistTrack().indexInPlaylist, 4);

    harness.handler.replacePlaylistTracks(playlist->id(), originalTracks);

    EXPECT_EQ(controller.currentPlaylistTrack().entryId, currentTrack->entryId);
    EXPECT_EQ(controller.currentPlaylistTrack().indexInPlaylist, 3);
    EXPECT_EQ(playlist->currentTrackIndex(), 3);
}

TEST(PlayerControllerTest, RestoringRemovedPlayingEntryReattachesPlaylistTrackState)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_restore_removed_playing_entry_test.ini"_s};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);

    const TrackList tracks{
        makeTrack(u"/tmp/cut-a.flac"_s, 121, 1000), makeTrack(u"/tmp/cut-b.flac"_s, 122, 1000),
        makeTrack(u"/tmp/cut-c.flac"_s, 123, 1000), makeTrack(u"/tmp/cut-d.flac"_s, 124, 1000),
        makeTrack(u"/tmp/cut-e.flac"_s, 125, 1000),
    };

    auto* playlist = harness.handler.createPlaylist(u"CutUndo"_s, tracks);
    ASSERT_NE(playlist, nullptr);

    harness.handler.changeActivePlaylist(playlist);

    PlayerController controller{&settings, &harness.handler};
    const PlaylistTrackList originalTracks = playlist->playlistTracks();
    const auto currentTrack                = playlist->playlistTrack(3);
    ASSERT_TRUE(currentTrack.has_value());

    controller.commitCurrentTrack(Player::TrackChangeRequest{
        .track        = *currentTrack,
        .context      = {.reason = Player::AdvanceReason::ManualSelection, .userInitiated = true},
        .isQueueTrack = false,
        .itemId       = 304,
    });

    PlaylistTrackList removedTracks = originalTracks;
    removedTracks.erase(removedTracks.begin() + 3);
    harness.handler.replacePlaylistTracks(playlist->id(), removedTracks);

    EXPECT_FALSE(controller.currentPlaylistTrack().isInPlaylist());
    EXPECT_FALSE(controller.currentPlaylistTrack().entryId.isValid());
    EXPECT_EQ(controller.currentPlaylistTrack().track.id(), currentTrack->track.id());

    harness.handler.replacePlaylistTracks(playlist->id(), originalTracks);

    EXPECT_EQ(controller.currentPlaylistTrack().entryId, currentTrack->entryId);
    EXPECT_EQ(controller.currentPlaylistTrack().playlistId, playlist->id());
    EXPECT_EQ(controller.currentPlaylistTrack().indexInPlaylist, 3);
    EXPECT_EQ(controller.currentPlaylistTrack().track.id(), currentTrack->track.id());
    EXPECT_EQ(playlist->currentTrackIndex(), 3);
}

TEST(PlayerControllerTest, QueueSourceStartMaterialisesPlaylistAndRetainsCommittedItem)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_queue_source_start_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::PlaybackQueueMode>(static_cast<int>(PlaybackQueueMode::QueueAsPlaybackSource));

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);
    auto* playlist
        = harness.handler.createPlaylist(u"QueueSourceStart"_s, {makeTrack(u"/tmp/source-a.flac"_s, 501, 1000),
                                                                 makeTrack(u"/tmp/source-b.flac"_s, 502, 1000),
                                                                 makeTrack(u"/tmp/source-c.flac"_s, 503, 1000)});
    ASSERT_NE(playlist, nullptr);
    playlist->changeCurrentIndex(1);

    PlayerController controller{&settings, &harness.handler};
    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};

    controller.startPlayback(playlist);

    ASSERT_EQ(requestSpy.count(), 1);
    const auto request = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_TRUE(request.isQueueTrack);
    EXPECT_NE(request.queueItemId, 0);
    EXPECT_EQ(request.track.entryId, playlist->playlistTrack(1)->entryId);
    EXPECT_EQ(controller.playbackQueueMode(), PlaybackQueueMode::QueueAsPlaybackSource);
    EXPECT_EQ(controller.playbackQueue().trackCount(), 3);
    EXPECT_EQ(controller.playbackQueue().currentIndex(), 1);

    controller.commitCurrentTrack(request);

    EXPECT_EQ(controller.playbackQueue().trackCount(), 3);
    EXPECT_EQ(controller.currentQueueItemId(), request.queueItemId);
    EXPECT_EQ(controller.upcomingPlaylistTrack().entryId, playlist->playlistTrack(2)->entryId);
}

TEST(PlayerControllerTest, QueueSourcePreviousUsesDisplayedOccurrence)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_queue_source_previous_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::PlaybackQueueMode>(static_cast<int>(PlaybackQueueMode::QueueAsPlaybackSource));

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);
    const Track duplicate = makeTrack(u"/tmp/source-duplicate.flac"_s, 511, 1000);
    auto* playlist        = harness.handler.createPlaylist(u"QueueSourcePrevious"_s, {duplicate, duplicate, duplicate});
    ASSERT_NE(playlist, nullptr);
    playlist->changeCurrentIndex(1);

    PlayerController controller{&settings, &harness.handler};
    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};
    controller.startPlayback(playlist);
    ASSERT_EQ(requestSpy.count(), 1);
    controller.commitCurrentTrack(requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>());

    controller.previous();

    ASSERT_EQ(requestSpy.count(), 1);
    const auto previous = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_EQ(previous.track.entryId, playlist->playlistTrack(0)->entryId);
    EXPECT_EQ(previous.queueItemId, controller.playbackQueue().item(0)->id);
}

TEST(PlayerControllerTest, QueueSourceRandomTrackAdvancesFromSelectedQueueItem)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_queue_source_random_track_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::PlaybackQueueMode>(static_cast<int>(PlaybackQueueMode::QueueAsPlaybackSource));
    settings.set<Settings::Core::PlayMode>(static_cast<int>(Playlist::RepeatPlaylist));

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);
    auto* playlist = harness.handler.createPlaylist(u"QueueSourceRandomTrack"_s,
                                                    {makeTrack(u"/tmp/source-random-a.flac"_s, 515, 1000),
                                                     makeTrack(u"/tmp/source-random-b.flac"_s, 516, 1000),
                                                     makeTrack(u"/tmp/source-random-c.flac"_s, 517, 1000)});
    ASSERT_NE(playlist, nullptr);

    PlayerController controller{&settings, &harness.handler};
    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};
    controller.startPlayback(playlist);
    ASSERT_EQ(requestSpy.count(), 1);
    controller.commitCurrentTrack(requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>());

    QSignalSpy positionSpy{&controller, &PlayerController::playbackQueuePositionChanged};
    controller.randomTrack();

    ASSERT_EQ(requestSpy.count(), 1);
    const auto random = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_TRUE(random.isQueueTrack);
    EXPECT_NE(random.queueItemId, 0);
    controller.commitCurrentTrack(random);
    ASSERT_EQ(positionSpy.count(), 1);
    EXPECT_EQ(positionSpy.takeFirst().constFirst().value<PlaybackQueueItemId>(), random.queueItemId);

    const int selectedQueueIndex = controller.playbackQueue().currentIndex();
    ASSERT_GT(selectedQueueIndex, 0);

    controller.next();

    ASSERT_EQ(requestSpy.count(), 1);
    const auto next          = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    const int nextQueueIndex = (selectedQueueIndex + 1) % controller.playbackQueue().trackCount();
    EXPECT_EQ(next.queueItemId, controller.playbackQueue().item(nextQueueIndex)->id);
}

TEST(PlayerControllerTest, QueueSourceNextAlbumAdvancesFromSelectedQueueItem)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_queue_source_next_album_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::PlaybackQueueMode>(static_cast<int>(PlaybackQueueMode::QueueAsPlaybackSource));

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);
    auto* playlist = harness.handler.createPlaylist(
        u"QueueSourceNextAlbum"_s, {makeAlbumTrack(u"/tmp/source-album-a1.flac"_s, 518, 1000, u"Album A"_s, u"1"_s),
                                    makeAlbumTrack(u"/tmp/source-album-a2.flac"_s, 519, 1000, u"Album A"_s, u"2"_s),
                                    makeAlbumTrack(u"/tmp/source-album-b1.flac"_s, 520, 1000, u"Album B"_s, u"1"_s),
                                    makeAlbumTrack(u"/tmp/source-album-b2.flac"_s, 521, 1000, u"Album B"_s, u"2"_s)});
    ASSERT_NE(playlist, nullptr);

    PlayerController controller{&settings, &harness.handler};
    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};
    controller.startPlayback(playlist);
    ASSERT_EQ(requestSpy.count(), 1);
    controller.commitCurrentTrack(requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>());

    QSignalSpy positionSpy{&controller, &PlayerController::playbackQueuePositionChanged};
    controller.nextAlbum();

    ASSERT_EQ(requestSpy.count(), 1);
    const auto nextAlbum = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_TRUE(nextAlbum.isQueueTrack);
    EXPECT_EQ(nextAlbum.queueItemId, controller.playbackQueue().item(2)->id);
    controller.commitCurrentTrack(nextAlbum);
    EXPECT_EQ(controller.playbackQueue().currentIndex(), 2);
    ASSERT_EQ(positionSpy.count(), 1);
    EXPECT_EQ(positionSpy.takeFirst().constFirst().value<PlaybackQueueItemId>(), nextAlbum.queueItemId);

    controller.next();

    ASSERT_EQ(requestSpy.count(), 1);
    const auto next = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_EQ(next.queueItemId, controller.playbackQueue().item(3)->id);
}

TEST(PlayerControllerTest, QueueSourceRandomAlbumSelectsQueueItem)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_queue_source_random_album_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::PlaybackQueueMode>(static_cast<int>(PlaybackQueueMode::QueueAsPlaybackSource));

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);
    auto* playlist = harness.handler.createPlaylist(
        u"QueueSourceRandomAlbum"_s,
        {makeAlbumTrack(u"/tmp/source-random-album-a1.flac"_s, 522, 1000, u"Album A"_s, u"1"_s),
         makeAlbumTrack(u"/tmp/source-random-album-a2.flac"_s, 523, 1000, u"Album A"_s, u"2"_s),
         makeAlbumTrack(u"/tmp/source-random-album-b1.flac"_s, 524, 1000, u"Album B"_s, u"1"_s),
         makeAlbumTrack(u"/tmp/source-random-album-b2.flac"_s, 525, 1000, u"Album B"_s, u"2"_s)});
    ASSERT_NE(playlist, nullptr);

    PlayerController controller{&settings, &harness.handler};
    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};
    controller.startPlayback(playlist);
    ASSERT_EQ(requestSpy.count(), 1);
    controller.commitCurrentTrack(requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>());

    QSignalSpy positionSpy{&controller, &PlayerController::playbackQueuePositionChanged};
    controller.randomAlbum();

    ASSERT_EQ(requestSpy.count(), 1);
    const auto randomAlbum = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_TRUE(randomAlbum.isQueueTrack);
    EXPECT_EQ(randomAlbum.queueItemId, controller.playbackQueue().item(2)->id);
    controller.commitCurrentTrack(randomAlbum);
    EXPECT_EQ(controller.playbackQueue().currentIndex(), 2);
    ASSERT_EQ(positionSpy.count(), 1);
    EXPECT_EQ(positionSpy.takeFirst().constFirst().value<PlaybackQueueItemId>(), randomAlbum.queueItemId);
}

TEST(PlayerControllerTest, QueueSourceShuffleShowsStableOrder)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_queue_source_shuffle_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::PlaybackQueueMode>(static_cast<int>(PlaybackQueueMode::QueueAsPlaybackSource));
    settings.set<Settings::Core::PlayMode>(static_cast<int>(Playlist::ShuffleTracks));

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);
    TrackList tracks;
    for(int i{0}; i < 8; ++i) {
        tracks.push_back(makeTrack(u"/tmp/source-shuffle-%1.flac"_s.arg(i), 520 + i, 1000));
    }
    auto* playlist = harness.handler.createPlaylist(u"QueueSourceShuffle"_s, tracks);
    ASSERT_NE(playlist, nullptr);
    playlist->changeCurrentIndex(4);

    PlayerController controller{&settings, &harness.handler};
    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};
    controller.startPlayback(playlist);

    ASSERT_EQ(requestSpy.count(), 1);
    EXPECT_EQ(controller.playbackQueue().trackCount(), 8);
    EXPECT_EQ(controller.playbackQueue().currentIndex(), 0);
    EXPECT_EQ(controller.playbackQueue().track(0).entryId, playlist->playlistTrack(4)->entryId);

    std::set<UId> entries;
    for(const auto& item : controller.playbackQueue().items()) {
        entries.insert(item.track.entryId);
    }
    EXPECT_EQ(entries.size(), 8U);
}

TEST(PlayerControllerTest, QueueSourceRepeatPlaylistWrapsDisplayedOrder)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_queue_source_repeat_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::PlaybackQueueMode>(static_cast<int>(PlaybackQueueMode::QueueAsPlaybackSource));
    settings.set<Settings::Core::PlayMode>(static_cast<int>(Playlist::RepeatPlaylist));

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);
    auto* playlist = harness.handler.createPlaylist(
        u"QueueSourceRepeat"_s,
        {makeTrack(u"/tmp/source-repeat-a.flac"_s, 541, 1000), makeTrack(u"/tmp/source-repeat-b.flac"_s, 542, 1000)});
    ASSERT_NE(playlist, nullptr);
    playlist->changeCurrentIndex(1);

    PlayerController controller{&settings, &harness.handler};
    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};
    controller.startPlayback(playlist);
    ASSERT_EQ(requestSpy.count(), 1);
    controller.commitCurrentTrack(requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>());

    ASSERT_TRUE(controller.hasNextTrack());
    EXPECT_EQ(controller.upcomingPlaylistTrack().entryId, playlist->playlistTrack(0)->entryId);
}

TEST(PlayerControllerTest, QueueSourceIgnoresTransientQueueStopSetting)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_queue_source_stop_setting_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::PlaybackQueueMode>(static_cast<int>(PlaybackQueueMode::QueueAsPlaybackSource));
    settings.set<Settings::Core::PlaybackQueueStopWhenFinished>(true);

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);
    auto* playlist = harness.handler.createPlaylist(
        u"QueueSourceStopSetting"_s,
        {makeTrack(u"/tmp/source-stop-a.flac"_s, 551, 1000), makeTrack(u"/tmp/source-stop-b.flac"_s, 552, 1000)});
    ASSERT_NE(playlist, nullptr);

    PlayerController controller{&settings, &harness.handler};
    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};
    controller.startPlayback(playlist);
    ASSERT_EQ(requestSpy.count(), 1);
    controller.commitCurrentTrack(requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>());

    controller.next();

    ASSERT_EQ(requestSpy.count(), 1);
    const auto next = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_TRUE(next.isQueueTrack);
    EXPECT_EQ(next.track.entryId, playlist->playlistTrack(1)->entryId);
}

TEST(PlayerControllerTest, QueueSourceStopAfterCurrentResumesAtNextItem)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_queue_source_stop_after_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::PlaybackQueueMode>(static_cast<int>(PlaybackQueueMode::QueueAsPlaybackSource));
    settings.set<Settings::Core::ResetStopAfterCurrent>(true);

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);
    auto* playlist = harness.handler.createPlaylist(u"QueueSourceStopAfter"_s,
                                                    {makeTrack(u"/tmp/source-stop-after-a.flac"_s, 553, 1000),
                                                     makeTrack(u"/tmp/source-stop-after-b.flac"_s, 554, 1000),
                                                     makeTrack(u"/tmp/source-stop-after-c.flac"_s, 555, 1000)});
    ASSERT_NE(playlist, nullptr);

    PlayerController controller{&settings, &harness.handler};
    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};
    controller.startPlayback(playlist);
    ASSERT_EQ(requestSpy.count(), 1);
    controller.commitCurrentTrack(requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>());

    controller.stopAfterQueueItem(controller.currentQueueItemId());
    controller.advance(Player::AdvanceReason::NaturalEnd);
    controller.syncPlayStateFromEngine(Player::PlayState::Stopped);

    EXPECT_FALSE(settings.value<Settings::Core::StopAfterCurrent>());
    EXPECT_EQ(controller.playbackQueue().currentIndex(), 1);

    controller.play();

    ASSERT_EQ(requestSpy.count(), 1);
    const auto resumed = requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>();
    EXPECT_TRUE(resumed.isQueueTrack);
    EXPECT_EQ(resumed.track.entryId, playlist->playlistTrack(1)->entryId);
}

TEST(PlayerControllerTest, QueueSourcePlayModeChangeReordersOnlyUpcomingGeneratedItems)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_queue_source_mode_change_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::PlaybackQueueMode>(static_cast<int>(PlaybackQueueMode::QueueAsPlaybackSource));

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);
    TrackList tracks;
    for(int i{0}; i < 8; ++i) {
        tracks.push_back(makeTrack(u"/tmp/source-mode-%1.flac"_s.arg(i), 560 + i, 1000));
    }
    auto* playlist = harness.handler.createPlaylist(u"QueueSourceModeChange"_s, tracks);
    ASSERT_NE(playlist, nullptr);
    playlist->changeCurrentIndex(1);

    PlayerController controller{&settings, &harness.handler};
    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};
    controller.startPlayback(playlist);
    ASSERT_EQ(requestSpy.count(), 1);
    controller.commitCurrentTrack(requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>());
    controller.queueTrackNext(makeTrack(u"/tmp/source-mode-manual.flac"_s, 568, 1000));

    const auto currentId = controller.currentQueueItemId();
    const auto manualId  = controller.playbackQueue().item(2)->id;
    std::vector<int> originalUpcoming;
    for(int index{3}; index < controller.playbackQueue().trackCount(); ++index) {
        originalUpcoming.push_back(controller.playbackQueue().item(index)->sourceOrder);
    }

    controller.setPlayMode(Playlist::ShuffleTracks);

    EXPECT_EQ(controller.currentQueueItemId(), currentId);
    EXPECT_EQ(controller.playbackQueue().item(0)->sourceOrder, 0);
    EXPECT_EQ(controller.playbackQueue().item(1)->sourceOrder, 1);
    EXPECT_EQ(controller.playbackQueue().item(2)->id, manualId);
    std::vector<int> shuffledUpcoming;
    for(int index{3}; index < controller.playbackQueue().trackCount(); ++index) {
        shuffledUpcoming.push_back(controller.playbackQueue().item(index)->sourceOrder);
    }
    EXPECT_NE(shuffledUpcoming, originalUpcoming);

    controller.setPlayMode(Playlist::Default);
    std::vector<int> restoredUpcoming;
    for(int index{3}; index < controller.playbackQueue().trackCount(); ++index) {
        restoredUpcoming.push_back(controller.playbackQueue().item(index)->sourceOrder);
    }
    EXPECT_EQ(restoredUpcoming, originalUpcoming);
}

TEST(PlayerControllerTest, QueueSourceRestoredDetachedSequenceReturnsToSourceOrder)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_queue_source_detached_restore_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::PlaybackQueueMode>(static_cast<int>(PlaybackQueueMode::QueueAsPlaybackSource));
    settings.set<Settings::Core::PlayMode>(static_cast<int>(Playlist::ShuffleTracks));

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);
    TrackList tracks;
    for(int i{0}; i < 5; ++i) {
        tracks.push_back(makeTrack(u"/tmp/source-detached-restore-%1.flac"_s.arg(i), 570 + i, 1000));
    }

    PlayerController controller{&settings, &harness.handler};

    PlaybackQueueSnapshot snapshot;
    for(const int sourceOrder : {0, 1, 4, 2, 3}) {
        snapshot.items.push_back(
            {.track       = {.track = tracks.at(sourceOrder), .playlistId = {}, .entryId = {}, .indexInPlaylist = -1},
             .origin      = PlaybackQueueItemOrigin::PlaylistGenerated,
             .sourceOrder = sourceOrder});
    }
    snapshot.currentIndex = 1;
    controller.restorePlaybackQueue(std::move(snapshot));
    controller.setPlayMode(Playlist::Default);

    std::vector<int> restoredOrder;
    for(const auto& item : controller.playbackQueue().items()) {
        restoredOrder.push_back(item.sourceOrder);
    }
    EXPECT_EQ(restoredOrder, (std::vector{0, 1, 2, 3, 4}));
}

TEST(PlayerControllerTest, QueueSourceRepeatAlbumWrapsWithinDisplayedAlbum)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_queue_source_repeat_album_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::PlaybackQueueMode>(static_cast<int>(PlaybackQueueMode::QueueAsPlaybackSource));
    settings.set<Settings::Core::PlayMode>(static_cast<int>(Playlist::RepeatAlbum));

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);
    auto* playlist = harness.handler.createPlaylist(
        u"QueueSourceRepeatAlbum"_s, {makeAlbumTrack(u"/tmp/source-album-a1.flac"_s, 580, 1000, u"Album A"_s, u"1"_s),
                                      makeAlbumTrack(u"/tmp/source-album-a2.flac"_s, 581, 1000, u"Album A"_s, u"2"_s),
                                      makeAlbumTrack(u"/tmp/source-album-b1.flac"_s, 582, 1000, u"Album B"_s, u"1"_s)});
    ASSERT_NE(playlist, nullptr);
    playlist->changeCurrentIndex(1);

    PlayerController controller{&settings, &harness.handler};
    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};
    controller.startPlayback(playlist);
    ASSERT_EQ(requestSpy.count(), 1);
    controller.commitCurrentTrack(requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>());

    ASSERT_TRUE(controller.hasNextTrack());
    EXPECT_EQ(controller.upcomingPlaylistTrack().entryId, playlist->playlistTrack(0)->entryId);
}

TEST(PlayerControllerTest, RestoringSequenceInOverrideModeKeepsOnlyManualQueueItems)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_queue_mode_restore_test.ini"_s};
    registerControllerSettings(settings);

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);
    PlayerController controller{&settings, &harness.handler};

    PlaybackQueueSnapshot snapshot;
    snapshot.items        = {{.track       = {.track           = makeTrack(u"/tmp/generated.flac"_s, 590, 1000),
                                              .playlistId      = {},
                                              .entryId         = {},
                                              .indexInPlaylist = -1},
                              .origin      = PlaybackQueueItemOrigin::PlaylistGenerated,
                              .sourceOrder = 0},
                             {.track  = {.track           = makeTrack(u"/tmp/manual.flac"_s, 591, 1000),
                                         .playlistId      = {},
                                         .entryId         = {},
                                         .indexInPlaylist = -1},
                              .origin = PlaybackQueueItemOrigin::Manual}};
    snapshot.currentIndex = 0;

    controller.restorePlaybackQueue(std::move(snapshot));

    EXPECT_EQ(controller.playbackQueueMode(), PlaybackQueueMode::PlaylistWithOverrides);
    ASSERT_EQ(controller.playbackQueue().trackCount(), 1);
    EXPECT_EQ(controller.playbackQueue().track(0).track.id(), 591);
    EXPECT_EQ(controller.playbackQueue().currentIndex(), -1);
}

TEST(PlayerControllerTest, ChangingToOverrideModeDropsGeneratedSequenceItems)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_queue_runtime_mode_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::PlaybackQueueMode>(static_cast<int>(PlaybackQueueMode::QueueAsPlaybackSource));

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);
    auto* playlist
        = harness.handler.createPlaylist(u"QueueRuntimeMode"_s, {makeTrack(u"/tmp/runtime-a.flac"_s, 610, 1000),
                                                                 makeTrack(u"/tmp/runtime-b.flac"_s, 611, 1000)});
    ASSERT_NE(playlist, nullptr);

    PlayerController controller{&settings, &harness.handler};
    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};
    controller.startPlayback(playlist);
    ASSERT_EQ(requestSpy.count(), 1);
    controller.commitCurrentTrack(requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>());
    controller.queueTrack(makeTrack(u"/tmp/runtime-manual.flac"_s, 612, 1000));

    settings.set<Settings::Core::PlaybackQueueMode>(static_cast<int>(PlaybackQueueMode::PlaylistWithOverrides));

    EXPECT_EQ(controller.playbackQueueMode(), PlaybackQueueMode::PlaylistWithOverrides);
    ASSERT_EQ(controller.playbackQueue().trackCount(), 1);
    EXPECT_EQ(controller.playbackQueue().track(0).track.id(), 612);
}

TEST(PlayerControllerTest, ClearingPlaybackSequenceLeavesPlayingTrackDetached)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_queue_clear_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::PlaybackQueueMode>(static_cast<int>(PlaybackQueueMode::QueueAsPlaybackSource));

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);
    auto* playlist = harness.handler.createPlaylist(
        u"QueueClear"_s, {makeTrack(u"/tmp/clear-a.flac"_s, 620, 1000), makeTrack(u"/tmp/clear-b.flac"_s, 621, 1000)});
    ASSERT_NE(playlist, nullptr);

    PlayerController controller{&settings, &harness.handler};
    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};
    controller.startPlayback(playlist);
    ASSERT_EQ(requestSpy.count(), 1);
    controller.commitCurrentTrack(requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>());
    controller.clearQueue();

    EXPECT_TRUE(controller.playbackQueue().empty());
    EXPECT_EQ(controller.currentQueueItemId(), 0);
    EXPECT_EQ(controller.currentTrack().id(), 620);
    EXPECT_FALSE(controller.hasNextTrack());
}

TEST(PlayerControllerTest, ChangingHistoryLimitPrunesPlayedSequenceTracks)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_queue_history_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::PlaybackQueueMode>(static_cast<int>(PlaybackQueueMode::QueueAsPlaybackSource));

    PlayerController controller{&settings, nullptr};
    PlaybackQueue queue;
    queue.replaceSequence(
        {PlaylistTrack{.track = makeTrack(u"/tmp/history-a.flac"_s, 630, 1000), .playlistId = {}, .entryId = {}},
         PlaylistTrack{.track = makeTrack(u"/tmp/history-b.flac"_s, 631, 1000), .playlistId = {}, .entryId = {}},
         PlaylistTrack{.track = makeTrack(u"/tmp/history-c.flac"_s, 632, 1000), .playlistId = {}, .entryId = {}},
         PlaylistTrack{.track = makeTrack(u"/tmp/history-d.flac"_s, 633, 1000), .playlistId = {}, .entryId = {}}},
        3);
    controller.restorePlaybackQueue(queue.snapshot());
    const auto currentId = controller.currentQueueItemId();
    QSignalSpy dequeuedSpy{&controller, &PlayerController::tracksDequeued};

    settings.set<Settings::Core::PlaybackQueueHistoryLimit>(1);

    ASSERT_EQ(dequeuedSpy.count(), 1);
    ASSERT_EQ(controller.playbackQueue().trackCount(), 2);
    EXPECT_EQ(controller.playbackQueue().track(0).track.id(), 632);
    EXPECT_EQ(controller.currentQueueItemId(), currentId);
    EXPECT_EQ(controller.playbackQueue().currentIndex(), 1);
}

TEST(PlayerControllerTest, AdvancingPlayingTracksPrunesHistory)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_playercontroller_queue_history_advance_test.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::PlaybackQueueMode>(static_cast<int>(PlaybackQueueMode::QueueAsPlaybackSource));
    settings.set<Settings::Core::PlaybackQueueHistoryLimit>(1);

    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);
    auto* playlist = harness.handler.createPlaylist(
        u"QueueHistory"_s,
        {makeTrack(u"/tmp/history-play-a.flac"_s, 640, 1000), makeTrack(u"/tmp/history-play-b.flac"_s, 641, 1000),
         makeTrack(u"/tmp/history-play-c.flac"_s, 642, 1000), makeTrack(u"/tmp/history-play-d.flac"_s, 643, 1000)});
    ASSERT_NE(playlist, nullptr);

    PlayerController controller{&settings, &harness.handler};
    QSignalSpy requestSpy{&controller, &PlayerController::trackChangeRequested};
    controller.startPlayback(playlist);
    ASSERT_EQ(requestSpy.count(), 1);
    controller.commitCurrentTrack(requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>());

    for(int i{0}; i < 3; ++i) {
        controller.next();
        ASSERT_EQ(requestSpy.count(), 1);
        controller.commitCurrentTrack(requestSpy.takeFirst().constFirst().value<Player::TrackChangeRequest>());
    }

    ASSERT_EQ(controller.playbackQueue().trackCount(), 2);
    EXPECT_EQ(controller.playbackQueue().track(0).track.id(), 642);
    EXPECT_EQ(controller.playbackQueue().track(1).track.id(), 643);
    EXPECT_EQ(controller.playbackQueue().currentIndex(), 1);
}
TEST(PlaybackHistoryServiceTest, ShutdownPersistsProgressBeforeQueuedAcknowledgements)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_history_shutdown_ack.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};
    const QTemporaryDir historyDir;
    ASSERT_TRUE(historyDir.isValid());
    const auto pool = createHistoryPool(historyDir.filePath(u"history.db"_s));
    PlaybackHistoryService history{&controller, pool};
    controller.commitCurrentTrack(makeTrack(u"/tmp/played.flac"_s, 13, 1000));
    controller.setCurrentPosition(100);
    controller.setCurrentPosition(500);
    controller.setCurrentPosition(800);

    history.shutdown();
    DbExecutor reader{pool};
    const auto stored = reader
                            .submit([](const DbConnectionProvider& provider) {
                                PlaybackHistoryDatabase database;
                                database.initialise(provider);
                                return database.history({});
                            })
                            .result();
    ASSERT_EQ(stored.entries.size(), 1);
    EXPECT_EQ(stored.entries.front().event.listeningTimeMs, controller.currentTimeListened());
    EXPECT_TRUE(stored.entries.front().event.playedAt.has_value());
    EXPECT_FALSE(stored.entries.front().event.isOpen());
}

TEST(PlaybackHistoryServiceTest, FailedClearKeepsActiveEventAndAllowsRetry)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_history_clear_retry.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};
    const QTemporaryDir historyDir;
    ASSERT_TRUE(historyDir.isValid());
    const auto pool = createHistoryPool(historyDir.filePath(u"history.db"_s));
    PlaybackHistoryService history{&controller, pool};
    controller.commitCurrentTrack(makeTrack(u"/tmp/retained.flac"_s, 23, 1000));
    controller.setCurrentPosition(600);
    const auto original = history.queryHistory({}).result();
    ASSERT_EQ(original.entries.size(), 1);
    DbExecutor maintenance{pool};
    ASSERT_TRUE(maintenance
                    .submit([](const DbConnectionProvider& provider) {
                        DbQuery trigger{provider.db(),
                                        u"CREATE TRIGGER PreventHistoryClear BEFORE DELETE ON PlaybackSources "
                                        "BEGIN SELECT RAISE(ABORT, 'History clear rejected'); END;"_s};
                        return trigger.exec();
                    })
                    .result());

    const auto failed = history.clearHistory();
    ASSERT_TRUE(QTest::qWaitFor([&] { return failed.isFinished(); }));
    EXPECT_FALSE(failed.result());
    const auto retained = history.queryHistory({}).result();
    ASSERT_EQ(retained.entries.size(), 1);
    EXPECT_TRUE(retained.entries.front().event.isOpen());
    EXPECT_EQ(retained.entries.front().event.id, original.entries.front().event.id);
    ASSERT_TRUE(maintenance
                    .submit([](const DbConnectionProvider& provider) {
                        DbQuery drop{provider.db(), u"DROP TRIGGER PreventHistoryClear"_s};
                        return drop.exec();
                    })
                    .result());
    const auto retry = history.clearHistory();
    ASSERT_TRUE(QTest::qWaitFor([&] { return retry.isFinished(); }));
    EXPECT_TRUE(retry.result());
    EXPECT_TRUE(history.queryHistory({}).result().entries.empty());
}

TEST(PlaybackHistoryServiceTest, AsyncClearPreservesProgressRecordedWhilePending)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_history_async_clear_progress.ini"_s};
    registerControllerSettings(settings);
    settings.set<Settings::Core::PlayedThreshold>(0.9);
    settings.set<Settings::Core::PlayedThresholdTime>(30000);
    PlayerController controller{&settings, nullptr};
    const QTemporaryDir historyDir;
    ASSERT_TRUE(historyDir.isValid());
    const auto pool = createHistoryPool(historyDir.filePath(u"history.db"_s));
    PlaybackHistoryService history{&controller, pool};
    controller.commitCurrentTrack(makeTrack(u"/tmp/clear-progress.flac"_s, 23, 120000));
    controller.setCurrentPosition(29000);
    controller.setCurrentPosition(30000);
    ASSERT_EQ(history.queryHistory({}).result().entries.size(), 1);
    const QSignalSpy clearedSpy{&history, &PlaybackHistoryService::historyCleared};

    const auto cleared = history.clearHistory();
    controller.setCurrentPosition(31000);
    controller.syncPlayStateFromEngine(Player::PlayState::Paused);
    ASSERT_TRUE(QTest::qWaitFor([&] { return cleared.isFinished(); }));
    EXPECT_TRUE(cleared.result());
    EXPECT_EQ(clearedSpy.count(), 1);
    EXPECT_TRUE(history.queryHistory({}).result().entries.empty());
    EXPECT_EQ(history.queryOverview(PlaybackHistoryScope::All).result().lifetime.listeningTimeMs, 1000);
}

TEST(PlaybackHistoryServiceTest, ClearRejectsOverlapAndPublishesBeforeFutureFinishes)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_history_clear_overlap.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};
    const QTemporaryDir historyDir;
    ASSERT_TRUE(historyDir.isValid());
    const auto pool = createHistoryPool(historyDir.filePath(u"history.db"_s));
    PlaybackHistoryService history{&controller, pool};
    EXPECT_TRUE(history.queryHistory({}).result().entries.empty());
    DbExecutor blocker{pool};
    ASSERT_TRUE(blocker
                    .submit([](const DbConnectionProvider& provider) {
                        DbQuery transaction{provider.db(), u"BEGIN IMMEDIATE"_s};
                        return transaction.exec();
                    })
                    .result());
    const QSignalSpy clearedSpy{&history, &PlaybackHistoryService::historyCleared};

    auto clear          = history.clearHistory();
    const auto rejected = history.clearHistory();
    EXPECT_FALSE(clear.isFinished());
    ASSERT_TRUE(rejected.isFinished());
    EXPECT_FALSE(rejected.result());
    auto published = clear.then([&clearedSpy](bool cleared) { return cleared && clearedSpy.count() == 1; });
    ASSERT_TRUE(blocker.submit([](const DbConnectionProvider& provider) { return provider.db().rollback(); }).result());
    ASSERT_TRUE(QTest::qWaitFor([&] { return published.isFinished(); }));
    EXPECT_TRUE(published.result());
}

TEST(PlaybackHistoryServiceTest, ClearAfterShutdownReturnsFinishedFailure)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_history_clear_after_shutdown.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};
    const QTemporaryDir historyDir;
    ASSERT_TRUE(historyDir.isValid());
    const auto pool = createHistoryPool(historyDir.filePath(u"history.db"_s));
    PlaybackHistoryService history{&controller, pool};
    const QSignalSpy clearedSpy{&history, &PlaybackHistoryService::historyCleared};
    history.shutdown();

    const auto clear = history.clearHistory();
    ASSERT_TRUE(clear.isFinished());
    EXPECT_FALSE(clear.result());
    EXPECT_TRUE(clearedSpy.isEmpty());
}

TEST(PlaybackHistoryServiceTest, TotalsOnlyOverlaySubtractsCommittedCheckpointBeforeAcknowledgement)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_history_totals_overlay.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};
    const QTemporaryDir historyDir;
    ASSERT_TRUE(historyDir.isValid());
    const auto pool = createHistoryPool(historyDir.filePath(u"history.db"_s));
    PlaybackHistoryService history{&controller, pool};
    history.setTrackingMode(static_cast<int>(ListeningHistoryMode::TotalsOnly));
    controller.commitCurrentTrack(makeTrack(u"/tmp/totals.flac"_s, 19, 1000));
    controller.syncPlayStateFromEngine(Player::PlayState::Playing);
    controller.setCurrentPosition(100);
    const auto firstSessionMs = controller.currentTimeListened();
    controller.syncPlayStateFromEngine(Player::PlayState::Stopped);
    controller.syncPlayStateFromEngine(Player::PlayState::Playing);
    controller.setCurrentPosition(100);
    controller.setCurrentPosition(500);
    controller.syncPlayStateFromEngine(Player::PlayState::Paused);

    const auto expectedMs = firstSessionMs + controller.currentTimeListened();
    EXPECT_EQ(history.queryOverview(PlaybackHistoryScope::All).result().lifetime.listeningTimeMs, expectedMs);
    EXPECT_TRUE(history.queryHistory({}).result().entries.empty());
}

TEST(PlaybackHistoryServiceTest, ShutdownCompletesPendingTotalsOnlyClear)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_history_totals_clear_shutdown.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};
    const QTemporaryDir historyDir;
    ASSERT_TRUE(historyDir.isValid());
    const auto pool = createHistoryPool(historyDir.filePath(u"history.db"_s));
    PlaybackHistoryService history{&controller, pool};
    history.setTrackingMode(static_cast<int>(ListeningHistoryMode::TotalsOnly));
    controller.commitCurrentTrack(makeTrack(u"/tmp/totals-clear.flac"_s, 19, 1000));
    controller.syncPlayStateFromEngine(Player::PlayState::Playing);
    controller.setCurrentPosition(500);
    controller.syncPlayStateFromEngine(Player::PlayState::Paused);
    const auto beforeClearMs = controller.currentTimeListened();
    const auto clear         = history.clearHistory();
    controller.syncPlayStateFromEngine(Player::PlayState::Playing);
    controller.setCurrentPosition(650);
    const auto afterClearMs = controller.currentTimeListened() - beforeClearMs;
    ASSERT_GT(afterClearMs, 0);

    history.shutdown();
    DbExecutor reader{pool};
    const auto stored
        = reader
              .submit([](const DbConnectionProvider& provider) {
                  PlaybackHistoryDatabase database;
                  database.initialise(provider);
                  return database.overview(PlaybackHistoryScope::All, QDateTime::currentMSecsSinceEpoch());
              })
              .result();
    EXPECT_EQ(stored.lifetime.listeningTimeMs, afterClearMs);
    QCoreApplication::processEvents();
    ASSERT_TRUE(clear.isFinished());
    EXPECT_TRUE(clear.result());
}

TEST(PlaybackHistoryServiceTest, ShutdownClosesStreamMetadataSpans)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_history_stream_spans.ini"_s};
    registerControllerSettings(settings);
    PlayerController controller{&settings, nullptr};
    const QTemporaryDir historyDir;
    ASSERT_TRUE(historyDir.isValid());
    const auto pool = createHistoryPool(historyDir.filePath(u"history.db"_s));
    PlaybackHistoryService history{&controller, pool};
    auto stream = makeTrack(u"https://example.invalid/radio"_s, 123, 0);
    stream.setTitle(u"First song"_s);
    stream.setArtists({u"Artist"_s});
    controller.commitCurrentTrack(stream);
    controller.syncPlayStateFromEngine(Player::PlayState::Playing);
    controller.setCurrentPosition(1000);
    stream.setTitle(u"Second song"_s);
    controller.updateCurrentTrack(stream);
    controller.setCurrentPosition(2000);

    history.shutdown();
    DbExecutor reader{pool};
    const auto spans = reader
                           .submit([](const DbConnectionProvider& provider) {
                               PlaybackHistoryDatabase database;
                               database.initialise(provider);
                               PlaybackHistoryQuery query;
                               query.scope     = PlaybackHistoryScope::RemoteStreams;
                               const auto page = database.history(query);
                               return page.entries.empty() ? std::vector<StreamMetadataSpan>{}
                                                           : database.metadataSpans(page.entries.front().event.id);
                           })
                           .result();
    ASSERT_EQ(spans.size(), 2);
    EXPECT_EQ(spans[0].title, u"First song"_s);
    EXPECT_EQ(spans[0].startedOffsetMs, 0);
    EXPECT_EQ(spans[0].endedOffsetMs, 1000);
    EXPECT_EQ(spans[1].title, u"Second song"_s);
    EXPECT_EQ(spans[1].startedOffsetMs, 1000);
    EXPECT_EQ(spans[1].endedOffsetMs, 2000);
}

TEST(PlaybackQueueStoreTest, RoundTripPreservesDetachedSequenceAndCurrentIndex)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_queue_store_roundtrip.ini"_s};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);
    ASSERT_TRUE(createPlaybackQueueTable(harness.dbPool));
    TrackList tracks;
    for(int i{0}; i < 5; ++i) {
        tracks.push_back(makeTrack(u"/tmp/queue-store-%1.flac"_s.arg(i), 570 + i, 1000));
    }
    harness.library.setTracks(tracks);

    PlaybackQueueStore store{harness.dbPool, &harness.library, &harness.handler};
    static const std::vector order{0, 1, 4, 2, 3};
    PlaybackQueueSnapshot snapshot;
    for(const int sourceOrder : order) {
        snapshot.items.push_back(
            {.track       = {.track = tracks.at(sourceOrder), .playlistId = {}, .entryId = {}, .indexInPlaylist = -1},
             .origin      = PlaybackQueueItemOrigin::PlaylistGenerated,
             .sourceOrder = sourceOrder});
    }
    snapshot.currentIndex = 1;

    PlaybackQueue queue;
    queue.restore(std::move(snapshot));

    store.save(queue);
    const auto saved = store.load().result();
    ASSERT_TRUE(saved) << saved.error().text().toStdString();
    const auto restored = store.resolve(*saved);
    ASSERT_EQ(restored.items.size(), order.size());
    EXPECT_EQ(restored.currentIndex, 1);
    for(size_t i{0}; i < order.size(); ++i) {
        EXPECT_EQ(restored.items.at(i).sourceOrder, order.at(i));
        EXPECT_EQ(restored.items.at(i).origin, PlaybackQueueItemOrigin::PlaylistGenerated);
        EXPECT_EQ(restored.items.at(i).track.track.id(), tracks.at(order.at(i)).id());
        EXPECT_FALSE(restored.items.at(i).track.playlistId.isValid());
    }
}

TEST(PlaybackQueueStoreTest, ReadFailureIsDistinctFromEmptyQueue)
{
    SettingsManager settings{QDir::tempPath() + u"/fooyin_queue_store_read_failure.ini"_s};
    registerControllerSettings(settings);
    PlaylistHandlerHarness harness{settings};
    ASSERT_TRUE(harness.dbInitialised);
    ASSERT_TRUE(createPlaybackQueueTable(harness.dbPool));
    PlaybackQueueStore store{harness.dbPool, &harness.library, &harness.handler};
    const auto empty = store.load().result();
    ASSERT_TRUE(empty);
    EXPECT_TRUE(empty->empty());
    {
        DbQuery drop{DbConnectionProvider{harness.dbPool}.db(), u"DROP TABLE PlaybackQueue"_s};
        ASSERT_TRUE(drop.exec());
    }

    const auto failure = store.load().result();
    ASSERT_FALSE(failure);
    EXPECT_TRUE(failure.error().isValid());
}

} // namespace Fooyin::Testing

int main(int argc, char* argv[])
{
    const QTemporaryDir stateDir{QDir::tempPath() + u"/fooyin-playercontroller-state-XXXXXX"_s};
    qputenv("XDG_STATE_HOME", stateDir.path().toUtf8());
    QStandardPaths::setTestModeEnabled(true);
    const QCoreApplication application{argc, argv};
    QCoreApplication::setApplicationName(u"fooyin-playercontroller-test"_s);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
