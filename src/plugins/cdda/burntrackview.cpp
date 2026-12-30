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

#include "burntrackview.h"

#include "burntrackmodel.h"

#include <gui/widgets/autoheaderview.h>

#include <QAction>
#include <QContextMenuEvent>
#include <QDropEvent>
#include <QMenu>
#include <QPainter>

#include <algorithm>
#include <vector>

namespace Fooyin::Cdda {
BurnTrackView::BurnTrackView(BurnTrackModel* model, QWidget* parent)
    : QTableView{parent}
    , m_tracks{model}
    , m_header{new AutoHeaderView(Qt::Horizontal, this)}
    , m_remove{new QAction(tr("Remove selected tracks"), this)}
{
    QTableView::setModel(model);

    setSelectionBehavior(SelectRows);
    setSelectionMode(ExtendedSelection);
    setDragDropMode(DragDrop);
    setDragDropOverwriteMode(false);
    setDropIndicatorShown(true);
    setHorizontalHeader(m_header);

    m_header->setStretchEnabled(true);
    m_header->setHeaderSectionWidths({{0, 0.45}, {1, 0.4}, {2, 0.15}});

    m_remove->setShortcut(QKeySequence::Delete);
    m_remove->setShortcutContext(Qt::WidgetShortcut);
    addAction(m_remove);

    const auto updateRemove = [this] {
        m_remove->setEnabled(selectionModel()->hasSelection());
    };
    QObject::connect(selectionModel(), &QItemSelectionModel::selectionChanged, this, updateRemove);
    QObject::connect(model, &QAbstractItemModel::modelReset, this, updateRemove);
    updateRemove();

    QObject::connect(m_remove, &QAction::triggered, this, [this] {
        if(const auto rows = selectionModel()->selectedRows(); !rows.empty()) {
            m_tracks->removeTracks(rows);
        }
    });
}

QByteArray BurnTrackView::saveHeaderState() const
{
    return m_header->saveHeaderState(false);
}

void BurnTrackView::restoreHeaderState(const QByteArray& state)
{
    if(!state.isEmpty()) {
        m_header->restoreHeaderState(state, false);
    }
}

void BurnTrackView::paintEvent(QPaintEvent* event)
{
    QTableView::paintEvent(event);

    if(m_tracks->rowCount({}) == 0) {
        QPainter painter{viewport()};
        painter.setPen(palette().color(QPalette::PlaceholderText));
        painter.drawText(viewport()->rect(), Qt::AlignCenter | Qt::TextWordWrap, tr("Drop tracks here"));
    }
}

void BurnTrackView::contextMenuEvent(QContextMenuEvent* event)
{
    if(m_tracks->rowCount({}) == 0) {
        return;
    }

    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->addAction(m_remove);
    menu->addAction(tr("Clear all tracks"), this, [this] {
        selectAll();
        m_tracks->removeTracks(selectionModel()->selectedRows());
    });
    menu->popup(event->globalPos());
}

void BurnTrackView::dragMoveEvent(QDragMoveEvent* event)
{
    QTableView::dragMoveEvent(event);

    if(event->source() != this && event->isAccepted()) {
        event->setDropAction(Qt::CopyAction);
    }
}

void BurnTrackView::dropEvent(QDropEvent* event)
{
    if(event->source() != this && !event->possibleActions().testFlag(Qt::CopyAction)) {
        event->ignore();
        return;
    }

    QTableView::dropEvent(event);

    if(event->source() != this) {
        if(event->isAccepted()) {
            event->setDropAction(Qt::CopyAction);
        }
        return;
    }

    // Qt < 6.8 and drops outside the table's items bypass QTableView's moveRow handling
    if(event->isAccepted()) {
        return;
    }

    const auto index = indexAt(event->position().toPoint());
    int destination  = index.isValid() ? index.row() : m_tracks->rowCount({});
    if(index.isValid() && dropIndicatorPosition() == BelowItem) {
        ++destination;
    }

    const auto rows = selectionModel()->selectedRows();
    std::vector<QPersistentModelIndex> selected{rows.begin(), rows.end()};
    std::ranges::sort(selected, {}, &QPersistentModelIndex::row);
    for(const auto& item : selected) {
        m_tracks->moveRow({}, item.row(), {}, destination);
        destination = item.row() + 1;
    }
    event->acceptProposedAction();
}
} // namespace Fooyin::Cdda
