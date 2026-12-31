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

#include <QLatin1StringView>

#include <array>

namespace Fooyin::Gme {
constexpr QLatin1StringView InputName{"Game Music Emu"};

constexpr auto DefaultLengthMinutes        = 3.0;
constexpr auto DefaultLength               = "Gme/MaxLength";
constexpr auto DefaultLoopCount            = 2;
constexpr auto LoopCount                   = "Gme/LoopCount";
constexpr auto DefaultFadeLength           = 4000;
constexpr auto FadeLength                  = "Gme/FadeLength";
constexpr auto DefaultFadeNonLoopingTracks = false;
constexpr auto FadeNonLoopingTracks        = "Gme/FadeNonLoopingTracks";

constexpr std::array SampleRates{22050, 32000, 44100, 48000, 88200, 96000};
constexpr int DefaultSampleRate{44100};
constexpr auto SampleRate          = "Gme/SampleRate";
constexpr auto AccurateEmulation   = "Gme/AccurateEmulation";
constexpr auto IgnoreNsfePlaylists = "Gme/IgnoreNsfePlaylists";
constexpr auto DisableSpcEcho      = "Gme/DisableSpcEcho";

constexpr auto EffectsEnabled = "Gme/EffectsEnabled";
constexpr auto Bass           = "Gme/Bass";
constexpr auto Treble         = "Gme/Treble";
constexpr auto StereoDepth    = "Gme/StereoDepth";
} // namespace Fooyin::Gme
