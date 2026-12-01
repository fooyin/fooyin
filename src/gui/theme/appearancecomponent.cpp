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

#include <gui/theme/appearancecomponent.h>

using namespace Qt::StringLiterals;

namespace Fooyin {
QString appearanceComponentKey(AppearanceComponent component)
{
    switch(component) {
        case AppearanceComponent::None:
            return {};
        case AppearanceComponent::Slider:
            return u"slider"_s;
        case AppearanceComponent::ScrollBar:
            return u"scrollBar"_s;
        case AppearanceComponent::PushButton:
            return u"pushButton"_s;
        case AppearanceComponent::ToolButton:
            return u"toolButton"_s;
        case AppearanceComponent::ToolBar:
            return u"toolBar"_s;
        case AppearanceComponent::DockWidget:
            return u"dockWidget"_s;
        case AppearanceComponent::Frame:
            return u"frame"_s;
        case AppearanceComponent::CheckBox:
            return u"checkBox"_s;
        case AppearanceComponent::RadioButton:
            return u"radioButton"_s;
        case AppearanceComponent::LineEdit:
            return u"lineEdit"_s;
        case AppearanceComponent::ComboBox:
            return u"comboBox"_s;
        case AppearanceComponent::SpinBox:
            return u"spinBox"_s;
        case AppearanceComponent::ProgressBar:
            return u"progressBar"_s;
        case AppearanceComponent::GroupBox:
            return u"groupBox"_s;
        case AppearanceComponent::Tab:
            return u"tab"_s;
        case AppearanceComponent::Menu:
            return u"menu"_s;
        case AppearanceComponent::Header:
            return u"header"_s;
        case AppearanceComponent::ItemView:
            return u"itemView"_s;
        case AppearanceComponent::ToolTip:
            return u"toolTip"_s;
        case AppearanceComponent::Splitter:
            return u"splitter"_s;
        case AppearanceComponent::RubberBand:
            return u"rubberBand"_s;
    }
    return {};
}
} // namespace Fooyin
