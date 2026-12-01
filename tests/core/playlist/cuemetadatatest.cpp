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

#include <core/constants.h>
#include <core/coresettings.h>
#include <core/engine/audioloader.h>
#include <core/engine/input/taglibparser.h>
#include <core/playlist/cuedocument.h>
#include <core/playlist/cuemetadata.h>
#include <core/playlist/parsers/cueparser.h>

#include <QBuffer>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <gtest/gtest.h>

using namespace Qt::StringLiterals;

namespace Fooyin::Testing {
class CueMetadataTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(dir.isValid());
        loader.addReader(u"TagLib"_s, [] { return std::make_unique<TagLibReader>(); });
        setPriority(CueMetadataPriority::Automatic);
        setDestination(CueEditDestination::Automatic);

        FySettings settings;
        settings.remove(QString::fromLatin1(CueGlobalFieldsKey));
        settings.remove(QString::fromLatin1(CueInheritedFieldsKey));
        settings.sync();
    }

    void TearDown() override
    {
        setPriority(CueMetadataPriority::Automatic);
        setDestination(CueEditDestination::Automatic);

        FySettings settings;
        settings.remove(QString::fromLatin1(CueGlobalFieldsKey));
        settings.remove(QString::fromLatin1(CueInheritedFieldsKey));
        settings.sync();
    }

    void setPriority(CueMetadataPriority priority)
    {
        FySettings settings;
        settings.setValue(QString::fromLatin1(CueMetadataPriorityKey), static_cast<int>(priority));
        settings.sync();
    }

    void setDestination(CueEditDestination destination)
    {
        FySettings settings;
        settings.setValue(QString::fromLatin1(CueEditDestinationKey), static_cast<int>(destination));
        settings.sync();
    }

    QString source(const QString& name, const QString& title)
    {
        const QString path = dir.filePath(name);
        EXPECT_TRUE(QFile::copy(testFilePath(u"data/audio/audiotest.flac"_s), path));
        Track track{path};
        EXPECT_TRUE(loader.readTrackMetadata(track));
        track.setTitle(title);
        track.setAlbum(u"File album"_s);
        track.setComposers({});
        EXPECT_TRUE(loader.writeTrackMetadata(track, AudioReader::Metadata));
        return path;
    }

    QString sheet(const QByteArray& data)
    {
        const QString path = dir.filePath(u"album.cue"_s);
        QFile file{path};
        EXPECT_TRUE(file.open(QIODevice::WriteOnly));
        EXPECT_EQ(file.write(data), data.size());
        return path;
    }

    QByteArray contents(const QString& path)
    {
        QFile file{path};
        EXPECT_TRUE(file.open(QIODevice::ReadOnly));
        return file.readAll();
    }

    TrackList read(const QString& path, bool embedded = false)
    {
        QByteArray data;
        if(embedded) {
            Track parent{path};
            EXPECT_TRUE(loader.readTrackMetadata(parent));
            const auto sheets = parent.extraTag(u"CUESHEET"_s);
            if(sheets.empty()) {
                return {};
            }
            data = sheets.front().toUtf8();
        }
        else {
            data = contents(path);
        }
        QBuffer buffer{&data};
        EXPECT_TRUE(buffer.open(QIODevice::ReadOnly));
        PlaylistParser::ReadPlaylistEntry reader;
        reader.readTrack = [this](const Track& source) {
            Track track{source};
            EXPECT_TRUE(loader.readTrackMetadata(track));
            return track;
        };
        CueParser parser;
        return parser.readPlaylist(&buffer, path, embedded ? QDir{} : QDir{dir.path()}, reader, false);
    }

    QByteArray sharedSheet()
    {
        return R"(REM DISCID 12345678
TITLE "CUE album"
FILE "image.flac" WAVE
  TRACK 01 AUDIO
    TITLE "First"
    FLAGS PRE
    INDEX 01 00:00:00
  TRACK 02 AUDIO
    TITLE "Second"
    INDEX 00 00:00:40
    INDEX 01 00:00:50
)";
    }

    QTemporaryDir dir;
    AudioLoader loader;
};

