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

#include "nativestyle.h"

#include <gui/widgets/expandedtreeview.h>

#include <QStyleOptionViewItem>

using namespace Qt::StringLiterals;

namespace Fooyin {
NativeStyle::NativeStyle(QStyle* style)
    : QProxyStyle{style}
{ }

QRect NativeStyle::subElementRect(SubElement element, const QStyleOption* option, const QWidget* widget) const
{
    if((element == SE_ItemViewItemText || element == SE_ItemViewItemDecoration
        || element == SE_ItemViewItemCheckIndicator)
       && usesListItemGeometry(widget)) {
        return QProxyStyle::subElementRect(element, option, &m_listView);
    }
    return QProxyStyle::subElementRect(element, option, widget);
}

QSize NativeStyle::sizeFromContents(ContentsType type, const QStyleOption* option, const QSize& contentsSize,
                                    const QWidget* widget) const
{
    const auto* item = qstyleoption_cast<const QStyleOptionViewItem*>(option);
    if(type == CT_ItemViewItem && item && usesListItemGeometry(widget)) {
        QStyleOptionViewItem probe{*item};
        probe.rect            = {0, 0, 4096, 4096};
        probe.features        = QStyleOptionViewItem::HasDisplay;
        probe.text            = u"M"_s;
        const auto nativeRect = QProxyStyle::subElementRect(SE_ItemViewItemText, &probe, &m_listView);
        const auto customRect = QProxyStyle::subElementRect(SE_ItemViewItemText, &probe, widget);
        const int margin      = item->direction == Qt::RightToLeft ? customRect.right() - nativeRect.right()
                                                                   : nativeRect.left() - customRect.left();

        QStyleOptionViewItem content{*item};
        content.rect.setRight(content.rect.right() - margin);
        auto size = QProxyStyle::sizeFromContents(type, &content, contentsSize, widget);
        size.rwidth() += margin;
        return size;
    }

    return QProxyStyle::sizeFromContents(type, option, contentsSize, widget);
}

bool NativeStyle::usesListItemGeometry(const QWidget* widget) const
{
    const auto* view = qobject_cast<const ExpandedTreeView*>(widget);
    return view && view->viewMode() == ExpandedTreeView::ViewMode::Tree
        && baseStyle()->name().compare("windows11"_L1, Qt::CaseInsensitive) == 0;
}
} // namespace Fooyin
