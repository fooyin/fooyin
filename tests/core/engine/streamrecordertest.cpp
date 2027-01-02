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

#include <core/engine/audioencoderregistry.h>
#include <core/engine/audioloader.h>
#include <core/engine/input/ffmpeg/ffmpegencoder.h>
#include <core/engine/input/taglibparser.h>
#include <core/engine/pipeline/audiostream.h>
#include <core/internalcoresettings.h>
#include <core/playback/streamrecorder.h>
#include <utils/settings/settingsmanager.h>

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>

using namespace Qt::StringLiterals;

namespace Fooyin::Testing {
namespace {
constexpr int Rate = 44100;
const AudioFormat Format{SampleFormat::F64, Rate, 2};

TEST(StreamRecorderTest, OverflowDoesNotInterruptPlayback)
{
    AudioStream stream{1, Format, 16};
    AudioStream::Capture capture{4};
    stream.startCapture(capture);
    const std::array<double, 6> data{1, 2, 3, 4, 5, 6};
    std::array<double, 6> output{};
    ASSERT_EQ(stream.writer().write(data.data(), 6), 6);
    EXPECT_EQ(stream.read(output.data(), 3), 3);
    EXPECT_EQ(data, output);
    EXPECT_TRUE(capture.overflow.load());
    EXPECT_EQ(capture.samples.readAvailable(), 0);
    stream.stopCapture();
}

TEST(StreamRecorderTest, SplitsAtTimedBoundaryAndSavesWithoutReplacing)
{
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());

    AudioEncoderRegistry registry;
    registry.addEncoderBackend(u"ffmpeg"_s, u"FFmpeg"_s, [] { return std::make_unique<FFmpegEncoder>(); });
    StreamRecorder recorder{&registry, {}, nullptr};
    QObject::connect(&recorder, &StreamRecorder::failed,
                     [](const QString& error) { ADD_FAILURE() << error.toStdString(); });
    auto stream = std::make_shared<AudioStream>(1, Format, Rate * 4);
    Track track{u"https://example.org/radio"_s};
    track.setTitle(u"One %1"_s);
    stream->setTrack(track);
    recorder.setSource(stream);
    ASSERT_FALSE(stream->capturing());

    auto options           = recorder.settings();
    options.encoder.id     = u"flac"_s;
    options.mode           = RecordingMode::Temporary;
    options.minimumSeconds = 0;
    options.pattern        = u"%title%"_s;
    options.folder         = dir.path();
    recorder.configure(options);
    ASSERT_TRUE(QTest::qWaitFor([&] { return stream->capturing(); }));
    track.setTitle(u"Two"_s);
    stream->appendTimedTrackChange(1000, track);
    std::vector audio(Rate * 4, 0.25);
    ASSERT_EQ(stream->writer().write(audio.data(), audio.size()), audio.size());
    ASSERT_EQ(stream->read(audio.data(), Rate * 2), Rate * 2);
    ASSERT_TRUE(QTest::qWaitFor(
        [&] { return recorder.recordings().size() == 2 && recorder.recordings().front().seconds == 1; }));
    const auto& rows = recorder.recordings();
    EXPECT_EQ(rows.back().seconds, 1);
    EXPECT_TRUE(rows.back().partial);
    EXPECT_EQ(rows.front().track.title(), u"Two"_s);
    QFile existing{dir.filePath(u"One %1.flac"_s)};
    ASSERT_TRUE(existing.open(QIODevice::WriteOnly));
    existing.close();
    recorder.save(rows.back().id);
    recorder.save(rows.front().id);
    recorder.setSource({});
    ASSERT_TRUE(QTest::qWaitFor([&] { return rows.size() == 2 && rows.front().saved && rows.back().saved; }));
    EXPECT_EQ(existing.size(), 0);
    EXPECT_EQ(rows.back().path, dir.filePath(u"One %1 (2).flac"_s));
    EXPECT_TRUE(rows.front().partial);
    for(const auto& row : rows) {
        QFile file{row.path};
        ASSERT_TRUE(file.open(QIODevice::ReadOnly));
        EXPECT_EQ(file.read(4), "fLaC");
    }
}

TEST(StreamRecorderTest, ContinuousRecordingIgnoresTitleChangesAndFinishesOnShutdown)
{
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());

    AudioEncoderRegistry registry;
    registry.addEncoderBackend(u"ffmpeg"_s, u"FFmpeg"_s, [] { return std::make_unique<FFmpegEncoder>(); });
    auto loader = std::make_shared<AudioLoader>();
    loader->addReader(u"TagLib"_s, [] { return std::make_unique<TagLibReader>(); });
    StreamRecorder recorder{&registry, loader, nullptr};
    auto options       = recorder.settings();
    options.folder     = dir.path();
    options.pattern    = u"Programme"_s;
    const bool hasOpus = registry.encoderInfo(u"opus"_s).has_value();
    if(!hasOpus && !registry.encoderInfo(u"vorbis"_s)) {
        options.encoder.id = u"flac"_s;
    }
    const auto encoder = options.resolveEncoder(registry);
    ASSERT_TRUE(encoder);
    if(hasOpus) {
        EXPECT_EQ(encoder->profile.formatId, u"opus"_s);
        EXPECT_EQ(encoder->profile.mode, EncoderMode::VariableBitrate);
        EXPECT_EQ(encoder->profile.bitrateKbps, 128);
    }
    else if(options.encoder.id.isEmpty()) {
        EXPECT_EQ(encoder->profile.formatId, u"vorbis"_s);
    }

