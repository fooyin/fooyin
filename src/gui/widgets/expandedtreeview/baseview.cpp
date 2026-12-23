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

#include "baseview.h"

#include "widgets/expandedtreeview_p.h"

#include <QAbstractItemDelegate>
#include <QHeaderView>
#include <QScrollBar>

namespace Fooyin {
BaseView::BaseView(ExpandedTreeView* view, ExpandedTreeViewPrivate* viewP)
    : m_view{view}
    , m_p{viewP}
{ }

QRect BaseView::itemPaintRect(const QModelIndex& index) const
{
    return visualRect(index, RectRule::SingleSection, true);
}

QModelIndex BaseView::nearestSelectionIndex(const QPoint& /*point*/) const
{
    return {};
}

QSize BaseView::contentSizeForWidth(int width) const
{
    return {width, m_contentsSize.height()};
}

int BaseView::spacing() const
{
    return 0;
}

QSize BaseView::effectiveIconSize() const
{
    return m_view->iconSize();
}

bool BaseView::resizeIcons(int /*steps*/)
{
    return false;
}

void BaseView::wheelEvent(QWheelEvent* /*event*/) { }

void BaseView::updateColumns() { }

void BaseView::layout(int i, bool afterIsUninitialised)
{
    const QModelIndex parent = i < 0 ? m_view->rootIndex() : m_p->modelIndex(i);

    if(i >= 0 && !parent.isValid()) {
        return;
    }

    int count{0};
    if(model()->hasChildren(parent)) {
        if(model()->canFetchMore(parent)) {
            model()->fetchMore(parent);
            const int itemHeight = m_p->m_defaultItemHeight <= 0 ? m_view->sizeHintForRow(0) : m_p->m_defaultItemHeight;
            const int viewCount  = itemHeight ? m_view->viewport()->height() / itemHeight : 0;

            int lastCount{-1};
            while((count = model()->rowCount(parent)) < viewCount && count != lastCount
                  && model()->canFetchMore(parent)) {
                model()->fetchMore(parent);
                lastCount = count;
            }
        }
        else {
            count = model()->rowCount(parent);
        }
    }

    if(i == -1) {
        m_p->m_viewItems.resize(count);
        afterIsUninitialised = true;
    }
    else if(viewItem(i).childCount != count) {
        if(!afterIsUninitialised) {
            m_p->insertViewItems(i + 1, count, ExpandedTreeViewItem{});
        }
        else if(count > 0) {
            m_p->m_viewItems.resize(itemCount() + count);
        }
    }

    const int first{i + 1};
    const int level = (i >= 0 ? viewItem(i).level + 1 : 0);
    int children{0};
    ExpandedTreeViewItem* item{nullptr};
    QModelIndex currentIndex;

    int columnCount{0};
    const int total = model()->columnCount();
    for(int column{0}; column < total; ++column) {
        if(!header()->isSectionHidden(column)) {
            ++columnCount;
        }
    }

    for(int index{first}; index < first + count; ++index) {
        currentIndex = model()->index(index - first, 0, parent);

        const int last = index + children;

        if(item) {
            item->hasMoreSiblings = true;
        }

        m_p->m_viewIndexes.insert_or_assign(currentIndex, last);
        item                  = &viewItem(last);
        item->index           = currentIndex;
        item->parentItem      = i;
        item->level           = level;
        item->height          = 0;
        item->childCount      = 0;
        item->hasMoreSiblings = false;
        item->hasChildren     = model()->hasChildren(currentIndex);
        item->expanded        = item->hasChildren
                             && (m_view->viewMode() != ExpandedTreeView::ViewMode::Tree || m_view->isExpanded(currentIndex));
        item->columnCount     = columnCount;

        if(item->expanded) {
            layout(last, afterIsUninitialised);
            item = &viewItem(last);
            children += item->childCount;
        }
    }

    while(i > -1) {
        viewItem(i).childCount += count;
        i = viewItem(i).parentItem;
    }
}

QRect BaseView::mapToViewport(const QRect& rect) const
{
    if(!rect.isValid()) {
        return rect;
    }

    const QRect result{rect};
    const int dx = -m_view->horizontalOffset();
    const int dy = -m_view->verticalOffset();

    return result.adjusted(dx, dy, dx, dy);
}

int BaseView::indexWidthHint(const QModelIndex& index, int hint, const QStyleOptionViewItem& option) const
{
    int indent{0};

    const int viewIndex = m_p->viewIndex(index);
    if(viewIndex >= 0) {
        indent = viewItem(viewIndex).level * m_p->m_indent;
    }

    const int xHint = delegate(index)->sizeHint(option, index).width() + indent;
    return std::max(hint, xHint);
}

std::pair<int, int> BaseView::startAndEndColumns(const QRect& rect) const
{
    const int start = std::min(header()->visualIndexAt(rect.left()), 0);
    int end         = header()->visualIndexAt(rect.right());

    if(end == -1) {
        end = header()->count() - 1;
    }

    return {std::min(start, end), std::max(start, end)};
}

void BaseView::calcLogicalIndexes(std::vector<int>& logicalIndexes,
                                  std::vector<QStyleOptionViewItem::ViewItemPosition>& itemPositions, int left,
                                  int right) const
{
    const int columnCount = header()->count();

    int logicalIndexBeforeLeft{-1};
    int logicalIndexAfterRight{-1};

    for(int visualIndex{left - 1}; visualIndex >= 0; --visualIndex) {
        const int logical = header()->logicalIndex(visualIndex);
        if(!header()->isSectionHidden(logical)) {
            logicalIndexBeforeLeft = logical;
            break;
        }
    }

    for(int visualIndex{left}; visualIndex < columnCount; ++visualIndex) {
        const int logical = header()->logicalIndex(visualIndex);
        if(!header()->isSectionHidden(logical)) {
            if(visualIndex > right) {
                logicalIndexAfterRight = logical;
                break;
            }
            logicalIndexes.emplace_back(logical);
        }
    }

    const auto count = static_cast<int>(logicalIndexes.size());
    itemPositions.resize(count);

    for(int visual{0}; visual < count; ++visual) {
        const int logical     = logicalIndexes.at(visual);
        const int nextLogical = (visual + 1) >= count ? logicalIndexAfterRight : logicalIndexes.at(visual + 1);
        const int prevLogical = (visual - 1) < 0 ? logicalIndexBeforeLeft : logicalIndexes.at(visual - 1);

        QStyleOptionViewItem::ViewItemPosition pos;

        if(columnCount == 1 || (nextLogical == 0 && prevLogical == -1) || (logical == 0 && nextLogical == -1)
           || m_view->isSpanning(logical)) {
            pos = QStyleOptionViewItem::OnlyOne;
        }
        else if(nextLogical != 0 && prevLogical == -1) {
            pos = QStyleOptionViewItem::Beginning;
        }
        else if(nextLogical == 0 || nextLogical == -1) {
            pos = QStyleOptionViewItem::End;
        }
        else {
            pos = QStyleOptionViewItem::Middle;
        }

        itemPositions[visual] = pos;
    }
}

ItemViewPaintPairs BaseView::draggablePaintPairs(const QModelIndexList& indexes, QRect& rect) const
{
    ItemViewPaintPairs ret;

    const QRect viewportRect = viewport()->rect();

    for(const auto& index : indexes) {
        if(!index.isValid() || m_view->isSpanning(index.column())) {
            continue;
        }

        const QRect currentRect = m_view->visualRect(index);
        if(currentRect.intersects(viewportRect)) {
            ret.emplace_back(currentRect, index);
            rect |= currentRect;
        }
    }

    const QRect clipped = rect & viewportRect;
    rect.setLeft(clipped.left());
    rect.setRight(clipped.right());

    return ret;
}

int BaseView::findValidItem(int item, int step) const
{
    int newItem{item + step};
    while(newItem >= 0 && newItem < itemCount()) {
        if(!m_p->isItemDisabled(newItem) && !m_p->skipParent(newItem)) {
            return newItem;
        }
        newItem += step;
    }
    return item;
}

bool BaseView::isIndexValid(const QModelIndex& index) const
{
    return m_p->isIndexValid(index);
}

QScrollBar* BaseView::verticalScrollBar() const
{
    return m_view->verticalScrollBar();
}

QScrollBar* BaseView::horizontalScrollBar() const
{
    return m_view->horizontalScrollBar();
}

Qt::ScrollBarPolicy BaseView::verticalScrollBarPolicy() const
{
    return m_view->verticalScrollBarPolicy();
}

Qt::ScrollBarPolicy BaseView::horizontalScrollBarPolicy() const
{
    return m_view->horizontalScrollBarPolicy();
}

int BaseView::itemCount() const
{
    return m_p->itemCount();
}

std::vector<ExpandedTreeViewItem>& BaseView::viewItems() const
{
    return m_p->m_viewItems;
}

ExpandedTreeViewItem& BaseView::viewItem(int i) const
{
    return m_p->m_viewItems.at(i);
}

bool BaseView::empty() const
{
    return m_p->m_viewItems.empty();
}

QWidget* BaseView::viewport() const
{
    return m_view->viewport();
}

QSize BaseView::viewportSize() const
{
    return m_view->contentsRect().size();
}

QAbstractItemModel* BaseView::model() const
{
    return m_p->m_model;
}

QHeaderView* BaseView::header() const
{
    return m_p->m_header;
}

QAbstractItemDelegate* BaseView::delegate(const QModelIndex& idx) const
{
    return m_view->itemDelegateForIndex(idx);
}
} // namespace Fooyin
