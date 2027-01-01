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

#pragma once

#include <cstdint>

class QComboBox;

namespace Fooyin {
class ActionManager;
class Track;
class TrackSelectionController;

enum class TrackDisplayAction : uint8_t
{
    None                 = 0,
    ShowTrack            = 1,
    OpenProperties       = 2,
    OpenContainingFolder = 3,
};

void addTrackDisplayActions(QComboBox* box);
void performTrackDisplayAction(TrackDisplayAction action, const Track& track, ActionManager* actionManager,
                               TrackSelectionController* trackSelection);
} // namespace Fooyin