    recorder.configure(options);
    auto stream = std::make_shared<AudioStream>(1, Format, Rate * 4);
    Track track{u"https://example.org/radio"_s};
    track.setTitle(u"First"_s);
    track.setArtists({u"Artist"_s});
    track.replaceExtraTag(u"STATION"_s, u"Test Radio"_s);
    stream->setTrack(track);
    recorder.setSource(stream);
    recorder.recordContinuously(true);
    ASSERT_TRUE(QTest::qWaitFor([&] { return stream->capturing(); }));
    track.setTitle(u"Second"_s);
    stream->appendTimedTrackChange(1000, track);
    std::vector audio(Rate * 4, 0.25);
    ASSERT_EQ(stream->writer().write(audio.data(), audio.size()), audio.size());
    ASSERT_EQ(stream->read(audio.data(), Rate * 2), Rate * 2);
    ASSERT_TRUE(QTest::qWaitFor([&] { return recorder.recording() && recorder.recordings().front().seconds == 2; }));
    ASSERT_EQ(recorder.recordings().size(), 1);
    EXPECT_EQ(QFileInfo{recorder.recordings().front().path}.absolutePath(), dir.path());
    const auto programme = recorder.recordings().front().track;
    EXPECT_EQ(programme.artist(), u"Test Radio"_s);
    recorder.shutdown();
    EXPECT_FALSE(stream->capturing());
    Track saved{dir.filePath(u"Programme."_s + encoder->profile.extension)};
    ASSERT_TRUE(loader->readTrackMetadata(saved));
    EXPECT_EQ(saved.artist(), u"Test Radio"_s);
    EXPECT_EQ(saved.title(), u"Test Radio — "_s + programme.title());
    EXPECT_TRUE(QDate::fromString(saved.date(), Qt::ISODate).isValid());
}

TEST(StreamRecorderTest, RestoresAutomaticModeAndSplitsOnlyOnNewTitles)
{
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());

    const auto settingsPath = dir.filePath(u"settings.ini"_s);
    AudioEncoderRegistry registry;
    registry.addEncoderBackend(u"ffmpeg"_s, u"FFmpeg"_s, [] { return std::make_unique<FFmpegEncoder>(); });

    {
        SettingsManager settings{settingsPath};
        CoreSettings coreSettings{&settings};
        StreamRecorder recorder{&registry, {}, &settings};
        auto options           = recorder.settings();
        options.encoder.id     = u"flac"_s;
        options.mode           = RecordingMode::Automatic;
        options.minimumSeconds = 0;
        options.folder         = dir.path();
        options.pattern        = u"%title%"_s;
        recorder.configure(options);
        settings.storeSettings();
    }

    SettingsManager settings{settingsPath};
    CoreSettings coreSettings{&settings};
    StreamRecorder recorder{&registry, {}, &settings};
    ASSERT_EQ(recorder.settings().mode, RecordingMode::Automatic);

    auto stream = std::make_shared<AudioStream>(1, Format, Rate * 4);
    Track track{u"https://example.org/radio"_s};
    track.setTitle(u"First"_s);
    stream->setTrack(track);
    std::vector audio(Rate * 2, 0.25);
    ASSERT_EQ(stream->writer().write(audio.data(), audio.size()), audio.size());
    track.setBitrate(192);
    stream->appendCaptureChange(track);
    ASSERT_EQ(stream->writer().write(audio.data(), audio.size()), audio.size());
    track.setTitle(u"Second"_s);
    stream->appendCaptureChange(track);
    recorder.setSource(stream);
    ASSERT_TRUE(QTest::qWaitFor([&] { return stream->capturing(); }));

    std::vector<double> output(Rate * 4);
    ASSERT_EQ(stream->read(output.data(), Rate * 2), Rate * 2);
    ASSERT_EQ(stream->writer().write(audio.data(), audio.size()), audio.size());
    ASSERT_EQ(stream->read(output.data(), Rate), Rate);
    recorder.setSource({});

    const auto& rows = recorder.recordings();
    ASSERT_TRUE(QTest::qWaitFor([&] { return rows.size() == 2 && rows.front().saved && rows.back().saved; }));
    EXPECT_EQ(rows.back().seconds, 2);
    EXPECT_EQ(rows.back().path, dir.filePath(u"First.flac"_s));
    EXPECT_EQ(rows.front().seconds, 1);
    EXPECT_EQ(rows.front().path, dir.filePath(u"Second.flac"_s));
}

