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

#include "core/database/database.h"
#include "core/database/playbackstatisticsdatabase.h"
#include "core/database/trackdatabase.h"
#include "core/fileaccesscoordinator.h"
#include "core/internalcoresettings.h"
#include "core/library/librarymanager.h"
#include "core/library/libraryscanner.h"
#include "core/library/unifiedmusiclibrary.h"
#include "core/network/networkaccessmanager.h"
#include "core/network/remoteioservice.h"
#include "core/playlist/libraryplaylistsync.h"
#include "core/playlist/parsers/cueparser.h"
#include "core/playlist/playlisthandler.h"
#include "core/playlist/playlistloader.h"
#include "gui/settings/library/librarymodel.h"

#include <core/constants.h>
#include <core/coresettings.h>
#include <core/engine/audioloader.h>
#include <core/engine/input/ratingtagpolicy.h>
#include <core/library/librarysourceregistry.h>
#include <core/library/pendingtrackcoverprovider.h>
#include <core/metadataoverrides.h>
#include <core/playlist/cuemetadata.h>
#include <utils/async.h>
#include <utils/database/dbconnectionhandler.h>
#include <utils/database/dbconnectionpool.h>
#include <utils/database/dbconnectionprovider.h>
#include <utils/database/dbquery.h>
#include <utils/settings/settingsmanager.h>

#include <QBuffer>
#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QPromise>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QSqlError>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QTimeZone>

#include <gtest/gtest.h>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <ranges>
#include <set>
#include <unordered_map>

using namespace Qt::StringLiterals;

namespace {
template <typename Predicate>
bool waitForCondition(Predicate&& predicate, int timeoutMs = 10000)
{
    QElapsedTimer timer;
    timer.start();

    while(timer.elapsed() < timeoutMs) {
        if(predicate()) {
            return true;
        }

        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }

    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return predicate();
}

Fooyin::DbConnectionPoolPtr createTestDbPool(const QString& dbPath)
{
    static std::atomic_int counter{0};

    Fooyin::DbConnection::DbParams params;
    params.type           = u"QSQLITE"_s;
    params.connectOptions = u"QSQLITE_OPEN_URI"_s;
    params.filePath       = dbPath;

    const auto connectionName = u"fooyin-unifiedmusiclibrary-test-%1"_s.arg(counter.fetch_add(1));
    auto dbPool               = Fooyin::DbConnectionPool::create(params, connectionName);

    const Fooyin::Database database{dbPool};
    EXPECT_EQ(database.status(), Fooyin::Database::Status::Ok);
    return dbPool;
}

void requireWorkingDatabase(const Fooyin::DbConnectionPoolPtr& dbPool)
{
    const Fooyin::DbConnectionProvider dbProvider{dbPool};
    Fooyin::DbQuery probeQuery{dbProvider.db(), u"SELECT 1;"_s};
    if(!probeQuery.exec()) {
        GTEST_SKIP() << probeQuery.lastError().text().toStdString();
    }
}

int insertLibrary(Fooyin::DbConnectionPoolPtr dbPool, const QString& path, const QString& name)
{
    const Fooyin::DbConnectionProvider dbProvider{std::move(dbPool)};

    Fooyin::DbQuery insertQuery{dbProvider.db(), u"INSERT INTO Libraries (Name, Path) VALUES (:name, :path);"_s};
    insertQuery.bindValue(u":name"_s, name);
    insertQuery.bindValue(u":path"_s, path);
    EXPECT_TRUE(insertQuery.exec()) << insertQuery.lastError().text().toStdString();

    Fooyin::DbQuery selectQuery{dbProvider.db(), u"SELECT LibraryID FROM Libraries WHERE Path = :path;"_s};
    selectQuery.bindValue(u":path"_s, path);
    EXPECT_TRUE(selectQuery.exec()) << selectQuery.lastError().text().toStdString();
    EXPECT_TRUE(selectQuery.next()) << selectQuery.lastError().text().toStdString();

    return selectQuery.value(0).toInt();
}

void writeFile(const QString& path, const QByteArray& data = "test")
{
    QFile file{path};
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    ASSERT_EQ(file.write(data), data.size());
}

QStringList sortedTrackTitles(const Fooyin::TrackList& tracks)
{
    QStringList titles;
    titles.reserve(static_cast<qsizetype>(tracks.size()));

    for(const auto& track : tracks) {
        titles.push_back(track.title());
    }

    std::ranges::sort(titles);
    return titles;
}

QStringList trackFileNames(const Fooyin::TrackList& tracks)
{
    QStringList fileNames;
    fileNames.reserve(static_cast<qsizetype>(tracks.size()));

    for(const auto& track : tracks) {
        fileNames.push_back(QFileInfo{track.filepath()}.fileName());
    }

    return fileNames;
}

QStringList activeTrackTitles(const Fooyin::TrackList& tracks)
{
    QStringList titles;
    for(const auto& track : tracks) {
        if(track.isInLibrary() && track.isEnabled()) {
            titles.push_back(track.title());
        }
    }

    std::ranges::sort(titles);
    return titles;
}

QVariantList waitForSignal(QSignalSpy& spy, int timeoutMs = 10000)
{
    if(spy.isEmpty()) {
        EXPECT_TRUE(spy.wait(timeoutMs));
    }

    EXPECT_FALSE(spy.isEmpty());
    return spy.isEmpty() ? QVariantList{} : spy.takeFirst();
}

void expectFinishedSignal(const QVariantList& args, int expectedId, Fooyin::ScanRequest::Type expectedType)
{
    ASSERT_EQ(args.size(), 3);
    EXPECT_EQ(args.at(0).toInt(), expectedId);
    EXPECT_EQ(args.at(1).value<Fooyin::ScanRequest::Type>(), expectedType);
    EXPECT_FALSE(args.at(2).toBool());
}

void expectSummarySignal(const QVariantList& args, int expectedId, Fooyin::ScanRequest::Type expectedType,
                         const Fooyin::ScanSummaryCounts& expectedSummary)
{
    ASSERT_EQ(args.size(), 3);
    EXPECT_EQ(args.at(0).toInt(), expectedId);
    EXPECT_EQ(args.at(1).value<Fooyin::ScanRequest::Type>(), expectedType);

    const auto summary = args.at(2).value<Fooyin::ScanSummaryCounts>();
    EXPECT_EQ(summary.added, expectedSummary.added);
    EXPECT_EQ(summary.updated, expectedSummary.updated);
    EXPECT_EQ(summary.removed, expectedSummary.removed);
}

class FakeLibraryReader : public Fooyin::AudioReader
{
public:
    struct State
    {
        std::atomic_int coverWrites{0};

        void setTitle(const QString& path, const QString& title)
        {
            const std::scoped_lock lock(m_mutex);
            m_titles.insert_or_assign(QFileInfo{path}.absoluteFilePath(), title);
        }

        [[nodiscard]] QString titleForPath(const QString& path) const
        {
            const std::scoped_lock lock(m_mutex);
            auto title = m_titles.find(QFileInfo{path}.absoluteFilePath());
            if(title == m_titles.cend()) {
                return QFileInfo{path}.completeBaseName();
            }
            return title->second;
        }

        void setExtraTags(const QString& path, std::map<QString, QStringList> tags)
        {
            const std::scoped_lock lock(m_mutex);
            m_extraTags.insert_or_assign(QFileInfo{path}.absoluteFilePath(), std::move(tags));
        }

        [[nodiscard]] std::map<QString, QStringList> extraTagsForPath(const QString& path) const
        {
            const std::scoped_lock lock(m_mutex);
            const auto tags = m_extraTags.find(QFileInfo{path}.absoluteFilePath());
            return tags != m_extraTags.cend() ? tags->second : std::map<QString, QStringList>{};
        }

        void failWritesFor(const QString& path)
        {
            const std::scoped_lock lock(m_mutex);
            m_failedWritePaths.insert(QFileInfo{path}.absoluteFilePath());
        }

        bool addWrite(const Fooyin::Track& track, WriteOptions options)
        {
            const std::scoped_lock lock(m_mutex);
            m_writes.emplace_back(track, options);

            if(options.testFlag(Rating)) {
                const auto policy = Fooyin::ratingTagPolicy();
                const auto tag    = policy.effectiveWriteTag();
                if(!tag.isEmpty()) {
                    auto& tags          = m_extraTags[QFileInfo{track.filepath()}.absoluteFilePath()];
                    const QString value = Fooyin::formatTextRating(track.rating(), policy.writeScale);
                    if(value.isEmpty()) {
                        tags.erase(tag);
                    }
                    else {
                        tags.insert_or_assign(tag, QStringList{value});
                    }
                }
            }

            return !m_failedWritePaths.contains(QFileInfo{track.filepath()}.absoluteFilePath());
        }

        [[nodiscard]] std::vector<std::pair<Fooyin::Track, WriteOptions>> writes() const
        {
            const std::scoped_lock lock(m_mutex);
            return m_writes;
        }

    private:
        mutable std::mutex m_mutex;
        std::unordered_map<QString, QString> m_titles;
        std::map<QString, std::map<QString, QStringList>> m_extraTags;
        std::vector<std::pair<Fooyin::Track, WriteOptions>> m_writes;
        std::set<QString> m_failedWritePaths;
    };

    explicit FakeLibraryReader(std::shared_ptr<State> state)
        : m_state{std::move(state)}
    { }

    QStringList extensions() const override
    {
        return {u"mp3"_s};
    }

    bool canReadCover() const override
    {
        return false;
    }

    bool canWriteMetaData() const override
    {
        return true;
    }

    bool canWriteCover() const override
    {
        return true;
    }

    bool writeCover(const Fooyin::AudioSource&, const Fooyin::Track&, const Fooyin::TrackCovers&, WriteOptions) override
    {
        ++m_state->coverWrites;
        return true;
    }

    bool readTrack(const Fooyin::AudioSource& source, Fooyin::Track& track) override
    {
        const QFileInfo info{source.filepath};
        track.setTitle(m_state->titleForPath(info.absoluteFilePath()));
        track.setAlbum(u"Library Test Album"_s);
        track.setArtists({u"Library Test Artist"_s});
        track.setAlbumArtists({u"Library Test Artist"_s});

        const auto match = QRegularExpression{u"(\\d+)"_s}.match(info.completeBaseName());
        track.setTrackNumber(match.hasMatch() ? match.captured(1) : u"1"_s);
        track.setDiscNumber(u"1"_s);

        const auto extraTags = m_state->extraTagsForPath(info.absoluteFilePath());
        for(const auto& [field, values] : extraTags) {
            track.addExtraTag(field, values);
        }

        return true;
    }

    bool writeTrack(const Fooyin::AudioSource& /*source*/, const Fooyin::Track& track, WriteOptions options) override
    {
        return m_state->addWrite(track, options);
    }

private:
    std::shared_ptr<State> m_state;
};

struct FakeArchiveReaderState
{
    std::map<QString, QByteArray> entries;
};

class FakeArchiveReader : public Fooyin::ArchiveReader
{
public:
    explicit FakeArchiveReader(std::shared_ptr<FakeArchiveReaderState> state)
        : m_state{std::move(state)}
    { }

    QStringList extensions() const override
    {
        return {u"zip"_s};
    }

    QString type() const override
    {
        return u"zip"_s;
    }

    bool init(const QString& /*file*/) override
    {
        return true;
    }

    Fooyin::ArchiveEntryData entry(const QString& file) override
    {
        const auto entry = m_state->entries.find(file);
        if(entry == m_state->entries.cend()) {
            return {};
        }

        auto buffer = std::make_unique<QBuffer>();
        buffer->setData(entry->second);
        buffer->open(QIODevice::ReadOnly);

        return {
            .info = {.path = entry->first, .size = static_cast<uint64_t>(entry->second.size()), .isRegularFile = true},
            .device = std::move(buffer),
        };
    }

    bool readTracks(ReadEntryCallback readEntry, const StopRequestedCallback& stopRequested) override
    {
        for(const auto& path : m_state->entries | std::views::keys) {
            if(stopRequested && stopRequested()) {
                return false;
            }
            readEntry(entry(path));
        }
        return true;
    }

    QByteArray readCover(const Fooyin::Track& /*track*/, Fooyin::Track::Cover /*cover*/) override
    {
        return {};
    }

private:
    std::shared_ptr<FakeArchiveReaderState> m_state;
};

struct LibraryTestContext
{
    LibraryTestContext()
        : settings{tempDir.filePath(u"settings.ini"_s)}
        , coreSettings{&settings}
        , dbPool{createTestDbPool(tempDir.filePath(u"library.db"_s))}
        , dbHandler{dbPool}
        , libraryManager{dbPool, &settings}
        , playlistLoader{std::make_shared<Fooyin::PlaylistLoader>()}
        , audioLoader{std::make_shared<Fooyin::AudioLoader>(nullptr, libraryManager.sourceRegistry())}
        , readerState{std::make_shared<FakeLibraryReader::State>()}
        , archiveReaderState{std::make_shared<FakeArchiveReaderState>()}
        , network{std::make_shared<Fooyin::NetworkAccessManager>(&settings)}
        , remoteIo{std::make_shared<Fooyin::RemoteIoService>(network, &settings)}
        , library{&libraryManager, dbPool, playlistLoader, audioLoader, remoteIo, &settings}
        , playlistHandler{dbPool, audioLoader, &library, &settings}
        , playlistSync{&libraryManager, &library, library.scanCoordinator(), &playlistHandler}
    {
        audioLoader->addReader(u"fake-library-reader"_s,
                               [state = readerState] { return std::make_unique<FakeLibraryReader>(state); });
        audioLoader->addArchiveReader(u"fake-archive-reader"_s, [state = archiveReaderState] {
            return std::make_unique<FakeArchiveReader>(state);
        });
    }

    QTemporaryDir tempDir;
    Fooyin::SettingsManager settings;
    Fooyin::CoreSettings coreSettings;
    Fooyin::DbConnectionPoolPtr dbPool;
    Fooyin::DbConnectionHandler dbHandler;
    Fooyin::LibraryManager libraryManager;
    std::shared_ptr<Fooyin::PlaylistLoader> playlistLoader;
    std::shared_ptr<Fooyin::AudioLoader> audioLoader;
    std::shared_ptr<FakeLibraryReader::State> readerState;
    std::shared_ptr<FakeArchiveReaderState> archiveReaderState;
    std::shared_ptr<Fooyin::NetworkAccessManager> network;
    std::shared_ptr<Fooyin::RemoteIoService> remoteIo;
    Fooyin::UnifiedMusicLibrary library;
    Fooyin::PlaylistHandler playlistHandler;
    Fooyin::LibraryPlaylistSync playlistSync;
};
} // namespace

namespace Fooyin::Testing {
class UnifiedMusicLibraryTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        resetRatingSettings();

        m_context = std::make_unique<LibraryTestContext>();
        ASSERT_TRUE(m_context->tempDir.isValid());
        requireWorkingDatabase(m_context->dbPool);
    }

    void TearDown() override
    {
        m_context.reset();
        QCoreApplication::processEvents(QEventLoop::AllEvents);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    [[nodiscard]] LibraryTestContext& context() const
    {
        return *m_context;
    }

    QString createTrackFile(const QString& fileName, const QString& title)
    {
        const QString path = context().tempDir.filePath(fileName);
        writeFile(path);
        context().readerState->setTitle(path, title);
        return path;
    }

    LibraryInfo addLibrary(const QString& name)
    {
        const int libraryId = insertLibrary(context().dbPool, context().tempDir.path(), name);
        EXPECT_GT(libraryId, 0);

        context().libraryManager.reset();

        const auto libraryInfo = context().libraryManager.libraryInfo(libraryId);
        EXPECT_TRUE(libraryInfo.has_value());
        return libraryInfo.value_or(LibraryInfo{});
    }

    void waitForSuccessfulScan(const std::function<ScanRequest()>& startScan,
                               ScanRequest::Type type = ScanRequest::Library)
    {
        QSignalSpy finishedSpy{&context().library, &MusicLibrary::scanFinished};

        const ScanRequest request = startScan();
        expectFinishedSignal(waitForSignal(finishedSpy), request.id, type);
    }

private:
    std::unique_ptr<LibraryTestContext> m_context;
};

class StatisticsKeyMigrationTest : public UnifiedMusicLibraryTest
{
protected:
    void SetUp() override
    {
        UnifiedMusicLibraryTest::SetUp();
        if(HasFatalFailure()) {
            return;
        }

        createTrackFile(u"statistics_migration.mp3"_s, u"Before"_s);
        const auto libraryInfo = addLibrary(u"Statistics Migration"_s);
        waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });
        ASSERT_EQ(context().library.tracks().size(), 1);

        Track lovedTrack = context().library.tracks().front();
        lovedTrack.setLoved(true);
        context().library.updateTrackStats(lovedTrack, Track::Stat::Loved);
        ASSERT_TRUE(waitForCondition([&] { return context().library.trackForId(lovedTrack.id()).isLoved(); }));

        PlaybackStatisticsRequest request;
        request.operation    = PlaybackStatisticsRequest::Operation::Rebuild;
        request.config.loved = LovedMergePolicy::All;
        const auto future    = context().library.managePlaybackStatistics(request);
        ASSERT_TRUE(waitForCondition([&] { return future.isFinished(); }));
        ASSERT_TRUE(future.result().error.isEmpty()) << future.result().error.toStdString();

        m_originalTrack = context().library.trackForId(lovedTrack.id());
        ASSERT_TRUE(m_originalTrack.isLoved());
        m_movedTrack = m_originalTrack;
        m_movedTrack.setTitle(u"After"_s);
        ASSERT_NE(m_movedTrack.hash(), m_originalTrack.statisticsKey());
    }

    Track m_originalTrack;
    Track m_movedTrack;
};

TEST_F(StatisticsKeyMigrationTest, MissingDestinationKeepsSourceStatistics)
{
    const auto write = context().library.writeTrackMetadata({m_movedTrack});
    ASSERT_TRUE(waitForCondition([&] { return write.finished.isFinished(); }));
    ASSERT_EQ(write.finished.result().failed, 0);
    ASSERT_TRUE(waitForCondition(
        [&] { return context().library.trackForId(m_originalTrack.id()).title() == m_movedTrack.title(); }));

    const Track updated = context().library.trackForId(m_originalTrack.id());
    EXPECT_EQ(updated.statisticsKey(), m_movedTrack.hash());
    EXPECT_TRUE(updated.isLoved());
}

TEST_F(StatisticsKeyMigrationTest, ExistingEmptyDestinationParticipatesInLovedMerge)
{
    const DbConnectionProvider dbProvider{context().dbPool};
    DbQuery insert{dbProvider.db(), u"INSERT INTO TrackStats (StatisticsKey, Loved) VALUES (:key, 0)"_s};
    insert.bindValue(u":key"_s, m_movedTrack.hash());
    ASSERT_TRUE(insert.exec()) << insert.lastError().text().toStdString();

    const auto write = context().library.writeTrackMetadata({m_movedTrack});
    ASSERT_TRUE(waitForCondition([&] { return write.finished.isFinished(); }));
    ASSERT_EQ(write.finished.result().failed, 0);
    ASSERT_TRUE(waitForCondition(
        [&] { return context().library.trackForId(m_originalTrack.id()).title() == m_movedTrack.title(); }));

    const Track updated = context().library.trackForId(m_originalTrack.id());
    EXPECT_EQ(updated.statisticsKey(), m_movedTrack.hash());
    EXPECT_FALSE(updated.isLoved());
}

