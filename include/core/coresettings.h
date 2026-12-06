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

#include "fycore_export.h"

#include <utils/settings/settingsentry.h>

#include <QNetworkProxy>
#include <QObject>
#include <QSettings>

namespace Fooyin {
class FYCORE_EXPORT FySettings : public QSettings
{
public:
    explicit FySettings(QObject* parent = nullptr);
};

class FYCORE_EXPORT FyStateSettings : public QSettings
{
public:
    explicit FyStateSettings(QObject* parent = nullptr);
};

namespace Settings::Core {
Q_NAMESPACE_EXPORT(FYCORE_EXPORT)

const auto PlayModeKey     = "Player/PlayMode";
const auto SearchModeKey   = "Searching/SearchMode";
const auto SearchScriptKey = "Searching/SearchScript";

enum CoreSettings : uint32_t
{
    Version                       = 1 | Type::String,
    FirstRun                      = 2 | Type::Bool,
    PlayMode                      = 3 | Type::Int,
    AutoRefresh                   = 4 | Type::Bool,
    LibrarySortScript             = 5 | Type::String,
    AudioOutput                   = 6 | Type::String,
    OutputVolume                  = 7 | Type::Double,
    RewindPreviousTrack           = 8 | Type::Bool,
    GaplessPlayback               = 9 | Type::Bool,
    Language                      = 10 | Type::String,
    BufferLength                  = 11 | Type::Int,
    OpenFilesPlaylist             = 12 | Type::String,
    OpenFilesSendTo               = 13 | Type::Bool,
    SaveRatingToMetadata          = 14 | Type::Bool,
    SavePlaycountToMetadata       = 15 | Type::Bool,
    PlayedThreshold               = 16 | Type::Double,
    ExternalSortScript            = 17 | Type::String,
    Shutdown                      = 18 | Type::Bool,
    StopAfterCurrent              = 19 | Type::Bool,
    RGMode                        = 20 | Type::Int,
    RGType                        = 21 | Type::Int,
    RGPreAmp                      = 22 | Type::Float,
    NonRGPreAmp                   = 23 | Type::Float,
    UseVariousForCompilations     = 24 | Type::Bool,
    ShuffleAlbumsGroupScript      = 25 | Type::String,
    ShuffleAlbumsSortScript       = 26 | Type::String,
    ActiveTrack                   = 27 | Type::Variant,
    ActiveTrackId                 = 28 | Type::Int,
    FollowPlaybackQueue           = 29 | Type::Bool,
    StopIfActivePlaylistDeleted   = 30 | Type::Bool,
    ResetStopAfterCurrent         = 31 | Type::Bool,
    PreserveTimestamps            = 32 | Type::Bool,
    PlaylistSkipMissing           = 33 | Type::Bool,
    PlaybackQueueStopWhenFinished = 34 | Type::Bool,
    OutputBitDepth                = 35 | Type::Int,
    OutputDither                  = 36 | Type::Bool,
    ClearPlaybackQueueOnStartup   = 37 | Type::Bool,
    LibraryViewPlaylistSortScript = 38 | Type::String,
    OverwriteRatingOnReload       = 39 | Type::Bool,
    OverwritePlaycountOnReload    = 40 | Type::Bool,
    OpenFileAddDirectory          = 41 | Type::Bool,
    AddFoldersIgnorePlaylists     = 42 | Type::Bool,
    PlaylistPreventDuplicates     = 43 | Type::Bool,
    PlayedThresholdTime           = 44 | Type::Int,
    PlaybackQueueMode             = 45 | Type::Int,
    PlaybackQueueHistoryLimit     = 46 | Type::Int,
    PlaybackQueuePlayNowAction    = 47 | Type::Int,
    VolumeControlEnabled          = 48 | Type::Bool,
    ListeningHistoryMode          = 49 | Type::Int,
    ABRepeatEnabled               = 50 | Type::Bool,
};
Q_ENUM_NS(CoreSettings)
} // namespace Settings::Core
} // namespace Fooyin