TEST(StreamRecorderTest, FailedAutomaticSaveCanBeRetried)
{
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());

    QFile blocked{dir.filePath(u"not-a-directory"_s)};
    ASSERT_TRUE(blocked.open(QIODevice::WriteOnly));
    blocked.close();

    AudioEncoderRegistry registry;
    registry.addEncoderBackend(u"ffmpeg"_s, u"FFmpeg"_s, [] { return std::make_unique<FFmpegEncoder>(); });
    StreamRecorder recorder{&registry, {}, nullptr};

    auto options           = recorder.settings();
    options.encoder.id     = u"flac"_s;
    options.mode           = RecordingMode::Automatic;
    options.minimumSeconds = 0;
    options.folder         = blocked.fileName();
    recorder.configure(options);

    auto stream = std::make_shared<AudioStream>(1, Format, Rate * 2);
    stream->setTrack(Track{u"https://example.org/radio"_s});
    recorder.setSource(stream);
    ASSERT_TRUE(QTest::qWaitFor([&] { return stream->capturing(); }));

    std::vector audio(Rate * 2, 0.25);
    ASSERT_EQ(stream->writer().write(audio.data(), audio.size()), audio.size());
    ASSERT_EQ(stream->read(audio.data(), Rate), Rate);
    recorder.setSource({});
    const auto& rows = recorder.recordings();
    ASSERT_TRUE(QTest::qWaitFor([&] { return rows.size() == 1 && !rows.front().error.isEmpty(); }));
    ASSERT_TRUE(QFileInfo::exists(rows.front().path));
    const auto target = dir.filePath(u"recovered.flac"_s);
    recorder.save(rows.front().id, target);
    ASSERT_TRUE(QTest::qWaitFor([&] { return rows.front().saved; }));
    recorder.setSource(stream);
    ASSERT_TRUE(QTest::qWaitFor([&] { return stream->capturing(); }));
    ASSERT_EQ(stream->writer().write(audio.data(), audio.size()), audio.size());
    ASSERT_EQ(stream->read(audio.data(), Rate), Rate);
    ASSERT_TRUE(QTest::qWaitFor([&] { return recorder.recording(); }));
    const auto pending = rows.front().path;
    recorder.shutdown();
    EXPECT_TRUE(QFileInfo::exists(target));
    EXPECT_TRUE(QFileInfo::exists(pending));
}

TEST(StreamRecorderTest, RetentionRemovesOnlyOldTemporaryFiles)
{
    AudioEncoderRegistry registry;
    registry.addEncoderBackend(u"ffmpeg"_s, u"FFmpeg"_s, [] { return std::make_unique<FFmpegEncoder>(); });
    StreamRecorder recorder{&registry, {}, nullptr};

    auto options           = recorder.settings();
    options.encoder.id     = u"flac"_s;
    options.mode           = RecordingMode::Temporary;
    options.limit          = 1;
    options.minimumSeconds = 0;
    recorder.configure(options);

    const QSignalSpy added{&recorder, &StreamRecorder::recordingAdded};
    const QSignalSpy updated{&recorder, &StreamRecorder::recordingUpdated};
    const QSignalSpy removed{&recorder, &StreamRecorder::recordingRemoved};

    QString previous;
    for(int i{0}; i < 2; ++i) {
        auto stream = std::make_shared<AudioStream>(i + 1, Format, Rate * 2);
        stream->setTrack(Track{u"https://example.org/radio"_s});
        recorder.setSource(stream);
        ASSERT_TRUE(QTest::qWaitFor([&] { return stream->capturing(); }));
        std::vector audio(Rate * 2, 0.25);
        ASSERT_EQ(stream->writer().write(audio.data(), audio.size()), audio.size());
        ASSERT_EQ(stream->read(audio.data(), Rate), Rate);
        recorder.setSource({});
        ASSERT_TRUE(QTest::qWaitFor([&] {
            return recorder.recordings().size() == 1 && !recorder.recording()
                && recorder.recordings().front().path != previous;
        }));

        if(!previous.isEmpty()) {
            EXPECT_FALSE(QFileInfo::exists(previous));
        }

        const auto& recording = recorder.recordings().front();
        ASSERT_EQ(added.size(), i + 1);
        EXPECT_EQ(added.last().at(0).value<StreamRecording>().id, recording.id);
        ASSERT_FALSE(updated.empty());
        EXPECT_EQ(updated.last().at(0).toInt(), 0);
        EXPECT_EQ(updated.last().at(1).value<StreamRecording>().id, recording.id);
        EXPECT_FALSE(updated.last().at(1).value<StreamRecording>().active);
        previous = recording.path;
        EXPECT_TRUE(QFileInfo::exists(previous));
    }

    ASSERT_EQ(removed.size(), 1);
    EXPECT_EQ(removed.first().at(0).toInt(), 1);
    recorder.discard(recorder.recordings().front().id);
    ASSERT_TRUE(QTest::qWaitFor([&] { return recorder.recordings().empty(); }));
    ASSERT_EQ(removed.size(), 2);
    EXPECT_EQ(removed.last().at(0).toInt(), 0);
    recorder.shutdown();
    EXPECT_FALSE(QFileInfo::exists(previous));
}
} // namespace
} // namespace Fooyin::Testing

int main(int argc, char* argv[])
{
    const QCoreApplication app{argc, argv};
    const QTemporaryDir cache;
    qputenv("XDG_CACHE_HOME", cache.path().toUtf8());
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
