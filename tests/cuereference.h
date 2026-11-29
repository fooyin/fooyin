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

#include <array>

namespace Fooyin::Testing {
struct CueReferenceTrack
{
    int index00;
    int index01;
    const char* index00Time;
    const char* index01Time;
};

// Independently recorded EAC layout, also verified against the physical disc's Q subchannel.
constexpr int CueReferenceLeadout = 359072;
constexpr std::array<CueReferenceTrack, 22> CueReference{{
    {-1, 0, "", "00:00:00"},
    {13405, 13594, "02:58:55", "03:01:19"},
    {33741, 33882, "07:29:66", "07:31:57"},
    {43703, 43844, "09:42:53", "09:44:44"},
    {65281, 65458, "14:30:31", "14:32:58"},
    {81182, 81351, "18:02:32", "18:04:51"},
    {94183, 94347, "20:55:58", "20:57:72"},
    {102342, 102519, "22:44:42", "22:46:69"},
    {113132, 113311, "25:08:32", "25:10:61"},
    {132204, 132381, "29:22:54", "29:25:06"},
    {145753, 145944, "32:23:28", "32:25:69"},
    {160162, 160341, "35:35:37", "35:37:66"},
    {182170, 182338, "40:28:70", "40:31:13"},
    {194360, 194541, "43:11:35", "43:13:66"},
    {207266, 207351, "46:03:41", "46:04:51"},
    {219119, 219263, "48:41:44", "48:43:38"},
    {232325, 232493, "51:37:50", "51:39:68"},
    {260539, 260719, "57:53:64", "57:56:19"},
    {294343, 294502, "65:24:43", "65:26:52"},
    {307764, 308055, "68:23:39", "68:27:30"},
    {320675, 320833, "71:15:50", "71:17:58"},
    {340826, 340987, "75:44:26", "75:46:37"},
}};
} // namespace Fooyin::Testing