TEST_F(StatisticsKeyMigrationTest, StatisticsQueryFailureKeepsOriginalTrack)
{
    const DbConnectionProvider dbProvider{context().dbPool};
    DbQuery rename{dbProvider.db(), u"ALTER TABLE TrackStats RENAME TO UnavailableTrackStats"_s};
    ASSERT_TRUE(rename.exec()) << rename.lastError().text().toStdString();

    DbQuery readable{dbProvider.db(), u"SELECT StatisticsKey FROM TracksView WHERE TrackID = :id"_s};
    readable.bindValue(u":id"_s, m_originalTrack.id());
    ASSERT_TRUE(readable.exec()) << readable.lastError().text().toStdString();
    ASSERT_TRUE(readable.next());
    EXPECT_EQ(readable.value(0).toString(), m_originalTrack.statisticsKey());
    readable = DbQuery{};

    const auto write = context().library.writeTrackMetadata({m_movedTrack});
    ASSERT_TRUE(waitForCondition([&] { return write.finished.isFinished(); }));
    EXPECT_EQ(write.finished.result().failed, 1);

    DbQuery restore{dbProvider.db(), u"ALTER TABLE UnavailableTrackStats RENAME TO TrackStats"_s};
    ASSERT_TRUE(restore.exec()) << restore.lastError().text().toStdString();
    DbQuery stored{dbProvider.db(), u"SELECT Title, StatisticsKey FROM Tracks WHERE TrackID = :id"_s};
    stored.bindValue(u":id"_s, m_originalTrack.id());
    ASSERT_TRUE(stored.exec()) << stored.lastError().text().toStdString();
    ASSERT_TRUE(stored.next());
    EXPECT_EQ(stored.value(0).toString(), m_originalTrack.title());
    EXPECT_EQ(stored.value(1).toString(), m_originalTrack.statisticsKey());
    EXPECT_TRUE(context().library.trackForId(m_originalTrack.id()).isLoved());
}

TEST_F(StatisticsKeyMigrationTest, MetadataMigrationPreservesClearPolicies)
{
    PlaybackStatisticsRequest request;
    request.operation        = PlaybackStatisticsRequest::Operation::Rebuild;
    request.config.playcount = PlaycountMergePolicy::Clear;
    request.config.rating    = RatingMergePolicy::Clear;

    auto rebuilt = context().library.managePlaybackStatistics(request);
    ASSERT_TRUE(waitForCondition([&] { return rebuilt.isFinished(); }));
    ASSERT_TRUE(rebuilt.result().error.isEmpty());

    context().library.trackWasPlayed(context().library.trackForId(m_originalTrack.id()));
    ASSERT_TRUE(waitForCondition([&] { return context().library.trackForId(m_originalTrack.id()).playCount() == 1; }));

    auto rated = context().library.trackForId(m_originalTrack.id());
    rated.setRating(0.5F);
    context().library.updateTrackStats(rated, Track::Stat::Rating);
    ASSERT_TRUE(waitForCondition([&] { return context().library.trackForId(rated.id()).rating() == 0.5F; }));

    auto moved = context().library.trackForId(rated.id());
    moved.setTitle(u"After"_s);

    const auto written = context().library.writeTrackMetadata({moved});
    ASSERT_TRUE(waitForCondition([&] { return written.finished.isFinished(); }));
    ASSERT_EQ(written.finished.result().failed, 0);
    ASSERT_TRUE(waitForCondition([&] { return context().library.trackForId(moved.id()).title() == u"After"_s; }));

    const PlaybackStatisticsDatabase statistics{DbConnectionProvider{context().dbPool}};
    const auto stored = statistics.trackStatistics(moved.id());
    ASSERT_TRUE(stored.has_value());
    EXPECT_EQ(stored->playCount(), 0);
    EXPECT_LE(stored->rating(), 0.0F);
    EXPECT_EQ(context().library.trackForId(moved.id()).playCount(), 0);
    EXPECT_LE(context().library.trackForId(moved.id()).rating(), 0.0F);
}

TEST_F(StatisticsKeyMigrationTest, StaleCoverWritePreservesCurrentMetadataAndStatistics)
{
    PlaybackStatisticsRequest request;
    request.operation  = PlaybackStatisticsRequest::Operation::Reset;
    request.trackIds   = {m_originalTrack.id()};
    request.resetStats = Track::Stat::Loved;

    const auto reset = context().library.managePlaybackStatistics(request);
    ASSERT_TRUE(waitForCondition([&] { return reset.isFinished(); }));
    ASSERT_TRUE(reset.result().error.isEmpty());

    auto current = context().library.trackForId(m_originalTrack.id());
    current.setTitle(u"Current title"_s);

    const auto metadata = context().library.writeTrackMetadata({current});
    ASSERT_TRUE(waitForCondition([&] { return metadata.finished.isFinished(); }));
    ASSERT_EQ(metadata.finished.result().failed, 0);
    ASSERT_TRUE(
        waitForCondition([&] { return context().library.trackForId(current.id()).title() == current.title(); }));
    current = context().library.trackForId(current.id());

    QSignalSpy changed{&context().library, &MusicLibrary::tracksMetadataChanged};
    const auto covers = context().library.writeTrackCovers(
        TrackCoverData{.tracks = {m_originalTrack}, .coverData = {{Track::Cover::Front, {}}}});
    ASSERT_TRUE(waitForCondition([&] { return covers.finished.isFinished(); }));
    ASSERT_EQ(covers.finished.result().failed, 0);
    ASSERT_EQ(covers.finished.result().succeeded, 1);

    waitForSignal(changed);

    const auto updated = context().library.trackForId(current.id());
    EXPECT_EQ(updated.title(), current.title());
    EXPECT_EQ(updated.statisticsKey(), current.statisticsKey());
    EXPECT_EQ(updated.statisticsRevision(), current.statisticsRevision());
    EXPECT_FALSE(updated.isLoved());

    QSignalSpy loaded{&context().library, &MusicLibrary::tracksLoaded};
    context().library.loadAllTracks();
    waitForSignal(loaded);
    EXPECT_EQ(context().library.trackForId(current.id()).title(), current.title());
    EXPECT_FALSE(context().library.trackForId(current.id()).isLoved());
}

TEST_F(StatisticsKeyMigrationTest, ClearingOnlyPlayedDatesDoesNotWritePlaycountTags)
{
    context().library.trackWasPlayed(m_originalTrack);
    ASSERT_TRUE(waitForCondition([&] { return context().library.trackForId(m_originalTrack.id()).playCount() == 1; }));
    const auto before = context().library.trackForId(m_originalTrack.id());
    ASSERT_GT(before.firstPlayed(), 0);
    ASSERT_GT(before.lastPlayed(), 0);
    ASSERT_TRUE(context().readerState->writes().empty());

    PlaybackStatisticsRequest request;
    request.operation               = PlaybackStatisticsRequest::Operation::Rebuild;
    request.config.clearFirstPlayed = true;
    request.config.clearLastPlayed  = true;
    request.fileTagStats            = Track::Stat::Playcount;
    context().library.setActivePlaybackTrack(before);

    const auto rebuilt = context().library.managePlaybackStatistics(request);
    ASSERT_TRUE(waitForCondition([&] { return rebuilt.isFinished(); }));
    ASSERT_TRUE(rebuilt.result().error.isEmpty());
    EXPECT_TRUE(context().readerState->writes().empty());

    const auto updated = context().library.trackForId(before.id());
    EXPECT_EQ(updated.playCount(), 1);
    EXPECT_EQ(updated.firstPlayed(), 0);
    EXPECT_EQ(updated.lastPlayed(), 0);

    context().library.flushPendingWrites();
    QSignalSpy loaded{&context().library, &MusicLibrary::tracksLoaded};
    context().library.loadAllTracks();
    waitForSignal(loaded);
    EXPECT_TRUE(context().readerState->writes().empty());
}

class StatisticsMetadataBatchTest : public UnifiedMusicLibraryTest
{
protected:
    void SetUp() override
    {
        UnifiedMusicLibraryTest::SetUp();
        if(HasFatalFailure()) {
            return;
        }

        createTrackFile(u"merge_first.mp3"_s, u"A"_s);
        createTrackFile(u"merge_second.mp3"_s, u"A"_s);
        createTrackFile(u"merge_third.mp3"_s, u"B"_s);

        const auto library = addLibrary(u"Statistics metadata batch"_s);
        waitForSuccessfulScan([&] { return context().library.rescan(library); });
        ASSERT_EQ(context().library.tracks().size(), 3);

        for(const auto& track : context().library.tracks()) {
            if(track.title() == u"A"_s) {
                m_groupA.push_back(track);
            }
            else {
                m_groupB = track;
            }
        }

        ASSERT_EQ(m_groupA.size(), 2);
        ASSERT_EQ(m_groupA.front().statisticsKey(), m_groupA.back().statisticsKey());

        const PlaybackStatisticsDatabase statistics{DbConnectionProvider{context().dbPool}};
        auto sourceA = m_groupA.front();
        sourceA.setPlayCount(1);
        auto sourceB = m_groupB;
        sourceB.setPlayCount(3);
        ASSERT_TRUE(statistics.replaceStats(sourceA.statisticsKey(), sourceA));
        ASSERT_TRUE(statistics.replaceStats(sourceB.statisticsKey(), sourceB));

        PlaybackStatisticsRequest request;
        request.operation        = PlaybackStatisticsRequest::Operation::Rebuild;
        request.config.script    = u"%title%"_s;
        request.config.playcount = PlaycountMergePolicy::Sum;

        const auto rebuilt = context().library.managePlaybackStatistics(request);
        ASSERT_TRUE(waitForCondition([&] { return rebuilt.isFinished(); }));
        ASSERT_TRUE(rebuilt.result().error.isEmpty());

        for(auto& track : m_groupA) {
            track = context().library.trackForId(track.id());
        }
        m_groupB = context().library.trackForId(m_groupB.id());
    }

    TrackList m_groupA;
    Track m_groupB;
};

TEST_F(StatisticsMetadataBatchTest, CountsEachSourceGroupOnceAndPublishesFinalValues)
{
    TrackList edited{m_groupA.front(), m_groupB, m_groupA.back()};
    for(auto& track : edited) {
        track.setTitle(u"Merged"_s);
    }

    const auto written = context().library.writeTrackMetadata(edited);
    ASSERT_TRUE(waitForCondition([&] { return written.finished.isFinished(); }));
    ASSERT_EQ(written.finished.result().failed, 0);
    ASSERT_EQ(written.finished.result().succeeded, 3);
    ASSERT_TRUE(waitForCondition([&] {
        return std::ranges::all_of(context().library.tracks(), [](const Track& track) {
            return track.title() == u"Merged"_s && track.playCount() == 4;
        });
    }));

    QSignalSpy loaded{&context().library, &MusicLibrary::tracksLoaded};
    context().library.loadAllTracks();
    waitForSignal(loaded);
    ASSERT_EQ(context().library.tracks().size(), 3);
    for(const auto& track : context().library.tracks()) {
        EXPECT_EQ(track.title(), u"Merged"_s);
        EXPECT_EQ(track.playCount(), 4);
    }
}

TEST_F(StatisticsMetadataBatchTest, FailedMigrationDoesNotConsumeSourceContribution)
{
    const DbConnectionProvider provider{context().dbPool};
    DbQuery reject{provider.db(), u"CREATE TRIGGER RejectMetadata BEFORE UPDATE OF Title ON Tracks "
                                  "WHEN OLD.TrackID = %1 AND NEW.Title = 'Merged' "
                                  "BEGIN SELECT RAISE(ABORT, 'Rejected metadata'); END"_s.arg(m_groupA.front().id())};
    ASSERT_TRUE(reject.exec()) << reject.lastError().text().toStdString();

    TrackList edited = m_groupA;
    for(auto& track : edited) {
        track.setTitle(u"Merged"_s);
    }

    const auto written = context().library.writeTrackMetadata(edited);
    ASSERT_TRUE(waitForCondition([&] { return written.finished.isFinished(); }));
    ASSERT_EQ(written.finished.result().failed, 1);
    ASSERT_EQ(written.finished.result().succeeded, 1);
    ASSERT_TRUE(
        waitForCondition([&] { return context().library.trackForId(m_groupA.back().id()).title() == u"Merged"_s; }));

    const PlaybackStatisticsDatabase statistics{provider};
    const auto stored = statistics.trackStatistics(m_groupA.back().id());
    ASSERT_TRUE(stored.has_value());
    EXPECT_EQ(stored->playCount(), 1);
    EXPECT_EQ(context().library.trackForId(m_groupA.back().id()).playCount(), 1);
    EXPECT_EQ(context().library.trackForId(m_groupA.front().id()).title(), u"A"_s);
}

TEST_F(UnifiedMusicLibraryTest, StatisticsResetWritesClearedHistoryToFileTags)
{
    createTrackFile(u"reset_first.mp3"_s, u"First"_s);
    createTrackFile(u"reset_second.mp3"_s, u"Second"_s);
    const auto libraryInfo = addLibrary(u"Statistics Reset"_s);
    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });
    ASSERT_EQ(context().library.tracks().size(), 2);

    for(const auto& track : context().library.tracks()) {
        context().library.trackWasPlayed(track);
    }
    ASSERT_TRUE(waitForCondition([&] {
        return std::ranges::all_of(context().library.tracks(),
                                   [](const Track& track) { return track.playCount() == 1; });
    }));
    ASSERT_TRUE(context().readerState->writes().empty());
    ASSERT_TRUE(context().settings.set<Settings::Core::SavePlaycountToMetadata>(true));

    PlaybackStatisticsRequest request;
    request.operation = PlaybackStatisticsRequest::Operation::Reset;
    for(const auto& track : context().library.tracks()) {
        request.trackIds.push_back(track.id());
    }
    MusicLibrary& library = context().library;
    const auto future     = library.managePlaybackStatistics(request);
    ASSERT_TRUE(waitForCondition([&] { return future.isFinished(); }));
    const auto result = future.result();
    ASSERT_TRUE(result.error.isEmpty()) << result.error.toStdString();
    EXPECT_EQ(result.tracks, 2);
    EXPECT_EQ(result.failedTagWrites, 0);

    const auto writes = context().readerState->writes();
    ASSERT_EQ(writes.size(), 2);
    for(const auto& [track, options] : writes) {
        EXPECT_EQ(track.playCount(), 0);
        EXPECT_EQ(track.firstPlayed(), 0);
        EXPECT_EQ(track.lastPlayed(), 0);
        EXPECT_EQ(options, AudioReader::Playcount);
    }

    QSignalSpy loadedSpy{&library, &MusicLibrary::tracksLoaded};
    library.loadAllTracks();
    waitForSignal(loadedSpy);
    ASSERT_EQ(library.tracks().size(), 2);
    for(const auto& track : library.tracks()) {
        EXPECT_EQ(track.playCount(), 0);
        EXPECT_EQ(track.firstPlayed(), 0);
        EXPECT_EQ(track.lastPlayed(), 0);
    }
}

TEST_F(UnifiedMusicLibraryTest, StatisticsResetCountsTagFailuresAndKeepsDatabaseChanges)
{
    const auto firstPath = createTrackFile(u"failed_first.mp3"_s, u"First"_s);
    createTrackFile(u"successful_second.mp3"_s, u"Second"_s);
    const auto thirdPath   = createTrackFile(u"failed_third.mp3"_s, u"Third"_s);
    const auto libraryInfo = addLibrary(u"Statistics Write Failures"_s);
    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });
    ASSERT_EQ(context().library.tracks().size(), 3);

    for(const auto& track : context().library.tracks()) {
        context().library.trackWasPlayed(track);
    }
    ASSERT_TRUE(waitForCondition([&] {
        return std::ranges::all_of(context().library.tracks(),
                                   [](const Track& track) { return track.playCount() == 1; });
    }));
    ASSERT_TRUE(context().readerState->writes().empty());
    context().readerState->failWritesFor(firstPath);
    context().readerState->failWritesFor(thirdPath);
    ASSERT_TRUE(context().settings.set<Settings::Core::SavePlaycountToMetadata>(true));

    PlaybackStatisticsRequest request;
    request.operation = PlaybackStatisticsRequest::Operation::Reset;
    for(const auto& track : context().library.tracks()) {
        request.trackIds.push_back(track.id());
    }
    MusicLibrary& library = context().library;
    const auto future     = library.managePlaybackStatistics(request);
    ASSERT_TRUE(waitForCondition([&] { return future.isFinished(); }));
    const auto result = future.result();
    ASSERT_TRUE(result.error.isEmpty()) << result.error.toStdString();
    EXPECT_EQ(result.tracks, 3);
    EXPECT_EQ(result.failedTagWrites, 2);
    EXPECT_EQ(context().readerState->writes().size(), 3);

    QSignalSpy loadedSpy{&library, &MusicLibrary::tracksLoaded};
    library.loadAllTracks();
    waitForSignal(loadedSpy);
    ASSERT_EQ(library.tracks().size(), 3);
    for(const auto& track : library.tracks()) {
        EXPECT_EQ(track.playCount(), 0);
        EXPECT_EQ(track.firstPlayed(), 0);
        EXPECT_EQ(track.lastPlayed(), 0);
    }
}

TEST_F(UnifiedMusicLibraryTest, StatisticsResetDefersActiveTrackTagWrite)
{
    createTrackFile(u"active_first.mp3"_s, u"First"_s);
    createTrackFile(u"inactive_second.mp3"_s, u"Second"_s);
    const auto libraryInfo = addLibrary(u"Deferred Statistics Reset"_s);
    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });
    ASSERT_EQ(context().library.tracks().size(), 2);

    for(const auto& track : context().library.tracks()) {
        context().library.trackWasPlayed(track);
    }
    ASSERT_TRUE(waitForCondition([&] {
        return std::ranges::all_of(context().library.tracks(),
                                   [](const Track& track) { return track.playCount() == 1; });
    }));
    ASSERT_TRUE(context().readerState->writes().empty());
    const Track activeTrack = context().library.tracks().front();
    context().library.setActivePlaybackTrack(activeTrack);
    ASSERT_TRUE(context().settings.set<Settings::Core::SavePlaycountToMetadata>(true));

    PlaybackStatisticsRequest request;
    request.operation = PlaybackStatisticsRequest::Operation::Reset;
    for(const auto& track : context().library.tracks()) {
        request.trackIds.push_back(track.id());
    }
    MusicLibrary& library = context().library;
    const auto future     = library.managePlaybackStatistics(request);
    ASSERT_TRUE(waitForCondition([&] { return future.isFinished(); }));
    ASSERT_TRUE(future.result().error.isEmpty()) << future.result().error.toStdString();
    EXPECT_EQ(future.result().failedTagWrites, 0);

    const auto immediateWrites = context().readerState->writes();
    ASSERT_EQ(immediateWrites.size(), 1);
    EXPECT_NE(immediateWrites.front().first.filepath(), activeTrack.filepath());
    EXPECT_EQ(library.trackForId(activeTrack.id()).playCount(), 0);

    context().library.flushPendingWrites();
    ASSERT_TRUE(waitForCondition([&] { return context().readerState->writes().size() == 2; }));
    const auto writes = context().readerState->writes();
    EXPECT_EQ(writes.back().first.filepath(), activeTrack.filepath());
    EXPECT_EQ(writes.back().first.playCount(), 0);
    EXPECT_EQ(writes.back().first.firstPlayed(), 0);
    EXPECT_EQ(writes.back().first.lastPlayed(), 0);
    EXPECT_EQ(writes.back().second, AudioReader::Playcount);
}

