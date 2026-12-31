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

namespace Fooyin::RGScanner {
constexpr auto ScannerPage = "Fooyin.Page.Playback.ReplayGain.Calculating";

constexpr auto ScannerOption                 = "RGScanner/Scanner";
constexpr auto SkipExistingSetting           = "RGScanner/SkipExisting";
constexpr auto TruePeakSetting               = "RGScanner/TruePeak";
constexpr auto AlbumGroupScriptSetting       = "RGScanner/AlbumGroupScript";
constexpr auto OpusHeaderTargetVolumeSetting = "RGScanner/OpusHeaderTargetVolume";
constexpr auto OpusHeaderLouderOnlySetting   = "RGScanner/OpusHeaderLouderOnly";
constexpr auto DefaultAlbumGroupScript       = "%albumartist% - %date% - %album%";
} // namespace Fooyin::RGScanner