TEST_F(CueMetadataTest, SplitFilePregapsKeepMetadataWithTheCorrectAudioFile)
{
    const auto first  = source(u"one.flac"_s, u"File one"_s);
    const auto second = source(u"two.flac"_s, u"File two"_s);
    const auto cue    = sheet(R"(TITLE "CUE album"
FILE "one.flac" WAVE
  TRACK 01 AUDIO
    TITLE "CUE one"
    INDEX 01 00:00:00
  TRACK 02 AUDIO
    TITLE "CUE two"
    SONGWRITER "Second composer"
    INDEX 00 00:01:00
FILE "two.flac" WAVE
    INDEX 01 00:00:00
)");
    auto tracks       = read(cue);
    ASSERT_EQ(tracks.size(), 2);
    EXPECT_EQ(tracks[0].filepath(), first);
    EXPECT_EQ(tracks[1].filepath(), second);
    EXPECT_EQ(tracks[0].title(), u"File one"_s);
    EXPECT_EQ(tracks[1].title(), u"File two"_s);
    EXPECT_EQ(tracks[1].composer(), u"Second composer"_s);
    EXPECT_EQ(tracks[1].offset(), 0);
    EXPECT_EQ(tracks[1].album(), u"File album"_s);
    EXPECT_TRUE(tracks[0].isMetadataEditable(loader.canWriteMetadata(tracks[0])));
    EXPECT_TRUE(tracks[1].isMetadataEditable(loader.canWriteMetadata(tracks[1])));
    setPriority(CueMetadataPriority::CueSheet);
    tracks = read(cue);
    ASSERT_EQ(tracks.size(), 2);
    EXPECT_EQ(tracks[0].title(), u"CUE one"_s);
    EXPECT_EQ(tracks[1].title(), u"CUE two"_s);
    EXPECT_EQ(tracks[1].album(), u"CUE album"_s);
}

TEST_F(CueMetadataTest, AutomaticEditsIndividualFileTagsAndPreservesTheSheet)
{
    const auto audio = source(u"one.flac"_s, u"File title"_s);
    const auto cue   = sheet(
        "TITLE \"CUE album\"\nFILE \"one.flac\" WAVE\nTRACK 01 AUDIO\nTITLE \"CUE title\"\nINDEX 01 00:00:00\n");
    const auto original = contents(cue);
    auto tracks         = read(cue);
    ASSERT_EQ(tracks.size(), 1);
    tracks[0].setTitle(u"Edited file title"_s);
    ASSERT_TRUE(loader.writeTrackMetadata(tracks[0], AudioReader::Metadata));
    EXPECT_EQ(contents(cue), original);

    Track reloaded{audio};
    ASSERT_TRUE(loader.readTrackMetadata(reloaded));
    EXPECT_EQ(reloaded.title(), u"Edited file title"_s);
    EXPECT_EQ(read(cue)[0].title(), reloaded.title());
}

TEST_F(CueMetadataTest, AutomaticEditsSharedCueTracksWithoutChangingAudioOrOtherTracks)
{
    const auto audio         = source(u"image.flac"_s, u"Container title"_s);
    const auto cue           = sheet(sharedSheet());
    const auto originalAudio = contents(audio);
    auto tracks              = read(cue);
    ASSERT_EQ(tracks.size(), 2);
    EXPECT_EQ(tracks[0].title(), u"First"_s);
    EXPECT_EQ(tracks[1].title(), u"Second"_s);
    EXPECT_TRUE(loader.canWriteMetadata(tracks[0]));
    tracks[0].setTitle(u"Edited first"_s);
    tracks[0].setGenres({u"Classical"_s, u"Opera"_s});
    tracks[0].setAlbum(u"Edited album"_s);
    ASSERT_TRUE(loader.writeTrackMetadata(tracks[0], AudioReader::Metadata));
    tracks[1].setTitle(u"Edited second"_s);
    ASSERT_TRUE(loader.writeTrackMetadata(tracks[1], AudioReader::Metadata));

    const auto reloaded = read(cue);
    ASSERT_EQ(reloaded.size(), 2);
    EXPECT_EQ(reloaded[0].title(), u"Edited first"_s);
    EXPECT_EQ(reloaded[1].title(), u"Edited second"_s);
    EXPECT_EQ(reloaded[0].genres(), (QStringList{u"Classical"_s, u"Opera"_s}));
    EXPECT_EQ(reloaded[0].album(), u"Edited album"_s);
    EXPECT_EQ(reloaded[1].album(), u"Edited album"_s);
    EXPECT_EQ(reloaded[1].offset(), 50 * 1000 / 75);

    const auto saved = contents(cue);
    EXPECT_TRUE(saved.contains("REM DISCID 12345678\n"));
    EXPECT_TRUE(saved.contains("    FLAGS PRE\n"));
    EXPECT_TRUE(saved.contains("    INDEX 00 00:00:40\n    INDEX 01 00:00:50\n"));
    EXPECT_EQ(contents(audio), originalAudio);
}