class StatisticsFileTagOptionsTest : public UnifiedMusicLibraryTest,
                                     public ::testing::WithParamInterface<PlaybackStatisticsRequest::Operation>
{
protected:
    void SetUp() override
    {
        UnifiedMusicLibraryTest::SetUp();
        if(HasFatalFailure()) {
            return;
        }

        setTagDefaults(false);
        createTrackFile(u"tag_options_first.mp3"_s, u"First"_s);
        createTrackFile(u"tag_options_second.mp3"_s, u"Second"_s);

        const auto libraryInfo = addLibrary(u"Statistics Tag Options"_s);
        waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });
        ASSERT_EQ(context().library.tracks().size(), 2);

        for(const auto& track : context().library.tracks()) {
            context().library.trackWasPlayed(track);
        }
        ASSERT_TRUE(waitForCondition([&] {
            return std::ranges::all_of(context().library.tracks(),
                                       [](const Track& track) { return track.playCount() == 1; });
        }));

        for(auto track : context().library.tracks()) {
            track.setRating(0.75F);
            context().library.updateTrackStats(track, Track::Stat::Rating);
        }
        ASSERT_TRUE(waitForCondition([&] {
            return std::ranges::all_of(context().library.tracks(),
                                       [](const Track& track) { return track.rating() == 0.75F; });
        }));
        ASSERT_TRUE(context().readerState->writes().empty());
    }

    void setTagDefaults(bool enabled)
    {
        context().settings.set<Settings::Core::SavePlaycountToMetadata>(enabled);
        context().settings.set<Settings::Core::SaveRatingToMetadata>(enabled);
        ASSERT_EQ(context().settings.value<Settings::Core::SavePlaycountToMetadata>(), enabled);
        ASSERT_EQ(context().settings.value<Settings::Core::SaveRatingToMetadata>(), enabled);
    }

    QFuture<PlaybackStatisticsResult> startMaintenance(std::optional<Track::Stats> fileTagStats)
    {
        PlaybackStatisticsRequest request;
        request.operation               = GetParam();
        request.resetStats              = Track::Stat::Playcount | Track::Stat::Rating;
        request.config.playcount        = PlaycountMergePolicy::Clear;
        request.config.rating           = RatingMergePolicy::Clear;
        request.config.clearFirstPlayed = true;
        request.config.clearLastPlayed  = true;
        request.fileTagStats            = fileTagStats;
        for(const auto& track : context().library.tracks()) {
            request.trackIds.push_back(track.id());
        }

        return context().library.managePlaybackStatistics(request);
    }

    PlaybackStatisticsResult maintain(std::optional<Track::Stats> fileTagStats)
    {
        const auto future = startMaintenance(fileTagStats);
        if(!waitForCondition([&] { return future.isFinished(); })) {
            ADD_FAILURE() << "Statistics maintenance did not finish";
            PlaybackStatisticsResult result;
            result.error = u"Timed out"_s;
            return result;
        }

        return future.result();
    }

    void expectClearedStatistics()
    {
        const DbConnectionProvider dbProvider{context().dbPool};
        DbQuery query{dbProvider.db(), u"SELECT PlayCount, FirstPlayed, LastPlayed, Rating FROM TracksView"_s};
        ASSERT_TRUE(query.exec()) << query.lastError().text().toStdString();

        int tracks{0};
        while(query.next()) {
            EXPECT_EQ(query.value(0).toInt(), 0);
            EXPECT_EQ(query.value(1).toULongLong(), 0);
            EXPECT_EQ(query.value(2).toULongLong(), 0);
            EXPECT_LE(query.value(3).toFloat(), 0.0F);
            ++tracks;
        }
        EXPECT_EQ(tracks, 2);
    }
};

TEST_P(StatisticsFileTagOptionsTest, ExplicitOptionsEnableWritesWithDisabledDefaults)
{
    const auto active = context().library.tracks().front();
    context().library.setActivePlaybackTrack(active);
    auto* coordinator = context().audioLoader->fileAccessCoordinator();
    QSignalSpy suspend{coordinator, &FileAccessCoordinator::suspendRequested};
    QSignalSpy resume{coordinator, &FileAccessCoordinator::resumeRequested};

    const auto result = maintain(Track::Stat::Playcount | Track::Stat::Rating);
    ASSERT_TRUE(result.error.isEmpty()) << result.error.toStdString();
    EXPECT_EQ(result.failedTagWrites, 0);

    ASSERT_EQ(waitForSignal(suspend), QVariantList{active.filepath()});
    coordinator->playbackSuspended();
    waitForSignal(resume);
    coordinator->playbackReleased();

    const auto writes = context().readerState->writes();
    ASSERT_EQ(writes.size(), 2);
    for(const auto& [track, options] : writes) {
        EXPECT_EQ(track.playCount(), 0);
        EXPECT_LE(track.rating(), 0.0F);
        EXPECT_EQ(options, AudioReader::Playcount | AudioReader::Rating);
    }
    EXPECT_FALSE(context().settings.value<Settings::Core::SavePlaycountToMetadata>());
    EXPECT_FALSE(context().settings.value<Settings::Core::SaveRatingToMetadata>());

    expectClearedStatistics();
}

TEST_P(StatisticsFileTagOptionsTest, ExplicitEmptyOptionsSuppressWritesWithEnabledDefaults)
{
    setTagDefaults(true);

    const auto result = maintain(Track::Stat::None);
    ASSERT_TRUE(result.error.isEmpty()) << result.error.toStdString();
    EXPECT_TRUE(context().readerState->writes().empty());
    EXPECT_TRUE(context().settings.value<Settings::Core::SavePlaycountToMetadata>());
    EXPECT_TRUE(context().settings.value<Settings::Core::SaveRatingToMetadata>());

    expectClearedStatistics();
}

TEST_P(StatisticsFileTagOptionsTest, WritesOnlySelectedTagFields)
{
    setTagDefaults(true);

    const auto result = maintain(Track::Stat::Rating);
    ASSERT_TRUE(result.error.isEmpty()) << result.error.toStdString();

    const auto writes = context().readerState->writes();
    ASSERT_EQ(writes.size(), 2);
    for(const auto& [track, options] : writes) {
        EXPECT_EQ(options, AudioReader::Rating);
    }

    expectClearedStatistics();
}

TEST_P(StatisticsFileTagOptionsTest, DeferredWritesKeepDefaultsCapturedForOperation)
{
    setTagDefaults(true);

    const auto active = context().library.tracks().front();
    context().library.setActivePlaybackTrack(active);

    const auto result = maintain({});
    ASSERT_TRUE(result.error.isEmpty()) << result.error.toStdString();
    ASSERT_EQ(context().readerState->writes().size(), 1);

    setTagDefaults(false);
    context().library.flushPendingWrites();
    ASSERT_TRUE(waitForCondition([&] { return context().readerState->writes().size() == 2; }));

    const auto writes = context().readerState->writes();
    EXPECT_EQ(writes.back().first.filepath(), active.filepath());
    EXPECT_EQ(writes.back().second, AudioReader::Playcount | AudioReader::Rating);

    expectClearedStatistics();
}

TEST_P(StatisticsFileTagOptionsTest, DisabledTagsStayDisabledInDeferredMetadataWrites)
{
    setTagDefaults(true);

    auto active = context().library.tracks().front();
    context().library.setActivePlaybackTrack(active);
    active.setComment(u"Pending metadata"_s);

    const auto write = context().library.writeTrackMetadata({active});
    ASSERT_TRUE(waitForCondition([&] { return write.finished.isFinished(); }));

    const auto result = maintain(Track::Stat::None);
    ASSERT_TRUE(result.error.isEmpty()) << result.error.toStdString();
    ASSERT_TRUE(context().readerState->writes().empty());

    context().library.flushPendingWrites();
    ASSERT_TRUE(waitForCondition([&] { return !context().readerState->writes().empty(); }));

    QSignalSpy loaded{&context().library, &MusicLibrary::tracksLoaded};
    context().library.loadAllTracks();
    waitForSignal(loaded);
    const auto writes = context().readerState->writes();
    ASSERT_EQ(writes.size(), 1);
    EXPECT_EQ(writes.front().first.comment(), u"Pending metadata"_s);
    EXPECT_EQ(writes.front().second, AudioReader::Metadata);

    expectClearedStatistics();
}

TEST_P(StatisticsFileTagOptionsTest, LaterOrdinaryUpdateRestoresPolicyForItsField)
{
    setTagDefaults(true);

    const auto active = context().library.tracks().front();
    context().library.setActivePlaybackTrack(active);

    auto* coordinator = context().audioLoader->fileAccessCoordinator();
    QSignalSpy suspend{coordinator, &FileAccessCoordinator::suspendRequested};
    QSignalSpy resume{coordinator, &FileAccessCoordinator::resumeRequested};
    const auto result = maintain(Track::Stat::None);
    ASSERT_TRUE(result.error.isEmpty()) << result.error.toStdString();

    EXPECT_TRUE(suspend.isEmpty());
    auto rated = context().library.trackForId(active.id());
    rated.setRating(0.5F);
    context().library.updateTrackStats(rated, Track::Stat::Rating);
    ASSERT_TRUE(waitForCondition([&] { return context().library.trackForId(active.id()).rating() == 0.5F; }));
    ASSERT_EQ(waitForSignal(suspend), QVariantList{active.filepath()});
    coordinator->playbackSuspended();
    waitForSignal(resume);
    coordinator->playbackReleased();

    const auto writes = context().readerState->writes();
    ASSERT_EQ(writes.size(), 1);
    EXPECT_FLOAT_EQ(writes.front().first.rating(), 0.5F);
    EXPECT_EQ(writes.front().second, AudioReader::Rating);
}

INSTANTIATE_TEST_SUITE_P(Maintenance, StatisticsFileTagOptionsTest,
                         ::testing::Values(PlaybackStatisticsRequest::Operation::Reset,
                                           PlaybackStatisticsRequest::Operation::Rebuild),
                         [](const auto& testCase) {
                             return testCase.param == PlaybackStatisticsRequest::Operation::Reset ? "Reset" : "Rebuild";
                         });

namespace {
class TestCatalogue : public LibrarySource
{
public:
    static LibrarySourcePage page()
    {
        Track track;
        track.setTitle(u"Track"_s);
        return {.entries = {{.id = u"42"_s, .track = track, .loved = true}}, .finished = true, .authoritative = true};
    }

    static void fillPage(LibrarySourcePage& page)
    {
        for(int i{0}; i < 501; ++i) {
            Track track;
            track.setTitle(QString::number(i));
            page.entries.push_back({.id = QString::number(i), .track = track});
        }
    }

    using PageReader = std::function<QFuture<LibrarySourcePage>(std::stop_token)>;
    PageReader readPage;
    LibrarySourcePage reloadPage{page()};

    void shutdown() override { }
    std::unique_ptr<LibrarySourceScan> createScan() override
    {
        struct Scan : LibrarySourceScan
        {
            PageReader read;

            QFuture<LibrarySourcePage> nextPage(std::stop_token token) override
            {
                return read ? read(token) : Utils::makeReadyFuture(page());
            }
        };

        auto scan  = std::make_unique<Scan>();
        scan->read = readPage;
        return scan;
    }

    QFuture<LibrarySourcePage> readTracks(const std::vector<QString>&, std::stop_token) override
    {
        return Utils::makeReadyFuture(reloadPage);
    }

    QFuture<RemoteMedia> resolveMedia(const QString&, std::stop_token) override
    {
        return Utils::makeReadyFuture(RemoteMedia{});
    }

    QFuture<RemoteMedia> resolveArtwork(const QString&, std::stop_token) override
    {
        return Utils::makeReadyFuture(RemoteMedia{});
    }

    LibrarySourceStatistics statistics() const override
    {
        Track::Stats enabled{Track::Stat::Loved};
        enabled.setFlag(Track::Stat::Rating, ratingsEnabled);
        enabled.setFlag(Track::Stat::Playcount, syncPlayback);
        auto fields{enabled};
        fields.setFlag(Track::Stat::Rating, ratingsEnabled && ratingsWritable);
        fields.setFlag(Track::Stat::Loved, lovedWritable);
        return {.readable = enabled, .writable = fields, .synchronised = enabled, .ratingSteps = 5};
    }

    Track::Stats pendingStatistics(const QString&) const override
    {
        Track::Stats fields;
        fields.setFlag(Track::Stat::Loved, pending);
        fields.setFlag(Track::Stat::Rating, pendingRating.has_value());
        return fields;
    }

    QFuture<LibrarySourceWriteResult> writeStatistics(const QString& id, const Track& track,
                                                      Track::Stats fields) override
    {
        if(fields == Track::Stat::Loved) {
            pending = true;
        }
        else if(fields == Track::Stat::Rating) {
            if(writeRating) {
                return writeRating(track.rating());
            }
            pendingRating = track.rating();
        }
        else if(fields == Track::Stat::Playcount) {
            writtenPlayback = track;
        }
        else {
            return LibrarySource::writeStatistics(id, track, fields);
        }
        return Utils::makeReadyFuture(LibrarySourceWriteResult{});
    }

    bool canWriteMetadata(const QString& id) const override
    {
        return writable && id == u"42"_s;
    }

    QFuture<LibrarySourceWriteResult> writeMetadata(const QString&, const Track& track, std::stop_token) override
    {
        writtenTitle = track.title();
        return Utils::makeReadyFuture(LibrarySourceWriteResult{});
    }

    std::function<QFuture<LibrarySourceWriteResult>(float)> writeRating;
    bool syncPlayback{false};
    std::optional<Track> writtenPlayback;
    bool lovedWritable{true};
    bool ratingsEnabled{false};
    bool ratingsWritable{true};
    std::optional<float> pendingRating;
    bool pending{false};
    bool writable{false};
    QString writtenTitle;
};
} // namespace

TEST_F(UnifiedMusicLibraryTest, SourceScansFilterExtensionsAndRestorePreviouslyExcludedTracks)
{
    auto& ctx           = context();
    const auto registry = ctx.libraryManager.sourceRegistry();
    const auto source   = std::make_shared<TestCatalogue>();
    source->readPage    = [first = true](std::stop_token) mutable {
        auto page   = TestCatalogue::page();
        auto& entry = page.entries.front();
        if(first) {
            entry.track.setExtraProperty(QLatin1StringView{Constants::PlaybackSource::Suffix}, u"MP3"_s);
            page.finished      = false;
            page.authoritative = false;
            page.continuation  = u"next"_s;
        }
        else {
            entry.id = u"43"_s;
            entry.track.setExtraProperty(QLatin1StringView{Constants::PlaybackSource::Path}, u"Music/song.FLAC"_s);
        }
        first = !first;
        return Utils::makeReadyFuture(page);
    };
    ASSERT_TRUE(registry->registerProvider(&ctx.libraryManager, {u"exttest"_s, u"Test"_s},
                                           [source](const auto&, const auto&) { return source; }));
    QSignalSpy failed{&ctx.library, &MusicLibrary::scanFailed};
    QSignalSpy finished{&ctx.library, &MusicLibrary::scanFinished};
    ctx.settings.fileSet(Settings::Core::Internal::LibraryRestrictTypes, QStringList{u"FLAC"_s});
    const auto added = registry->addSource(u"Test"_s, u"exttest"_s, {}, {});
    ASSERT_TRUE(waitForCondition([&] { return added.isFinished() && !finished.empty(); }));

    const auto library = ctx.libraryManager.libraryInfo(added.result());
    ASSERT_TRUE(library);
    ASSERT_EQ(ctx.library.tracks().size(), 1);

    const auto original = ctx.library.tracks().front();
    EXPECT_EQ(original.extension(), u"flac"_s);

    ctx.settings.fileSet(Settings::Core::Internal::LibraryExcludeTypes, QStringList{u"flac"_s});
    waitForSuccessfulScan([&] { return ctx.library.refresh(*library); });
    EXPECT_TRUE(ctx.library.libraryTracks().empty());
    EXPECT_FALSE(ctx.library.trackForId(original.id()).isEnabled());

    ctx.settings.fileSet(Settings::Core::Internal::LibraryRestrictTypes, QStringList{});
    ctx.settings.fileSet(Settings::Core::Internal::LibraryExcludeTypes, QStringList{});
    waitForSuccessfulScan([&] { return ctx.library.rescan(*library); });
    EXPECT_EQ(ctx.library.libraryTracks().size(), 2);
    EXPECT_EQ(ctx.library.tracks().size(), 2);
    EXPECT_TRUE(ctx.library.trackForId(original.id()).isEnabled());
    EXPECT_TRUE(failed.empty());
}

TEST_F(UnifiedMusicLibraryTest, SourceExclusionsUseServerPathsAndStableIdentities)
{
    auto& ctx           = context();
    const auto registry = ctx.libraryManager.sourceRegistry();
    const auto source   = std::make_shared<TestCatalogue>();
    source->readPage    = [](std::stop_token) {
        LibrarySourcePage page{.finished = true, .authoritative = true};
        for(const auto& path : {u"Music/Album/a.flac"_s, u"Music/Albums/b.flac"_s, u"other.flac"_s, QString{}}) {
            Track track;
            track.setTitle(path.isEmpty() ? u"Unknown"_s : path);
            if(!path.isEmpty()) {
                track.setExtraProperty(QLatin1StringView{Constants::PlaybackSource::Path}, path);
            }
            page.entries.push_back({.id = QString::number(page.entries.size()), .track = track});
        }
        return Utils::makeReadyFuture(page);
    };
    ASSERT_TRUE(registry->registerProvider(&ctx.libraryManager, {u"pathtest"_s, u"Test"_s},
                                           [source](const auto&, const auto&) { return source; }));

    QSignalSpy finished{&ctx.library, &MusicLibrary::scanFinished};
    const auto added = registry->addSource(u"Test"_s, u"pathtest"_s, {}, {});
    ASSERT_TRUE(waitForCondition([&] { return added.isFinished() && !finished.empty(); }));

    const auto tracks = ctx.library.libraryTracks();
    ASSERT_EQ(tracks.size(), 4);

    LibraryExclusions exclusions;
    for(const auto& track : tracks) {
        if(track.title() == u"Music/Album/a.flac"_s) {
            exclusions.folders.emplace(LibraryExclusions::trackPath(track, true));
        }
        if(track.title() == u"other.flac"_s || track.title() == u"Unknown"_s) {
            EXPECT_TRUE(LibraryExclusions::trackPath(track, true).isEmpty());
            exclusions.files.emplace(LibraryExclusions::trackPath(track, false));
        }
    }
    EXPECT_TRUE(exclusions.folders.contains(u"Music/Album"_s));
    EXPECT_TRUE(exclusions.files.contains(u"other.flac"_s));

    const auto saved = ctx.libraryManager.setExclusions(added.result(), exclusions);
    ASSERT_TRUE(waitForCondition([&] { return saved.isFinished() && finished.size() == 2; }));
    ASSERT_TRUE(saved.result());
    ASSERT_EQ(ctx.library.libraryTracks().size(), 1);
    EXPECT_EQ(ctx.library.libraryTracks().front().title(), u"Music/Albums/b.flac"_s);

    const auto cleared = ctx.libraryManager.setExclusions(added.result(), {});
    ASSERT_TRUE(waitForCondition([&] { return cleared.isFinished() && finished.size() == 3; }));
    ASSERT_TRUE(cleared.result());
    EXPECT_EQ(ctx.library.libraryTracks().size(), 4);
    for(const auto& track : tracks) {
        EXPECT_EQ(ctx.library.trackForId(track.id()).libraryId(), added.result());
    }
}

TEST_F(UnifiedMusicLibraryTest, SourceConnectionKeepsSelectedLibrariesIndependent)
{
    auto& ctx           = context();
    auto& manager       = ctx.libraryManager;
    auto registry       = manager.sourceRegistry();
    const auto provider = u"testmulti"_s;
    ASSERT_TRUE(registry->registerProvider(&manager, {provider, u"Test"_s},
                                           [](const auto&, const auto&) { return std::make_shared<TestCatalogue>(); }));

    LibraryModel model{&manager};
    QSignalSpy finished{&ctx.library, &MusicLibrary::scanFinished};
    model.stageSources({{{}, provider, u"Home"_s, {}}, {}, {{u"Music"_s, u"1"_s, {}}, {u"Books"_s, u"2"_s, {}}}});
    model.processQueue();
    ASSERT_TRUE(waitForCondition([&] { return finished.size() == 2; }));

    const auto choices = model.setupContext(provider).connections;
    ASSERT_EQ(choices.size(), 1);
    EXPECT_EQ(choices.front().added, (std::set<QString>{u"1"_s, u"2"_s}));

    auto connection   = choices.front().connection;
    const auto tracks = ctx.library.libraryTracks();
    ASSERT_EQ(tracks.size(), 2);
    EXPECT_NE(tracks.front().filepath(), tracks.back().filepath());
    EXPECT_NE(tracks.front().libraryId(), tracks.back().libraryId());

    ctx.library.setActiveLibraryFilters(
        {{.name = u"Music"_s,
          .expression
          = u"%libraryname% IS Music AND %libraryprovider% IS testmulti AND %libraryconnection% IS Home"_s}});
    ASSERT_TRUE(waitForCondition([&] { return ctx.library.visibleLibraryTracks().size() == 1; }));
    const int id = ctx.library.visibleLibraryTracks().front().libraryId();
    ASSERT_TRUE(manager.sourceInfo(id));
    EXPECT_EQ(manager.sourceInfo(id)->remoteId, u"1"_s);
    const auto duplicate
        = registry->saveSources(connection, {{u"New"_s, u"3"_s, {}}, {u"Duplicate"_s, u"1"_s, {}}}, {});
    ASSERT_TRUE(waitForCondition([&] { return duplicate.isFinished(); }));
    EXPECT_TRUE(duplicate.result().empty());
    EXPECT_EQ(manager.allLibraries().size(), 2);

    const auto path    = manager.sourceInfo(id)->library.path;
    connection.name    = u"Office"_s;
    const auto updated = registry->saveSources(connection, {{u"Music"_s, u"1"_s, {{u"syncLoved"_s, true}}, id}}, {});
    ASSERT_TRUE(waitForCondition([&] { return updated.isFinished() && finished.size() == 4; }));
    ASSERT_EQ(updated.result(), std::vector<int>{id});

    const auto checkLibraries = [&] {
        ASSERT_EQ(manager.allLibraries().size(), 2);
        for(const auto& library : manager.allLibraries() | std::views::values) {
            EXPECT_EQ(library.providerId, provider);
            EXPECT_EQ(library.connectionName, connection.name);
        }
    };
    checkLibraries();
    manager.reset();
    checkLibraries();
    ASSERT_TRUE(manager.sourceInfo(id));
    EXPECT_EQ(manager.sourceInfo(id)->library.path, path);
    EXPECT_TRUE(manager.sourceInfo(id)->configuration.value(u"syncLoved"_s).toBool());
    ASSERT_TRUE(waitForCondition([&] { return ctx.library.visibleLibraryTracks().empty(); }));

    auto removed = manager.removeLibrary(id);
    ASSERT_TRUE(waitForCondition([&] { return removed.isFinished(); }));
    ASSERT_TRUE(removed.result());
    ASSERT_EQ(manager.allLibraries().size(), 1);

    const int sibling = manager.allLibraries().begin()->first;
    ASSERT_TRUE(manager.sourceInfo(sibling));
    EXPECT_EQ(manager.sourceInfo(sibling)->remoteId, u"2"_s);
    EXPECT_EQ(manager.sourceInfo(sibling)->connection, connection);

    removed = manager.removeLibrary(sibling, false);
    ASSERT_TRUE(waitForCondition([&] { return removed.isFinished(); }));
    ASSERT_TRUE(removed.result());

    manager.reset();
    ASSERT_EQ(registry->connections(provider).size(), 1);

    const auto reused = registry->saveSources(registry->connections(provider).front(), {{u"Live"_s, u"3"_s, {}}}, {});
    ASSERT_TRUE(waitForCondition([&] { return reused.isFinished() && finished.size() == 5; }));
    ASSERT_EQ(reused.result().size(), 1);

    removed = manager.removeLibrary(reused.result().front());
    ASSERT_TRUE(waitForCondition([&] { return removed.isFinished(); }));
    ASSERT_TRUE(removed.result());
    EXPECT_TRUE(registry->connections(provider).empty());
}

