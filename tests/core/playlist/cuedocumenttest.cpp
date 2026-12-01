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

#include <core/playlist/cuedocument.h>

#include <gtest/gtest.h>

using namespace Qt::StringLiterals;

namespace Fooyin::Testing {
TEST(CueDocumentTest, PreservesSpacingAndQuotesInsideUnquotedRemValues)
{
    for(const auto& value : {u"Recorded  live"_s, u"Recorded\tlive"_s, u"Recorded \"live\" in  London"_s}) {
        SCOPED_TRACE(value.toStdString());
        const QString text  = u"REM COMMENT "_s + value
                            + u"\nFILE \"album.flac\" WAVE\n"
                              "  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n"_s;
        const auto document = CueDocument::parse(text);
        ASSERT_TRUE(document.metadata().contains(u"COMMENT"_s));
        EXPECT_EQ(document.metadata().at(u"COMMENT"_s), QStringList{value});
        EXPECT_EQ(document.text(), text);
    }
}

TEST(CueDocumentTest, PreservesSpacingInsideQuotedRemValues)
{
    const QString text  = u"REM COMMENT \"Recorded  live\tin London\"\nFILE \"album.flac\" WAVE\n"
                          "  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n"_s;
    const auto document = CueDocument::parse(text);
    ASSERT_TRUE(document.metadata().contains(u"COMMENT"_s));
    EXPECT_EQ(document.metadata().at(u"COMMENT"_s), QStringList{u"Recorded  live\tin London"_s});
    EXPECT_EQ(document.text(), text);
}

TEST(CueDocumentTest, RecognisesTrailingGlobalMetadataWithIndentedTrackMetadata)
{
    for(const auto& indent : {QString{}, u"  "_s, u"\t"_s}) {
        SCOPED_TRACE(indent.toStdString());
        const QString text  = u"FILE \"album.flac\" WAVE\n"_s + indent
                            + u"TRACK 01 AUDIO\n    TITLE \"First\"\n    INDEX 01 00:00:00\n"_s + indent
                            + u"TRACK 02 AUDIO\n    TITLE \"Second\"\n    INDEX 01 01:00:00\n"
                              "TITLE \"Album\"\nPERFORMER \"Album artist\"\nSONGWRITER \"Composer\"\n"
                              "REM DATE 1999\nREM COMMENT \"Album comment\"\n"_s;
        const auto document = CueDocument::parse(text);
        const CueMetadata expected{{u"ALBUM"_s, {u"Album"_s}},
                                   {u"ALBUMARTIST"_s, {u"Album artist"_s}},
                                   {u"COMPOSER"_s, {u"Composer"_s}},
                                   {u"DATE"_s, {u"1999"_s}},
                                   {u"COMMENT"_s, {u"Album comment"_s}}};
        EXPECT_EQ(document.metadata(), expected);
        ASSERT_EQ(document.tracks().size(), 2);
        EXPECT_EQ(document.tracks()[0].metadata, (CueMetadata{{u"TITLE"_s, {u"First"_s}}}));
        EXPECT_EQ(document.tracks()[1].metadata, (CueMetadata{{u"TITLE"_s, {u"Second"_s}}}));
        EXPECT_EQ(document.text(), text);
    }
}

TEST(CueDocumentTest, KeepsTrackMetadataInFullyUnindentedSheets)
{
    const QString text  = u"TITLE \"Album\"\nFILE \"album.flac\" WAVE\n"
                          "TRACK 01 AUDIO\nTITLE \"First\"\nINDEX 01 00:00:00\n"
                          "TRACK 02 AUDIO\nTITLE \"Second\"\nINDEX 01 01:00:00\nREM COMMENT \"Track comment\"\n"_s;
    const auto document = CueDocument::parse(text);
    EXPECT_EQ(document.metadata(), (CueMetadata{{u"ALBUM"_s, {u"Album"_s}}}));
    ASSERT_EQ(document.tracks().size(), 2);
    EXPECT_EQ(document.tracks()[0].metadata, (CueMetadata{{u"TITLE"_s, {u"First"_s}}}));
    EXPECT_EQ(document.tracks()[1].metadata,
              (CueMetadata{{u"TITLE"_s, {u"Second"_s}}, {u"COMMENT"_s, {u"Track comment"_s}}}));
    EXPECT_EQ(document.text(), text);
}

TEST(CueDocumentTest, ParsesIndex01TimestampBoundariesAsExactSectors)
{
    for(const auto& [timestamp, sectors] : std::vector<std::pair<QString, uint64_t>>{
            {u"0:00:00"_s, 0}, {u"00:00:01"_s, 1}, {u"01:00:00"_s, 4500}, {u"999:59:74"_s, 4499999}}) {
        SCOPED_TRACE(timestamp.toStdString());
        const QString text  = u"FILE \"album.flac\" WAVE\nTRACK 01 AUDIO\nINDEX 01 "_s + timestamp + u'\n';
        const auto document = CueDocument::parse(text);
        ASSERT_EQ(document.tracks().size(), 1);
        ASSERT_TRUE(document.tracks()[0].index01.has_value());
        EXPECT_EQ(*document.tracks()[0].index01, sectors);
        EXPECT_EQ(document.text(), text);
    }
}

TEST(CueDocumentTest, RejectsMalformedAndOutOfRangeIndex01Timestamps)
{
    for(const auto& timestamp : {u"00:60:00"_s, u"00:00:75"_s, u"1000:00:00"_s, u"00:0:00"_s, u"00:00:0"_s,
                                 u"-01:00:00"_s, u"prefix00:00:00"_s, u"00:00:00suffix"_s}) {
        SCOPED_TRACE(timestamp.toStdString());
        const QString text  = u"FILE \"album.flac\" WAVE\nTRACK 01 AUDIO\nINDEX 01 "_s + timestamp + u'\n';
        const auto document = CueDocument::parse(text);
        ASSERT_EQ(document.tracks().size(), 1);
        EXPECT_FALSE(document.tracks()[0].index01.has_value());
        EXPECT_EQ(document.text(), text);
    }
}

TEST(CueDocumentTest, AssociatesIndex01WithItsFileAndPreservesSplitFilePregaps)
{
    const QString text  = uR"(TITLE "Album"
FILE "one.flac" WAVE
  TRACK 01 AUDIO
    TITLE "First"
    INDEX 01 00:00:00
  TRACK 02 AUDIO
    TITLE "Second"
    INDEX 00 03:15:00
FILE "two.flac" WAVE
    INDEX 01 00:00:00
)"_s;
    const auto document = CueDocument::parse(text);
    ASSERT_EQ(document.tracks().size(), 2);
    EXPECT_EQ(document.tracks()[0].file, u"one.flac"_s);
    EXPECT_EQ(document.tracks()[1].file, u"two.flac"_s);
    EXPECT_EQ(document.tracks()[1].metadata.at(u"TITLE"_s), QStringList{u"Second"_s});
    EXPECT_EQ(document.sourceKind(0), CueSourceKind::IndividualFile);
    EXPECT_EQ(document.sourceKind(1), CueSourceKind::IndividualFile);
    EXPECT_EQ(document.text(), text);
}