TEST_F(CueMetadataTest, SharedGenreComposerAndPerformerEditsRetainTrackOverrides)
{
    source(u"image.flac"_s, u"Container title"_s);
    auto data = sharedSheet();
    data.prepend("REM GENRE \"Album genre\"\nSONGWRITER \"Album composer\"\nREM PERFORMER \"Album performer\"\n");
    data.replace("    TITLE \"Second\"\n",
                 "    TITLE \"Second\"\n    REM GENRE \"Track genre\"\n"
                 "    SONGWRITER \"Track composer\"\n    REM PERFORMER \"Track performer\"\n");
    const auto cue = sheet(data);
    auto tracks    = read(cue);
    ASSERT_EQ(tracks.size(), 2);
    tracks[0].setGenres({u"New album genre"_s});
    tracks[0].setComposers({u"New album composer"_s});
    tracks[0].setPerformers({u"New album performer"_s});
    ASSERT_TRUE(loader.writeTrackMetadata(tracks[0], AudioReader::Metadata));
    tracks = read(cue);
    ASSERT_EQ(tracks.size(), 2);
    EXPECT_EQ(tracks[0].genre(), u"New album genre"_s);
    EXPECT_EQ(tracks[0].composer(), u"New album composer"_s);
    EXPECT_EQ(tracks[0].performer(), u"New album performer"_s);
    EXPECT_EQ(tracks[1].genre(), u"Track genre"_s);
    EXPECT_EQ(tracks[1].composer(), u"Track composer"_s);
    EXPECT_EQ(tracks[1].performer(), u"Track performer"_s);

    const auto document = CueDocument::parse(QString::fromUtf8(contents(cue)));
    for(const QString& field : {u"GENRE"_s, u"COMPOSER"_s, u"PERFORMER"_s}) {
        EXPECT_TRUE(document.metadata().contains(field));
        EXPECT_FALSE(document.tracks()[0].metadata.contains(field));
    }
    tracks[1].setGenres({u"New track genre"_s});
    tracks[1].setComposers({u"New track composer"_s});
    tracks[1].setPerformers({u"New track performer"_s});
    ASSERT_TRUE(loader.writeTrackMetadata(tracks[1], AudioReader::Metadata));
    tracks = read(cue);
    ASSERT_EQ(tracks.size(), 2);
    EXPECT_EQ(tracks[0].genre(), u"New album genre"_s);
    EXPECT_EQ(tracks[0].composer(), u"New album composer"_s);
    EXPECT_EQ(tracks[0].performer(), u"New album performer"_s);
    EXPECT_EQ(tracks[1].genre(), u"New track genre"_s);
    EXPECT_EQ(tracks[1].composer(), u"New track composer"_s);
    EXPECT_EQ(tracks[1].performer(), u"New track performer"_s);
}

TEST_F(CueMetadataTest, ConfiguredGlobalFieldsRemoveEmbeddedOverridesAcrossTracks)
{
    const auto audio = source(u"image.flac"_s, u"Container title"_s);
    Track parent{audio};
    ASSERT_TRUE(loader.readTrackMetadata(parent));
    parent.replaceExtraTag(u"CUESHEET"_s, QString::fromUtf8(sharedSheet()));
    parent.replaceExtraTag(u"CUE_TRACK02_MOOD"_s, u"Old override"_s);
    ASSERT_TRUE(loader.writeTrackMetadata(parent, AudioReader::Metadata));
    {
        FySettings settings;
        settings.setValue(QString::fromLatin1(CueGlobalFieldsKey), QStringList{u"MOOD"_s});
        settings.sync();
    }
    auto tracks = read(audio, true);
    ASSERT_EQ(tracks.size(), 2);
    tracks[0].replaceExtraTag(u"MOOD"_s, u"Global mood"_s);
    ASSERT_TRUE(loader.writeTrackMetadata(tracks[0], AudioReader::Metadata));
    tracks = read(audio, true);
    ASSERT_EQ(tracks.size(), 2);
    EXPECT_EQ(tracks[0].extraTag(u"MOOD"_s), QStringList{u"Global mood"_s});
    EXPECT_EQ(tracks[1].extraTag(u"MOOD"_s), QStringList{u"Global mood"_s});
    ASSERT_TRUE(loader.readTrackMetadata(parent));
    EXPECT_TRUE(parent.extraTag(u"CUE_TRACK02_MOOD"_s).isEmpty());
}