TEST_F(UnifiedMusicLibraryTest, ReaddingRemoteLibraryOnSameConnectionRestoresPlaylistTracks)
{
    auto& ctx           = context();
    auto& manager       = ctx.libraryManager;
    const auto registry = manager.sourceRegistry();
    const auto provider = u"restoretest"_s;
    ASSERT_TRUE(registry->registerProvider(&manager, {provider, u"Test"_s},
                                           [](const auto&, const auto&) { return std::make_shared<TestCatalogue>(); }));

    QSignalSpy finished{&ctx.library, &MusicLibrary::scanFinished};
    const auto added = registry->saveSources({{}, provider, u"Home"_s, {}}, {{u"Music"_s, u"1"_s, {}}}, {});
    ASSERT_TRUE(waitForCondition([&] { return added.isFinished() && finished.size() == 1; }));
    ASSERT_EQ(added.result().size(), 1);
    ASSERT_EQ(ctx.library.libraryTracks().size(), 1);
    const auto original = ctx.library.libraryTracks().front();
    auto* playlist      = ctx.playlistHandler.createPlaylist(u"Favourites"_s, {original});
    ASSERT_NE(playlist, nullptr);
    ctx.playlistHandler.savePlaylists();

    const auto removed = manager.removeLibrary(added.result().front(), false);
    ASSERT_TRUE(waitForCondition([&] { return removed.isFinished(); }));
    ASSERT_TRUE(removed.result());
    ASSERT_TRUE(waitForCondition([&] { return ctx.library.libraryTracks().empty(); }));
    ASSERT_EQ(ctx.library.tracks().size(), 1);
    EXPECT_FALSE(registry->item(original));

    manager.reset();
    const auto connections = registry->connections(provider);
    ASSERT_EQ(connections.size(), 1);
    const auto restored = registry->saveSources(connections.front(), {{u"Renamed"_s, u"1"_s, {}}}, {});
    ASSERT_TRUE(waitForCondition([&] { return restored.isFinished() && finished.size() == 2; }));
    ASSERT_EQ(restored.result().size(), 1);
    ASSERT_EQ(playlist->trackCount(), 1);
    EXPECT_EQ(playlist->tracks().front().id(), original.id());
    EXPECT_TRUE(registry->item(original));
    EXPECT_EQ(ctx.library.trackForId(original.id()).libraryId(), restored.result().front());
    EXPECT_EQ(ctx.library.tracks().size(), 1);
}

TEST_F(UnifiedMusicLibraryTest, SourceItemLookupRequiresAnActiveMatchingLibraryAndItemId)
{
    auto& ctx           = context();
    const auto registry = ctx.libraryManager.sourceRegistry();
    const auto source   = std::make_shared<TestCatalogue>();
    const auto factory  = [source](const auto&, const auto&) {
        return source;
    };
    ASSERT_TRUE(registry->registerProvider(&ctx.libraryManager, {u"itemtest"_s, u"Test"_s}, factory));
    ASSERT_TRUE(registry->registerProvider(&ctx.libraryManager, {u"otheritemtest"_s, u"Other"_s}, factory));

    QSignalSpy finished{&ctx.library, &MusicLibrary::scanFinished};
    const auto added = registry->addSource(u"Test"_s, u"itemtest"_s, {}, {});
    ASSERT_TRUE(waitForCondition([&] { return added.isFinished() && !finished.isEmpty(); }));

    const auto info = ctx.libraryManager.sourceInfo(added.result());
    ASSERT_TRUE(info);

    const QUrl root{info->library.path};
    EXPECT_EQ(registry->sourceForUrl(root).source, source);
    EXPECT_FALSE(registry->item(root));
    EXPECT_FALSE(registry->item(Track{}));

    const auto id  = u"folder/a %2F?#音"_s;
    const auto url = librarySourceUrl(u"itemtest"_s, info->uuid, id);
    Track track;
    track.setFilePath(url.toString(QUrl::FullyEncoded));
    const auto item = registry->item(track);
    ASSERT_TRUE(item);
    EXPECT_EQ(item->source, source);
    EXPECT_EQ(item->id, id);
    EXPECT_FALSE(registry->item(librarySourceUrl(u"otheritemtest"_s, info->uuid, id)));
    EXPECT_FALSE(registry->item(librarySourceUrl(u"itemtest"_s, u"missing"_s, id)));

    auto invalid{url};
    invalid.setQuery(u"query"_s);
    EXPECT_FALSE(registry->item(invalid));

    registry->cancelOperations();
    EXPECT_TRUE(item->cancellation.stop_requested());
    EXPECT_FALSE(registry->item(url));
    EXPECT_FALSE(registry->item(track));
}

TEST_F(UnifiedMusicLibraryTest, SourceHonoursWriteCapabilityAndPendingLovedChanges)
{
    auto& ctx     = context();
    auto registry = ctx.libraryManager.sourceRegistry();
    auto source   = std::make_shared<TestCatalogue>();
    ASSERT_TRUE(registry->registerProvider(&ctx.libraryManager, {u"testcatalogue"_s, u"Test"_s},
                                           [source](const auto&, const auto&) { return source; }));

    QSignalSpy finished{&ctx.library, &MusicLibrary::scanFinished};
    auto added = registry->addSource(u"Test"_s, u"testcatalogue"_s, {}, {});
    ASSERT_TRUE(waitForCondition([&] { return added.isFinished(); }));
    ASSERT_GT(added.result(), 0);
    ASSERT_FALSE(waitForSignal(finished).isEmpty());
    ASSERT_EQ(ctx.library.tracks().size(), 1);
    ASSERT_TRUE(waitForCondition([&] { return ctx.library.tracks().front().isLoved(); }));

    auto track = ctx.library.tracks().front();
    EXPECT_FALSE(source->pending);
    EXPECT_FALSE(ctx.audioLoader->canWriteMetadata(track));
    EXPECT_FALSE(ctx.audioLoader->writeTrackMetadata(track, AudioReader::Metadata));
    EXPECT_TRUE(source->writtenTitle.isEmpty());

    source->writable = true;
    track.setTitle(u"Edited"_s);
    EXPECT_TRUE(ctx.audioLoader->canWriteMetadata(track));
    EXPECT_TRUE(ctx.audioLoader->writeTrackMetadata(track, AudioReader::Metadata));
    EXPECT_EQ(source->writtenTitle, track.title());

    track.setLoved(false);
    ctx.library.updateTrackStats(track, Track::Stat::Loved);
    ASSERT_TRUE(waitForCondition([&] { return source->pending && !ctx.library.trackForId(track.id()).isLoved(); }));
    const auto refresh = [&] {
        return ctx.library.scanTracks({ctx.library.trackForId(track.id())});
    };
    waitForSuccessfulScan(refresh, ScanRequest::Tracks);
    EXPECT_FALSE(ctx.library.trackForId(track.id()).isLoved());
    source->pending = false;
    waitForSuccessfulScan(refresh, ScanRequest::Tracks);
    EXPECT_TRUE(waitForCondition([&] { return ctx.library.trackForId(track.id()).isLoved(); }));
    EXPECT_FALSE(source->pending);
}

class MetadataOverrideTest : public UnifiedMusicLibraryTest
{
protected:
    void SetUp() override
    {
        UnifiedMusicLibraryTest::SetUp();
        if(HasFatalFailure()) {
            return;
        }

        auto& ctx     = context();
        auto registry = ctx.libraryManager.sourceRegistry();
        ASSERT_TRUE(registry->registerProvider(&ctx.libraryManager, {u"testcatalogue"_s, u"Test"_s},
                                               [source = m_source](const auto&, const auto&) { return source; }));

        QSignalSpy finished{&ctx.library, &MusicLibrary::scanFinished};
        auto added = registry->addSource(u"Test"_s, u"testcatalogue"_s, {}, {});
        ASSERT_TRUE(waitForCondition([&] { return added.isFinished(); }));
        ASSERT_GT(added.result(), 0);
        ASSERT_FALSE(waitForSignal(finished).isEmpty());
        ASSERT_EQ(ctx.library.tracks().size(), 1);
        m_track = ctx.library.tracks().front();
    }

    void save()
    {
        auto& library = context().library;
        QSignalSpy changed{&library, &MusicLibrary::tracksMetadataChanged};
        const auto request = library.writeTrackMetadata({m_track});
        ASSERT_TRUE(waitForCondition([&] { return request.finished.isFinished(); }));
        ASSERT_EQ(request.finished.result().succeeded, 1);
        ASSERT_FALSE(waitForSignal(changed).isEmpty());
        m_track = library.trackForId(m_track.id());
    }

    std::shared_ptr<TestCatalogue> m_source{std::make_shared<TestCatalogue>()};
    Track m_track;
};

TEST_F(MetadataOverrideTest, ReadOnlySourceStoresEditsLocallyWithoutChangingStatisticsKey)
{
    EXPECT_EQ(context().audioLoader->metadataEditDestination(m_track), MetadataEditDestination::Database);
    const auto originalKey = m_track.statisticsKey();
    m_track.setTitle(u"Local"_s);
    ASSERT_NO_FATAL_FAILURE(save());

    EXPECT_EQ(m_track.title(), u"Local"_s);
    EXPECT_EQ(m_track.statisticsKey(), originalKey);
    EXPECT_TRUE(m_source->writtenTitle.isEmpty());
    const auto originals = MetadataOverrides::originalValues(m_track);
    ASSERT_TRUE(originals.contains(u"TITLE"_s));
    EXPECT_EQ(originals.at(u"TITLE"_s), QStringList{u"Track"_s});
}

TEST_F(MetadataOverrideTest, ReloadPreservesOverridesAndRestoresLatestSourceValues)
{
    m_track.setTitle({});
    m_track.setArtists({u"A"_s, u"B"_s});
    m_track.replaceExtraTag(u"CUSTOM"_s, u"Local"_s);
    m_track.setRGTrackGain(-6.25F);
    m_track.setRGTrackPeak(0.9876543F);
    m_track.setRGAlbumGain(0.0F);
    m_track.setRGAlbumPeak(1.1F);
    ASSERT_NO_FATAL_FAILURE(save());

    auto& upstream = m_source->reloadPage.entries.front().track;
    upstream.setTitle(u"Updated"_s);
    upstream.setAlbum(u"Album"_s);
    upstream.setArtists({u"Artist"_s});
    upstream.setRGTrackGain(-3.5F);
    upstream.setRGTrackPeak(0.8765432F);
    waitForSuccessfulScan([&] { return context().library.scanTracks({m_track}); }, ScanRequest::Tracks);
    m_track = context().library.trackForId(m_track.id());
    EXPECT_TRUE(m_track.title().isEmpty());
    EXPECT_EQ(m_track.album(), u"Album"_s);
    EXPECT_EQ(m_track.artists(), (QStringList{u"A"_s, u"B"_s}));
    EXPECT_EQ(m_track.extraTag(u"CUSTOM"_s), QStringList{u"Local"_s});

    EXPECT_EQ(m_track.rgTrackGain(), -6.25F);
    EXPECT_EQ(m_track.rgTrackPeak(), 0.9876543F);
    EXPECT_EQ(m_track.rgAlbumGain(), 0.0F);
    EXPECT_EQ(m_track.rgAlbumPeak(), 1.1F);

    m_track.clearRGInfo();
    ASSERT_NO_FATAL_FAILURE(save());
    EXPECT_FALSE(m_track.hasRGInfo());
    ASSERT_TRUE(MetadataOverrides::hasReplayGain(m_track));
    ASSERT_TRUE(MetadataOverrides::restoreReplayGain(m_track));
    ASSERT_NO_FATAL_FAILURE(save());
    EXPECT_EQ(m_track.rgTrackGain(), upstream.rgTrackGain());
    EXPECT_EQ(m_track.rgTrackPeak(), upstream.rgTrackPeak());
    EXPECT_FALSE(m_track.hasAlbumGain());
    EXPECT_FALSE(m_track.hasAlbumPeak());
    EXPECT_FALSE(MetadataOverrides::hasReplayGain(m_track));

    ASSERT_TRUE(MetadataOverrides::restore(m_track, u"TITLE"_s));
    ASSERT_TRUE(MetadataOverrides::restore(m_track, u"ARTIST"_s));
    ASSERT_TRUE(MetadataOverrides::restore(m_track, u"CUSTOM"_s));
    ASSERT_NO_FATAL_FAILURE(save());
    EXPECT_EQ(m_track.title(), u"Updated"_s);
    EXPECT_EQ(m_track.artists(), QStringList{u"Artist"_s});
    EXPECT_FALSE(m_track.hasExtraTag(u"CUSTOM"_s));
    EXPECT_TRUE(MetadataOverrides::originalValues(m_track).empty());
}

TEST_F(MetadataOverrideTest, WritableSourceResumesWritesOnlyAfterLastOverrideIsRestored)
{
    m_track.setTitle(u"Local"_s);
    m_track.setAlbum(u"Local album"_s);
    ASSERT_NO_FATAL_FAILURE(save());

    m_source->writable = true;
    EXPECT_EQ(context().audioLoader->metadataEditDestination(m_track), MetadataEditDestination::Database);
    ASSERT_TRUE(MetadataOverrides::restore(m_track, u"title"_s));
    ASSERT_NO_FATAL_FAILURE(save());
    EXPECT_EQ(m_track.title(), u"Track"_s);
    EXPECT_EQ(m_track.album(), u"Local album"_s);
    EXPECT_FALSE(MetadataOverrides::restore(m_track, u"TITLE"_s));
    EXPECT_EQ(context().audioLoader->metadataEditDestination(m_track), MetadataEditDestination::Database);
    EXPECT_TRUE(m_source->writtenTitle.isEmpty());

    ASSERT_TRUE(MetadataOverrides::restore(m_track, u"ALBUM"_s));
    ASSERT_NO_FATAL_FAILURE(save());
    EXPECT_TRUE(m_track.album().isEmpty());
    EXPECT_TRUE(m_source->writtenTitle.isEmpty());
    EXPECT_EQ(context().audioLoader->metadataEditDestination(m_track), MetadataEditDestination::LibrarySource);
}

TEST_F(UnifiedMusicLibraryTest, SourceRatingsRespectGranularityAndIndependentPendingChanges)
{
    auto& ctx              = context();
    const auto registry    = ctx.libraryManager.sourceRegistry();
    const auto source      = std::make_shared<TestCatalogue>();
    source->ratingsEnabled = true;
    source->readPage       = [](std::stop_token) {
        auto page                   = TestCatalogue::page();
        page.entries.front().rating = 0.6F;
        return Utils::makeReadyFuture(std::move(page));
    };
    ASSERT_TRUE(registry->registerProvider(&ctx.libraryManager, {u"ratingtest"_s, u"Test"_s},
                                           [source](const auto&, const auto&) { return source; }));
    QSignalSpy finished{&ctx.library, &MusicLibrary::scanFinished};
    const auto added = registry->addSource(u"Test"_s, u"ratingtest"_s, {}, {});
    ASSERT_TRUE(waitForCondition([&] { return added.isFinished() && !finished.empty(); }));
    ASSERT_EQ(ctx.library.tracks().size(), 1);
    const int id       = ctx.library.tracks().front().id();
    const auto current = [&] {
        return ctx.library.trackForId(id);
    };
    ASSERT_TRUE(waitForCondition([&] { return current().ratingStars() == 6 && current().isLoved(); }));
    EXPECT_FALSE(source->pendingRating);
    EXPECT_FALSE(source->pending);
    const Track local{u"/tmp/local.flac"_s};
    EXPECT_EQ(ctx.library.ratingSteps(local), 10);
    EXPECT_EQ(ctx.library.ratingSteps(current()), 5);
    EXPECT_EQ(ctx.library.ratingSteps(TrackList{local, current()}), 5);

    auto track = current();
    track.setRatingStars(7);
    track.setLoved(false);
    ctx.library.updateTrackStats(track, Track::Stat::Rating | Track::Stat::Loved);
    ASSERT_TRUE(source->pendingRating);
    EXPECT_FLOAT_EQ(*source->pendingRating, 0.8F);
    ASSERT_TRUE(waitForCondition([&] { return current().ratingStars() == 8 && !current().isLoved(); }));

    const auto info = ctx.libraryManager.libraryInfo(added.result());
    ASSERT_TRUE(info);
    const auto refresh = [&] {
        return ctx.library.rescan(*info);
    };
    source->pending = false;
    waitForSuccessfulScan(refresh);
    ASSERT_TRUE(waitForCondition([&] { return current().isLoved(); }));
    EXPECT_EQ(current().ratingStars(), 8);

    source->pendingRating.reset();
    waitForSuccessfulScan([&] { return ctx.library.scanTracks({current()}); }, ScanRequest::Tracks);
    EXPECT_EQ(current().ratingStars(), 8);
    source->readPage = [](std::stop_token) {
        auto page                   = TestCatalogue::page();
        page.entries.front().rating = -1.0F;
        return Utils::makeReadyFuture(std::move(page));
    };
    waitForSuccessfulScan(refresh);
    ASSERT_TRUE(waitForCondition([&] { return current().rating() < 0; }));
    EXPECT_FALSE(source->pendingRating);

    source->ratingsWritable = false;
    EXPECT_EQ(ctx.library.ratingSteps(current()), 0);
    ctx.library.updateTrackStats(track, Track::Stat::Rating);
    EXPECT_FALSE(source->pendingRating);
    source->ratingsEnabled = false;
    EXPECT_EQ(ctx.library.ratingSteps(current()), 10);
    ctx.library.updateTrackStats(track, Track::Stat::Rating);
    ASSERT_TRUE(waitForCondition([&] { return current().ratingStars() == 7; }));
    EXPECT_FALSE(source->pendingRating);
}

