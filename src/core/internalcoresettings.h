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

#include "fycore_export.h"

#include <utils/database/dbconnectionpool.h>
#include <utils/settings/settingsentry.h>

#include <QStringList>

namespace Fooyin {
class SettingsManager;

enum class CredentialStorage : uint8_t
{
    Keychain = 0,
    Database,
    Memory,
};

enum class Id3v2WriteVersion : uint8_t
{
    V3 = 3,
    V4 = 4,
};

enum class Mp3TagWritingScheme : uint8_t
{
    Id3v2AndId3v1 = 0,
    Id3v2,
    ApeAndId3v1,
    Ape,
};

enum class ReplayGainType : uint8_t
{
    Track = 0,
    Album,
    // Track gain if shuffle, else album gain
    PlaybackOrder
};

namespace Settings::Core::Internal {
Q_NAMESPACE_EXPORT(FYCORE_EXPORT)

constexpr auto CredentialStorageKey              = "Networking/CredentialStorage";
constexpr auto PlaylistSaveMetadata              = "Playlist/SaveMetadata";
constexpr auto PlaylistSavePathType              = "Playlist/SavePathType";
constexpr auto AutoExportPlaylists               = "Playlist/AutoExport";
constexpr auto AutoExportPlaylistsType           = "Playlist/AutoExportType";
constexpr auto AutoExportPlaylistsPath           = "Playlist/AutoExportPath";
constexpr auto AutoExportPlaylistsRemove         = "Playlist/AutoExportRemove";
constexpr auto AutoExportPlaylistsSaveRemoved    = "Playlist/AutoExportSaveRemoved";
constexpr auto MarkUnavailable                   = "Library/MarkUnavailable";
constexpr auto MarkUnavailableStartup            = "Library/MarkUnavailableOnStartup";
constexpr auto SaveActivePlaylistState           = "Playlist/SaveActivePlaylistState";
constexpr auto SavePlaybackState                 = "Player/SavePlaybackState";
constexpr auto LibraryRestrictTypes              = "Library/RestrictTypes";
constexpr auto LibraryExcludeTypes               = "Library/ExcludeTypes";
constexpr auto ExternalRestrictTypes             = "Library/ExternalRestrictTypes";
constexpr auto ExternalExcludeTypes              = "Library/ExternalExcludeTypes";
constexpr auto LibraryScanReaders                = "Library/ScanReaders";
constexpr auto LibraryScanPendingFiles           = "Library/ScanPendingFiles";
constexpr auto FFmpegAllExtensions               = "Engine/FFmpegAllExtensions";
constexpr auto FFmpegPriorityExtensions          = "Engine/FFmpegPriorityExtensions";
constexpr auto ReaderProbeAllExtensions          = "Engine/ReaderProbeAllExtensions";
constexpr auto SplitId3v23SemicolonSeparatedTags = "Tagging/SplitId3v23SemicolonSeparatedTags";
constexpr auto Id3v2WriteVersion                 = "Tagging/Id3v2WriteVersion";
constexpr auto Mp3TagWritingScheme               = "Tagging/Mp3TagWritingScheme";

constexpr auto ExtraTagCompressionMinSize       = "Library/ExtraTagCompressionMinSizeBytes";
constexpr auto ExtraTagCompressionLevel         = "Library/ExtraTagCompressionLevel";
constexpr auto ExtraTagCompressionAlways        = "Library/ExtraTagCompressionAlways";
constexpr auto ExtraTagCompressionNever         = "Library/ExtraTagCompressionNever";
constexpr int DefaultExtraTagCompressionMinSize = 4 * 1024;
constexpr int DefaultExtraTagCompressionLevel   = 1;

constexpr auto DefaultLibraryScanReaders      = 4;
constexpr auto DefaultLibraryScanPendingFiles = 16;
constexpr auto MaxLibraryScanReaders          = 64;
constexpr auto MaxLibraryScanPendingFiles     = 4096;

constexpr auto DefaultRemoteReadAheadKb   = 2048;
constexpr auto DefaultRemotePrebufferMs   = 0;
constexpr auto DefaultRemoteOpenTimeoutMs = 8000;

constexpr auto DefaultAutoCrossfadeAlbumScript = "$if(%album%,%albumartist%|%date%|%album%,)";

FYCORE_EXPORT QStringList defaultFFmpegPriorityExtensions();
FYCORE_EXPORT QStringList defaultReaderProbeAllExtensions();
FYCORE_EXPORT bool shouldProbeAllReadersForFile(const QString& file);
FYCORE_EXPORT QStringList defaultOutputResamplerPreference();

enum CoreInternalSettings : uint32_t
{
    MonitorLibraryDirectories        = 0 | Type::Bool,
    MuteVolume                       = 1 | Type::Double,
    DisabledPlugins                  = 2 | Type::StringList,
    EngineFading                     = 3 | Type::Bool,
    FadingValues                     = 4 | Type::Variant,
    EngineCrossfading                = 5 | Type::Bool,
    CrossfadingValues                = 6 | Type::Variant,
    VBRUpdateInterval                = 7 | Type::Int,
    ProxyMode                        = 8 | Type::Int,
    ProxyType                        = 9 | Type::Int,
    ProxyHost                        = 10 | Type::String,
    ProxyPort                        = 11 | Type::Int,
    ProxyAuth                        = 12 | Type::Bool,
    ProxyUsername                    = 13 | Type::String,
    ProxyPassword                    = 14 | Type::String,
    DecodeLowWatermarkRatio          = 15 | Type::Double,
    DecodeHighWatermarkRatio         = 16 | Type::Double,
    CrossfadeSwitchPolicy            = 17 | Type::Int,
    OutputDeviceProfiles             = 18 | Type::Variant,
    OpusHeaderWriteMode              = 19 | Type::Int,
    RemoteReadAheadKb                = 20 | Type::Int,
    RemoteBufferLengthMs             = 21 | Type::Int,
    RemotePrebufferMs                = 22 | Type::Int,
    RemoteOpenTimeoutMs              = 23 | Type::Int,
    MonitorTrackFiles                = 24 | Type::Bool,
    OutputAutoResample               = 25 | Type::Bool,
    OutputResamplerPreference        = 26 | Type::StringList,
    PlaylistSkipUnavailable          = 27 | Type::Bool,
    ReplayGainLastActiveMode         = 28 | Type::Int,
    SkipSameAlbumCrossfade           = 29 | Type::Bool,
    AutoCrossfadeAlbumScript         = 30 | Type::String,
    RememberPlaylistTrack            = 31 | Type::Bool,
    RememberPlaylistPosition         = 32 | Type::Bool,
    OpenFilesStartPlayback           = 33 | Type::Bool,
    AccountStorage                   = 34 | Type::Int,
    WriteDuringPlayback              = 35 | Type::Bool,
    RecordingMode                    = 36 | Type::Int,
    RecordingKeepPartial             = 37 | Type::Bool,
    RecordingWriteTags               = 38 | Type::Bool,
    RecordingTrackLimit              = 39 | Type::Int,
    RecordingStorageLimitMiB         = 40 | Type::Int,
    RecordingMinimumSeconds          = 41 | Type::Int,
    RecordingMaximumMinutes          = 42 | Type::Int,
    RecordingFolder                  = 43 | Type::String,
    RecordingPattern                 = 44 | Type::String,
    RecordingEncoder                 = 45 | Type::String,
    RecordingEncoderCodec            = 46 | Type::String,
    RecordingEncoderMode             = 47 | Type::Int,
    RecordingEncoderQuality          = 48 | Type::Double,
    RecordingEncoderBitrateKbps      = 49 | Type::Int,
    RecordingEncoderCompressionLevel = 50 | Type::Int,
};
Q_ENUM_NS(CoreInternalSettings)
} // namespace Settings::Core::Internal

class FYCORE_EXPORT CoreSettings
{
public:
    explicit CoreSettings(SettingsManager* settingsManager, DbConnectionPoolPtr dbPool = {});
    ~CoreSettings();

private:
    SettingsManager* m_settings;
};
} // namespace Fooyin
