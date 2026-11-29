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

#include "cuereference.h"

#include <core/playlist/cuewriter.h>

#include <gtest/gtest.h>

#include <array>
#include <limits>
#include <vector>

using namespace Qt::StringLiterals;

namespace Fooyin::Testing {
namespace {
TrackList makeTracks(size_t count)
{
    TrackList tracks;
    for(size_t i{0}; i < count; ++i) {
        Track track{u"source.wav"_s};
        track.setTitle(u"Track %1"_s.arg(i + 1));
        tracks.push_back(std::move(track));
    }
    return tracks;
}
} // namespace

TEST(CueWriterTest, WritesEveryRecordedEacTrackStartAndPregapExactly)
{
    const auto tracks = makeTracks(CueReference.size());

    std::vector<uint64_t> starts;
    std::vector<std::optional<uint64_t>> gaps;
    for(const auto& reference : CueReference) {
        starts.push_back(static_cast<uint64_t>(reference.index01) * 588);
        gaps.push_back(reference.index00 < 0 ? std::nullopt
                                             : std::optional<uint64_t>{static_cast<uint64_t>(reference.index00) * 588});
    }

    const auto result = CueWriter::generate(u"album.wav"_s, tracks, starts, 44100, false, gaps);
    ASSERT_TRUE(result) << result.error().toStdString();

    QByteArray expected{"FILE \"album.wav\" WAVE\r\n"};
    for(size_t i{0}; i < CueReference.size(); ++i) {
        expected += u"  TRACK %1 AUDIO\r\n"_s.arg(i + 1, 2, 10, QChar{u'0'}).toUtf8();
        const auto& reference = CueReference[i];
        if(reference.index00 >= 0) {
            expected += QByteArray{"    INDEX 00 "} + reference.index00Time + "\r\n";
        }
        expected += QByteArray{"    INDEX 01 "} + reference.index01Time + "\r\n";
    }

    EXPECT_EQ(*result, expected);
}

TEST(CueWriterTest, RoundsAbsoluteSamplePositionsWithoutAccumulatingError)
{
    const auto result = CueWriter::generate(u"album.flac"_s, makeTracks(4),
                                            std::array<uint64_t, 4>{0, 88064, 176128, 264192}, 48000, false);
    ASSERT_TRUE(result);
    EXPECT_TRUE(result->contains("FILE \"album.flac\" WAVE\r\n"));
    EXPECT_TRUE(result->contains("INDEX 01 00:01:63\r\n"));
    EXPECT_TRUE(result->contains("INDEX 01 00:03:50\r\n"));
    EXPECT_TRUE(result->contains("INDEX 01 00:05:38\r\n"));
}

TEST(CueWriterTest, PreservesUtf8MetadataAndPreventsInjectedCueCommands)
{
    auto tracks = makeTracks(2);
    tracks[0].setAlbum(u"Pietà"_s);
    tracks[0].setAlbumArtists({u"Pavarotti"_s});
    tracks[0].setArtists({u"Pavarotti"_s});
    tracks[0].setTitle(u"Act \"I\"\r\nTRACK 99 AUDIO"_s);
    tracks[1].setArtists({u"Guest"_s});
    tracks[1].setComposers({u"Composer"_s});

    const auto result = CueWriter::generate(u"album.wav"_s, tracks, std::array<uint64_t, 2>{0, 44100}, 44100, true);
    ASSERT_TRUE(result);
    EXPECT_TRUE(result->contains(u"TITLE \"Pietà\"\r\n"_s.toUtf8()));
    EXPECT_TRUE(result->contains("TITLE \"Act 'I'  TRACK 99 AUDIO\"\r\n"));
    EXPECT_TRUE(result->contains("    PERFORMER \"Guest\"\r\n"));
    EXPECT_TRUE(result->contains("    SONGWRITER \"Composer\"\r\n"));
    EXPECT_EQ(result->count("\r\n  TRACK "), 2);
}

TEST(CueWriterTest, OmitsMetadataAndDoesNotInventPregaps)
{
    auto tracks = makeTracks(2);
    tracks[0].setAlbum(u"Album"_s);
    tracks[0].setArtists({u"Artist"_s});

    const auto result = CueWriter::generate(u"album.wav"_s, tracks, std::array<uint64_t, 2>{0, 44100}, 44100, false);
    ASSERT_TRUE(result);
    EXPECT_FALSE(result->contains("TITLE"));
    EXPECT_FALSE(result->contains("PERFORMER"));
    EXPECT_FALSE(result->contains("INDEX 00"));
    EXPECT_EQ(result->count("INDEX 01"), 2);
}

TEST(CueWriterTest, RejectsMissingUnorderedAndIndistinguishableTrackPositions)
{
    const auto tracks = makeTracks(3);
    for(const auto& starts : std::vector<std::vector<uint64_t>>{{},
                                                                {0, 44100},
                                                                {1, 44100, 88200},
                                                                {0, 88200, 44100},
                                                                {0, 1, 2},
                                                                {0, 44100, std::numeric_limits<uint64_t>::max()}}) {
        EXPECT_FALSE(CueWriter::generate(u"album.wav"_s, tracks, starts, 44100, false));
    }

    EXPECT_FALSE(CueWriter::generate(u"album.wav"_s, {}, {}, 44100, false));
    EXPECT_FALSE(CueWriter::generate(u"album.wav"_s, makeTracks(1), std::array<uint64_t, 1>{0}, 0, false));
}

TEST(CueWriterTest, RejectsPregapsOutsideTheirPrecedingTrackOrRoundedOntoTrackStart)
{
    const auto tracks = makeTracks(3);
    static constexpr std::array<uint64_t, 3> starts{0, 44100, 88200};
    for(const auto& gaps : std::vector<std::vector<std::optional<uint64_t>>>{{0, std::nullopt, std::nullopt},
                                                                             {std::nullopt, std::nullopt, 44099},
                                                                             {std::nullopt, 44100, std::nullopt},
                                                                             {std::nullopt, 44099, std::nullopt},
                                                                             {std::nullopt}}) {
        EXPECT_FALSE(CueWriter::generate(u"album.wav"_s, tracks, starts, 44100, false, gaps));
    }
}
} // namespace Fooyin::Testing