TEST_F(UnifiedMusicLibraryTest, SourcePlaybackStatisticsMergeIndependentlyOnRescanAndReload)
{
    auto& ctx               = context();
    const auto registry     = ctx.libraryManager.sourceRegistry();
    const auto source       = std::make_shared<TestCatalogue>();
    const auto playbackPage = [](int count, uint64_t lastPlayed) {
        auto page   = TestCatalogue::page();
        auto& entry = page.entries.front();
        entry.loved.reset();
        entry.track.setPlayCount(count);
        entry.track.setLastPlayed(lastPlayed);
        return page;
    };
    source->readPage = [playbackPage](std::stop_token) {
        return Utils::makeReadyFuture(playbackPage(5, 2000));
    };
    ASSERT_TRUE(registry->registerProvider(&ctx.libraryManager, {u"playbacktest"_s, u"Test"_s},
                                           [source](const auto&, const auto&) { return source; }));

    QSignalSpy finished{&ctx.library, &MusicLibrary::scanFinished};
    const auto added = registry->addSource(u"Test"_s, u"playbacktest"_s, {}, {});
    ASSERT_TRUE(waitForCondition([&] { return added.isFinished() && !finished.empty(); }));
    const auto info = ctx.libraryManager.libraryInfo(added.result());
    ASSERT_TRUE(info);
    ASSERT_EQ(ctx.library.tracks().size(), 1);
    auto track         = ctx.library.tracks().front();
    const auto current = [&] {
        return ctx.library.trackForId(track.id());
    };
    EXPECT_EQ(track.playCount(), 5);
    EXPECT_EQ(track.lastPlayed(), 2000U);
    EXPECT_EQ(track.firstPlayed(), 0U);

    track.setFirstPlayed(1000);
    track.setLastPlayed(3000);
    track.setPlayCount(6);
    ctx.library.updateTrackStats(track, Track::Stat::Playcount);
    ASSERT_TRUE(waitForCondition([&] { return current().playCount() == 6; }));

    EXPECT_FALSE(source->writtenPlayback);

    const auto rescan = [&] {
        return ctx.library.rescan(*info);
    };
    waitForSuccessfulScan(rescan);
    EXPECT_EQ(current().playCount(), 6);
    EXPECT_EQ(current().lastPlayed(), 3000U);
    EXPECT_EQ(current().firstPlayed(), 1000U);

    ctx.settings.set<Settings::Core::OverwritePlaycountOnReload>(true);
    source->reloadPage = playbackPage(4, 4000);
    waitForSuccessfulScan([&] { return ctx.library.scanTracks({current()}); }, ScanRequest::Tracks);
    EXPECT_EQ(current().playCount(), 6);
    EXPECT_EQ(current().lastPlayed(), 4000U);
    EXPECT_EQ(current().firstPlayed(), 1000U);

    source->readPage = [playbackPage](std::stop_token) {
        return Utils::makeReadyFuture(playbackPage(8, 2500));
    };
    waitForSuccessfulScan(rescan);
    EXPECT_EQ(current().playCount(), 8);
    EXPECT_EQ(current().lastPlayed(), 4000U);
    EXPECT_EQ(current().firstPlayed(), 1000U);

    source->syncPlayback = true;
    track                = current();
    track.setPlayCount(9);
    track.setLastPlayed(5000);
    ctx.library.updateTrackStats(track, Track::Stat::Playcount);
    ASSERT_TRUE(source->writtenPlayback);
    EXPECT_EQ(source->writtenPlayback->playCount(), 9);
    EXPECT_EQ(source->writtenPlayback->lastPlayed(), 5000U);
    ASSERT_TRUE(waitForCondition([&] { return current().playCount() == 9; }));
}

TEST_F(UnifiedMusicLibraryTest, SourceWaitsForBatchPublicationBeforeRequestingAnotherPage)
{
    auto& ctx     = context();
    auto registry = ctx.libraryManager.sourceRegistry();
    auto source   = std::make_shared<TestCatalogue>();
    std::atomic_int applied{0};
    QObject guard;
    QObject::connect(&ctx.library, &MusicLibrary::scanApplyCompleted, &guard, [&](int) { ++applied; });
    source->readPage = [&, first = true](std::stop_token) mutable {
        if(!std::exchange(first, false)) {
            EXPECT_EQ(applied.load(), 3);
            return Utils::makeReadyFuture(LibrarySourcePage{.finished = true, .authoritative = true});
        }
        LibrarySourcePage page{.continuation = u"more"_s};
        TestCatalogue::fillPage(page);
        return Utils::makeReadyFuture(std::move(page));
    };
    ASSERT_TRUE(registry->registerProvider(&ctx.libraryManager, {u"batchcatalogue"_s, u"Batch"_s},
                                           [source](const auto&, const auto&) { return source; }));

    QSignalSpy finished{&ctx.library, &MusicLibrary::scanFinished};
    const auto added = registry->addSource(u"Batch"_s, u"batchcatalogue"_s, {}, {});
    ASSERT_FALSE(waitForSignal(finished).isEmpty());
    EXPECT_GT(added.result(), 0);
    EXPECT_EQ(ctx.library.tracks().size(), 501);
    EXPECT_EQ(applied.load(), 3);
}

TEST_F(UnifiedMusicLibraryTest, StatisticsWaitForSourcePublicationAndResumeQueuedScans)
{
    auto& ctx           = context();
    const auto registry = ctx.libraryManager.sourceRegistry();
    auto source         = std::make_shared<TestCatalogue>();
    QPromise<LibrarySourcePage> pending;
    pending.start();
    std::atomic_int reads{0};
    source->readPage = [&](std::stop_token) {
        if(++reads == 1) {
            return pending.future();
        }
        return Utils::makeReadyFuture(TestCatalogue::page());
    };
    ASSERT_TRUE(registry->registerProvider(&ctx.libraryManager, {u"statscatalogue"_s, u"Test"_s},
                                           [source](const auto&, const auto&) { return source; }));

    QSignalSpy scanned{&ctx.library, &MusicLibrary::scanFinished};
    const auto added = registry->addSource(u"Statistics"_s, u"statscatalogue"_s, {}, {});
    ASSERT_TRUE(waitForCondition([&] { return added.isFinished() && reads.load() == 1; }));

    const auto info = ctx.libraryManager.libraryInfo(added.result());
    ASSERT_TRUE(info);

    const auto maintenance = ctx.library.managePlaybackStatistics({});
    EXPECT_FALSE(maintenance.isFinished());

    pending.addResult(TestCatalogue::page());
    pending.finish();
    ASSERT_TRUE(waitForCondition([&] { return !scanned.isEmpty(); }));
    ASSERT_EQ(ctx.library.libraryTracks().size(), 1);
    ASSERT_GE(ctx.library.rescan(*info).id, 0);
    ASSERT_TRUE(waitForCondition([&] { return maintenance.isFinished() && scanned.size() == 2; }));
    EXPECT_TRUE(maintenance.result().error.isEmpty());
    EXPECT_EQ(reads.load(), 2);
}

TEST_F(UnifiedMusicLibraryTest, SourceChangeCancelsPendingPageAndIgnoresLateResults)
{
    auto& ctx     = context();
    auto registry = ctx.libraryManager.sourceRegistry();
    auto source   = std::make_shared<TestCatalogue>();
    QPromise<LibrarySourcePage> pending;
    pending.start();
    std::stop_token pageToken;
    std::atomic_bool started{false};
    source->readPage = [&](std::stop_token token) {
        pageToken   = token;
        auto future = pending.future();
        started.store(true);
        return future;
    };
    ASSERT_TRUE(registry->registerProvider(
        &ctx.libraryManager, {u"slowcatalogue"_s, u"Slow"_s}, [source](const auto& info, const auto&) {
            return info.configuration.isEmpty() ? source : std::make_shared<TestCatalogue>();
        }));

    QSignalSpy finished{&ctx.library, &MusicLibrary::scanFinished};
    const auto added = registry->addSource(u"Slow"_s, u"slowcatalogue"_s, {}, {});
    ASSERT_TRUE(waitForCondition([&] { return started.load() && added.isFinished(); }));

    const auto id      = added.result();
    const auto updated = registry->updateSource(id, u"Replacement"_s, {{u"changed"_s, true}}, {});
    EXPECT_TRUE(pageToken.stop_requested());
    ASSERT_TRUE(waitForCondition([&] { return updated.isFinished() && finished.size() == 2; }));
    ASSERT_TRUE(updated.result());
    EXPECT_TRUE(finished.front().back().toBool());
    EXPECT_FALSE(finished.back().back().toBool());

    pending.addResult(LibrarySourcePage{.finished = true, .authoritative = true});
    pending.finish();
    ASSERT_EQ(ctx.library.tracks().size(), 1);

    const auto removed = ctx.libraryManager.removeLibrary(id);
    ASSERT_TRUE(waitForCondition([&] { return removed.isFinished(); }));
    EXPECT_TRUE(removed.result());
    EXPECT_FALSE(ctx.libraryManager.hasLibrary(id));
    EXPECT_EQ(finished.size(), 2);
}

TEST_F(UnifiedMusicLibraryTest, SourceRemovalDuringBatchCommitCancelsRemainingWrites)
{
    auto& ctx        = context();
    auto registry    = ctx.libraryManager.sourceRegistry();
    auto source      = std::make_shared<TestCatalogue>();
    source->readPage = [](std::stop_token) {
        LibrarySourcePage page{.finished = true, .authoritative = true};
        TestCatalogue::fillPage(page);
        return Utils::makeReadyFuture(std::move(page));
    };
    ASSERT_TRUE(registry->registerProvider(&ctx.libraryManager, {u"removedcatalogue"_s, u"Remove"_s},
                                           [source](const auto&, const auto&) { return source; }));

    QSignalSpy finished{&ctx.library, &MusicLibrary::scanFinished};
    std::optional<QFuture<bool>> removed;
    QObject guard;
    QObject::connect(&ctx.library, &MusicLibrary::tracksAdded, &guard, [&](const TrackList& tracks) {
        if(!removed && !tracks.empty()) {
            removed = ctx.libraryManager.removeLibrary(tracks.front().libraryId());
        }
    });
    auto added = registry->addSource(u"Remove"_s, u"removedcatalogue"_s, {}, {});
    ASSERT_TRUE(waitForCondition([&] { return removed && removed->isFinished(); }));
    EXPECT_TRUE(removed->result());
    EXPECT_FALSE(ctx.libraryManager.hasLibrary(added.result()));
    ASSERT_EQ(finished.size(), 1);
    EXPECT_TRUE(finished.front().back().toBool());
    EXPECT_TRUE(waitForCondition([&] { return activeTrackTitles(ctx.library.tracks()).isEmpty(); }));
}

TEST_F(UnifiedMusicLibraryTest, SourceShutdownReleasesScannerWithoutCompletingThePage)
{
    auto& ctx     = context();
    auto registry = ctx.libraryManager.sourceRegistry();
    auto source   = std::make_shared<TestCatalogue>();
    QPromise<LibrarySourcePage> pending;
    pending.start();
    std::atomic_bool started{false};
    std::stop_token pageToken;
    source->readPage = [&](std::stop_token token) {
        pageToken   = token;
        auto future = pending.future();
        started.store(true);
        return future;
    };
    ASSERT_TRUE(registry->registerProvider(&ctx.libraryManager, {u"closingcatalogue"_s, u"Closing"_s},
                                           [source](const auto&, const auto&) { return source; }));

    const auto added = registry->addSource(u"Closing"_s, u"closingcatalogue"_s, {}, {});
    ASSERT_TRUE(waitForCondition([&] { return started.load() && added.isFinished(); }));
    registry->cancelOperations();
    ctx.library.shutdownSources();
    ctx.library.finishDatabaseWork();
    registry->shutdown();
    EXPECT_TRUE(pageToken.stop_requested());
    pending.finish();
}

TEST_F(UnifiedMusicLibraryTest, ScanForChangesMakesTracksVisibleBeforeScanFinished)
{
    createTrackFile(u"initial_track.mp3"_s, u"Initial"_s);

    const LibraryInfo libraryInfo = addLibrary(u"Refresh Visibility"_s);
    ASSERT_GE(libraryInfo.id, 0);

    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });
    ASSERT_EQ(context().library.tracks().size(), 1);

    createTrackFile(u"new_track.mp3"_s, u"Added Later"_s);

    QSignalSpy summarySpy{&context().library, &MusicLibrary::scanSummary};
    QSignalSpy finishedSpy{&context().library, &MusicLibrary::scanFinished};

    const ScanRequest request       = context().library.refresh(libraryInfo);
    const QVariantList finishedArgs = waitForSignal(finishedSpy);
    const int tracksAtFinish        = static_cast<int>(context().library.tracks().size());
    const QVariantList summaryArgs  = waitForSignal(summarySpy);

    expectFinishedSignal(finishedArgs, request.id, ScanRequest::Library);
    expectSummarySignal(summaryArgs, request.id, ScanRequest::Library, {.added = 1, .updated = 0, .removed = 0});

    EXPECT_EQ(tracksAtFinish, 2);
    EXPECT_EQ(context().library.tracks().size(), 2);
    EXPECT_EQ(sortedTrackTitles(context().library.tracks()), (QStringList{u"Added Later"_s, u"Initial"_s}));
}

TEST_F(UnifiedMusicLibraryTest, ExcludingArchiveTypeRemovesPreviouslyIndexedEntries)
{
    const QString archivePath = context().tempDir.filePath(u"album.zip"_s);
    writeFile(archivePath, "archive");
    context().archiveReaderState->entries.emplace(u"track.mp3"_s, "track");

    const LibraryInfo libraryInfo = addLibrary(u"Archive Exclusion"_s);
    ASSERT_GE(libraryInfo.id, 0);

    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });
    ASSERT_EQ(context().library.tracks().size(), 1);
    EXPECT_TRUE(context().library.tracks().front().isInArchive());

    context().settings.fileSet(Settings::Core::Internal::LibraryExcludeTypes, QStringList{u"zip"_s});

    QSignalSpy summarySpy{&context().library, &MusicLibrary::scanSummary};
    QSignalSpy finishedSpy{&context().library, &MusicLibrary::scanFinished};

    const ScanRequest request       = context().library.rescan(libraryInfo);
    const QVariantList finishedArgs = waitForSignal(finishedSpy);
    const QVariantList summaryArgs  = waitForSignal(summarySpy);

    expectFinishedSignal(finishedArgs, request.id, ScanRequest::Library);
    expectSummarySignal(summaryArgs, request.id, ScanRequest::Library, {.added = 0, .updated = 0, .removed = 1});
    ASSERT_EQ(context().library.tracks().size(), 1);
    EXPECT_FALSE(context().library.tracks().front().isInLibrary());
    EXPECT_FALSE(context().library.tracks().front().isEnabled());
    EXPECT_TRUE(QFileInfo::exists(archivePath));
}

TEST_F(UnifiedMusicLibraryTest, RemovingCueEntryRemovesOnlyStaleTrack)
{
    createTrackFile(u"album.mp3"_s, u"Backing File"_s);
    const QString cuePath = context().tempDir.filePath(u"album.cue"_s);
    writeFile(cuePath, "FILE \"album.mp3\" MP3\n"
                       "  TRACK 01 AUDIO\n"
                       "    TITLE \"Cue One\"\n"
                       "    INDEX 01 00:00:00\n"
                       "  TRACK 02 AUDIO\n"
                       "    TITLE \"Cue Two\"\n"
                       "    INDEX 01 01:00:00\n");
    context().playlistLoader->addParser(std::make_unique<CueParser>());
    context().settings.fileSet(Settings::Core::Internal::LibraryExcludeTypes, QStringList{});

    const LibraryInfo libraryInfo = addLibrary(u"Changed CUE"_s);
    ASSERT_GE(libraryInfo.id, 0);

    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });
    ASSERT_EQ(activeTrackTitles(context().library.tracks()), (QStringList{u"Cue One"_s, u"Cue Two"_s}));

    writeFile(cuePath, "FILE \"album.mp3\" MP3\n"
                       "  TRACK 01 AUDIO\n"
                       "    TITLE \"Cue One\"\n"
                       "    INDEX 01 00:00:00\n");

    QSignalSpy summarySpy{&context().library, &MusicLibrary::scanSummary};
    QSignalSpy finishedSpy{&context().library, &MusicLibrary::scanFinished};

    const ScanRequest request       = context().library.rescan(libraryInfo);
    const QVariantList finishedArgs = waitForSignal(finishedSpy);
    const QVariantList summaryArgs  = waitForSignal(summarySpy);

    expectFinishedSignal(finishedArgs, request.id, ScanRequest::Library);
    expectSummarySignal(summaryArgs, request.id, ScanRequest::Library, {.added = 0, .updated = 1, .removed = 1});
    EXPECT_EQ(activeTrackTitles(context().library.tracks()), (QStringList{u"Backing File"_s}));
}

TEST_F(UnifiedMusicLibraryTest, PartialCueCoverageKeepsFileAlbumsAndUncoveredTracks)
{
    const auto covered   = createTrackFile(u"covered.mp3"_s, u"Covered"_s);
    const auto uncovered = createTrackFile(u"uncovered.mp3"_s, u"Uncovered"_s);
    writeFile(context().tempDir.filePath(u"album.cue"_s),
              "TITLE \"Different CUE Album\"\nFILE \"covered.mp3\" MP3\n"
              "  TRACK 01 AUDIO\n    TITLE \"CUE title\"\n    INDEX 01 00:00:00\n");
    context().playlistLoader->addParser(std::make_unique<CueParser>());
    context().settings.fileSet(Settings::Core::Internal::LibraryExcludeTypes, QStringList{u"cue"_s});
    const auto libraryInfo = addLibrary(u"Partial CUE coverage"_s);
    ASSERT_GT(libraryInfo.id, 0);
    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });
    const auto before = context().library.libraryTracks();
    ASSERT_EQ(before.size(), 2);
    context().settings.fileSet(Settings::Core::Internal::LibraryExcludeTypes, QStringList{});
    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });

    const auto tracks = context().library.libraryTracks();
    ASSERT_EQ(tracks.size(), 2);
    EXPECT_EQ(context().library.tracks().size(), 2);
    for(const auto& track : tracks) {
        EXPECT_EQ(track.album(), u"Library Test Album"_s);
        EXPECT_EQ(track.hasCue(), track.filepath() == covered);
        const auto existing = std::ranges::find(before, track.filepath(), &Track::filepath);
        ASSERT_NE(existing, before.end());
        EXPECT_EQ(track.id(), existing->id());
    }
    EXPECT_TRUE(
        std::ranges::any_of(tracks, [&uncovered](const Track& track) { return track.filepath() == uncovered; }));
}

TEST_F(UnifiedMusicLibraryTest, MalformedCueDoesNotKeepPreviouslyIndexedCueTracksActive)
{
    context().settings.set<Settings::Core::LibrarySortScript>(u"%title%"_s);
    createTrackFile(u"album.mp3"_s, u"Backing File"_s);
    const QString cuePath = context().tempDir.filePath(u"album.cue"_s);
    writeFile(cuePath, "FILE \"album.mp3\" MP3\n"
                       "  TRACK 01 AUDIO\n    TITLE \"Zulu\"\n    INDEX 01 00:00:00\n"
                       "  TRACK 02 AUDIO\n    TITLE \"Alpha\"\n    INDEX 01 00:02:00\n");
    context().playlistLoader->addParser(std::make_unique<CueParser>());
    context().settings.fileSet(Settings::Core::Internal::LibraryExcludeTypes, QStringList{});
    const auto libraryInfo = addLibrary(u"Malformed CUE"_s);
    ASSERT_GT(libraryInfo.id, 0);
    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });
    ASSERT_EQ(context().library.libraryTracks().size(), 2);
    ASSERT_EQ(context().library.libraryTracks().front().offset(), 2000);
    const QSignalSpy failedSpy{&context().library, &MusicLibrary::scanFailed};

    writeFile(cuePath, "FILE \"album.mp3\" MP3\n  TRACK 01 AUDIO\n    INDEX 01 invalid\n");
    waitForSuccessfulScan([&] { return context().library.refresh(libraryInfo); });

    EXPECT_TRUE(failedSpy.isEmpty());
    const auto tracks = context().library.libraryTracks();
    ASSERT_EQ(tracks.size(), 1);
    EXPECT_FALSE(tracks.front().hasCue());
    EXPECT_EQ(tracks.front().title(), u"Backing File"_s);
}