TEST(CueDocumentTest, ClassifiesEachBackingFileInMixedSheets)
{
    const auto document = CueDocument::parse(uR"(FILE "one.flac" WAVE
TRACK 01 AUDIO
INDEX 01 00:00:00
FILE "image.flac" WAVE
TRACK 02 AUDIO
INDEX 01 00:00:00
TRACK 03 AUDIO
INDEX 01 01:00:00
FILE "segment.flac" WAVE
TRACK 04 AUDIO
INDEX 01 00:01:00
)"_s);
    ASSERT_EQ(document.tracks().size(), 4);
    EXPECT_EQ(document.sourceKind(0), CueSourceKind::IndividualFile);
    EXPECT_EQ(document.sourceKind(1), CueSourceKind::SharedFile);
    EXPECT_EQ(document.sourceKind(2), CueSourceKind::SharedFile);
    EXPECT_EQ(document.sourceKind(3), CueSourceKind::SharedFile);
}

TEST(CueDocumentTest, EditsMetadataWithoutChangingUnknownCommandsIndexesOrNewlines)
{
    const QString text = u"REM CUSTOM \"preserve me\"\r\nFILE \"album.flac\" WAVE\r\n"
                         "  TRACK 01 AUDIO\r\n    TITLE \"Old\"\r\n    FLAGS PRE\r\n"
                         "    INDEX 00 00:00:00\r\n    INDEX 01 00:00:10\r\n"
                         "  TRACK 02 AUDIO\r\n    TITLE \"Unchanged\"\r\n    INDEX 01 01:00:00"_s;
    auto document      = CueDocument::parse(text);
    ASSERT_TRUE(document.updateTrack(0, {{u"TITLE"_s, {u"Pietà"_s}}}));
    QString expected = text;
    expected.replace(u"Old"_s, u"Pietà"_s);
    EXPECT_EQ(document.text(), expected);
    EXPECT_EQ(document.tracks()[0].index01, 10);
    EXPECT_EQ(document.tracks()[1].index01, 4500);
}

TEST(CueDocumentTest, KeepsExplicitlyEmptyAndMultipleMetadataValues)
{
    auto document = CueDocument::parse(u"FILE \"album.flac\" WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n"_s);
    ASSERT_TRUE(document.updateTrack(0, {{u"TITLE"_s, {}}, {u"GENRE"_s, {u"Classical"_s, u"Opera"_s}}}));
    EXPECT_EQ(document.tracks()[0].metadata.at(u"TITLE"_s), QStringList{QString{}});
    EXPECT_EQ(document.tracks()[0].metadata.at(u"GENRE"_s), (QStringList{u"Classical"_s, u"Opera"_s}));
}

