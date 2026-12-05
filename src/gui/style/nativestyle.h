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

#include <QListView>
#include <QProxyStyle>

namespace Fooyin {
/*!
 * Adapts native Qt styles to fooyin's custom item views.
 *
 * Qt's Windows 11 style reserves space for the selection accent by checking for
 * QListView. ExpandedTreeView inherits QAbstractItemView directly, so its rows
 * can paint the accent without receiving the corresponding content inset,
 * leaving text, icons and check indicators against the accent.
 *
 * For ExpandedTreeView in tree mode, this proxy queries the native style with a
 * hidden QListView to obtain the same content geometry. Size hints reserve the
 * matching width for wrapping and column sizing while retaining the custom view's row height. 
 * Row backgrounds and other view modes continue to use the original native style behaviour.
 *
 * Use Gui::styleName() to identify the wrapped style, since QProxyStyle doesn't
 * preserve its base style's name. This keeps native colour and dark mode handling
 * working when the proxy is installed as the app style.
 */
class NativeStyle : public QProxyStyle
{
public:
    explicit NativeStyle(QStyle* style);

    [[nodiscard]] QRect subElementRect(SubElement element, const QStyleOption* option,
                                       const QWidget* widget = nullptr) const override;
    [[nodiscard]] QSize sizeFromContents(ContentsType type, const QStyleOption* option, const QSize& contentsSize,
                                         const QWidget* widget = nullptr) const override;

private:
    [[nodiscard]] bool usesListItemGeometry(const QWidget* widget) const;

    // Not shown, but supplies the concrete view expected by Qt's native geometry queries
    QListView m_listView;
};
} // namespace Fooyin