TEST_F(UnifiedMusicLibraryTest, MissingCueTargetDoesNotKeepPreviouslyIndexedCueTracksActive)
{
    const auto audioPath  = createTrackFile(u"album.mp3"_s, u"Backing File"_s);
    const QString cuePath = context().tempDir.filePath(u"album.cue"_s);
    writeFile(cuePath, "FILE \"album.mp3\" MP3\n"
                       "  TRACK 01 AUDIO\n    TITLE \"Cue One\"\n    INDEX 01 00:00:00\n"
                       "  TRACK 02 AUDIO\n    TITLE \"Cue Two\"\n    INDEX 01 00:02:00\n");
    context().playlistLoader->addParser(std::make_unique<CueParser>());
    context().settings.fileSet(Settings::Core::Internal::LibraryExcludeTypes, QStringList{});
    context().settings.set<Settings::Core::PlaylistSkipMissing>(true);
    const auto libraryInfo = addLibrary(u"Missing CUE target"_s);
    ASSERT_GT(libraryInfo.id, 0);
    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });
    ASSERT_EQ(context().library.libraryTracks().size(), 2);

    ASSERT_TRUE(QFile::remove(audioPath));
    waitForSuccessfulScan([&] { return context().library.refresh(libraryInfo); });

    EXPECT_TRUE(context().library.libraryTracks().empty());
    EXPECT_TRUE(activeTrackTitles(context().library.tracks()).empty());

    DbQuery stored{DbConnectionProvider{context().dbPool}.db(),
                   u"SELECT COUNT(*) FROM Tracks WHERE FilePath = :path AND LibraryID = :library"_s};
    stored.bindValue(u":path"_s, audioPath);
    stored.bindValue(u":library"_s, libraryInfo.id);
    ASSERT_TRUE(stored.exec());
    ASSERT_TRUE(stored.next());
    EXPECT_EQ(stored.value(0).toInt(), 0);
}

TEST_F(UnifiedMusicLibraryTest, MultipleScanUpdatesCommitInOrder)
{
    constexpr int TrackCount = 300;

    for(int i = 0; i < TrackCount; ++i) {
        const QString fileName = u"track_%1.mp3"_s.arg(i, 3, 10, QChar{u'0'});
        createTrackFile(fileName, u"Track %1"_s.arg(i));
    }

    const LibraryInfo libraryInfo = addLibrary(u"Batch Commit Order"_s);
    ASSERT_GE(libraryInfo.id, 0);

    QSignalSpy applySpy{&context().library, &MusicLibrary::scanApplyCompleted};
    QSignalSpy summarySpy{&context().library, &MusicLibrary::scanSummary};
    QSignalSpy finishedSpy{&context().library, &MusicLibrary::scanFinished};

    const ScanRequest request = context().library.rescan(libraryInfo);
    ASSERT_TRUE(waitForCondition([&] { return applySpy.count() >= 2; }));

    const QVariantList finishedArgs = waitForSignal(finishedSpy);
    const int tracksAtFinish        = static_cast<int>(context().library.tracks().size());
    const QVariantList summaryArgs  = waitForSignal(summarySpy);

    for(int i{0}; i < applySpy.count(); ++i) {
        const QVariantList& applyArgs = applySpy.at(i);
        ASSERT_EQ(applyArgs.size(), 1);
        EXPECT_EQ(applyArgs.at(0).toInt(), request.id);
    }

    expectFinishedSignal(finishedArgs, request.id, ScanRequest::Library);
    expectSummarySignal(summaryArgs, request.id, ScanRequest::Library,
                        {.added = TrackCount, .updated = 0, .removed = 0});

    EXPECT_EQ(summarySpy.count(), 0);
    EXPECT_EQ(finishedSpy.count(), 0);
    EXPECT_EQ(tracksAtFinish, TrackCount);
    EXPECT_EQ(static_cast<int>(context().library.tracks().size()), TrackCount);
    EXPECT_EQ(applySpy.count(), 2);
}

TEST_F(UnifiedMusicLibraryTest, TrackRescanUpdatesMetadataBeforeScanFinished)
{
    const QString filePath = createTrackFile(u"single_track.mp3"_s, u"Before"_s);

    const LibraryInfo libraryInfo = addLibrary(u"Rescan Metadata"_s);
    ASSERT_GE(libraryInfo.id, 0);

    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });
    ASSERT_EQ(context().library.tracks().size(), 1);

    const Track existingTrack = context().library.tracks().front();
    ASSERT_TRUE(existingTrack.isValid());
    ASSERT_EQ(existingTrack.title(), u"Before"_s);

    context().readerState->setTitle(filePath, u"After"_s);

    QSignalSpy summarySpy{&context().library, &MusicLibrary::scanSummary};
    QSignalSpy finishedSpy{&context().library, &MusicLibrary::scanFinished};

    const ScanRequest request       = context().library.scanTracks({existingTrack});
    const QVariantList finishedArgs = waitForSignal(finishedSpy);
    const QString titleAtFinish     = context().library.trackForId(existingTrack.id()).title();
    const QVariantList summaryArgs  = waitForSignal(summarySpy);

    expectFinishedSignal(finishedArgs, request.id, ScanRequest::Tracks);
    expectSummarySignal(summaryArgs, request.id, ScanRequest::Tracks, {.added = 0, .updated = 1, .removed = 0});

    EXPECT_EQ(titleAtFinish, u"After"_s);
    EXPECT_EQ(context().library.trackForId(existingTrack.id()).title(), u"After"_s);
}

TEST_F(UnifiedMusicLibraryTest, TrackRescanReloadsEmbeddedCueTracks)
{
    const QString filePath = createTrackFile(u"embedded.mp3"_s, u"Backing File"_s);
    const QString cueSheet = uR"(FILE "embedded.mp3" MP3
  TRACK 01 AUDIO
    TITLE "Cue One"
    INDEX 01 00:00:00
  TRACK 02 AUDIO
    TITLE "Cue Two"
    INDEX 01 01:00:00
)"_s;

    context().readerState->setExtraTags(filePath, {{u"CUESHEET"_s, {cueSheet}},
                                                   {u"CUE_TRACK01_CONDUCTOR"_s, {u"First Conductor"_s}},
                                                   {u"CUE_TRACK02_CONDUCTOR"_s, {u"Second Conductor"_s}}});
    context().playlistLoader->addParser(std::make_unique<CueParser>());

    const LibraryInfo libraryInfo = addLibrary(u"Embedded CUE reload"_s);
    ASSERT_GE(libraryInfo.id, 0);
    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });

    TrackList cueTracks = context().library.tracks();
    ASSERT_EQ(2, cueTracks.size());
    ASSERT_TRUE(std::ranges::all_of(cueTracks, &Track::hasEmbeddedCue));

    std::map<QString, int> idsByTrackNumber;
    for(const Track& track : cueTracks) {
        idsByTrackNumber.emplace(track.trackNumber(), track.id());
    }

    const QString updatedCueSheet = QString{cueSheet}.replace(u"Cue Two"_s, u"Cue Two Reloaded"_s);
    context().readerState->setExtraTags(filePath, {{u"CUESHEET"_s, {updatedCueSheet}},
                                                   {u"CUE_TRACK01_CONDUCTOR"_s, {u"First Reloaded"_s}},
                                                   {u"CUE_TRACK02_CONDUCTOR"_s, {u"Second Reloaded"_s}}});

    waitForSuccessfulScan([&] { return context().library.scanTracks(cueTracks); }, ScanRequest::Tracks);

    cueTracks = context().library.tracks();
    ASSERT_EQ(2, cueTracks.size());
    for(const Track& track : cueTracks) {
        EXPECT_EQ(idsByTrackNumber.at(track.trackNumber()), track.id());
        EXPECT_EQ(QStringList{track.trackNumber() == u"01"_s ? u"First Reloaded"_s : u"Second Reloaded"_s},
                  track.extraTag(u"CONDUCTOR"_s));
        EXPECT_FALSE(std::ranges::any_of(track.extraTags(), [](const auto& tag) {
            return tag.first.startsWith(u"CUE_TRACK"_s, Qt::CaseInsensitive);
        }));
    }
    EXPECT_EQ(activeTrackTitles(cueTracks), (QStringList{u"Cue One"_s, u"Cue Two Reloaded"_s}));
}

TEST_F(UnifiedMusicLibraryTest, TrackRescanReloadsExternalCueTracks)
{
    createTrackFile(u"external.mp3"_s, u"Backing File"_s);
    const QString cuePath = context().tempDir.filePath(u"external.cue"_s);
    writeFile(cuePath, "FILE \"external.mp3\" MP3\n"
                       "  TRACK 01 AUDIO\n"
                       "    TITLE \"Cue One\"\n"
                       "    INDEX 01 00:00:00\n"
                       "  TRACK 02 AUDIO\n"
                       "    TITLE \"Cue Two\"\n"
                       "    INDEX 01 01:00:00\n");
    context().playlistLoader->addParser(std::make_unique<CueParser>());
    context().settings.fileSet(Settings::Core::Internal::LibraryExcludeTypes, QStringList{});

    const LibraryInfo libraryInfo = addLibrary(u"External CUE reload"_s);
    ASSERT_GE(libraryInfo.id, 0);
    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });

    TrackList cueTracks = context().library.tracks();
    ASSERT_EQ(2, cueTracks.size());
    ASSERT_TRUE(
        std::ranges::all_of(cueTracks, [](const Track& track) { return track.hasCue() && !track.hasEmbeddedCue(); }));

    std::map<QString, int> idsByTrackNumber;
    for(const Track& track : cueTracks) {
        idsByTrackNumber.emplace(track.trackNumber(), track.id());
    }

    writeFile(cuePath, "FILE \"external.mp3\" MP3\n"
                       "  TRACK 01 AUDIO\n"
                       "    TITLE \"Cue One Reloaded\"\n"
                       "    INDEX 01 00:00:00\n"
                       "  TRACK 02 AUDIO\n"
                       "    TITLE \"Cue Two Reloaded\"\n"
                       "    INDEX 01 01:00:00\n");

    waitForSuccessfulScan([&] { return context().library.scanTracks(cueTracks); }, ScanRequest::Tracks);

    cueTracks = context().library.tracks();
    ASSERT_EQ(2, cueTracks.size());
    for(const Track& track : cueTracks) {
        EXPECT_EQ(idsByTrackNumber.at(track.trackNumber()), track.id());
    }
    EXPECT_EQ(activeTrackTitles(cueTracks), (QStringList{u"Cue One Reloaded"_s, u"Cue Two Reloaded"_s}));
}

TEST_F(UnifiedMusicLibraryTest, CueAlbumEditRefreshesUnselectedTracksWithoutCountingThemAsWrites)
{
    createTrackFile(u"global-cue.mp3"_s, u"Backing File"_s);
    const QString cuePath = context().tempDir.filePath(u"global-cue.cue"_s);
    writeFile(cuePath, "TITLE \"Old album\"\nFILE \"global-cue.mp3\" MP3\n"
                       "  TRACK 01 AUDIO\n    TITLE \"Cue One\"\n    INDEX 01 00:00:00\n"
                       "  TRACK 02 AUDIO\n    TITLE \"Cue Two\"\n    INDEX 01 01:00:00\n");
    context().playlistLoader->addParser(std::make_unique<CueParser>());
    context().settings.fileSet(Settings::Core::Internal::LibraryExcludeTypes, QStringList{});

    const auto libraryInfo = addLibrary(u"Global CUE edits"_s);

    ASSERT_GE(libraryInfo.id, 0);
    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });
    auto tracks = context().library.tracks();
    ASSERT_EQ(tracks.size(), 2);

    Track edited{tracks.front()};
    edited.setAlbum(u"New album"_s);
    const auto written = context().library.writeMetadata({{.track         = edited,
                                                           .destination   = MetadataEditDestination::CueSheet,
                                                           .changedFields = std::set<QString>{u"ALBUM"_s}}});
    ASSERT_TRUE(waitForCondition([&] { return written.finished.isFinished(); }));
    EXPECT_EQ(written.finished.result().failed, 0);
    EXPECT_EQ(written.finished.result().succeeded, 1);
    ASSERT_TRUE(waitForCondition([&] {
        return std::ranges::all_of(context().library.tracks(),
                                   [](const Track& track) { return track.album() == u"New album"_s; });
    }));
    EXPECT_EQ(activeTrackTitles(context().library.tracks()), (QStringList{u"Cue One"_s, u"Cue Two"_s}));
}

TEST_F(UnifiedMusicLibraryTest, BatchesTagAndArtworkEdits)
{
    auto& library = context().library;
    createTrackFile(u"playing.mp3"_s, u"Before"_s);
    const auto info = addLibrary(u"Active edits"_s);
    waitForSuccessfulScan([&] { return library.rescan(info); });
    ASSERT_EQ(library.tracks().size(), 1);
    auto track        = library.tracks().front();
    auto* coordinator = context().audioLoader->fileAccessCoordinator();
    auto playback     = coordinator->acquire(track.filepath(), FileAccessCoordinator::Access::Playback);
    ASSERT_TRUE(playback);
    QSignalSpy suspend{coordinator, &FileAccessCoordinator::suspendRequested};
    QSignalSpy resume{coordinator, &FileAccessCoordinator::resumeRequested};

    library.setActivePlaybackTrack(track);
    track.setTitle(u"First"_s);
    library.writeTrackMetadata({track});
    ASSERT_EQ(waitForSignal(suspend), QVariantList{track.filepath()});
    track.setTitle(u"Latest"_s);
    library.writeTrackMetadata({track});
    library.writeTrackCovers({{track}, {{Track::Cover::Front, {u"image/png"_s, "cover"}}}});
    EXPECT_TRUE(context().readerState->writes().empty());
    EXPECT_EQ(context().readerState->coverWrites.load(), 0);

    playback.reset();
    coordinator->playbackSuspended();
    waitForSignal(resume);
    playback = coordinator->acquire(track.filepath(), FileAccessCoordinator::Access::Playback);
    ASSERT_TRUE(playback);
    coordinator->playbackReleased();
    const auto writes = context().readerState->writes();
    ASSERT_EQ(writes.size(), 1);
    EXPECT_EQ(writes.front().first.title(), u"Latest"_s);
    EXPECT_EQ(context().readerState->coverWrites.load(), 1);
    EXPECT_TRUE(suspend.isEmpty());
}

TEST_F(UnifiedMusicLibraryTest, FailedWriteRequestsResume)
{
    auto& library = context().library;
    createTrackFile(u"failed.mp3"_s, u"Before"_s);
    const auto info = addLibrary(u"Failed edit"_s);
    waitForSuccessfulScan([&] { return library.rescan(info); });
    ASSERT_EQ(library.tracks().size(), 1);
    auto track = library.tracks().front();
    context().readerState->failWritesFor(track.filepath());
    auto* coordinator = context().audioLoader->fileAccessCoordinator();
    QSignalSpy suspend{coordinator, &FileAccessCoordinator::suspendRequested};
    QSignalSpy resume{coordinator, &FileAccessCoordinator::resumeRequested};
    QSignalSpy failed{&library, &MusicLibrary::sourceWriteFailed};

    library.setActivePlaybackTrack(track);
    track.setTitle(u"After"_s);
    library.writeTrackMetadata({track});
    ASSERT_EQ(waitForSignal(suspend), QVariantList{track.filepath()});
    coordinator->playbackSuspended();
    waitForSignal(resume);
    coordinator->playbackReleased();
    const auto error = waitForSignal(failed);
    ASSERT_EQ(error.size(), 1);
    EXPECT_TRUE(error.front().toString().contains(track.filepath()));
    EXPECT_TRUE(coordinator->acquire(track.filepath(), FileAccessCoordinator::Access::Read));
}

TEST_F(UnifiedMusicLibraryTest, StopFlushesPendingEditOnce)
{
    auto& library = context().library;
    createTrackFile(u"stopping.mp3"_s, u"Before"_s);
    const auto info = addLibrary(u"Stopping"_s);
    waitForSuccessfulScan([&] { return library.rescan(info); });
    ASSERT_EQ(library.tracks().size(), 1);
    auto track        = library.tracks().front();
    auto* coordinator = context().audioLoader->fileAccessCoordinator();
    auto playback     = coordinator->acquire(track.filepath(), FileAccessCoordinator::Access::Playback);
    ASSERT_TRUE(playback);

    QSignalSpy suspend{coordinator, &FileAccessCoordinator::suspendRequested};
    {
        const auto reader = context().audioLoader->loadReaderForTrack(track);
        ASSERT_TRUE(reader.reader);
        library.setActivePlaybackTrack(track);
        track.setTitle(u"After"_s);
        library.writeTrackMetadata({track});
        library.writeTrackCovers({{track}, {{Track::Cover::Front, {}}}});
        library.flushPendingWrites();
        ASSERT_TRUE(waitForCondition([&] { return library.trackForId(track.id()).title() == track.title(); }));
        EXPECT_TRUE(suspend.isEmpty());
        EXPECT_TRUE(context().readerState->writes().empty());
    }
    ASSERT_EQ(waitForSignal(suspend), QVariantList{track.filepath()});

    // The player reports Stop before the decoder closes the file
    coordinator->playbackReleased();
    playback.reset();
    ASSERT_TRUE(waitForCondition([&] { return context().readerState->coverWrites.load() == 1; }));
    library.finishDatabaseWork();
    EXPECT_EQ(context().readerState->coverWrites.load(), 1);
    const auto writes = context().readerState->writes();
    ASSERT_EQ(writes.size(), 1);
    EXPECT_EQ(writes.front().first.title(), track.title());
}

TEST_F(UnifiedMusicLibraryTest, ShutdownDrainsSuccessiveArtworkWrites)
{
    auto& library = context().library;
    createTrackFile(u"cover.mp3"_s, u"Artwork"_s);
    const auto info = addLibrary(u"Artwork"_s);
    waitForSuccessfulScan([&] { return library.rescan(info); });
    ASSERT_EQ(library.tracks().size(), 1);
    const auto track = library.tracks().front();

    library.setActivePlaybackTrack(track);
    library.writeTrackCovers({{track}, {{Track::Cover::Front, {u"image/png"_s, "first"}}}});
    library.flushPendingWrites();

    // Shut down before the first completion can reach the library thread
    library.setActivePlaybackTrack(track);
    library.writeTrackCovers({{track}, {{Track::Cover::Front, {}}}});
    library.finishDatabaseWork();
    EXPECT_EQ(context().readerState->coverWrites.load(), 2);
}

TEST_F(UnifiedMusicLibraryTest, DeferredWritesMergeMetadataAndStatsSnapshots)
{
    ASSERT_TRUE(context().settings.set<Settings::Core::SaveRatingToMetadata>(true));
    ASSERT_TRUE(context().settings.set<Settings::Core::Internal::WriteDuringPlayback>(false));
    QSignalSpy suspend{context().audioLoader->fileAccessCoordinator(), &FileAccessCoordinator::suspendRequested};

    createTrackFile(u"deferred_write.mp3"_s, u"Before"_s);

    const LibraryInfo libraryInfo = addLibrary(u"Deferred Writes"_s);
    ASSERT_GE(libraryInfo.id, 0);

    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });
    ASSERT_EQ(context().library.tracks().size(), 1);

    const Track originalTrack = context().library.tracks().front();
    context().library.setActivePlaybackTrack(originalTrack);

    Track statsTrack{originalTrack};
    statsTrack.setRating(0.8F);
    context().library.updateTrackStats(statsTrack, Track::Stat::Rating);

    ASSERT_TRUE(waitForCondition([&] { return context().library.trackForId(originalTrack.id()).rating() == 0.8F; }));

    Track metadataTrack{originalTrack};
    metadataTrack.setTitle(u"After"_s);
    context().library.writeTrackMetadata({metadataTrack});
    context().library.flushPendingWrites();

    ASSERT_TRUE(waitForCondition([&] { return context().readerState->writes().size() == 2; }));
    EXPECT_TRUE(suspend.isEmpty());

    const auto writes = context().readerState->writes();
    ASSERT_EQ(writes.size(), 2);
    EXPECT_EQ(writes.at(0).first.title(), u"After"_s);
    EXPECT_FLOAT_EQ(writes.at(0).first.rating(), 0.8F);
    EXPECT_TRUE(writes.at(0).second.testFlag(AudioReader::Metadata));
    EXPECT_EQ(writes.at(1).first.title(), u"After"_s);
    EXPECT_FLOAT_EQ(writes.at(1).first.rating(), 0.8F);
    EXPECT_EQ(writes.at(1).second, AudioReader::Rating);
}

