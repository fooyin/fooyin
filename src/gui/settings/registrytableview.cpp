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

#include "registrytableview.h"

#include <utils/modelutils.h>

#include <QAction>
#include <QDrag>
#include <QDragEnterEvent>
#include <QMimeData>

#include <algorithm>
#include <ranges>
#include <set>

using namespace Qt::StringLiterals;

namespace Fooyin {
Qt::ItemFlags ReorderableTableModel::flags(const QModelIndex& index) const
{
    return index.isValid() ? ExtendableTableModel::flags(index) | Qt::ItemIsDragEnabled : Qt::ItemIsDropEnabled;
}

Qt::DropActions ReorderableTableModel::supportedDropActions() const
{
    return Qt::MoveAction;
}

bool ReorderableTableModel::moveRows(const QModelIndex& sourceParent, int sourceRow, int count,
                                     const QModelIndex& destinationParent, int destinationChild)
{
    const int size = rowCount();
    if(sourceParent.isValid() || destinationParent.isValid() || count <= 0 || sourceRow < 0 || sourceRow > size - count
       || destinationChild < 0 || destinationChild > size) {
        return false;
    }

    if(!beginMoveRows({}, sourceRow, sourceRow + count - 1, {}, destinationChild)) {
        return false;
    }

    if(destinationChild < sourceRow) {
        rotateRows(destinationChild, sourceRow, sourceRow + count);
    }
    else {
        rotateRows(sourceRow, sourceRow + count, destinationChild);
    }

    endMoveRows();
    return true;
}

void ReorderableTableModel::moveRowsUp(const QModelIndexList& indexes)
{
    if(!indexes.empty()) {
        const int first = indexes.front().row();
        moveRows({}, first, static_cast<int>(indexes.size()), {}, first - 1);
    }
}

void ReorderableTableModel::moveRowsDown(const QModelIndexList& indexes)
{
    if(!indexes.empty()) {
        moveRows({}, indexes.front().row(), static_cast<int>(indexes.size()), {}, indexes.back().row() + 2);
    }
}

RegistryTableView::RegistryTableView(ExtendableTableModel* model, QWidget* parent)
    : ExtendableTableView{Move, parent}
    , m_indicator{new QWidget(viewport())}
{
    setExtendableModel(model);
    setDragDropMode(InternalMove);
    setDragDropOverwriteMode(false);
    setDropIndicatorShown(false);
    m_indicator->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_indicator->setAutoFillBackground(true);
    m_indicator->setBackgroundRole(QPalette::Highlight);
    m_indicator->hide();

    QObject::connect(selectionModel(), &QItemSelectionModel::selectionChanged, this,
                     &RegistryTableView::updateMoveActions);
    QObject::connect(model, &QAbstractItemModel::rowsMoved, this, &RegistryTableView::updateMoveActions);
    QObject::connect(model, &QAbstractItemModel::rowsInserted, this, &RegistryTableView::updateMoveActions);
    QObject::connect(model, &QAbstractItemModel::rowsRemoved, this, &RegistryTableView::updateMoveActions);
    QObject::connect(model, &QAbstractItemModel::modelReset, this, &RegistryTableView::updateMoveActions);
    updateMoveActions();
}

void RegistryTableView::startDrag(Qt::DropActions /*supportedActions*/)
{
    // The model moves the original rows
    // Qt's default drag can remove them again after a move
    auto* mime = new QMimeData();
    mime->setData(u"application/x-fooyin-registry-rows"_s, {});

    auto* drag = new QDrag(this);
    drag->setMimeData(mime);
    drag->exec(Qt::MoveAction);
}

void RegistryTableView::dragEnterEvent(QDragEnterEvent* event)
{
    if(event->source() == this) {
        setState(DraggingState);
        event->acceptProposedAction();
    }
}

void RegistryTableView::dragMoveEvent(QDragMoveEvent* event)
{
    if(event->source() != this) {
        return;
    }

    QTableView::dragMoveEvent(event);

    const int row = insertionRow(event->position().toPoint().y());
    const int y   = row == 0 ? 0 : rowViewportPosition(row - 1) + rowHeight(row - 1);
    m_indicator->setGeometry(0, std::clamp(y - 1, 0, std::max(0, viewport()->height() - 2)), viewport()->width(), 2);
    m_indicator->show();
    event->acceptProposedAction();
}

void RegistryTableView::dragLeaveEvent(QDragLeaveEvent* event)
{
    m_indicator->hide();
    QTableView::dragLeaveEvent(event);
}

void RegistryTableView::dropEvent(QDropEvent* event)
{
    if(event->source() != this) {
        return;
    }

    stopAutoScroll();
    setState(NoState);
    m_indicator->hide();
    moveSelection(insertionRow(event->position().toPoint().y()));
    event->acceptProposedAction();
}

void RegistryTableView::updateMoveActions()
{
    const auto selection     = selectionModel()->selectedIndexes();
    const auto [first, last] = std::ranges::minmax_element(selection, {}, &QModelIndex::row);
    moveUpAction()->setEnabled(!selection.empty() && first->row() > 0);
    moveDownAction()->setEnabled(!selection.empty() && last->row() + 1 < model()->rowCount());
}

int RegistryTableView::insertionRow(int y) const
{
    const int row = rowAt(y);
    if(row < 0) {
        return model()->rowCount();
    }
    return y < rowViewportPosition(row) + (rowHeight(row) / 2) ? row : row + 1;
}

void RegistryTableView::moveSelection(int destination)
{
    std::set<int> rows;

    const auto selection = selectedIndexes();
    for(const auto& index : selection) {
        rows.emplace(index.row());
    }
    QModelIndexList indexes;
    for(const int row : rows) {
        indexes.push_back(model()->index(row, 0));
    }

    // Work outwards from the drop so that unprocessed ranges keep their original row numbers
    const auto ranges = Utils::getIndexRanges(indexes);

    int above{destination};
    int below{destination};
    for(const auto& range : ranges | std::views::reverse) {
        const int first = range.front().row();
        const int count = static_cast<int>(range.size());
        if(first < destination) {
            if(first + count > destination) {
                above = first;
                below = first + count;
            }
            else {
                model()->moveRows({}, first, count, {}, above);
                above -= count;
            }
        }
    }

    for(const auto& range : ranges) {
        const int first = range.front().row();
        const int count = static_cast<int>(range.size());
        if(first >= destination) {
            model()->moveRows({}, first, count, {}, below);
            below += count;
        }
    }
}
} // namespace Fooyin
