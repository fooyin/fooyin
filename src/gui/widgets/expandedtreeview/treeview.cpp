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

#include "treeview.h"

#include "treelayoutprovider.h"
#include "widgets/expandedtreeview_p.h"

#include <gui/widgets/widgetbackground.h>

#include <QAbstractItemDelegate>
#include <QHeaderView>
#include <QPainter>
#include <QScrollBar>

#include <ranges>
#include <set>

namespace Fooyin {
void TreeView::invalidate()
{
    m_uniformRowHeight = 0;
    m_p->m_uniformRoleHeights.clear();
    m_p->m_itemOffsetsDirty = true;
}

void TreeView::doItemLayout()
{
    invalidate();
    m_ranges.clear();
    if(!layoutRowRanges({}, 0)) {
        layout(-1);
        recalculatePadding();
    }
}

bool TreeView::layoutRowRanges(const QModelIndex& parent, int first)
{
    if(m_view->rootIndex().isValid() || m_p->m_uniformHeightRole < 0 || !m_p->m_defaultExpanded
       || !m_p->m_expansionOverrides.empty() || model()->canFetchMore({}) || m_p->m_uniformRowHeights) {
        return false;
    }

    const auto* provider = dynamic_cast<const TreeLayoutProvider*>(model());
    if(!provider) {
        return false;
    }

    // Appending to any other branch would shift existing visual positions
    const int parentItem = m_p->viewIndex(parent);
    if(parent.isValid() && (parentItem < 0 || parentItem + 1 + m_p->rowRange(parentItem).descendants != itemCount())) {
        return false;
    }

    auto rows = provider->treeRowRanges(m_p->m_uniformHeightRole, {parent, first, itemCount(), parentItem});
    if(rows.empty() || rows.front().index.row() != first) {
        return false;
    }

    for(const auto& row : rows) {
        if(!m_p->m_uniformRoleHeights.contains(row.heightKey) && indexRowSizeHint(row.index) <= 0) {
            return false;
        }
    }

    const auto start = m_p->rowRanges().size();
    m_p->appendRowRanges(std::move(rows));
    updateRangeHeights(start);
    return true;
}

void TreeView::drawView(QPainter* painter, const QRegion& region) const
{
    QStyleOptionViewItem opt;
    m_view->initViewItemOption(&opt);

    if(empty() || header()->count() == 0) {
        return;
    }

    int firstVisibleOffset{0};
    const int firstVisible = firstVisibleItem(&firstVisibleOffset);
    if(firstVisible < 0) {
        return;
    }

    const QRegion branchClip = painter->hasClipping() ? painter->clipRegion() : region;
    const bool hasSpans      = !m_p->m_spans.empty();
    if(hasSpans) {
        drawAndClipSpans(painter, opt, firstVisible, firstVisibleOffset);
    }

    const int count          = itemCount();
    const int viewportWidth  = viewport()->width();
    const int rowWidth       = header()->length();
    const QModelIndex hover  = m_p->m_hoverIndex;
    const bool multipleRects = (region.rectCount() > 1);
    std::set<int> drawn;

    for(const QRect& regionArea : region) {
        const QRect area = multipleRects ? QRect{0, regionArea.y(), viewportWidth, regionArea.height()} : regionArea;
        m_leftAndRight   = startAndEndColumns(area);

        int i{firstVisible};
        int y{firstVisibleOffset};

        for(; i < count; ++i) {
            const int height = itemHeight(i) + itemPadding(i);
            if(y + height > area.top()) {
                break;
            }
            y += height;
        }

        for(; i < count && y <= area.bottom(); ++i) {
            const auto& item         = viewItem(i);
            const QModelIndex& index = item.index;

            opt.rect = {0, y, rowWidth, itemHeight(i)};
            opt.state.setFlag(QStyle::State_Selected, m_view->selectionModel()->isSelected(index));
            opt.state.setFlag(QStyle::State_MouseOver, index.parent() == hover.parent() && index.row() == hover.row());
            opt.state.setFlag(QStyle::State_Open, !item.hasChildren || item.expanded);
            opt.state.setFlag(QStyle::State_Sibling, item.hasMoreSiblings);

            if(item.hasChildren) {
                opt.state |= QStyle::State_Children;
            }
            else {
                opt.state &= ~QStyle::State_Children;
            }

            if(!multipleRects || !drawn.contains(i)) {
                drawRow(painter, opt, i);
                if(m_p->m_itemsExpandable) {
                    if(hasSpans) {
                        painter->save();
                        painter->setClipRegion(branchClip);
                    }
                    drawBranches(painter, opt, i);
                    if(hasSpans) {
                        painter->restore();
                    }
                }

                if(multipleRects) {
                    drawn.emplace(i);
                }
            }

            y += itemHeight(i) + item.padding;
        }
    }
}

QRect TreeView::visualRect(const QModelIndex& index, RectRule rule, bool includePadding) const
{
    if(!isIndexValid(index)) {
        return {};
    }

    if(rule != RectRule::FullRow && m_view->isIndexHidden(index)) {
        return {};
    }

    m_p->layoutItems();

    const int viewIndex = m_p->viewIndex(index);
    if(viewIndex < 0) {
        return {};
    }

    const int column = index.column();
    int x{0};
    const int y = coordinateForItem(viewIndex).y();
    int width   = header()->sectionSize(column);
    int height{0};

    if(rule == RectRule::FullRow) {
        x      = 0;
        width  = header()->length();
        height = itemHeight(viewIndex);
    }
    else {
        x      = header()->sectionViewportPosition(column);
        height = indexSizeHint(index);
    }

    if(includePadding) {
        height += itemPadding(viewIndex);
    }

    return {x, y, width, height};
}

ExpandedTreeViewItem TreeView::indexToViewItem(const QModelIndex& index) const
{
    const int item = m_p->viewIndex(index);
    return item >= 0 ? viewItem(item) : ExpandedTreeViewItem{};
}

QModelIndex TreeView::findIndexAt(const QPoint& point, bool includeSpans, bool includePadding) const
{
    const int visualIndex = itemAtCoordinate(point, includePadding);
    QModelIndex index     = m_p->modelIndex(visualIndex);
    if(!index.isValid()) {
        return {};
    }

    const int column = header()->logicalIndexAt(point.x());

    if(!includeSpans && !model()->hasChildren(index) && m_view->isSpanning(column)) {
        return {};
    }

    if(column == index.column()) {
        return index;
    }

    if(column < 0) {
        return {};
    }

    return index.sibling(index.row(), column);
}

QModelIndexList TreeView::visibleIndexes(int margin) const
{
    QModelIndexList indexes;

    int offset{0};
    const int firstVisible = firstVisibleItem(&offset);
    if(firstVisible < 0) {
        return indexes;
    }

    const int marginRows  = margin <= 0 ? 0 : std::max(1, margin / std::max(1, itemHeight(firstVisible)));
    const int lastVisible = lastVisibleItem(firstVisible, offset - margin);
    const int firstItem   = std::max(0, firstVisible - marginRows);
    for(int item = firstItem; item <= lastVisible && item < itemCount(); ++item) {
        indexes.push_back(viewItem(item).index);
    }

    return indexes;
}

void TreeView::dataChanged(const QModelIndex& topLeft, const QModelIndex& bottomRight, const QList<int>& roles)
{
    const bool heightChanged = roles.contains(m_p->m_uniformHeightRole);
    if(m_p->m_rangeRowCount > 0) {
        if(!roles.empty() && !heightChanged && !roles.contains(Qt::SizeHintRole)) {
            return;
        }
        if(topLeft.row() != bottomRight.row()
           || indexRowSizeHint(topLeft.siblingAtColumn(0)) != itemHeight(m_p->viewIndex(topLeft))) {
            m_p->m_preserveLayoutPosition |= heightChanged;
            m_p->doDelayedItemsLayout();
        }
        return;
    }

    const auto anchor = heightChanged ? m_p->viewportAnchor() : ViewportAnchor{};
    bool sizeChanged{false};
    const int topViewIndex = m_p->viewIndex(topLeft);

    if(topViewIndex == 0) {
        const int defaultHeight  = indexRowSizeHint(topLeft);
        sizeChanged              = m_p->m_defaultItemHeight != defaultHeight;
        m_p->m_defaultItemHeight = defaultHeight;
    }

    if(topViewIndex != -1) {
        // Single row
        if(topLeft.row() == bottomRight.row()) {
            const int oldHeight = itemHeight(topViewIndex);
            m_p->invalidateHeightCache(topViewIndex);
            sizeChanged |= (oldHeight != itemHeight(topViewIndex));
            if(topLeft.column() == 0) {
                auto& item       = m_p->mutableViewItem(topViewIndex);
                item.hasChildren = m_p->hasVisibleChildren(topLeft);
                item.expanded    = item.hasChildren && m_view->isExpanded(item.index);
            }
        }
        else {
            const int bottomViewIndex = m_p->viewIndex(bottomRight);
            for(int i = topViewIndex; i <= bottomViewIndex; ++i) {
                const int oldHeight = itemHeight(i);
                m_p->invalidateHeightCache(i);
                sizeChanged |= (oldHeight != itemHeight(i));
                if(topLeft.column() == 0) {
                    auto& item       = m_p->mutableViewItem(i);
                    item.hasChildren = m_p->hasVisibleChildren(item.index);
                    item.expanded    = item.hasChildren && m_view->isExpanded(item.index);
                }
            }
        }
    }

    if(sizeChanged) {
        m_p->stopBranchAnimation();
        m_p->m_itemOffsetsDirty = true;
        updateScrollBars();
        m_p->restoreViewportAnchor(anchor);
        viewport()->update();
    }
}

int TreeView::sizeHintForColumn(int column) const
{
    QStyleOptionViewItem option;
    m_view->initViewItemOption(&option);

    const int count = itemCount();

    const int maximumProcessRows = header()->resizeContentsPrecision();

    int offset{0};
    int start = firstVisibleItem(&offset);
    int end   = lastVisibleItem(start, offset);
    if(start < 0 || end < 0 || end == count - 1) {
        end = count - 1;
        if(maximumProcessRows < 0) {
            start = 0;
        }
        else if(maximumProcessRows == 0) {
            start               = std::max(0, end - 1);
            int remainingHeight = viewport()->height();
            while(start > 0 && remainingHeight > 0) {
                remainingHeight -= itemHeight(start);
                --start;
            }
        }
        else {
            start = std::max(0, end - maximumProcessRows);
        }
    }

    int width{0};
    int rowsProcessed{0};

    for(int i = start; i <= end; ++i) {
        if(viewItem(i).hasChildren) {
            continue;
        }
        QModelIndex index = viewItem(i).index;
        index             = index.sibling(index.row(), column);
        width             = indexWidthHint(index, width, option);
        ++rowsProcessed;
        if(rowsProcessed == maximumProcessRows) {
            break;
        }
    }

    --end;

    const int actualBottom = count - 1;

    if(maximumProcessRows == 0) {
        rowsProcessed = 0;
    }

    while(rowsProcessed != maximumProcessRows && (start > 0 || end < actualBottom)) {
        int index{-1};

        if((rowsProcessed % 2 && start > 0) || end == actualBottom) {
            while(start > 0) {
                --start;
                if(viewItem(start).hasChildren) {
                    continue;
                }
                index = start;
                break;
            }
        }
        else {
            while(end < actualBottom) {
                ++end;
                if(viewItem(end).hasChildren) {
                    continue;
                }
                index = end;
                break;
            }
        }
        if(index < 0) {
            continue;
        }

        QModelIndex viewIndex = viewItem(index).index;
        viewIndex             = viewIndex.sibling(viewIndex.row(), column);
        width                 = indexWidthHint(viewIndex, width, option);
        ++rowsProcessed;
    }

    return width;
}

int TreeView::firstVisibleItem(int* offset) const
{
    const int value = verticalScrollBar()->value();
    const int count = itemCount();

    if(m_view->verticalScrollMode() == QAbstractItemView::ScrollPerItem) {
        if(offset) {
            *offset = 0;
        }
        return (value < 0 || value >= count) ? -1 : value;
    }

    if(m_p->m_uniformRowHeights) {
        if(m_uniformRowHeight <= 0) {
            return -1;
        }

        if(offset) {
            *offset = -(value % m_uniformRowHeight);
        }
        return value / m_uniformRowHeight;
    }

    const int item = itemAtOffset(value, false);
    if(item < 0) {
        return -1;
    }

    if(offset) {
        *offset = itemOffset(item) - value;
    }
    return item;
}

int TreeView::lastVisibleItem(int firstVisual, int offset) const
{
    if(firstVisual < 0 || offset < 0) {
        firstVisual = firstVisibleItem(&offset);
        if(firstVisual < 0) {
            return -1;
        }
    }

    int y{offset};
    const int value = viewport()->height();

    const int count = itemCount();
    for(int i{firstVisual}; i < count; ++i) {
        if(y >= value) {
            return std::max(firstVisual, i - 1);
        }

        y += itemHeight(i) + itemPadding(i);
        if(y >= value) {
            return i;
        }
    }

    return count - 1;
}

QPoint TreeView::coordinateForItem(int item) const
{
    const int vertScrollValue = verticalScrollBar()->value();

    if(m_view->verticalScrollMode() == QAbstractItemView::ScrollPerPixel) {
        if(m_p->m_uniformRowHeights) {
            return {0, (item * m_uniformRowHeight) - vertScrollValue};
        }
        return {0, itemOffset(item) - vertScrollValue};
    }

    const int topViewItemIndex{vertScrollValue};
    if(m_p->m_uniformRowHeights) {
        return {0, m_uniformRowHeight * (item - topViewItemIndex)};
    }

    int y{0};
    for(int i = std::min(item, topViewItemIndex); i < std::max(item, topViewItemIndex); ++i) {
        y += itemHeight(i) + itemPadding(i);
    }
    return {0, item < topViewItemIndex ? -y : y};
}

int TreeView::itemAtCoordinate(QPoint coordinate, bool includePadding) const
{
    const int count = itemCount();
    if(count == 0) {
        return -1;
    }
    if(m_p->m_uniformRowHeights && m_uniformRowHeight <= 0) {
        return -1;
    }

    const int vertScrollValue = verticalScrollBar()->value();

    if(m_view->verticalScrollMode() == QAbstractItemView::ScrollPerPixel) {
        if(m_p->m_uniformRowHeights) {
            const int viewItemIndex = (coordinate.y() + vertScrollValue) / m_uniformRowHeight;
            return ((viewItemIndex >= count || viewItemIndex < 0) ? -1 : viewItemIndex);
        }

        return itemAtOffset(coordinate.y() + vertScrollValue, includePadding);
    }

    const int topViewItemIndex{vertScrollValue};
    if(m_p->m_uniformRowHeights) {
        if(coordinate.y() < 0) {
            coordinate.ry() -= m_uniformRowHeight - 1;
        }
        const int viewItemIndex = topViewItemIndex + (coordinate.y() / m_uniformRowHeight);
        return ((viewItemIndex >= itemCount() || viewItemIndex < 0) ? -1 : viewItemIndex);
    }

    int item{topViewItemIndex};
    int y{0};
    if(coordinate.y() < 0) {
        while(item > 0 && y > coordinate.y()) {
            --item;
            y -= itemHeight(item) + itemPadding(item);
        }
        if(y > coordinate.y()) {
            return -1;
        }
    }
    else {
        while(item < count) {
            const int height = itemHeight(item) + itemPadding(item);
            if(coordinate.y() < y + height) {
                break;
            }
            y += height;
            ++item;
        }
        if(item >= count) {
            return -1;
        }
    }

    if(includePadding && coordinate.y() >= y + itemHeight(item)) {
        return -1;
    }
    return item;
}

int TreeView::itemAbove(int item) const
{
    return findValidItem(item, -1);
}

int TreeView::itemBelow(int item) const
{
    return findValidItem(item, 1);
}

int TreeView::itemLeft(int /*item*/) const
{
    return -1;
}

int TreeView::itemRight(int /*item*/) const
{
    return -1;
}

int TreeView::pageUp(int item) const
{
    if(m_p->m_itemsExpandable) {
        auto coord = coordinateForItem(item);
        coord.ry() -= viewport()->height();
        const int target    = std::max(0, itemAtCoordinate(coord, false));
        const int candidate = findValidItem(target + 1, -1);
        if(candidate <= target && candidate >= 0) {
            return candidate;
        }
        const int next = findValidItem(target - 1, 1);
        return next >= target && next < itemCount() ? next : item;
    }

    auto coord = coordinateForItem(item);
    coord.ry() -= viewport()->height();

    int index = itemAtCoordinate(coord, false);

    while(m_p->isItemDisabled(index) || m_p->itemHasChildren(index)) {
        index--;
    }

    if(index == -1) {
        index = 0;
    }

    while(m_p->isItemDisabled(index) || m_p->itemHasChildren(index)) {
        index++;
    }

    return index >= itemCount() ? 0 : index;
}

int TreeView::pageDown(int item) const
{
    if(m_p->m_itemsExpandable) {
        auto coord = coordinateForItem(item);
        coord.ry() += viewport()->height();
        const int targetItem = itemAtCoordinate(coord, false);
        const int target     = targetItem < 0 ? itemCount() - 1 : targetItem;
        const int candidate  = findValidItem(target - 1, 1);
        if(candidate >= target && candidate < itemCount()) {
            return candidate;
        }
        const int previous = findValidItem(target + 1, -1);
        return previous <= target && previous >= 0 ? previous : item;
    }

    auto coord = coordinateForItem(item);
    coord.ry() += viewport()->height();

    int index = itemAtCoordinate(coord, false);

    while(m_p->isItemDisabled(index) || m_p->itemHasChildren(index)) {
        index++;
    }

    if(index == -1 || index >= itemCount()) {
        index = itemCount() - 1;
    }

    while(m_p->isItemDisabled(index) || m_p->itemHasChildren(index)) {
        index--;
    }

    return index == -1 ? itemCount() - 1 : index;
}

void TreeView::renderToPixmap(QPainter* painter, const ItemViewPaintPairs& paintPairs, QRect& rect) const
{
    QStyleOptionViewItem opt;
    m_view->initViewItemOption(&opt);

    opt.state |= QStyle::State_Selected;

    int lastRow{0};
    bool paintedBg{false};
    for(const auto& [paintRect, index] : paintPairs) {
        if(m_view->isSpanning(index.column())) {
            continue;
        }

        if(std::exchange(lastRow, index.row()) != lastRow) {
            paintedBg = false;
        }

        opt.rect = paintRect.translated(-rect.topLeft());
        adjustViewOptionsForIndex(&opt, index);

        const int cellHeight = indexSizeHint(index);
        opt.rect.setHeight(cellHeight);

        if(!paintedBg) {
            const QRect cellRect{opt.rect};
            paintedBg = true;

            opt.rect.setRect(0, opt.rect.top(), header()->length(), cellHeight);

            opt.backgroundBrush = WidgetBackground::itemBackground(index, opt);
            m_view->style()->drawPrimitive(QStyle::PE_PanelItemViewRow, &opt, painter, m_view);
            m_view->style()->drawControl(QStyle::CE_ItemViewItem, &opt, painter, m_view);

            opt.rect = cellRect;
        }

        delegate(index)->paint(painter, opt, index);
    }
}

void TreeView::updateScrollBars()
{
    QSize viewportSize = m_view->viewport()->size();
    if(!viewportSize.isValid()) {
        viewportSize = {0, 0};
    }

    m_p->layoutItems();

    if(empty()) {
        m_view->doItemsLayout();
    }

    int itemsInViewport{0};
    const int count          = itemCount();
    const int viewportHeight = viewportSize.height();

    bool uniform{false};
    if(m_p->m_uniformRowHeights) {
        if(m_uniformRowHeight <= 0) {
            m_uniformRowHeight = itemHeight(0);
        }
        uniform = m_uniformRowHeight > 0;
    }

    if(uniform) {
        itemsInViewport = viewportSize.height() / m_uniformRowHeight;
    }
    else {
        for(int height{0}, item = count - 1; item >= 0; --item) {
            height += itemHeight(item);
            if(height > viewportHeight) {
                break;
            }
            ++itemsInViewport;
        }
    }

    auto* verticalBar = verticalScrollBar();

    if(m_view->verticalScrollMode() == QAbstractItemView::ScrollPerItem) {
        if(!empty()) {
            itemsInViewport = std::max(1, itemsInViewport);
        }
        verticalBar->setRange(0, count - itemsInViewport);
        verticalBar->setPageStep(itemsInViewport);
        verticalBar->setSingleStep(1);
    }
    else {
        const int contentsHeight = itemOffset(count);

        const int vMax = m_view->adjustVerticalScrollMaximum(std::max(0, contentsHeight - viewportHeight));
        if(verticalBar->isVisible() && vMax <= 0) {
            m_p->m_hidingScrollbar = 2;
        }

        verticalBar->setRange(0, vMax);
        verticalBar->setPageStep(viewportHeight);
        verticalBar->setSingleStep(std::max(viewportHeight / (itemsInViewport + 1), 2));
    }

    const int columnCount   = header()->count();
    const int viewportWidth = viewportSize.width();
    int columnsInViewport{0};

    for(int width{0}, column = columnCount - 1; column >= 0; --column) {
        const int logical = header()->logicalIndex(column);
        width += header()->sectionSize(logical);
        if(width > viewportWidth) {
            break;
        }
        ++columnsInViewport;
    }

    if(columnCount > 0) {
        columnsInViewport = std::max(1, columnsInViewport);
    }

    auto* horizontalBar = horizontalScrollBar();

    const int horizontalLength = header()->length();
    const QSize maxSize        = m_view->maximumViewportSize();

    if(maxSize.width() >= horizontalLength && verticalBar->maximum() <= 0) {
        viewportSize = maxSize;
    }

    horizontalBar->setPageStep(viewportSize.width());
    horizontalBar->setRange(0, qMax(horizontalLength - viewportSize.width(), 0));
    horizontalBar->setSingleStep(std::max(viewportSize.width() / (columnsInViewport + 1), 2));
}

void TreeView::updateColumns()
{
    recalculatePadding();
}

int TreeView::itemHeight(int item) const
{
    if(item < 0 || item >= itemCount()) {
        return 0;
    }

    if(m_p->m_rangeRowCount > 0) {
        return rangeForRow(item).height;
    }
    if(m_p->m_uniformRowHeights && m_uniformRowHeight > 0) {
        return m_uniformRowHeight;
    }

    auto& row = m_p->mutableViewItem(item);
    if(!row.index.isValid()) {
        return 0;
    }

    int height{row.height};
    if(height <= 0) {
        height     = indexRowSizeHint(row.index);
        row.height = height;
    }

    height = std::max(height, 0);

    if(m_p->m_uniformRowHeights) {
        m_uniformRowHeight = height;
    }

    return height;
}

int TreeView::itemPadding(int item) const
{
    if(item < 0 || item >= itemCount()) {
        return 0;
    }

    if(m_p->m_rangeRowCount > 0) {
        const auto& range = rangeForRow(item);
        return item + 1 == range.end ? range.padding : 0;
    }
    return viewItem(item).padding;
}

int TreeView::itemIdentation(int item) const
{
    if(item < 0 || item >= itemCount()) {
        return 0;
    }

    const int level = viewItem(item).level;
    if(m_p->m_itemsExpandable) {
        const int indent = std::max(m_p->m_indent, m_view->style()->pixelMetric(QStyle::PM_TreeViewIndentation));
        return (level + 1) * indent;
    }
    return level * m_p->m_indent;
}

QRect TreeView::branchRect(const QModelIndex& index) const
{
    if(!m_p->m_itemsExpandable || !index.isValid()) {
        return {};
    }

    const int item = m_p->viewIndex(index);
    if(item < 0 || !viewItem(item).hasChildren) {
        return {};
    }

    const int width = std::max(m_p->m_indent, m_view->style()->pixelMetric(QStyle::PM_TreeViewIndentation));
    QRect rect      = visualRect(index, RectRule::FullRow, false);
    const int inset = itemIdentation(item) - width;
    rect.setLeft(m_view->isRightToLeft() ? rect.right() - inset - width + 1 : rect.left() + inset);
    rect.setWidth(width);
    return rect;
}

void TreeView::drawRow(QPainter* painter, const QStyleOptionViewItem& option, int item) const
{
    const auto& row          = viewItem(item);
    const QModelIndex& index = row.index;
    if(!index.isValid()) {
        return;
    }

    QStyleOptionViewItem opt{option};

    const bool rowFocused = m_view->hasFocus();
    const bool isParent   = row.hasChildren;

    if(m_view->alternatingRowColors()) {
        if(m_p->m_alternateRowsByVisualIndex) {
            opt.features.setFlag(QStyleOptionViewItem::Alternate, item & 1);
        }
        else {
            // Group headers use the base colour; child rows restart alternation within each group
            const bool alternate = !isParent && (index.parent().isValid() ? (index.row() % 2) == 0 : index.row() & 1);
            opt.features.setFlag(QStyleOptionViewItem::Alternate, alternate);
        }
    }

    if(isParent) {
        // Span first column of parents
        opt.rect.setX(0);
        opt.rect.setWidth(header()->length());

        if(WidgetBackground::hasTransparentRows(m_view) && !opt.state.testFlag(QStyle::State_Selected)
           && WidgetBackground::itemBackground(index, opt).style() == Qt::NoBrush) {
            WidgetBackground::makeRowPaletteTransparent(opt.palette);
        }

        m_view->style()->drawPrimitive(QStyle::PE_PanelItemViewRow, &opt, painter, m_view);
        if(!m_p->m_delegateDrawsItemPanel) {
            WidgetBackground::drawItemBackground(painter, opt);
        }
        if(m_p->m_itemsExpandable) {
            const int indent = itemIdentation(item);
            opt.rect.adjust(m_view->isRightToLeft() ? 0 : indent, 0, m_view->isRightToLeft() ? -indent : 0, 0);
        }
        delegate(index)->paint(painter, opt, index);

        if(m_p->m_itemsExpandable && rowFocused
           && m_view->currentIndex().siblingAtColumn(0) == index.siblingAtColumn(0)) {
            m_view->drawFocus(painter, opt, index, opt.rect.y());
        }
        return;
    }

    const QPoint offset       = m_p->m_scrollDelayOffset;
    const int y               = opt.rect.y() + offset.y();
    const int left            = m_leftAndRight.first;
    const int right           = m_leftAndRight.second;
    const QModelIndex parent  = index.parent();
    const QModelIndex current = m_view->currentIndex();

    QModelIndex modelIndex;
    std::vector<int> logicalIndices;
    std::vector<QStyleOptionViewItem::ViewItemPosition> viewItemPosList;

    calcLogicalIndexes(logicalIndices, viewItemPosList, left, right);

    const auto count = static_cast<int>(logicalIndices.size());
    bool paintedBg{false};
    bool currentRowHasFocus{false};

    for(int section{0}; section < count; ++section) {
        const int headerSection = logicalIndices.at(section);
        if(m_view->isSpanning(headerSection)) {
            continue;
        }

        modelIndex = headerSection == 0 ? index : model()->index(index.row(), headerSection, parent);
        if(!modelIndex.isValid()) {
            continue;
        }

        opt.viewItemPosition = viewItemPosList.at(section);

        opt.state.setFlag(QStyle::State_Selected, headerSection == 0
                                                      ? option.state.testFlag(QStyle::State_Selected)
                                                      : m_view->selectionModel()->isSelected(modelIndex));
        if(opt.state.testFlag(QStyle::State_Selected)) {
            opt.features.setFlag(QStyleOptionViewItem::Alternate, false);
        }
        if(rowFocused && (current == modelIndex)) {
            currentRowHasFocus = true;
        }

        if(opt.state & QStyle::State_Enabled) {
            QPalette::ColorGroup cg;
            if((model()->flags(modelIndex) & Qt::ItemIsEnabled) == 0) {
                opt.state &= ~QStyle::State_Enabled;
                cg = QPalette::Disabled;
            }
            else if(opt.state & QStyle::State_Active) {
                cg = QPalette::Active;
            }
            else {
                cg = QPalette::Inactive;
            }
            opt.palette.setCurrentColorGroup(cg);
        }

        const int width    = header()->sectionSize(headerSection);
        const int position = header()->sectionViewportPosition(headerSection) + offset.x();

        const int cellHeight{option.rect.height()};
        if(cellHeight > 0) {
            opt.rect = {position, y, width, cellHeight};

            if(section == 0) {
                const int indent = itemIdentation(item);
                opt.rect.adjust(m_p->m_itemsExpandable && m_view->isRightToLeft() ? 0 : indent, 0,
                                m_p->m_itemsExpandable && m_view->isRightToLeft() ? -indent : 0, 0);
            }

            if(!paintedBg) {
                // Some styles use a gradient for the selection bg which only covers each individual cell
                // Show this as a single gradient across the entire row
                paintedBg = true;
                drawRowBackground(painter, opt, modelIndex, y);
            }

            delegate(modelIndex)->paint(painter, opt, modelIndex);
        }
    }

    if(currentRowHasFocus) {
        m_view->drawFocus(painter, opt, modelIndex, y);
    }
}

void TreeView::drawRowBackground(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index,
                                 int y) const
{
    const bool transparentBase = WidgetBackground::hasTransparentRows(m_view);
    const bool selected        = option.state.testFlag(QStyle::State_Selected);

    const auto paintRects = m_p->rectsToPaint(index, option, y);
    for(const auto& rect : paintRects) {
        if(rect.width() > 0) {
            QStyleOptionViewItem opt{option};
            opt.rect = rect;

            if(transparentBase && !selected) {
                WidgetBackground::makeRowPaletteTransparent(opt.palette);
            }

            m_view->style()->drawPrimitive(QStyle::PE_PanelItemViewRow, &opt, painter, m_view);
            if(m_p->m_delegateDrawsItemPanel) {
                continue;
            }
            opt.backgroundBrush = WidgetBackground::itemBackground(index, opt);
            if(opt.backgroundBrush.style() != Qt::NoBrush) {
                opt.features.setFlag(QStyleOptionViewItem::Alternate, false);
            }
            opt.viewItemPosition = QStyleOptionViewItem::OnlyOne;
            WidgetBackground::drawItemBackground(painter, opt);
        }
    }
}

int TreeView::maximumSpanHeight() const
{
    int height{0};
    for(const int section : m_p->m_spans) {
        if(const auto index = model()->index(0, section); index.isValid()) {
            height = std::max(height, m_view->spanHeight(index));
        }
    }
    return height;
}

void TreeView::updateRangeHeights(size_t start)
{
    const int span = maximumSpanHeight();
    if(span > 0 || start == 0) {
        m_ranges.clear();
        start = 0;
    }

    int rowHeight{0};
    const auto& rows = m_p->rowRanges();
    for(size_t i{start}; i < rows.size(); ++i) {
        const auto& row  = rows[i];
        const int height = m_p->m_uniformRoleHeights.at(row.heightKey);
        const int end    = row.first + row.count;

        int padding{0};
        // Match the normal layout: only the last leaf of each group gets artwork padding
        if(span > 0 && row.descendants == 0 && (i + 1 == rows.size() || rows[i + 1].level < row.level)) {
            if(rowHeight == 0) {
                rowHeight = height;
            }
            padding = std::max(0, span - ((row.index.row() + row.count) * rowHeight));
        }

        int top{0};
        if(!m_ranges.empty()) {
            auto& previous = m_ranges.back();
            if(previous.height == height && previous.padding == 0) {
                previous.end     = end;
                previous.padding = padding;
                continue;
            }
            top = previous.top + ((row.first - previous.first) * previous.height) + previous.padding;
        }
        m_ranges.push_back({.first = row.first, .top = top, .height = height, .end = end, .padding = padding});
    }
}

const TreeView::HeightRange& TreeView::rangeForRow(int row) const
{
    return *std::prev(std::ranges::upper_bound(m_ranges, row, {}, &HeightRange::first));
}

int TreeView::indexRowSizeHint(const QModelIndex& index) const
{
    if(!isIndexValid(index)) {
        return 0;
    }

    if(m_p->m_uniformRowHeights && m_uniformRowHeight > 0) {
        return m_uniformRowHeight;
    }

    int uniformData{-1};
    if(m_p->m_uniformHeightRole >= 0) {
        uniformData = index.data(m_p->m_uniformHeightRole).toInt();
        if(m_p->m_uniformRoleHeights.contains(uniformData)) {
            return m_p->m_uniformRoleHeights.at(uniformData);
        }
    }

    int start{-1};
    int end{-1};
    const int indexRow       = index.row();
    const QModelIndex parent = index.parent();
    int count                = header()->count();
    const bool headerIsEmpty = (count == 0);

    if(count > 0 && m_view->isVisible()) {
        start = std::min(header()->visualIndexAt(0), 0);
    }
    else {
        count = model()->columnCount(parent);
    }

    if(m_view->isRightToLeft()) {
        start = (start == -1 ? count - 1 : start);
        end   = 0;
    }
    else {
        start = (start == -1 ? 0 : start);
        end   = count - 1;
    }

    if(end < start) {
        std::swap(end, start);
    }

    QStyleOptionViewItem opt;
    m_view->initViewItemOption(&opt);

    opt.rect.setWidth(-1);
    int height{-1};

    for(int column{start}; column <= end; ++column) {
        const int logical = headerIsEmpty ? column : header()->logicalIndex(column);
        if(header()->isSectionHidden(logical)) {
            continue;
        }

        const QModelIndex colIndex = model()->index(indexRow, logical, parent);
        if(colIndex.isValid()) {
            if(m_p->m_wordWrap) {
                opt.rect.setSize({header()->sectionSize(logical), opt.fontMetrics.height()});
            }
            const int hint = delegate(colIndex)->sizeHint(opt, colIndex).height();
            height         = std::max(height, hint);
        }
    }

    if(m_p->m_uniformRowHeights) {
        m_uniformRowHeight = height;
    }

    if(m_p->m_uniformHeightRole >= 0) {
        if(!m_p->m_uniformRoleHeights.contains(uniformData)) {
            m_p->m_uniformRoleHeights.emplace(uniformData, height);
        }
    }

    return height;
}

int TreeView::indexSizeHint(const QModelIndex& index, bool span) const
{
    if(!isIndexValid(index)) {
        return 0;
    }

    int height{0};
    if(span && m_view->isSpanning(index.column())) {
        height = m_view->spanHeight(index);
    }

    if(m_p->m_uniformRowHeights && m_uniformRowHeight > 0) {
        return std::max(m_uniformRowHeight, height);
    }

    int uniformData{-1};
    if(m_p->m_uniformHeightRole >= 0) {
        uniformData = index.data(m_p->m_uniformHeightRole).toInt();
        if(m_p->m_uniformRoleHeights.contains(uniformData)) {
            return std::max(m_p->m_uniformRoleHeights.at(uniformData), height);
        }
    }

    QStyleOptionViewItem opt;
    m_view->initViewItemOption(&opt);

    const int column = index.column();
    if(header()->isSectionHidden(column)) {
        return 0;
    }

    opt.rect.setWidth(header()->sectionSize(column));
    if(m_p->m_wordWrap) {
        opt.rect.setHeight(opt.fontMetrics.height());
    }
    const int hint = delegate(index)->sizeHint(opt, index).height();
    height         = std::max(height, hint);

    if(m_p->m_uniformRowHeights) {
        m_uniformRowHeight = height;
    }

    return height;
}

void TreeView::ensureItemOffsetCache() const
{
    const int count = itemCount();
    if(!m_p->m_itemOffsetsDirty && static_cast<int>(m_p->m_itemOffsets.size()) == count + 1) {
        return;
    }

    const int first = m_p->m_itemOffsetsDirty ? 0 : static_cast<int>(m_p->m_itemOffsets.size()) - 1;
    m_p->m_itemOffsets.resize(count + 1);
    m_p->m_itemOffsets[0] = 0;

    for(int i = std::max(0, first); i < count; ++i) {
        m_p->m_itemOffsets[i + 1] = m_p->m_itemOffsets[i] + itemHeight(i) + itemPadding(i);
    }

    m_p->m_itemOffsetsDirty = false;
}

int TreeView::itemOffset(int item) const
{
    if(item <= 0) {
        return 0;
    }

    if(m_p->m_rangeRowCount > 0) {
        const auto& range = rangeForRow(item);
        return range.top + ((std::min(item, itemCount()) - range.first) * range.height)
             + (item >= range.end ? range.padding : 0);
    }

    ensureItemOffsetCache();

    if(std::cmp_greater_equal(item, m_p->m_itemOffsets.size())) {
        return m_p->m_itemOffsets.empty() ? 0 : m_p->m_itemOffsets.back();
    }
    return m_p->m_itemOffsets.at(item);
}

int TreeView::itemAtOffset(int offset, bool includePadding) const
{
    if(offset < 0 || itemCount() == 0) {
        return -1;
    }

    if(m_p->m_rangeRowCount > 0) {
        const auto& range = *std::prev(std::ranges::upper_bound(m_ranges, offset, {}, &HeightRange::top));
        const int row     = range.first + ((offset - range.top) / range.height);
        if(row < range.end) {
            return row;
        }
        const int bottom = range.top + ((range.end - range.first) * range.height) + range.padding;
        return !includePadding && offset < bottom ? range.end - 1 : -1;
    }

    ensureItemOffsetCache();

    const auto begin = m_p->m_itemOffsets.cbegin();
    const auto end   = m_p->m_itemOffsets.cend();
    const auto it    = std::ranges::upper_bound(begin, end, offset);
    if(it == begin || it == end) {
        return -1;
    }

    const int item = static_cast<int>(std::ranges::distance(begin, it)) - 1;
    if(includePadding && offset >= m_p->m_itemOffsets.at(item) + itemHeight(item)) {
        return -1;
    }

    return item;
}

void TreeView::recalculatePadding()
{
    if(empty()) {
        return;
    }

    if(m_p->m_rangeRowCount > 0) {
        updateRangeHeights(0);
        return;
    }

    const int max = maximumSpanHeight();
    int rowHeight{0};
    const int count = itemCount();
    for(int i{0}; i < count; ++i) {
        auto& item   = m_p->mutableViewItem(i);
        item.padding = 0;

        if(item.hasChildren) {
            continue;
        }

        const QModelIndex parent = m_p->modelIndex(item.parentItem);
        const int rowCount       = model()->rowCount(parent);
        const int row            = item.index.row();

        if(row == rowCount - 1) {
            if(rowHeight == 0) {
                // Assume all track rows have the same height
                rowHeight = indexRowSizeHint(item.index);
            }

            const int sectionHeight = rowCount * rowHeight;
            item.padding            = (max > sectionHeight) ? max - sectionHeight : 0;
        }
    }

    m_p->m_itemOffsetsDirty = true;
}

void TreeView::drawBranches(QPainter* painter, const QStyleOptionViewItem& option, int item) const
{
    const auto& row    = viewItem(item);
    const bool reverse = m_view->isRightToLeft();
    const int indent   = std::max(m_p->m_indent, m_view->style()->pixelMetric(QStyle::PM_TreeViewIndentation));
    const int inset    = row.level * indent;

    QStyleOptionViewItem branch{option};
    branch.rect.setLeft(reverse ? option.rect.right() - inset - indent + 1 : option.rect.left() + inset);
    branch.rect.setWidth(indent);

    auto state = option.state;
    state &= ~(QStyle::State_Item | QStyle::State_Children | QStyle::State_Sibling | QStyle::State_Open);

    branch.state = state | QStyle::State_Item;
    branch.state.setFlag(QStyle::State_Children, row.hasChildren);
    branch.state.setFlag(QStyle::State_Sibling, row.hasMoreSiblings);
    branch.state.setFlag(QStyle::State_Open, row.hasChildren && option.state.testFlag(QStyle::State_Open));

    const bool perPixel = m_view->verticalScrollMode() == QAbstractItemView::ScrollPerPixel;
    if(perPixel) {
        painter->save();
        painter->setBrushOrigin(0, m_view->verticalOffset());
    }
    m_view->style()->drawPrimitive(QStyle::PE_IndicatorBranch, &branch, painter, m_view);

    const int padding = itemPadding(item);
    if(padding > 0 && row.hasMoreSiblings) {
        const QRect rowRect = branch.rect;
        branch.rect.setTop(rowRect.bottom() + 1);
        branch.rect.setHeight(padding);
        branch.state = state | QStyle::State_Sibling;
        m_view->style()->drawPrimitive(QStyle::PE_IndicatorBranch, &branch, painter, m_view);
        branch.rect = rowRect;
    }

    // Ancestor branches continue through the full row, including artwork padding
    branch.rect.setHeight(option.rect.height() + padding);
    for(int parent = row.parentItem; parent >= 0; parent = viewItem(parent).parentItem) {
        branch.rect.translate(reverse ? indent : -indent, 0);
        if(viewItem(parent).hasMoreSiblings) {
            branch.state = state | QStyle::State_Sibling;
            m_view->style()->drawPrimitive(QStyle::PE_IndicatorBranch, &branch, painter, m_view);
        }
    }
    if(perPixel) {
        painter->restore();
    }
}

void TreeView::drawAndClipSpans(QPainter* painter, const QStyleOptionViewItem& option, int firstVisibleItem,
                                int firstVisibleItemOffset) const
{
    QStyleOptionViewItem opt{option};

    const auto spanTopInset = [this](const QModelIndex& index) {
        if(!m_view->extendSpansIntoParents() || !index.parent().isValid()) {
            return 0;
        }

        QModelIndex topLevelContainer{index.parent()};
        while(topLevelContainer.parent().isValid()) {
            topLevelContainer = topLevelContainer.parent();
        }

        QModelIndex firstLeaf{topLevelContainer};
        while(model()->hasChildren(firstLeaf)) {
            firstLeaf = model()->index(0, 0, firstLeaf);
        }

        if(index.row() != firstLeaf.row() || index.parent() != firstLeaf.parent()) {
            return 0;
        }

        int inset{0};
        for(QModelIndex ancestor = index.parent(); ancestor.parent().isValid(); ancestor = ancestor.parent()) {
            inset += indexRowSizeHint(ancestor);
        }

        return inset;
    };

    const QRect rect = viewport()->rect();
    QRegion region{rect};
    const int count = itemCount();

    int i{firstVisibleItem};
    int y{firstVisibleItemOffset};

    for(; i < count; ++i) {
        const int height = itemHeight(i) + itemPadding(i);
        if(y + height > rect.top()) {
            break;
        }
        y += height;
    }

    for(; i < count && y <= rect.bottom(); ++i) {
        const auto& item  = viewItem(i);
        QModelIndex index = item.index;

        if(!index.isValid() || model()->hasChildren(index)) {
            y += itemHeight(i) + item.padding;
            continue;
        }

        if(i == firstVisibleItem && index.row() > 0) {
            index = index.siblingAtRow(0);
        }

        if(index.row() > 0) {
            y += itemHeight(i) + item.padding;
            continue;
        }

        y = visualRect(index, RectRule::FullRow, false).y();

        m_leftAndRight           = startAndEndColumns(rect);
        const int left           = m_leftAndRight.first;
        const int right          = m_leftAndRight.second;
        const QModelIndex parent = index.parent();

        int position;
        QModelIndex modelIndex;

        std::vector<int> logicalIndices;
        std::vector<QStyleOptionViewItem::ViewItemPosition> viewItemPosList;

        calcLogicalIndexes(logicalIndices, viewItemPosList, left, right);

        const auto sectionCount = static_cast<int>(logicalIndices.size());

        for(int section{0}; section < sectionCount; ++section) {
            const int headerSection = logicalIndices.at(section);
            const bool spanning     = m_view->isSpanning(headerSection);

            if(!spanning) {
                continue;
            }

            const int width = header()->sectionSize(headerSection);
            position        = header()->sectionViewportPosition(headerSection);

            modelIndex = model()->index(0, headerSection, parent);
            if(!modelIndex.isValid()) {
                continue;
            }

            const int topInset = spanTopInset(index);

            opt.rect = {position, y - topInset, width, indexSizeHint(modelIndex, true) + topInset};
            region -= m_view->drawSpan(painter, opt, modelIndex);
        }

        y += itemHeight(i) + item.padding;
    }

    painter->setClipRegion(region, Qt::IntersectClip);
}

void TreeView::adjustViewOptionsForIndex(QStyleOptionViewItem* option, const QModelIndex& currentIndex) const
{
    const int row    = m_p->viewIndex(currentIndex);
    const auto& item = viewItem(row);
    option->state.setFlag(QStyle::State_Open, !item.hasChildren || item.expanded);
    option->state.setFlag(QStyle::State_Children, item.hasChildren);
    option->state.setFlag(QStyle::State_Sibling, item.hasMoreSiblings);

    std::vector<int> logicalIndexes;
    std::vector<QStyleOptionViewItem::ViewItemPosition> viewItemPosList;

    const bool isSpanning = m_view->isSpanning(currentIndex.column());
    const int left        = (isSpanning ? header()->visualIndex(0) : 0);
    const int right       = (isSpanning ? header()->visualIndex(0) : header()->count() - 1);

    calcLogicalIndexes(logicalIndexes, viewItemPosList, left, right);

    const int visualIndex = static_cast<int>(
        std::ranges::distance(logicalIndexes.cbegin(), std::ranges::find(logicalIndexes, currentIndex.column())));
    option->viewItemPosition = viewItemPosList.at(visualIndex);
}
} // namespace Fooyin