TEST_F(UnifiedMusicLibraryTest, VirtualTrackMetadataIsStoredOnlyInDatabase)
{
    Track virtualTrack{u"cdda:///I5l9cCSFccLKFEKS.7wqSZAorPU-"_s, 0};
    virtualTrack.setTitle(u"Before"_s);

    EXPECT_FALSE(virtualTrack.isMetadataEditable(context().audioLoader->canWriteMetadata(virtualTrack)));

    auto* playlist = context().playlistHandler.createPlaylist(u"Audio CD"_s, {virtualTrack});
    ASSERT_NE(playlist, nullptr);
    ASSERT_EQ(playlist->trackCount(), 1);

    virtualTrack = playlist->tracks().front();
    ASSERT_TRUE(virtualTrack.isInDatabase());
    ASSERT_TRUE(virtualTrack.isMetadataEditable(context().audioLoader->canWriteMetadata(virtualTrack)));

    virtualTrack.setTitle(u"After"_s);
    QSignalSpy metadataSpy{&context().library, &MusicLibrary::tracksMetadataChanged};
    context().library.writeTrackMetadata({virtualTrack});
    waitForSignal(metadataSpy);

    EXPECT_TRUE(context().readerState->writes().empty());

    QSignalSpy loadedSpy{&context().library, &MusicLibrary::tracksLoaded};
    context().library.loadAllTracks();
    waitForSignal(loadedSpy);

    EXPECT_EQ(context().library.trackForId(virtualTrack.id()).title(), u"After"_s);
}

TEST_F(UnifiedMusicLibraryTest, StalePlaycountUpdatePreservesPendingRating)
{
    ASSERT_TRUE(context().settings.set<Settings::Core::SaveRatingToMetadata>(true));
    ASSERT_TRUE(context().settings.set<Settings::Core::SavePlaycountToMetadata>(true));

    createTrackFile(u"stale_playcount.mp3"_s, u"Track"_s);

    const LibraryInfo libraryInfo = addLibrary(u"Stale Playcount"_s);
    ASSERT_GE(libraryInfo.id, 0);

    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });
    ASSERT_EQ(context().library.tracks().size(), 1);

    const Track originalTrack = context().library.tracks().front();
    context().library.setActivePlaybackTrack(originalTrack);

    Track ratingTrack{originalTrack};
    ratingTrack.setRating(0.4F);
    context().library.updateTrackStats(ratingTrack, Track::Stat::Rating);
    ASSERT_TRUE(waitForCondition([&] { return context().library.trackForId(originalTrack.id()).rating() == 0.4F; }));

    const Track stalePlaycountTrack{originalTrack};
    QSignalSpy staleUpdateSpy{&context().library, &MusicLibrary::tracksUpdated};
    context().library.updateTracks({stalePlaycountTrack});
    waitForSignal(staleUpdateSpy);
    ASSERT_FLOAT_EQ(context().library.trackForId(originalTrack.id()).rating(), originalTrack.rating());

    auto* coordinator = context().audioLoader->fileAccessCoordinator();
    QSignalSpy suspend{coordinator, &FileAccessCoordinator::suspendRequested};
    QSignalSpy resume{coordinator, &FileAccessCoordinator::resumeRequested};
    QSignalSpy updateSpy{&context().library, &MusicLibrary::tracksUpdated};
    context().library.trackWasPlayed(stalePlaycountTrack);

    const QVariantList updateArgs = waitForSignal(updateSpy);
    ASSERT_EQ(updateArgs.size(), 1);
    const auto updatedTracks = updateArgs.front().value<TrackList>();
    ASSERT_EQ(updatedTracks.size(), 1);
    EXPECT_EQ(updatedTracks.front().playCount(), 1);
    EXPECT_FLOAT_EQ(updatedTracks.front().rating(), 0.4F);

    ASSERT_EQ(waitForSignal(suspend), QVariantList{originalTrack.filepath()});
    coordinator->playbackSuspended();
    waitForSignal(resume);
    coordinator->playbackReleased();

    const auto writes = context().readerState->writes();
    ASSERT_EQ(writes.size(), 1);
    EXPECT_FLOAT_EQ(writes.front().first.rating(), 0.4F);
    EXPECT_EQ(writes.front().first.playCount(), 1);
    EXPECT_EQ(writes.front().second, AudioReader::Rating | AudioReader::Playcount);
}

TEST_F(UnifiedMusicLibraryTest, RatingUpdateDoesNotWriteMetadataWhenDisabled)
{
    context().settings.set<Settings::Core::SaveRatingToMetadata>(false);
    ASSERT_FALSE(context().settings.value<Settings::Core::SaveRatingToMetadata>());

    createTrackFile(u"rating_update.mp3"_s, u"Track"_s);

    const LibraryInfo libraryInfo = addLibrary(u"Rating Update"_s);
    ASSERT_GE(libraryInfo.id, 0);

    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });
    ASSERT_EQ(context().library.tracks().size(), 1);

    Track track = context().library.tracks().front();
    track.setRating(0.8F);
    context().library.updateTrackStats(track, Track::Stat::Rating);

    ASSERT_TRUE(waitForCondition([&] { return context().library.trackForId(track.id()).rating() == 0.8F; }));
    EXPECT_TRUE(context().readerState->writes().empty());
}

TEST_F(UnifiedMusicLibraryTest, RatingWriteUpdatesRawRatingTag)
{
    ASSERT_TRUE(context().settings.set<Settings::Core::SaveRatingToMetadata>(true));

    {
        FySettings settings;
        settings.setValue(RatingSettings::WriteTag, u"RATING"_s);
        settings.setValue(RatingSettings::WriteScale, u"OneToFive"_s);
    }

    createTrackFile(u"raw_rating.mp3"_s, u"Track"_s);

    const LibraryInfo libraryInfo = addLibrary(u"Raw Rating"_s);
    ASSERT_GE(libraryInfo.id, 0);

    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });
    ASSERT_EQ(context().library.tracks().size(), 1);

    Track track = context().library.tracks().front();
    track.setRating(0.6F);
    track.setRawRatingTag(u"RATING"_s, u"3"_s);

    QSignalSpy metadataSpy{&context().library, &MusicLibrary::tracksMetadataChanged};
    context().library.updateTrackMetadata({track});
    waitForSignal(metadataSpy);

    track = context().library.trackForId(track.id());
    ASSERT_EQ(track.rawRatingTag(u"RATING"_s), u"3"_s);

    track.setRating(1.0F);
    context().library.updateTrackStats(track, Track::Stat::Rating);

    ASSERT_TRUE(waitForCondition([&] {
        const Track updatedTrack = context().library.trackForId(track.id());
        return updatedTrack.rating() == 1.0F && updatedTrack.rawRatingTag(u"RATING"_s) == u"5"_s;
    }));

    const auto writes = context().readerState->writes();
    ASSERT_EQ(writes.size(), 1);
    EXPECT_EQ(writes.front().second, AudioReader::Rating);

    QSignalSpy loadedSpy{&context().library, &MusicLibrary::tracksLoaded};
    context().library.loadAllTracks();
    waitForSignal(loadedSpy);

    const Track restoredTrack = context().library.trackForId(track.id());
    EXPECT_FLOAT_EQ(restoredTrack.rating(), 1.0F);
    EXPECT_EQ(restoredTrack.rawRatingTag(u"RATING"_s), u"5"_s);
}

TEST_F(UnifiedMusicLibraryTest, MissingCueImageWithNonAudioSidecarDoesNotBlockOtherFolders)
{
    context().settings.set<Settings::Core::PlaylistSkipMissing>(true);
    ASSERT_TRUE(context().settings.value<Settings::Core::PlaylistSkipMissing>());
    context().playlistLoader->addParser(std::make_unique<CueParser>());

    const QTemporaryDir cueDir;
    const QTemporaryDir audioDir;
    ASSERT_TRUE(cueDir.isValid());
    ASSERT_TRUE(audioDir.isValid());
    writeFile(cueDir.filePath(u"test.accurip"_s), {});
    writeFile(cueDir.filePath(u"test.cue"_s), "FILE \"test.flac\" WAVE\n"
                                              "  TRACK 01 AUDIO\n"
                                              "    TITLE \"Cue One\"\n"
                                              "    INDEX 01 00:00:00\n"
                                              "  TRACK 02 AUDIO\n"
                                              "    TITLE \"Cue Two\"\n"
                                              "    INDEX 01 00:02:00\n");
    const QString audioPath = audioDir.filePath(u"other.mp3"_s);
    writeFile(audioPath);
    context().readerState->setTitle(audioPath, u"Other track"_s);

    QSignalSpy scannedSpy{&context().library, &MusicLibrary::tracksScanned};
    const QSignalSpy failedSpy{&context().library, &MusicLibrary::scanFailed};
    waitForSuccessfulScan(
        [&] {
            return context().library.scanFiles(
                {QUrl::fromLocalFile(cueDir.path()), QUrl::fromLocalFile(audioDir.path())});
        },
        ScanRequest::Files);

    EXPECT_TRUE(failedSpy.isEmpty());
    ASSERT_EQ(scannedSpy.size(), 1);
    const auto tracks = scannedSpy.front().at(1).value<TrackList>();
    ASSERT_EQ(tracks.size(), 1);
    EXPECT_EQ(tracks.front().filepath(), audioPath);
    EXPECT_TRUE(tracks.front().isInDatabase());
    EXPECT_FALSE(tracks.front().hash().isEmpty());
}

TEST_F(UnifiedMusicLibraryTest, UnreadableCueImageDoesNotRollBackOtherTracks)
{
    context().settings.set<Settings::Core::PlaylistSkipMissing>(true);
    ASSERT_TRUE(context().settings.value<Settings::Core::PlaylistSkipMissing>());
    context().playlistLoader->addParser(std::make_unique<CueParser>());

    const QTemporaryDir cueDir;
    const QTemporaryDir audioDir;
    ASSERT_TRUE(cueDir.isValid());
    ASSERT_TRUE(audioDir.isValid());
    const QString imagePath = cueDir.filePath(u"test.flac"_s);
    writeFile(imagePath, {});
    writeFile(cueDir.filePath(u"test.cue"_s), "FILE \"test.flac\" WAVE\n"
                                              "  TRACK 01 AUDIO\n"
                                              "    TITLE \"Cue One\"\n"
                                              "    INDEX 01 00:00:00\n"
                                              "  TRACK 02 AUDIO\n"
                                              "    TITLE \"Cue Two\"\n"
                                              "    INDEX 01 00:02:00\n");
    const QString audioPath = audioDir.filePath(u"other.mp3"_s);
    writeFile(audioPath);
    context().readerState->setTitle(audioPath, u"Other track"_s);

    QSignalSpy scannedSpy{&context().library, &MusicLibrary::tracksScanned};
    const QSignalSpy failedSpy{&context().library, &MusicLibrary::scanFailed};
    waitForSuccessfulScan(
        [&] {
            return context().library.scanFiles(
                {QUrl::fromLocalFile(cueDir.path()), QUrl::fromLocalFile(audioDir.path())});
        },
        ScanRequest::Files);

    EXPECT_TRUE(failedSpy.isEmpty());
    ASSERT_EQ(scannedSpy.size(), 1);
    const auto tracks = scannedSpy.front().at(1).value<TrackList>();
    ASSERT_EQ(tracks.size(), 3);
    EXPECT_EQ(sortedTrackTitles(tracks), (QStringList{u"Cue One"_s, u"Cue Two"_s, u"Other track"_s}));
    std::set<QString> hashes;
    for(const auto& track : tracks) {
        EXPECT_TRUE(track.isInDatabase());
        EXPECT_FALSE(track.hash().isEmpty());
        hashes.insert(track.hash());
        EXPECT_EQ(track.isEnabled(), track.filepath() == audioPath);
        if(track.hasCue()) {
            EXPECT_EQ(track.filepath(), imagePath);
        }
    }
    EXPECT_EQ(hashes.size(), tracks.size());

    DbQuery stored{DbConnectionProvider{context().dbPool}.db(), u"SELECT COUNT(*) FROM Tracks"_s};
    ASSERT_TRUE(stored.exec());
    ASSERT_TRUE(stored.next());
    EXPECT_EQ(stored.value(0).toInt(), 3);
}

TEST_F(UnifiedMusicLibraryTest, UnmanagedRatingWriteUpdatesPlaylistRawRatingTag)
{
    ASSERT_TRUE(context().settings.set<Settings::Core::SaveRatingToMetadata>(true));

    {
        FySettings settings;
        settings.setValue(RatingSettings::WriteTag, u"RATING"_s);
        settings.setValue(RatingSettings::WriteScale, u"OneToFive"_s);
    }

    QTemporaryDir externalDir;
    ASSERT_TRUE(externalDir.isValid());
    const QString path = externalDir.filePath(u"raw_rating.mp3"_s);
    writeFile(path);
    context().readerState->setTitle(path, u"Track"_s);

    QSignalSpy scannedSpy{&context().library, &MusicLibrary::tracksScanned};
    waitForSuccessfulScan([&] { return context().library.scanFiles({QUrl::fromLocalFile(path)}); }, ScanRequest::Files);

    ASSERT_FALSE(scannedSpy.isEmpty());
    auto tracks = scannedSpy.takeLast().at(1).value<TrackList>();
    ASSERT_EQ(tracks.size(), 1);

    Track track = tracks.front();
    ASSERT_FALSE(track.isInLibrary());
    track.setRating(0.6F);
    track.setRawRatingTag(u"RATING"_s, u"3"_s);

    QSignalSpy metadataSpy{&context().library, &MusicLibrary::tracksMetadataChanged};
    context().library.updateTrackMetadata({track});
    waitForSignal(metadataSpy);

    track          = context().library.trackForId(track.id());
    auto* playlist = context().playlistHandler.createPlaylist(u"Unmanaged"_s, {track});
    ASSERT_NE(playlist, nullptr);

    track.setRating(1.0F);
    context().library.updateTrackStats(track, Track::Stat::Rating);

    ASSERT_TRUE(waitForCondition([&] {
        if(playlist->tracks().empty()) {
            return false;
        }
        const Track& updatedTrack = playlist->tracks().front();
        return updatedTrack.rating() == 1.0F && updatedTrack.rawRatingTag(u"RATING"_s) == u"5"_s;
    }));
}

TEST_F(UnifiedMusicLibraryTest, RemoteFileMetadataUpdatesPlaylistAndDatabase)
{
    const QDateTime modifiedTime{QDate{2020, 11, 24}, QTime{10, 3, 40}, QTimeZone::utc()};
    TrackDatabase database;
    database.initialise(DbConnectionProvider{context().dbPool});
    database.setMetadataStore(context().library.metadataStore());
    TrackList tracks{Track{u"https://example.com/track.mp3"_s}};
    tracks.front().generateHash();

    ASSERT_TRUE(database.storeTracks(tracks));
    ASSERT_GE(tracks.front().id(), 0);
    auto* playlist = context().playlistHandler.createPlaylist(u"Remote file"_s, tracks);
    ASSERT_NE(playlist, nullptr);
    ASSERT_EQ(playlist->tracks().front().duration(), 0);

    Track updatedTrack{tracks.front()};
    updatedTrack.setDuration(398000);
    updatedTrack.setFileSize(6368861);
    updatedTrack.setModifiedTime(modifiedTime.toMSecsSinceEpoch());
    updatedTrack.setSampleRate(44100);
    updatedTrack.setCodec(u"MP3"_s);
    updatedTrack.setCodecProfile(u"CBR"_s);
    updatedTrack.setTool(u"LAME3.99r"_s);
    updatedTrack.setExtraProperty(u"ENC_DELAY"_s, u"576"_s);
    updatedTrack.setExtraProperty(u"ENC_PADDING"_s, u"648"_s);

    const QSignalSpy playlistSpy{&context().playlistHandler, &PlaylistHandler::tracksChanged};
    QSignalSpy metadataSpy{&context().library, &MusicLibrary::tracksMetadataChanged};
    context().library.updateTrackMetadata({updatedTrack});
    waitForSignal(metadataSpy);
    ASSERT_FALSE(playlistSpy.isEmpty());

    const Track playlistTrack = playlist->tracks().front();
    EXPECT_EQ(playlistTrack.duration(), 398000);
    EXPECT_EQ(playlistTrack.fileSize(), 6368861);
    EXPECT_EQ(playlistTrack.modifiedTime(), modifiedTime.toMSecsSinceEpoch());
    EXPECT_EQ(playlistTrack.codecProfile(), u"CBR"_s);
    EXPECT_EQ(playlistTrack.tool(), u"LAME3.99r"_s);
    EXPECT_EQ(playlistTrack.extraProperties().value(u"ENC_DELAY"_s), u"576"_s);
    EXPECT_EQ(playlistTrack.extraProperties().value(u"ENC_PADDING"_s), u"648"_s);

    Track restoredTrack{tracks.front()};
    ASSERT_TRUE(database.reloadTrack(restoredTrack));
    EXPECT_EQ(restoredTrack.duration(), playlistTrack.duration());
    EXPECT_EQ(restoredTrack.fileSize(), playlistTrack.fileSize());
    EXPECT_EQ(restoredTrack.modifiedTime(), playlistTrack.modifiedTime());
    EXPECT_EQ(restoredTrack.tool(), playlistTrack.tool());
    EXPECT_EQ(restoredTrack.extraProperties().value(u"ENC_DELAY"_s),
              playlistTrack.extraProperties().value(u"ENC_DELAY"_s));
    EXPECT_TRUE(context().readerState->writes().empty());
}

TEST_F(UnifiedMusicLibraryTest, OverlappingSortAndScanDoNotLoseNewTracks)
{
    ASSERT_TRUE(context().settings.set<Settings::Core::LibrarySortScript>(u"%title%"_s));

    createTrackFile(u"b.mp3"_s, u"Alpha"_s);
    createTrackFile(u"a.mp3"_s, u"Zulu"_s);

    const LibraryInfo libraryInfo = addLibrary(u"Sort Overlap"_s);
    ASSERT_GE(libraryInfo.id, 0);

    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });
    ASSERT_EQ(trackFileNames(context().library.tracks()), (QStringList{u"b.mp3"_s, u"a.mp3"_s}));

    createTrackFile(u"c.mp3"_s, u"Beta"_s);

    QSignalSpy summarySpy{&context().library, &MusicLibrary::scanSummary};
    QSignalSpy finishedSpy{&context().library, &MusicLibrary::scanFinished};

    const ScanRequest request = context().library.refresh(libraryInfo);

    ASSERT_TRUE(context().settings.set<Settings::Core::LibrarySortScript>(u"%filepath%"_s));
    const QVariantList finishedArgs     = waitForSignal(finishedSpy);
    const QStringList fileNamesAtFinish = trackFileNames(context().library.tracks());
    const QVariantList summaryArgs      = waitForSignal(summarySpy);

    expectFinishedSignal(finishedArgs, request.id, ScanRequest::Library);
    expectSummarySignal(summaryArgs, request.id, ScanRequest::Library, {.added = 1, .updated = 0, .removed = 0});

    EXPECT_EQ(fileNamesAtFinish, (QStringList{u"a.mp3"_s, u"b.mp3"_s, u"c.mp3"_s}));
    EXPECT_EQ(sortedTrackTitles(context().library.tracks()), (QStringList{u"Alpha"_s, u"Beta"_s, u"Zulu"_s}));
}

