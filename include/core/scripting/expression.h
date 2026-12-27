/*
 * Fooyin
 * Copyright © 2023, Luke Taylor <luket@pm.me>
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

#include <QString>

#include <variant>
#include <vector>

namespace Fooyin {
namespace Expr {
enum Type : uint8_t
{
    Null = 0,
    Literal,
    Variable,
    VariableList,
    VariableRaw,
    Date,
    Function,
    FunctionArg,
    Conditional,
    Not,
    Group,
    And,
    Or,
    XOr,
    Equals,
    Contains,
    Greater,
    GreaterEqual,
    Less,
    LessEqual,
    SortAscending,
    SortDescending,
    All,
    QuotedLiteral,
    Missing,
    Present,
    Before,
    After,
    Since,
    During,
    Limit,
    StartsWith,
    EndsWith,
    In,
    ContainsAny,
    ContainsWord,
    Between,
};

constexpr bool isQueryExpression(Type type)
{
    switch(type) {
        case Not:
        case Group:
        case And:
        case Or:
        case XOr:
        case Equals:
        case Contains:
        case StartsWith:
        case EndsWith:
        case In:
        case ContainsAny:
        case ContainsWord:
        case Greater:
        case GreaterEqual:
        case Less:
        case LessEqual:
        case SortAscending:
        case SortDescending:
        case All:
        case Missing:
        case Present:
        case Before:
        case After:
        case Since:
        case During:
        case Between:
        case Date:
        case Limit:
            return true;
        case Null:
        case Literal:
        case Variable:
        case VariableList:
        case VariableRaw:
        case Function:
        case FunctionArg:
        case Conditional:
        case QuotedLiteral:
            break;
    }

    return false;
}
} // namespace Expr

enum class FunctionKind : uint8_t
{
    Generic = 0,
    Get,
    Put,
    Puts,
    If,
    If2,
    If3,
    IfEqual,
    IfGreater,
    IfLonger,
    Select,
    Add,
    Sub,
    Mul,
    Div,
    Mod,
    Num,
    Pad,
    PadRight,
};

enum class VariableKind : uint8_t
{
    Generic = 0,
    Track,
    TrackTotal,
    Disc,
    DiscTotal,
    Title,
    Artist,
    TrackArtist,
    UniqueArtist = TrackArtist,
    PlayCount,
    Duration,
    DurationSecs,
    DurationMSecs,
    AlbumArtist,
    Album,
    Genre,
    Genres,
    Composer,
    Performer,
    Comment,
    Date,
    Year,
    FileSize,
    FileSizeNatural,
    Bitrate,
    SampleRate,
    BitDepth,
    FirstPlayed,
    LastPlayed,
    Rating,
    RatingNormalized,
    Stars,
    RatingStars,
    RatingStarsPadded,
    RatingEditor,
    Loved,
    LoveEditor,
    Codec,
    CodecProfile,
    Tool,
    TagType,
    Encoding,
    Channels,
    CreatedTime,
    AddedTime,
    LastModified,
    FilePath,
    FileName,
    Extension,
    FileNameWithExt,
    Directory,
    Path,
    Subsong,
    RGTrackGain,
    RGTrackPeak,
    RGTrackPeakDB,
    RGAlbumGain,
    RGAlbumPeak,
    RGAlbumPeakDB,
    TrackCount,
    Playtime,
    PlaylistName,
    PlaylistSize,
    PlaylistDuration,
    PlaylistElapsed,
    PlaybackTime,
    PlaybackTimeSeconds,
    PlaybackTimeRemaining,
    PlaybackTimeRemainingSeconds,
    InputDecoder,
    OutputSampleRate,
    OutputChannels,
    OutputChannelMask,
    OutputBitDepth,
    OutputDevice,
    OutputDsps,
    OutputDspPreset,
    OutputVolume,
    OutputRgSource,
    OutputRgMode,
    OutputRgGain,
    OutputRgPeak,
    OutputRgPeakDb,
    OutputBufferLength,
    IsPlaying,
    IsPaused,
    IsStopped,
    LibraryName,
    LibraryPath,
    RelativePath,
    Depth,
    ListIndex,
    QueueIndex,
    QueueIndexes,
    QueueTotal,
    PlayingIcon,
    FrontCover,
    BackCover,
    ArtistPicture,
    IsQueueCurrent,
    IsQueueUpcoming,
    IsQueuePlayed,
    QueueMode,
    AverageBitrate,
    IsRemote,
    IsVirtual,
    IsInArchive,
    IsLiveStream,
    LibraryProvider,
    LibraryConnection,
    PrettyPath,
    DirectoryPath,
};

struct Expression;
using ExpressionList = std::vector<Expression>;

struct FuncValue
{
    QString name;
    ExpressionList args;
};

struct DateValue
{
    // Date comparisons resolve their operands during parsing, so retain the original syntax
    QString operand;
    QString endOperand;
    ExpressionList args;
};

using ExpressionValue = std::variant<QString, FuncValue, DateValue, ExpressionList>;

struct Expression
{
    Expression() = default;

    Expression(Expr::Type exprType)
        : type{exprType}
    { }

    Expression(Expr::Type exprType, ExpressionValue exprValue)
        : type{exprType}
        , value{std::move(exprValue)}
    { }

    Expr::Type type{Expr::Null};
    ExpressionValue value{QString{}};
};
} // namespace Fooyin
