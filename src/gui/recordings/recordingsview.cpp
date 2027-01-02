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

#include "recordingsview.h"

#include <QHeaderView>
#include <QPainter>

namespace Fooyin {
RecordingsView::RecordingsView(QWidget* parent)
    : ExpandedTreeView{parent}
{
    setHeaderHidden(true);
    header()->setStretchLastSection(true);
    setIndentation(0);
    setMouseTracking(true);
    setSelectionMode(ExtendedSelection);
    setContextMenuPolicy(Qt::CustomContextMenu);
}

void RecordingsView::setEmptyText(const QString& text)
{
    if(m_emptyText != text) {
        m_emptyText = text;
        viewport()->update();
    }
}

void RecordingsView::paintEvent(QPaintEvent* event)
{
    ExpandedTreeView::paintEvent(event);

    if(model() && model()->rowCount() == 0) {
        QPainter painter{viewport()};
        painter.setPen(palette().color(QPalette::Text));
        painter.drawText(viewport()->rect().adjusted(8, 0, -8, 0), Qt::AlignCenter | Qt::TextWordWrap, m_emptyText);
    }
}
} // namespace Fooyin