TEST_F(UnifiedMusicLibraryTest, ReaddingLibraryUpdatesExistingPlaylistTracksAndEmitsMetadataChange)
{
    createTrackFile(u"restored_track.mp3"_s, u"Restored"_s);

    const LibraryInfo originalLibrary = addLibrary(u"Original Library"_s);
    ASSERT_GE(originalLibrary.id, 0);

    const ScanRequest initialRequest = context().library.rescan(originalLibrary);
    ASSERT_GE(initialRequest.id, 0);
    ASSERT_TRUE(waitForCondition([&] { return context().library.tracks().size() == 1; }));
    ASSERT_EQ(context().library.tracks().size(), 1);

    const Track originalTrack = context().library.tracks().front();
    ASSERT_TRUE(originalTrack.isValid());
    ASSERT_TRUE(originalTrack.isInLibrary());

    auto* playlist = context().playlistHandler.createPlaylist(u"Regression Playlist"_s, context().library.tracks());
    ASSERT_NE(playlist, nullptr);
    ASSERT_EQ(playlist->trackCount(), 1);
    ASSERT_TRUE(playlist->tracks().front().isInLibrary());
    context().playlistHandler.savePlaylists();

    const auto removal = context().libraryManager.removeLibrary(originalLibrary.id);
    ASSERT_TRUE(waitForCondition([&] { return removal.isFinished(); }));
    ASSERT_TRUE(removal.result());
    ASSERT_TRUE(waitForCondition([&] {
        const Track track = context().library.trackForId(originalTrack.id());
        return track.isValid() && !track.isInLibrary();
    }));

    context().playlistHandler.replacePlaylistTracks(playlist->id(), context().library.tracks());
    ASSERT_EQ(playlist->trackCount(), 1);
    ASSERT_FALSE(playlist->tracks().front().isInLibrary());

    const QSignalSpy metadataSpy{&context().library, &MusicLibrary::tracksMetadataChanged};

    const LibraryInfo readdedLibrary = addLibrary(u"Readded Library"_s);
    ASSERT_GE(readdedLibrary.id, 0);

    const ScanRequest request = context().library.rescan(readdedLibrary);
    ASSERT_GE(request.id, 0);

    const bool restored = waitForCondition([&] {
        const Track track = context().library.trackForId(originalTrack.id());
        if(!track.isValid() || !track.isInLibrary()) {
            return false;
        }

        for(int i{0}; i < metadataSpy.count(); ++i) {
            const QVariantList& args = metadataSpy.at(i);
            if(args.size() != 1) {
                continue;
            }

            const auto tracks = args.front().value<TrackList>();
            if(std::ranges::any_of(tracks, [&](const Track& updatedTrack) {
                   return updatedTrack.id() == originalTrack.id() && updatedTrack.isInLibrary();
               })) {
                return true;
            }
        }

        return false;
    });

    EXPECT_TRUE(restored);

    bool sawRestoredTrack{false};
    for(int i{0}; i < metadataSpy.count(); ++i) {
        const QVariantList& args = metadataSpy.at(i);
        ASSERT_EQ(args.size(), 1);
        const auto tracks = args.front().value<TrackList>();
        if(std::ranges::any_of(
               tracks, [&](const Track& track) { return track.id() == originalTrack.id() && track.isInLibrary(); })) {
            sawRestoredTrack = true;
        }
    }

    EXPECT_TRUE(sawRestoredTrack);
    EXPECT_TRUE(context().library.trackForId(originalTrack.id()).isInLibrary());
    ASSERT_EQ(playlist->trackCount(), 1);
    EXPECT_TRUE(playlist->tracks().front().isInLibrary());
}

TEST_F(UnifiedMusicLibraryTest, QueuedExclusionUpdatesMergeBeforeFollowingRead)
{
    const auto library = addLibrary(u"Exclusion merge"_s);
    ASSERT_GT(library.id, 0);
    LibraryExclusions files;
    files.files.emplace(context().tempDir.filePath(u"excluded.mp3"_s));
    LibraryExclusions folders;
    folders.folders.emplace(context().tempDir.filePath(u"excluded-folder"_s));

    const auto first      = context().libraryManager.addExclusions(library.id, files);
    const auto second     = context().libraryManager.addExclusions(library.id, folders);
    const auto exclusions = context().libraryManager.exclusions(library.id);
    ASSERT_TRUE(waitForCondition([&] { return exclusions.isFinished(); }));
    EXPECT_TRUE(first.result());
    EXPECT_TRUE(second.result());

    const auto result = exclusions.result();
    ASSERT_TRUE(result);
    EXPECT_EQ(result->files, files.files);
    EXPECT_EQ(result->folders, folders.folders);
}

TEST_F(UnifiedMusicLibraryTest, QueuedRenamesCompleteInSubmissionOrder)
{
    const auto library = addLibrary(u"Original name"_s);
    ASSERT_GT(library.id, 0);
    const QSignalSpy renamedSpy{&context().libraryManager, &LibraryManager::libraryRenamed};
    const auto queued = context().libraryManager.renameLibrary(library.id, u"Queued name"_s);
    const auto final  = context().libraryManager.renameLibrary(library.id, u"Final name"_s);
    ASSERT_TRUE(waitForCondition([&] { return final.isFinished(); }));
    ASSERT_TRUE(final.result());
    ASSERT_TRUE(queued.isFinished());
    EXPECT_TRUE(queued.result());
    ASSERT_EQ(renamedSpy.count(), 2);
    EXPECT_EQ(renamedSpy.at(0).at(0).value<LibraryInfo>().name, u"Queued name"_s);
    EXPECT_EQ(renamedSpy.at(1).at(0).value<LibraryInfo>().name, u"Final name"_s);
    const auto renamed = context().libraryManager.libraryInfo(library.id);
    ASSERT_TRUE(renamed);
    EXPECT_EQ(renamed->name, u"Final name"_s);

    DbQuery stored{DbConnectionProvider{context().dbPool}.db(), u"SELECT Name FROM Libraries WHERE LibraryID = :id"_s};
    stored.bindValue(u":id"_s, library.id);
    ASSERT_TRUE(stored.exec());
    ASSERT_TRUE(stored.next());
    EXPECT_EQ(stored.value(0).toString(), u"Final name"_s);
}

TEST_F(UnifiedMusicLibraryTest, FailedLibraryRemovalPreservesMembershipAndCanBeRetried)
{
    createTrackFile(u"retained.mp3"_s, u"Retained"_s);
    const auto library = addLibrary(u"Removal rollback"_s);
    ASSERT_GT(library.id, 0);
    waitForSuccessfulScan([&] { return context().library.rescan(library); });
    ASSERT_EQ(context().library.tracks().size(), 1);
    const auto original = context().library.tracks().front();
    auto* playlist      = context().playlistHandler.createPlaylist(u"Retained membership"_s, {original});
    ASSERT_NE(playlist, nullptr);
    context().playlistHandler.savePlaylists();
    const QSignalSpy removedSpy{&context().libraryManager, &LibraryManager::libraryRemoved};
    {
        DbQuery trigger{DbConnectionProvider{context().dbPool}.db(),
                        u"CREATE TRIGGER FailLibraryDetach BEFORE UPDATE OF LibraryID ON Tracks "
                        "BEGIN SELECT RAISE(ABORT, 'fail detach'); END;"_s};
        ASSERT_TRUE(trigger.exec());
    }

    const auto removal = context().libraryManager.removeLibrary(library.id);
    ASSERT_TRUE(waitForCondition([&] { return removal.isFinished(); }));
    EXPECT_FALSE(removal.result());
    EXPECT_TRUE(context().libraryManager.hasLibrary(library.id));
    EXPECT_TRUE(context().library.trackForId(original.id()).isInLibrary());
    EXPECT_TRUE(removedSpy.isEmpty());
    {
        DbQuery track{DbConnectionProvider{context().dbPool}.db(),
                      u"SELECT LibraryID FROM Tracks WHERE TrackID = :id"_s};
        track.bindValue(u":id"_s, original.id());
        ASSERT_TRUE(track.exec());
        ASSERT_TRUE(track.next());
        EXPECT_EQ(track.value(0).toInt(), library.id);
    }
    {
        DbQuery drop{DbConnectionProvider{context().dbPool}.db(), u"DROP TRIGGER FailLibraryDetach"_s};
        ASSERT_TRUE(drop.exec());
    }
    const auto retry = context().libraryManager.removeLibrary(library.id);
    ASSERT_TRUE(waitForCondition([&] { return retry.isFinished(); }));
    ASSERT_TRUE(retry.result());
    EXPECT_FALSE(context().libraryManager.hasLibrary(library.id));
    EXPECT_EQ(removedSpy.count(), 1);
}

TEST_F(UnifiedMusicLibraryTest, ScanBatchForRemovedLibraryIsRejected)
{
    createTrackFile(u"stale-scan.mp3"_s, u"Stale scan"_s);
    const auto library = addLibrary(u"Removed library"_s);
    ASSERT_GT(library.id, 0);
    waitForSuccessfulScan([&] { return context().library.rescan(library); });
    ASSERT_EQ(context().library.tracks().size(), 1);
    const auto original = context().library.tracks().front();
    auto* playlist      = context().playlistHandler.createPlaylist(u"Retained stale track"_s, {original});
    ASSERT_NE(playlist, nullptr);
    context().playlistHandler.savePlaylists();
    const auto removal = context().libraryManager.removeLibrary(library.id);
    ASSERT_TRUE(waitForCondition([&] { return removal.isFinished(); }));
    ASSERT_TRUE(removal.result());
    ASSERT_TRUE(waitForCondition([&] {
        const auto track = context().library.trackForId(original.id());
        return track.isValid() && !track.isInLibrary();
    }));

    DbExecutor writer{context().dbPool};
    const auto result = writer
                            .submit([original](const DbConnectionProvider& provider) {
                                TrackDatabase database;
                                database.initialise(provider);
                                TrackList added;
                                TrackList updated{original};
                                return database.writeScanBatch(added, updated);
                            })
                            .result();
    EXPECT_FALSE(result);

    DbQuery track{DbConnectionProvider{context().dbPool}.db(),
                  u"SELECT LibraryID FROM Tracks WHERE TrackID = :track"_s};
    track.bindValue(u":track"_s, original.id());
    ASSERT_TRUE(track.exec());
    ASSERT_TRUE(track.next());
    EXPECT_EQ(track.value(0).toInt(), -1);
}

TEST_F(UnifiedMusicLibraryTest, AddingLibraryAsynchronouslyStartsScan)
{
    createTrackFile(u"automatic-scan.mp3"_s, u"Automatic scan"_s);
    const auto addition = context().libraryManager.addLibrary(context().tempDir.path(), u"Automatic library"_s);
    ASSERT_TRUE(waitForCondition([&] { return addition.isFinished(); }));
    ASSERT_GT(addition.result(), 0);
    EXPECT_TRUE(context().libraryManager.hasLibrary(addition.result()));
    ASSERT_TRUE(waitForCondition([&] {
        const auto tracks = context().library.libraryTracks();
        return tracks.size() == 1 && tracks.front().libraryId() == addition.result();
    }));
    EXPECT_EQ(context().library.libraryTracks().front().title(), u"Automatic scan"_s);
}

TEST_F(UnifiedMusicLibraryTest, RestoresStatsWhenUnmanagedTrackIsReadded)
{
    const QString path = createTrackFile(u"external.mp3"_s, u"External Track"_s);

    QSignalSpy scannedSpy{&context().library, &MusicLibrary::tracksScanned};
    ScanRequest firstRequest = context().library.scanFiles({QUrl::fromLocalFile(path)});
    waitForSuccessfulScan([&firstRequest] { return firstRequest; }, ScanRequest::Files);

    ASSERT_FALSE(scannedSpy.isEmpty());
    auto tracks = scannedSpy.takeLast().at(1).value<TrackList>();
    ASSERT_EQ(tracks.size(), 1);

    const Track& track = tracks.front();
    ASSERT_GE(track.id(), 0);

    {
        const DbConnectionProvider dbProvider{context().dbPool};

        DbQuery query{
            dbProvider.db(),
            u"UPDATE TrackStats "
            "SET Loved = 1, PlayCount = 5, FirstPlayed = 100, LastPlayed = 500 "
            "WHERE StatisticsKey = :hash;"_s,
        };
        query.bindValue(u":hash"_s, track.hash());

        ASSERT_TRUE(query.exec()) << query.lastError().text().toStdString();
        ASSERT_EQ(query.numRowsAffected(), 1);
    }

    {
        const DbConnectionProvider dbProvider{context().dbPool};

        DbQuery query{
            dbProvider.db(),
            u"DELETE FROM Tracks WHERE TrackID = :id;"_s,
        };
        query.bindValue(u":id"_s, track.id());

        ASSERT_TRUE(query.exec()) << query.lastError().text().toStdString();
    }

    context().library.loadAllTracks();
    ASSERT_TRUE(waitForCondition([&] { return context().library.tracks().empty(); }));

    scannedSpy.clear();

    ScanRequest secondRequest = context().library.scanFiles({QUrl::fromLocalFile(path)});
    waitForSuccessfulScan([&secondRequest] { return secondRequest; }, ScanRequest::Files);

    ASSERT_FALSE(scannedSpy.isEmpty());
    tracks = scannedSpy.takeLast().at(1).value<TrackList>();

    ASSERT_EQ(tracks.size(), 1);
    EXPECT_TRUE(tracks.front().isLoved());
    EXPECT_EQ(tracks.front().playCount(), 5);
    EXPECT_EQ(tracks.front().firstPlayed(), 100);
    EXPECT_EQ(tracks.front().lastPlayed(), 500);
}

namespace {
class CueLibraryScanTest : public UnifiedMusicLibraryTest,
                           public ::testing::WithParamInterface<int>
{
protected:
    void SetUp() override
    {
        UnifiedMusicLibraryTest::SetUp();
        if(HasFatalFailure()) {
            return;
        }

        audioPath             = createTrackFile(u"album.mp3"_s, u"Backing File"_s);
        const QString cuePath = context().tempDir.filePath(u"album.cue"_s);
        const auto cue        = u"TITLE \"CUE Album\"\nFILE \"album.mp3\" MP3\n"
                                "  TRACK 01 AUDIO\n    TITLE \"Cue One\"\n    INDEX 01 %1\n"_s.arg(
                                    GetParam() == 0 ? u"00:00:00"_s : u"00:02:00"_s);
        writeFile(cuePath, cue.toUtf8());
        context().playlistLoader->addParser(std::make_unique<CueParser>());
        context().settings.fileSet(Settings::Core::Internal::LibraryExcludeTypes, QStringList{u"cue"_s});

        libraryInfo = addLibrary(u"CUE transition"_s);
        ASSERT_GT(libraryInfo.id, 0);
        waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });
        const auto tracks = context().library.libraryTracks();
        ASSERT_EQ(tracks.size(), 1);
        original = tracks.front();
        ASSERT_FALSE(original.hasCue());
        ASSERT_EQ(original.offset(), 0);
        original.setPlayCount(5);
        original.setRating(0.8F);
        original.setLoved(true);
        context().library.updateTrackStats(original, Track::Stat::All);
        ASSERT_TRUE(waitForCondition([&] { return context().library.trackForId(original.id()).playCount() == 5; }));
        original = context().library.trackForId(original.id());
    }

    QString audioPath;
    LibraryInfo libraryInfo;
    Track original;
};
} // namespace

TEST_P(CueLibraryScanTest, ExternalCueImportPreservesLibraryMembershipWithoutDuplicateRecords)
{
    QSignalSpy scannedSpy{&context().library, &MusicLibrary::tracksScanned};
    waitForSuccessfulScan([&] { return context().library.scanFiles({QUrl::fromLocalFile(context().tempDir.path())}); },
                          ScanRequest::Files);

    ASSERT_EQ(scannedSpy.size(), 1);
    const auto tracks = scannedSpy.front().at(1).value<TrackList>();
    ASSERT_EQ(tracks.size(), 1);
    EXPECT_EQ(tracks.front().filepath(), audioPath);
    EXPECT_TRUE(tracks.front().isEnabled());
    EXPECT_EQ(context().library.trackForId(original.id()).libraryId(), libraryInfo.id);
    EXPECT_EQ(context().library.libraryTracks().size(), 1);
    EXPECT_EQ(context().library.tracks().size(), 1);

    EXPECT_EQ(tracks.front().id(), original.id());
    EXPECT_EQ(tracks.front().libraryId(), libraryInfo.id);
    EXPECT_EQ(tracks.front().addedTime(), original.addedTime());
    EXPECT_FALSE(tracks.front().hasCue());
    EXPECT_EQ(tracks.front().offset(), 0);
    EXPECT_EQ(tracks.front().playCount(), 5);
    EXPECT_FLOAT_EQ(tracks.front().rating(), 0.8F);
    EXPECT_TRUE(tracks.front().isLoved());

    DbQuery stored{DbConnectionProvider{context().dbPool}.db(),
                   u"SELECT COUNT(*), SUM(LibraryID = :library) FROM Tracks WHERE FilePath = :path"_s};
    stored.bindValue(u":library"_s, libraryInfo.id);
    stored.bindValue(u":path"_s, audioPath);
    ASSERT_TRUE(stored.exec());
    ASSERT_TRUE(stored.next());
    EXPECT_EQ(stored.value(0).toInt(), 1);
    EXPECT_EQ(stored.value(1).toInt(), 1);
}

TEST_P(CueLibraryScanTest, EnablingCueScanningReplacesTheStandaloneRecord)
{
    auto* playlist = context().playlistHandler.createPlaylist(u"CUE transition"_s, {original, original});
    ASSERT_NE(playlist, nullptr);
    context().playlistHandler.savePlaylists();
    const auto entries = playlist->playlistTracks();
    context().settings.fileSet(Settings::Core::Internal::LibraryExcludeTypes, QStringList{});
    waitForSuccessfulScan([&] { return context().library.rescan(libraryInfo); });

    const auto tracks = context().library.libraryTracks();
    ASSERT_EQ(tracks.size(), 1);
    EXPECT_EQ(tracks.front().filepath(), audioPath);
    EXPECT_TRUE(tracks.front().hasCue());
    EXPECT_EQ(tracks.front().offset(), GetParam());
    EXPECT_TRUE(tracks.front().isEnabled());
    EXPECT_EQ(tracks.front().id(), original.id());
    ASSERT_EQ(playlist->trackCount(), 2);
    EXPECT_EQ(tracks.front().playCount(), 5);
    EXPECT_FLOAT_EQ(tracks.front().rating(), 0.8F);
    EXPECT_TRUE(tracks.front().isLoved());
    const auto reloadedEntries = playlist->playlistTracks();
    for(size_t i{0}; i < reloadedEntries.size(); ++i) {
        EXPECT_EQ(reloadedEntries[i].entryId, entries[i].entryId);
        EXPECT_EQ(reloadedEntries[i].track.id(), original.id());
        EXPECT_EQ(reloadedEntries[i].track.offset(), GetParam());
        EXPECT_TRUE(reloadedEntries[i].track.hasCue());
    }
    EXPECT_EQ(context().library.tracks().size(), 1);

    DbQuery stored{DbConnectionProvider{context().dbPool}.db(),
                   u"SELECT Offset, LibraryID FROM Tracks WHERE FilePath = :path"_s};
    stored.bindValue(u":path"_s, audioPath);
    ASSERT_TRUE(stored.exec());
    ASSERT_TRUE(stored.next());
    EXPECT_EQ(stored.value(0).toInt(), GetParam());
    EXPECT_EQ(stored.value(1).toInt(), libraryInfo.id);
    EXPECT_FALSE(stored.next()) << "The standalone record should be superseded by the CUE track";
    waitForSuccessfulScan([&] { return context().library.refresh(libraryInfo); });
    EXPECT_EQ(context().library.tracks().size(), 1);
    EXPECT_EQ(context().library.libraryTracks().front().id(), original.id());
}

TEST_P(CueLibraryScanTest, RepeatedExternalImportsReuseLibraryTracksWithOverlappingPaths)
{
    const auto cuePath = context().tempDir.filePath(u"album.cue"_s);
    const QList<QUrl> urls{QUrl::fromLocalFile(cuePath), QUrl::fromLocalFile(audioPath),
                           QUrl::fromLocalFile(context().tempDir.path())};
    for(int scan{0}; scan < 2; ++scan) {
        QSignalSpy scannedSpy{&context().library, &MusicLibrary::tracksScanned};
        waitForSuccessfulScan([&] { return context().library.scanFiles(urls); }, ScanRequest::Files);
        ASSERT_EQ(scannedSpy.size(), 1);
        const auto tracks = scannedSpy.front().at(1).value<TrackList>();
        ASSERT_EQ(tracks.size(), 1);
        EXPECT_EQ(tracks.front().id(), original.id());
        EXPECT_EQ(tracks.front().libraryId(), libraryInfo.id);
        EXPECT_FALSE(tracks.front().hasCue());
        EXPECT_EQ(context().library.tracks().size(), 1);
    }
}

INSTANTIATE_TEST_SUITE_P(CueOffsets, CueLibraryScanTest, ::testing::Values(0, 2000),
                         [](const auto& testCase) { return testCase.param == 0 ? "ZeroOffset" : "NonZeroOffset"; });
} // namespace Fooyin::Testing

int main(int argc, char* argv[])
{
    QStandardPaths::setTestModeEnabled(true);
    const QCoreApplication application{argc, argv};
    QCoreApplication::setApplicationName(u"fooyin-unifiedmusiclibrary-test"_s);
    QLoggingCategory::setFilterRules(u"fy.db.info=false\nfy.library.info=false\nfy.scanner.info=false"_s);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