TEST_F(CueMetadataTest, PriorityAndEditDestinationAreIndependent)
{
    source(u"one.flac"_s, u"File title"_s);
    const auto cue = sheet("FILE \"one.flac\" WAVE\nTRACK 01 AUDIO\nTITLE \"CUE title\"\nINDEX 01 00:00:00\n");
    setDestination(CueEditDestination::CueSheet);
    auto tracks = read(cue);
    ASSERT_EQ(tracks.size(), 1);
    tracks[0].setTitle(u"Edited CUE title"_s);
    ASSERT_TRUE(loader.writeTrackMetadata(tracks[0], AudioReader::Metadata));
    EXPECT_EQ(read(cue)[0].title(), u"File title"_s);
    setPriority(CueMetadataPriority::CueSheet);
    EXPECT_EQ(read(cue)[0].title(), u"Edited CUE title"_s);
}

TEST_F(CueMetadataTest, RejectsOrdinaryFileTagWritesForSharedAudio)
{
    const auto audio = source(u"image.flac"_s, u"Container title"_s);
    const auto cue   = sheet(sharedSheet());
    setDestination(CueEditDestination::AudioFiles);
    auto tracks = read(cue);
    ASSERT_EQ(tracks.size(), 2);

    const auto original = contents(audio);
    EXPECT_FALSE(loader.canWriteMetadata(tracks[0]));
    tracks[0].setTitle(u"Unsafe shared title"_s);
    EXPECT_FALSE(loader.writeTrackMetadata(tracks[0], AudioReader::Metadata));
    EXPECT_EQ(contents(audio), original);
}

TEST_F(CueMetadataTest, ClearingCueMetadataDoesNotRestoreTheFileValue)
{
    source(u"image.flac"_s, u"Container title"_s);
    const auto cue = sheet(sharedSheet());
    auto tracks    = read(cue);
    ASSERT_EQ(tracks.size(), 2);
    tracks[0].setTitle({});
    ASSERT_TRUE(loader.writeTrackMetadata(tracks[0], AudioReader::Metadata));
    EXPECT_TRUE(read(cue)[0].title().isEmpty());
}

TEST_F(CueMetadataTest, EmbeddedEditsPreserveOtherTrackOverridesAndParentTags)
{
    const auto audio = source(u"image.flac"_s, u"Container title"_s);
    Track parent{audio};
    ASSERT_TRUE(loader.readTrackMetadata(parent));
    parent.replaceExtraTag(u"CUESHEET"_s, QString::fromUtf8(sharedSheet()));
    parent.replaceExtraTag(u"CUE_TRACK02_TITLE"_s, u"Override title"_s);
    parent.replaceExtraTag(u"CUE_TRACK02_COMPOSER"_s, u"Override composer"_s);
    ASSERT_TRUE(loader.writeTrackMetadata(parent, AudioReader::Metadata));

    auto tracks = read(audio, true);
    ASSERT_EQ(tracks.size(), 2);
    EXPECT_EQ(tracks[1].title(), u"Override title"_s);
    tracks[1].setTitle(u"Edited embedded title"_s);
    ASSERT_TRUE(loader.writeTrackMetadata(tracks[1], AudioReader::Metadata));
    tracks = read(audio, true);
    ASSERT_EQ(tracks.size(), 2);
    EXPECT_EQ(tracks[0].title(), u"First"_s);
    EXPECT_EQ(tracks[1].title(), u"Edited embedded title"_s);
    EXPECT_EQ(tracks[1].composer(), u"Override composer"_s);
    Track reloaded{audio};
    ASSERT_TRUE(loader.readTrackMetadata(reloaded));
    EXPECT_EQ(reloaded.title(), u"Container title"_s);
    EXPECT_EQ(reloaded.album(), u"File album"_s);
    EXPECT_TRUE(reloaded.extraTag(u"CUE_TRACK02_TITLE"_s).isEmpty());
    EXPECT_EQ(reloaded.extraTag(u"CUE_TRACK02_COMPOSER"_s), QStringList{u"Override composer"_s});
}
TEST_F(CueMetadataTest, EmbeddedAlbumEditSupersedesAlbumOverridesOnOtherTracks)
{
    const auto audio = source(u"image.flac"_s, u"Container title"_s);
    Track parent{audio};
    ASSERT_TRUE(loader.readTrackMetadata(parent));
    parent.replaceExtraTag(u"CUESHEET"_s, QString::fromUtf8(sharedSheet()));
    parent.replaceExtraTag(u"CUE_TRACK02_ALBUM"_s, u"Obsolete album override"_s);
    ASSERT_TRUE(loader.writeTrackMetadata(parent, AudioReader::Metadata));

    auto tracks = read(audio, true);
    ASSERT_EQ(tracks.size(), 2);
    tracks[0].setAlbum(u"Edited global album"_s);
    ASSERT_TRUE(loader.writeTrackMetadata(tracks[0], AudioReader::Metadata));

    const auto reloaded = read(audio, true);
    ASSERT_EQ(reloaded.size(), 2);
    EXPECT_EQ(reloaded[0].album(), u"Edited global album"_s);
    EXPECT_EQ(reloaded[1].album(), u"Edited global album"_s);
    ASSERT_TRUE(loader.readTrackMetadata(parent));

    const auto sheets = parent.extraTag(u"CUESHEET"_s);
    ASSERT_EQ(sheets.size(), 1);
    EXPECT_TRUE(sheets[0].startsWith(u"TITLE \"Edited global album\"\n"_s));
    EXPECT_TRUE(parent.extraTag(u"CUE_TRACK02_ALBUM"_s).isEmpty());
}

