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

#include <gui/widgets/toolbutton.h>

#include "style/fooyinstyle.h"
#include "style/styleutils.h"

#include <gui/guisettings.h>
#include <gui/iconloader.h>
#include <utils/settings/settingsmanager.h>

#include <QAction>
#include <QActionEvent>
#include <QEvent>
#include <QStyleOptionToolButton>
#include <QStylePainter>

namespace Fooyin {
ToolButton::ToolButton(QWidget* parent)
    : QToolButton{parent}
    , m_padding{20}
    , m_minimumSize{10}
    , m_maximumSize{100}
    , m_stretchEnabled{false}
    , m_menuIndicatorHidden{true}
{
    setFocusPolicy(Qt::NoFocus);
}

ToolButton::ToolButton(SettingsManager* settings, QWidget* parent)
    : ToolButton{parent}
{
    applyButtonStyle(settings->value<Settings::Gui::ToolButtonStyle>());
    settings->subscribe<Settings::Gui::ToolButtonStyle>(this, &ToolButton::applyButtonStyle);
}

void ToolButton::setStretchEnabled(bool enabled)
{
    m_stretchEnabled = enabled;
    setSizePolicy(enabled ? QSizePolicy::Preferred : QSizePolicy::Fixed,
                  enabled ? QSizePolicy::Preferred : QSizePolicy::Fixed);
    update();
}

void ToolButton::setMenuIndicatorHidden(bool hidden)
{
    if(std::exchange(m_menuIndicatorHidden, hidden) == hidden) {
        return;
    }

    QEvent styleChange{QEvent::StyleChange};
    changeEvent(&styleChange);
    updateGeometry();
    update();
}

void ToolButton::setIconPadding(int padding)
{
    m_padding = padding;
}

void ToolButton::setMinimumIconSize(int size)
{
    m_minimumSize = size;
}

void ToolButton::setMaximumIconSize(int size)
{
    m_maximumSize = size;
}

void ToolButton::initStyleOption(QStyleOptionToolButton* option) const
{
    QToolButton::initStyleOption(option);
    if(m_menuIndicatorHidden) {
        option->features &= ~QStyleOptionToolButton::HasMenu;
    }
}

void ToolButton::actionEvent(QActionEvent* event)
{
    QToolButton::actionEvent(event);
    if(const auto* action = defaultAction(); action && action->icon().cacheKey() == icon().cacheKey()) {
        if(const auto name = Gui::themeIconName(action); !name.isEmpty()) {
            setIcon(Gui::iconFromTheme(name, palette()));
        }
    }
}

void ToolButton::enterEvent(QEnterEvent* event)
{
    QToolButton::enterEvent(event);
    Q_EMIT entered();
}

void ToolButton::paintEvent(QPaintEvent* /*event*/)
{
    QStylePainter painter{this};
    QStyleOptionToolButton opt;
    initStyleOption(&opt);

    const bool checked       = (opt.state & QStyle::State_On);
    const bool highlightIcon = autoRaise() && checked && !qobject_cast<const FooyinStyle*>(style());
    if(highlightIcon) {
        opt.state &= ~QStyle::State_On;

        const QColor activeColour = opt.palette.color(QPalette::Highlight);
        opt.palette.setColor(QPalette::ButtonText, activeColour);
        opt.palette.setColor(QPalette::WindowText, activeColour);
    }

    if(m_stretchEnabled) {
        const auto rect    = style()->subControlRect(QStyle::CC_ToolButton, &opt, QStyle::SC_ToolButton, this);
        const int length   = std::min(rect.height(), rect.width());
        const int baseSize = length - 2 * static_cast<int>((static_cast<double>(m_padding) / 100) * length);
        const int maxSize  = std::clamp(baseSize, m_minimumSize, m_maximumSize);
        opt.iconSize       = {maxSize, maxSize};
    }

    if(highlightIcon && !opt.icon.isNull()) {
        const auto mode = !(opt.state & QStyle::State_Enabled) ? QIcon::Disabled
                        : opt.state & QStyle::State_MouseOver  ? QIcon::Active
                                                               : QIcon::Normal;
        opt.icon        = Style::tintedIcon(opt.icon, opt.iconSize, devicePixelRatioF(), mode, QIcon::On,
                                            opt.palette.color(QPalette::Highlight));
    }

    painter.drawComplexControl(QStyle::CC_ToolButton, opt);
}

void ToolButton::applyButtonStyle(int value)
{
    const auto options = static_cast<Settings::Gui::ToolButtonOptions>(value);
    setStretchEnabled(options & Settings::Gui::Stretch);

    const bool raise = options & Settings::Gui::Raise;
    if(autoRaise() == !raise) {
        return;
    }

    setAutoRaise(!raise);

    QEvent styleChange{QEvent::StyleChange};
    changeEvent(&styleChange);
    updateGeometry();
}
} // namespace Fooyin

#include "gui/widgets/moc_toolbutton.cpp"
