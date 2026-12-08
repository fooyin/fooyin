/*
 * Fooyin
 * Copyright © 2024, Luke Taylor <luket@pm.me>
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

#include <QColor>
#include <QLoggingCategory>
#include <QMargins>
#include <QStringList>

class QPalette;

namespace Fooyin {
class SettingsManager;

namespace Lyrics {
namespace Settings {
constexpr auto Paths           = "Lyrics/Paths";
constexpr auto Background      = "Lyrics/Background";
constexpr auto Colours         = "Lyrics/Colours";
constexpr auto BaseFont        = "Lyrics/BaseFont";
constexpr auto LineFont        = "Lyrics/CurrentLineFont";
constexpr auto WordLineFont    = "Lyrics/CurrentWordLineFont";
constexpr auto WordFont        = "Lyrics/CurrentWordFont";
constexpr auto Alignment       = "Lyrics/Alignment";
constexpr auto ScrollDuration  = "Lyrics/ScrollDuration";
constexpr auto SearchTags      = "Lyrics/SearchTags";
constexpr auto LineSpacing     = "Lyrics/LineSpacing";
constexpr auto Margins         = "Lyrics/Margins";
constexpr auto NoLyricsScript  = "Lyrics/NoLyricsScript";
constexpr auto SeekOnClick     = "Lyrics/SeekOnClick";
constexpr auto ShowScrollbar   = "Lyrics/ShowScrollbar";
constexpr auto ScrollMode      = "Lyrics/ScrollMode";
constexpr auto CentreFirstLine = "Lyrics/CentreFirstSyncedLine";
constexpr auto CentreLastLine  = "Lyrics/CentreLastSyncedLine";
constexpr auto ProgressFill    = "Lyrics/ProgressFill";
constexpr auto EdgeFadeMode    = "Lyrics/EdgeFadeMode";
constexpr auto EdgeFadeSize    = "Lyrics/EdgeFadeSize";
constexpr auto TitleField      = "Lyrics/TitleField";
constexpr auto AlbumField      = "Lyrics/AlbumField";
constexpr auto ArtistField     = "Lyrics/ArtistField";
constexpr auto SaveScheme      = "Lyrics/SaveScheme";
constexpr auto SaveMethod      = "Lyrics/SaveMethod";
constexpr auto SavePrefer      = "Lyrics/SavePrefer";
constexpr auto SaveSyncedTag   = "Lyrics/SaveSyncedTag";
constexpr auto SaveUnsyncedTag = "Lyrics/SaveUnsyncedTag";
constexpr auto SaveDir         = "Lyrics/SaveDir";
constexpr auto SaveFilename    = "Lyrics/SaveFilename";
constexpr auto SaveConflict    = "Lyrics/SaveConflicts";
constexpr auto SkipRemaining   = "Lyrics/SkipRemaining";
constexpr auto SkipExternal    = "Lyrics/SkipExternal";
constexpr auto AutoSearch      = "Lyrics/AutoSearch";
constexpr auto AutoSearchSkip  = "Lyrics/AutoSearchSkip";
constexpr auto SaveOptions     = "Lyrics/SaveOptions";
constexpr auto MatchThreshold  = "Lyrics/MatchThreshold";

constexpr auto EditorEditingColour  = "Lyrics/EditorEditingColour";
constexpr auto EditorPlaybackColour = "Lyrics/EditorPlaybackColour";
constexpr auto EditorFollowPlayback = "Lyrics/EditorFollowPlayback";
} // namespace Settings

enum class ScrollMode : uint8_t
{
    Manual = 0,
    Synced,
    Automatic
};

enum class EdgeFadeMode : uint8_t
{
    Off = 0,
    SyncedOnly,
    ScrollingLyrics,
    AllLyrics
};

enum class ProgressMode : uint8_t
{
    Off = 0,
    SyncedLines,
    SyncedWords,
    AllSynced
};

enum class SaveScheme : uint8_t
{
    Manual = 0,
    Autosave,
    AutosavePeriod
};

enum class SaveMethod : uint8_t
{
    Tag = 0,
    Directory
};

enum class SavePrefer : uint8_t
{
    None = 0,
    Synced,
    Unsynced
};

enum class SaveConflictPolicy : uint8_t
{
    KeepOriginal = 0,
    RemoveOriginal,
};

namespace Defaults {
QStringList paths();
QStringList searchTags();
QString autoSearchSkipScript();
QMargins margins();
QColor editorEditingColour(const QPalette& palette);
QColor editorPlaybackColour(const QPalette& palette);
} // namespace Defaults

class LyricsSettings
{
public:
    explicit LyricsSettings(SettingsManager* settings);
};
} // namespace Lyrics
} // namespace Fooyin