TEST_F(CueMetadataTest, PerEditDestinationOverridesPreferenceWithoutChangingIt)
{
    const auto audio = source(u"one.flac"_s, u"File title"_s);
    const auto cue   = sheet("FILE \"one.flac\" WAVE\nTRACK 01 AUDIO\nTITLE \"CUE title\"\nINDEX 01 00:00:00\n");
    auto tracks      = read(cue);
    ASSERT_EQ(tracks.size(), 1);
    setDestination(CueEditDestination::AudioFiles);
    CueMetadataIO::setEditDestination(tracks[0], CueEditDestination::CueSheet);
    tracks[0].setTitle(u"Saved to sheet"_s);
    EXPECT_TRUE(loader.canWriteMetadata(tracks[0]));
    ASSERT_TRUE(loader.writeTrackMetadata(tracks[0], AudioReader::Metadata));
    EXPECT_TRUE(contents(cue).contains("TITLE \"Saved to sheet\""));
    Track parent{audio};
    ASSERT_TRUE(loader.readTrackMetadata(parent));
    EXPECT_EQ(parent.title(), u"File title"_s);
    EXPECT_EQ(FySettings{}.value(QString::fromLatin1(CueEditDestinationKey)).toInt(),
              static_cast<int>(CueEditDestination::AudioFiles));
    CueMetadataIO::setEditDestination(tracks[0], CueEditDestination::Automatic);
    EXPECT_EQ(CueMetadataIO::editDestination(tracks[0]), CueEditDestination::AudioFiles);
    EXPECT_FALSE(tracks[0].hasExtraProperty(QString::fromLatin1(CueEditDestinationProperty)));

    setDestination(CueEditDestination::CueSheet);
    CueMetadataIO::setEditDestination(tracks[0], CueEditDestination::AudioFiles);
    tracks[0].setTitle(u"Saved to audio"_s);
    ASSERT_TRUE(loader.writeTrackMetadata(tracks[0], AudioReader::Metadata));
    ASSERT_TRUE(loader.readTrackMetadata(parent));
    EXPECT_EQ(parent.title(), u"Saved to audio"_s);
    EXPECT_TRUE(contents(cue).contains("TITLE \"Saved to sheet\""));
}

TEST_F(CueMetadataTest, PerEditOverrideCannotForceOrdinaryTagsForSharedAudio)
{
    source(u"image.flac"_s, u"Container title"_s);
    const auto cue = sheet(sharedSheet());
    auto tracks    = read(cue);
    ASSERT_EQ(tracks.size(), 2);
    CueMetadataIO::setEditDestination(tracks[0], CueEditDestination::AudioFiles);
    EXPECT_FALSE(loader.canWriteMetadata(tracks[0]));
    EXPECT_FALSE(loader.writeTrackMetadata(tracks[0], AudioReader::Metadata));
    CueMetadataIO::setEditDestination(tracks[0], CueEditDestination::CueSheet);
    EXPECT_TRUE(loader.canWriteMetadata(tracks[0]));
}