TEST(CueDocumentTest, AlbumEditsReplaceGlobalFieldsAndRemoveOldTrackOverrides)
{
    auto document = CueDocument::parse(uR"(TITLE "Old album"
PERFORMER "Album artist"
FILE "album.flac" WAVE
  TRACK 01 AUDIO
    TITLE "First"
    REM ALBUM "Old override"
    INDEX 01 00:00:00
  TRACK 02 AUDIO
    TITLE "Second"
    REM ALBUM "Another override"
    INDEX 01 01:00:00
)"_s);
    ASSERT_TRUE(document.updateTrack(0, {{u"ALBUM"_s, {u"New album"_s}}, {u"ALBUMARTIST"_s, {u"New artist"_s}}}));
    EXPECT_EQ(document.metadata().at(u"ALBUM"_s), QStringList{u"New album"_s});
    EXPECT_EQ(document.metadata().at(u"ALBUMARTIST"_s), QStringList{u"New artist"_s});
    EXPECT_TRUE(document.text().startsWith(u"TITLE \"New album\"\nPERFORMER \"New artist\"\n"_s));
    EXPECT_FALSE(document.text().contains(u"REM ALBUM"_s));
    EXPECT_EQ(document.tracks()[0].metadata.at(u"TITLE"_s), QStringList{u"First"_s});
    EXPECT_EQ(document.tracks()[1].metadata.at(u"TITLE"_s), QStringList{u"Second"_s});
}

TEST(CueDocumentTest, DateEditsPreserveInheritedAndTrackSpecificScope)
{
    auto document = CueDocument::parse(uR"(REM DATE "1999"
FILE "album.flac" WAVE
  TRACK 01 AUDIO
    INDEX 01 00:00:00
  TRACK 02 AUDIO
    REM DATE "1980"
    INDEX 01 01:00:00
)"_s);
    ASSERT_TRUE(document.updateTrack(0, {{u"DATE"_s, {u"2000"_s}}}));
    EXPECT_EQ(document.metadata().at(u"DATE"_s), QStringList{u"2000"_s});
    EXPECT_FALSE(document.tracks()[0].metadata.contains(u"DATE"_s));
    EXPECT_EQ(document.tracks()[1].metadata.at(u"DATE"_s), QStringList{u"1980"_s});
    ASSERT_TRUE(document.updateTrack(1, {{u"DATE"_s, {u"1981"_s}}}));
    EXPECT_EQ(document.metadata().at(u"DATE"_s), QStringList{u"2000"_s});
    EXPECT_EQ(document.tracks()[1].metadata.at(u"DATE"_s), QStringList{u"1981"_s});
}

TEST(CueDocumentTest, InheritedMetadataEditsPreserveTheirExistingScope)
{
    for(const auto& [field, command] : std::vector<std::pair<QString, QString>>{{u"GENRE"_s, u"REM GENRE"_s},
                                                                                {u"COMPOSER"_s, u"SONGWRITER"_s},
                                                                                {u"PERFORMER"_s, u"REM PERFORMER"_s},
                                                                                {u"COMMENT"_s, u"REM COMMENT"_s}}) {
        SCOPED_TRACE(field.toStdString());
        const QString sheet = command
                            + u" \"Album value\"\nFILE \"album.flac\" WAVE\n"
                              "  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n  TRACK 02 AUDIO\n    "_s
                            + command + u" \"Track override\"\n    INDEX 01 01:00:00\n"_s;
        auto document       = CueDocument::parse(sheet);
        ASSERT_TRUE(document.updateTrack(0, {{field, {u"New album value"_s}}}));
        EXPECT_EQ(document.metadata().at(field), QStringList{u"New album value"_s});
        EXPECT_FALSE(document.tracks()[0].metadata.contains(field));
        EXPECT_EQ(document.tracks()[1].metadata.at(field), QStringList{u"Track override"_s});
        ASSERT_TRUE(document.updateTrack(1, {{field, {u"New track value"_s}}}));
        EXPECT_EQ(document.metadata().at(field), QStringList{u"New album value"_s});
        EXPECT_EQ(document.tracks()[1].metadata.at(field), QStringList{u"New track value"_s});
    }
}

TEST(CueDocumentTest, RejectsInvalidTrackIdentityAndInjectedCommands)
{
    const QString text = u"FILE \"album.flac\" WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n"_s;
    auto document      = CueDocument::parse(text);
    EXPECT_FALSE(document.updateTrack(0, {{u"TRACKNUMBER"_s, {u"02"_s}}}));
    EXPECT_FALSE(document.updateTrack(0, {{u"TITLE\nFILE"_s, {u"other.flac"_s}}}));
    EXPECT_FALSE(document.updateTrack(1, {{u"TITLE"_s, {u"Other"_s}}}));
    EXPECT_EQ(document.text(), text);
}
} // namespace Fooyin::Testing
