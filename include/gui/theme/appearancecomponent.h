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

#include "fygui_export.h"

#include <QFlags>
#include <QString>

#include <cstdint>

namespace Fooyin {
/** Components understood by FooyinStyle. Existing flag values must remain stable. */
enum class AppearanceComponent : uint32_t
{
    None        = 0,
    Slider      = 1 << 0,
    ScrollBar   = 1 << 1,
    PushButton  = 1 << 2,
    ToolButton  = 1 << 3,
    ToolBar     = 1 << 4,
    DockWidget  = 1 << 5,
    Frame       = 1 << 6,
    CheckBox    = 1 << 7,
    RadioButton = 1 << 8,
    LineEdit    = 1 << 9,
    ComboBox    = 1 << 10,
    SpinBox     = 1 << 11,
    ProgressBar = 1 << 12,
    GroupBox    = 1 << 13,
    Tab         = 1 << 14,
    Menu        = 1 << 15,
    Header      = 1 << 16,
    ItemView    = 1 << 17,
    ToolTip     = 1 << 18,
    Splitter    = 1 << 19,
    RubberBand  = 1 << 20,
};
Q_DECLARE_FLAGS(AppearanceComponents, AppearanceComponent)

/** Returns the theme JSON key for a single component, or an empty string for None or an unknown value. */
FYGUI_EXPORT QString appearanceComponentKey(AppearanceComponent component);
} // namespace Fooyin

Q_DECLARE_OPERATORS_FOR_FLAGS(Fooyin::AppearanceComponents)