TEST_F(CueMetadataTest, ExplicitFilePriorityKeepsSharedCueTrackIdentity)
{
    source(u"image.flac"_s, u"Container title"_s);
    const auto cue = sheet(sharedSheet());
    setPriority(CueMetadataPriority::AudioFiles);
    const auto tracks = read(cue);
    ASSERT_EQ(tracks.size(), 2);
    EXPECT_EQ(tracks[0].title(), u"Container title"_s);
    EXPECT_EQ(tracks[1].title(), u"Container title"_s);
    EXPECT_EQ(tracks[0].trackNumber(), u"01"_s);
    EXPECT_EQ(tracks[1].trackNumber(), u"02"_s);
    EXPECT_EQ(tracks[1].offset(), 50 * 1000 / 75);
}

TEST_F(CueMetadataTest, ClearingCueReplayGainDoesNotRestoreTheSharedFileGain)
{
    const auto audio = source(u"image.flac"_s, u"Container title"_s);
    Track parent{audio};
    ASSERT_TRUE(loader.readTrackMetadata(parent));
    parent.setRGTrackGain(-4.0F);
    ASSERT_TRUE(loader.writeTrackMetadata(parent, AudioReader::Metadata));

    auto data = sharedSheet();
    data.replace("    TITLE \"First\"\n", "    TITLE \"First\"\n    REM REPLAYGAIN_TRACK_GAIN -7.0 dB\n");
    const auto cue = sheet(data);
    auto tracks    = read(cue);
    ASSERT_EQ(tracks.size(), 2);
    EXPECT_FLOAT_EQ(tracks[0].rgTrackGain(), -7.0F);
    tracks[0].setRGTrackGain(Constants::InvalidGain);
    ASSERT_TRUE(loader.writeTrackMetadata(tracks[0], AudioReader::Metadata));
    EXPECT_FALSE(read(cue)[0].hasTrackGain());
}

TEST_F(CueMetadataTest, ExistingCueTracksWithoutLayoutPropertiesCanStillEditTheSheet)
{
    source(u"image.flac"_s, u"Container title"_s);
    const auto cue = sheet(sharedSheet());
    auto tracks    = read(cue);
    ASSERT_EQ(tracks.size(), 2);
    tracks[0].clearExtraProperties();
    tracks[0].setTitle(u"Edited legacy track"_s);
    ASSERT_TRUE(loader.writeTrackMetadata(tracks[0], AudioReader::Metadata));
    EXPECT_EQ(read(cue)[0].title(), u"Edited legacy track"_s);
}

TEST_F(CueMetadataTest, RechecksTheLayoutBeforeWritingIndividualFileTags)
{
    const auto audio = source(u"image.flac"_s, u"File title"_s);
    const auto cue   = sheet("FILE \"image.flac\" WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n");
    auto tracks      = read(cue);
    ASSERT_EQ(tracks.size(), 1);
    EXPECT_TRUE(loader.canWriteMetadata(tracks[0]));
    sheet(sharedSheet());
    tracks[0].setTitle(u"Must not replace the shared title"_s);
    EXPECT_FALSE(loader.writeTrackMetadata(tracks[0], AudioReader::Metadata));
    Track reloaded{audio};
    ASSERT_TRUE(loader.readTrackMetadata(reloaded));
    EXPECT_EQ(reloaded.title(), u"File title"_s);
}

TEST_F(CueMetadataTest, PreservesTheCueModificationTimeWhenRequested)
{
    source(u"image.flac"_s, u"Container title"_s);
    const auto cue    = sheet(sharedSheet());
    const auto before = QFileInfo{cue}.lastModified().toMSecsSinceEpoch();
    auto tracks       = read(cue);
    ASSERT_EQ(tracks.size(), 2);
    tracks[0].setTitle(u"Edited first"_s);
    ASSERT_TRUE(loader.writeTrackMetadata(tracks[0], AudioReader::Metadata | AudioReader::PreserveTimestamps));
    EXPECT_EQ(QFileInfo{cue}.lastModified().toMSecsSinceEpoch(), before);
    EXPECT_EQ(read(cue)[0].title(), u"Edited first"_s);
}

} // namespace Fooyin::Testing

int main(int argc, char* argv[])
{
    const QTemporaryDir configDir{QDir::tempPath() + u"/fooyin-cue-config-XXXXXX"_s};
    qputenv("XDG_CONFIG_HOME", configDir.path().toUtf8());
    QStandardPaths::setTestModeEnabled(true);
    const QCoreApplication application{argc, argv};
    QCoreApplication::setApplicationName(u"fooyin-cue-test"_s);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
