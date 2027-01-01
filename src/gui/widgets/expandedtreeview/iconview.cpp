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

#include "iconview.h"

#include "widgets/expandedtreeview_p.h"

#include <gui/widgets/widgetbackground.h>

#include <QAbstractItemDelegate>
#include <QHeaderView>
#include <QPainter>
#include <QScrollBar>

#include <cmath>
#include <limits>

constexpr auto RightCaptionWidth = 180;

namespace Fooyin {
void IconView::invalidate()
{
    invalidateMeasurements();
    resetGrid();
}

void IconView::doItemLayout()
{
    doItemLayout(false);
}

void IconView::doItemLayout(bool reuseMeasurements)
{
    m_p->m_expansionRect = {};
    if(reuseMeasurements) {
        resetGrid();
        m_p->mutableViewItem(0).width = m_uniformRowWidth;
    }
    else {
        invalidate();
        layout(-1);
    }

    if(empty()) {
        m_fittedIconSize = {};
        return;
    }

    m_needsVerticalScrollBar = false;
    if(useAutoFitArtwork() && verticalScrollBarPolicy() == Qt::ScrollBarAsNeeded) {
        const QSize maximumViewport = m_view->maximumViewportSize();
        layoutGrid(maximumViewport.width(), m_fullWidthMeasurements);
        m_needsVerticalScrollBar = m_contentsSize.height() > maximumViewport.height();
        if(maximumViewport.width() == viewport()->width()) {
            return;
        }
    }

    layoutGrid(viewport()->width(), m_viewportMeasurements);
}

void IconView::drawView(QPainter* painter, const QRegion& region) const
{
    QStyleOptionViewItem opt;
    m_view->initViewItemOption(&opt);

    if(empty() || header()->count() == 0 || m_segmentSize <= 0) {
        return;
    }

    const QRect area    = region.boundingRect();
    m_leftAndRight      = startAndEndColumns(area);
    const int firstItem = firstVisibleItem();

    // A frame from the preceding row can remain visible in the gap above the first item
    const int firstVisible
        = firstItem < 0 ? ((itemCount() - 1) / m_segmentSize) * m_segmentSize : std::max(0, firstItem - m_segmentSize);
    for(int rowStart{firstVisible}; rowStart < itemCount(); rowStart += m_segmentSize) {
        if(itemPaintRect(viewItem(rowStart).index).top() > area.bottom()) {
            break;
        }
        const int rowEnd = std::min(itemCount(), rowStart + m_segmentSize);
        for(int item{rowStart}; item < rowEnd; ++item) {
            const auto& index = viewItem(item).index;
            if(itemPaintRect(index).intersects(area)) {
                drawItem(painter, opt, index);
            }
        }
    }
}

bool IconView::canReuseMeasurements() const
{
    return !empty() && m_uniformRowWidth > 0 && m_layoutBounds.width() == viewport()->width();
}

QRect IconView::rowRect(const QModelIndex& index) const
{
    const int item = m_p->viewIndex(index);
    if(item < 0 || m_segmentSize <= 0) {
        return {};
    }

    const int rowStart = item - (item % m_segmentSize);
    QRect rect;
    for(int i{rowStart}; i < std::min(rowStart + m_segmentSize, itemCount()); ++i) {
        rect |= viewItem(i).rect();
    }
    return mapToViewport(rect);
}

QRect IconView::itemPaintRect(const QModelIndex& index) const
{
    const int item = m_p->viewIndex(index);
    if(item < 0 || m_segmentSize <= 0) {
        return {};
    }

    const QRect rect         = mapToViewport(viewItem(item).rect());
    const QRect viewportRect = viewport()->rect();
    const int column         = item % m_segmentSize;
    const int rowStart       = item - column;

    int left  = viewportRect.left();
    int right = viewportRect.right() + 1;
    if(column > 0) {
        const QRect previous = mapToViewport(viewItem(item - 1).rect());
        left                 = rect.left() - (std::max(0, rect.left() - previous.right() - 1) / 2);
    }
    if(column + 1 < m_segmentSize && item + 1 < itemCount()) {
        const QRect next = mapToViewport(viewItem(item + 1).rect());
        right            = rect.right() + 1 + (std::max(0, next.left() - rect.right() - 1) / 2);
    }

    const int top = rowStart == 0 ? viewportRect.top() : rect.top() - (m_rowSpacing / 2);
    const int bottom
        = rowStart + m_segmentSize >= itemCount() ? viewportRect.bottom() + 1 : rect.bottom() + 1 + (m_rowSpacing / 2);
    return {QPoint{left, top}, QSize{std::max(0, right - left), std::max(0, bottom - top)}};
}

int IconView::expansionRow(const QModelIndex& index, bool above) const
{
    const int item = m_p->viewIndex(index);
    if(item < 0 || m_segmentSize <= 0) {
        return -1;
    }

    return item / m_segmentSize + (above ? 0 : 1);
}

int IconView::spacing() const
{
    return m_rowSpacing;
}

QSize IconView::effectiveIconSize() const
{
    return useAutoFitArtwork() && m_fittedIconSize.isValid() ? m_fittedIconSize : iconSize();
}

bool IconView::resizeIcons(int steps)
{
    if(!useAutoFitArtwork() || empty() || m_segmentSize <= 0) {
        return false;
    }

    const int padding    = std::max(0, indexSizeHint(viewItem(0).index, iconSize()).width() - iconSize().width());
    const int width      = viewport()->width() - m_horizontalMargins + m_itemSpacing;
    const int minWidth   = iconSizeForWidth(std::max(16, m_view->minimumIconSize().width())).width();
    const int maxWidth   = iconSizeForWidth(m_view->maximumIconSize().width()).width();
    const int maxPitch   = maxWidth + padding + m_itemSpacing;
    const int minColumns = std::max(1, (width + maxPitch - 1) / maxPitch);
    const int maxColumns = std::max(minColumns, width / (minWidth + padding + m_itemSpacing));
    const int columns    = std::clamp(m_segmentSize - steps, minColumns, maxColumns);
    if(columns != m_segmentSize) {
        const int pitch = steps > 0 ? (width / (columns + 1)) + 1 : width / columns;
        m_view->changeIconSize(iconSizeForWidth(std::max(minWidth, pitch - m_itemSpacing - padding)));
    }
    return true;
}

QRect IconView::visualRect(const QModelIndex& index, RectRule /*rule*/, bool /*includePadding*/) const
{
    if(!isIndexValid(index)) {
        return {};
    }

    m_p->layoutItems();

    const int viewIndex = m_p->viewIndex(index);
    if(viewIndex < 0) {
        return {};
    }

    return mapToViewport(viewItem(viewIndex).rect());
}

ExpandedTreeViewItem IconView::indexToViewItem(const QModelIndex& index) const
{
    if(index.isValid() && index.row() < itemCount()) {
        return viewItem(index.row());
    }

    return {};
}

QModelIndex IconView::findIndexAt(const QPoint& point, bool /*includeSpans*/, bool /*includePadding*/) const
{
    const int count = itemCount();
    if(count == 0) {
        return {};
    }

    const int contentsXCoord = point.x() + horizontalScrollBar()->value();
    const int contentsYCoord = point.y() + verticalScrollBar()->value();

    for(int i{0}; i < count; ++i) {
        const auto& item = viewItem(i);

        if(item.rect().contains(contentsXCoord, contentsYCoord)) {
            return iconItemIndex(item.index);
        }
    }

    return {};
}

QModelIndex IconView::nearestSelectionIndex(const QPoint& point) const
{
    const int item = itemAtCoordinate(point, true);
    return item >= 0 ? iconItemIndex(viewItem(item).index) : QModelIndex{};
}

QModelIndexList IconView::visibleIndexes(int margin) const
{
    QModelIndexList indexes;

    if(empty() || m_segmentSize <= 0) {
        return indexes;
    }

    int firstVisibleOffset{0};
    const int firstVisible = firstVisibleItem(&firstVisibleOffset);
    if(firstVisible < 0) {
        return indexes;
    }

    const QRect viewportRect = viewport()->rect().adjusted(-margin, -margin, margin, margin);

    const int count         = itemCount();
    const int firstRowStart = std::max(0, firstVisible - m_segmentSize);
    for(int rowStart = firstRowStart; rowStart < count; rowStart += m_segmentSize) {
        if(mapToViewport(viewItem(rowStart).rect()).top() > viewportRect.bottom()) {
            break;
        }

        const int rowEnd = std::min(rowStart + m_segmentSize, count);
        for(int item = rowStart; item < rowEnd; ++item) {
            const auto& viewItem = this->viewItem(item);
            if(mapToViewport(viewItem.rect()).intersects(viewportRect)) {
                indexes.push_back(viewItem.index);
            }
        }
    }

    return indexes;
}

void IconView::dataChanged(const QModelIndex& /*topLeft*/, const QModelIndex& /*bottomRight*/,
                           const QList<int>& /*roles*/)
{
    // Keep the current geometry, but rebuild measurements on the next expansion refresh
    invalidateMeasurements();
}

int IconView::sizeHintForColumn(int /*column*/) const
{
    return -1;
}

int IconView::itemHeight(int item) const
{
    if(empty()) {
        return 0;
    }

    const QModelIndex& index = viewItem(item).index;
    if(!index.isValid()) {
        return 0;
    }

    int height = viewItem(item).height;

    if(height <= 0) {
        if(m_p->m_uniformRowHeights && !useAutoFitArtwork()) {
            if(m_uniformRowHeight == 0) {
                const QSize hint   = indexSizeHint(index, iconSize(item));
                m_uniformRowHeight = hint.height();
            }
            height = m_uniformRowHeight;
        }
        else {
            const QSize hint = indexSizeHint(index, iconSize(item));
            height           = hint.height();
        }

        m_p->mutableViewItem(item).height = height;
    }

    return std::max(height, 0);
}

int IconView::firstVisibleItem(int* offset) const
{
    const int value = verticalScrollBar()->value();
    const int count = itemCount();

    for(int i{0}; i < count; i += m_segmentSize) {
        const int y = viewItem(i).y;
        if(y + rowHeight(i) + spacing() > value) {
            if(offset) {
                *offset = y - value;
            }
            return i;
        }
    }

    return -1;
}

int IconView::lastVisibleItem(int firstVisual, int /*offset*/) const
{
    if(firstVisual < 0) {
        firstVisual = firstVisibleItem();
    }
    int last{firstVisual};
    for(int i{std::max(0, firstVisual)}; i < itemCount(); ++i) {
        if(viewItem(i).y > verticalScrollBar()->value() + viewport()->height()) {
            break;
        }
        last = i;
    }
    return last;
}

QPoint IconView::coordinateForItem(int item) const
{
    if(item < 0 || item >= itemCount()) {
        return {0, 0};
    }

    const auto& itm = viewItem(item);

    return {mapToViewport(itm.rect()).topLeft()};
}

int IconView::itemAtCoordinate(QPoint coordinate, bool includePadding) const
{
    const int count = itemCount();
    if(count == 0) {
        return -1;
    }

    coordinate += {horizontalScrollBar()->value(), verticalScrollBar()->value()};
    for(int i{0}; i < count; ++i) {
        if(viewItem(i).rect().contains(coordinate)) {
            return i;
        }
    }

    if(includePadding) {
        int nearest{0};
        int distance = std::numeric_limits<int>::max();
        for(int i{0}; i < count; ++i) {
            const QPoint delta  = viewItem(i).rect().center() - coordinate;
            const int candidate = delta.manhattanLength();
            if(candidate < distance) {
                nearest  = i;
                distance = candidate;
            }
        }
        return nearest;
    }

    return -1;
}

int IconView::itemAbove(int item) const
{
    return findValidItem(item, -m_segmentSize);
}

int IconView::itemBelow(int item) const
{
    return findValidItem(item, m_segmentSize);
}

int IconView::itemLeft(int item) const
{
    if(item % m_segmentSize == 0) {
        return item;
    }

    --item;
    while(m_p->isItemDisabled(item)) {
        --item;
    }
    return item;
}

int IconView::itemRight(int item) const
{
    if((item + 1) % m_segmentSize == 0) {
        return item;
    }

    ++item;
    while(m_p->isItemDisabled(item)) {
        ++item;
    }
    return item;
}

int IconView::pageUp(int item) const
{
    auto coord = coordinateForItem(item);
    coord.ry() -= viewport()->height();

    const int target = itemAtCoordinate(coord, true);
    return m_p->m_expansionRect.isValid() && target >= item ? itemAbove(item) : target;
}

int IconView::pageDown(int item) const
{
    auto coord = coordinateForItem(item);
    coord.ry() += viewport()->height();

    const int target = itemAtCoordinate(coord, true);
    return m_p->m_expansionRect.isValid() && target <= item ? itemBelow(item) : target;
}

void IconView::renderToPixmap(QPainter* painter, const ItemViewPaintPairs& paintPairs, QRect& rect) const
{
    QStyleOptionViewItem opt;
    m_view->initViewItemOption(&opt);

    opt.state |= QStyle::State_Selected;

    for(const auto& [paintRect, index] : paintPairs) {
        const QModelIndex iconIndex = iconItemIndex(index);
        if(!iconIndex.isValid()) {
            continue;
        }

        QStyleOptionViewItem paintOpt{opt};
        paintOpt.decorationSize         = iconSize(m_p->viewIndex(iconIndex));
        paintOpt.showDecorationSelected = true;
        setupDecorationProps(&paintOpt);

        paintOpt.rect = paintRect.translated(-rect.topLeft());

        delegate(iconIndex)->paint(painter, paintOpt, iconIndex);
    }
}

void IconView::updateScrollBars()
{
    if(empty()) {
        return;
    }

    verticalScrollBar()->setSingleStep(itemHeight(0) / 4);
    verticalScrollBar()->setPageStep(viewport()->height());
    horizontalScrollBar()->setSingleStep(itemWidth(0) / 4);
    horizontalScrollBar()->setPageStep(viewport()->width());

    const bool bothScrollBarsAuto = m_view->verticalScrollBarPolicy() == Qt::ScrollBarAsNeeded
                                 && m_view->horizontalScrollBarPolicy() == Qt::ScrollBarAsNeeded;

    const QSize vpSize = viewportSize();

    const bool horizontalWantsToShow = m_contentsSize.width() > vpSize.width();
    bool verticalWantsToShow{false};

    if(horizontalWantsToShow) {
        verticalWantsToShow = m_contentsSize.height() > vpSize.height() - m_view->horizontalScrollBar()->height();
    }
    else {
        verticalWantsToShow = m_contentsSize.height() > vpSize.height();
    }

    if(m_p->m_expansionAnimationHeight >= 0) {
        // Keep the viewport width stable while the expansion changes the scroll range
        verticalScrollBar()->setRange(
            0, std::max(m_p->m_expansionAnimationScrollMax, m_contentsSize.height() - viewport()->height()));
    }
    else if(useAutoFitArtwork() && verticalScrollBarPolicy() == Qt::ScrollBarAsNeeded) {
        verticalScrollBar()->setRange(
            0, m_needsVerticalScrollBar ? std::max(1, m_contentsSize.height() - viewport()->height()) : 0);
    }
    else if(bothScrollBarsAuto && !verticalWantsToShow) {
        verticalScrollBar()->setRange(0, 0);
    }
    else {
        verticalScrollBar()->setRange(0, m_contentsSize.height() - viewport()->height());
    }

    if(bothScrollBarsAuto && !horizontalWantsToShow) {
        horizontalScrollBar()->setRange(0, 0);
    }
    else {
        horizontalScrollBar()->setRange(0, m_contentsSize.width() - viewport()->width());
    }
}

void IconView::invalidateMeasurements()
{
    m_uniformRowWidth             = 0;
    m_uniformRowHeight            = 0;
    m_fullWidthMeasurements.width = -1;
    m_viewportMeasurements.width  = -1;
}

void IconView::layoutGrid(int width, FittedMeasurements& measurements)
{
    m_p->m_expansionRect = {};
    resetGrid();
    if(m_uniformRowWidth > 0) {
        m_p->mutableViewItem(0).width = m_uniformRowWidth;
    }

    // Use the full width first to decide whether a scrollbar is needed
    m_layoutBounds = QRect{{}, QSize{width, viewport()->height()}};

    const auto& gridMargins     = m_p->m_iconGridMargins;
    const auto effectiveMargins = m_p->iconGridMargins();
    const QPoint topLeft{m_layoutBounds.x(), m_layoutBounds.y() + effectiveMargins.top()};

    int segStartPosition{m_layoutBounds.left()};
    int segEndPosition{m_layoutBounds.right() + 1};

    int deltaSegPosition{0};
    int segPosition{topLeft.y()};

    const bool useConfiguredGridSpacing = useIconGaps();
    const bool autoFit                  = useAutoFitArtwork();
    const bool fixedGridSpacing         = useConfiguredGridSpacing && (autoFit || m_p->m_iconHorizontalGap >= 0);

    const int horizontalInset
        = haveSideCaptions() ? 0 : std::min(MinItemSpacing, std::max(0, (m_layoutBounds.width() - 1) / 2));
    const int leftMargin = gridMargins ? std::min(gridMargins->left(), std::max(0, width - 1)) : horizontalInset;
    const int rightMargin
        = gridMargins ? std::min(gridMargins->right(), std::max(0, width - leftMargin - 1)) : horizontalInset;
    m_horizontalMargins = leftMargin + rightMargin;
    segStartPosition += leftMargin;
    segEndPosition -= rightMargin;

    if(!gridMargins && useConfiguredGridSpacing && !fixedGridSpacing) {
        segStartPosition += m_itemSpacing;
        segEndPosition -= m_itemSpacing;
    }

    // Determine the number of items per row
    const int count = itemCount();
    if(autoFit) {
        if(measurements.width != width || measurements.heights.size() != static_cast<size_t>(count)) {
            measurements.width = width;
            measurements.heights.assign(count, 0);
        }
        m_segmentSize
            = std::max(1, (segEndPosition - segStartPosition + m_itemSpacing) / (itemWidth(0) + m_itemSpacing));
        const int artworkPadding = std::max(0, m_uniformRowWidth - iconSize().width());
        const int maxWidth       = iconSizeForWidth(m_view->maximumIconSize().width()).width();
        const int maxPitch       = maxWidth + artworkPadding + m_itemSpacing;
        const int minColumns
            = std::max(1, (segEndPosition - segStartPosition + m_itemSpacing + maxPitch - 1) / maxPitch);
        m_segmentSize = std::max(m_segmentSize, minColumns);
    }
    else {
        for(int i{1}; i <= count; ++i) {
            const int requiredWidth = (i * itemWidth(0)) + ((i - 1) * m_itemSpacing);
            if(requiredWidth > (segEndPosition - segStartPosition)) {
                m_segmentSize = (i == 1) ? 1 : i - 1;
                break;
            }
        }
    }

    double maxPaddingRatio{1.0};

    if(m_segmentSize == 0) {
        m_segmentSize   = std::max(count, 1);
        maxPaddingRatio = 0.13;
    }

    const int totalWidthAvailable = segEndPosition - segStartPosition;
    const int totalItemWidth      = m_segmentSize * itemWidth(0);
    const int itmWidth            = useConfiguredGridSpacing ? itemWidth(0) : totalWidthAvailable / m_segmentSize;
    const int maxPadding          = static_cast<int>(totalWidthAvailable * maxPaddingRatio);

    int gridStartPosition{segStartPosition};
    if(fixedGridSpacing && !autoFit) {
        const int nextRowWidth = ((m_segmentSize + 1) * itmWidth) + (m_segmentSize * m_itemSpacing);
        if(nextRowWidth > totalWidthAvailable) {
            const int gridWidth      = (m_segmentSize * itmWidth) + (std::max(0, m_segmentSize - 1) * m_itemSpacing);
            const int remainingWidth = totalWidthAvailable - gridWidth;
            gridStartPosition += std::max(0, remainingWidth / 2);
        }
        else if(!gridMargins) {
            gridStartPosition += MinItemSpacing;
        }
    }

    if(!fixedGridSpacing) {
        const int totalPadding = totalWidthAvailable - totalItemWidth;
        const int gapCount     = gridMargins ? std::max(1, m_segmentSize - 1) : m_segmentSize + 1;
        m_itemSpacing          = std::max(0, totalPadding / gapCount);

        if(maxPadding > 0 && m_itemSpacing > maxPadding) {
            m_itemSpacing = MinItemSpacing;
        }
    }

    const int fittedWidth    = totalWidthAvailable - ((m_segmentSize - 1) * m_itemSpacing);
    const int artworkPadding = std::max(0, m_uniformRowWidth - iconSize().width());
    m_fittedIconSize
        = autoFit ? iconSizeForWidth(((fittedWidth + m_segmentSize - 1) / m_segmentSize) - artworkPadding) : QSize{};

    QRect rect{{}, topLeft};
    QRect gridBounds;
    const bool animating   = m_p->m_expansionAnimationHeight >= 0;
    const auto expanded    = animating ? m_p->m_expansionAnimationIndex : m_p->m_expandedIndex;
    const int expandedItem = m_p->m_expansionWidget ? m_p->viewIndex(expanded) : -1;
    const int expandedRow  = expandedItem >= 0 ? expandedItem / m_segmentSize : -1;

    for(int i{0}; i < count; ++i) {
        auto& item = m_p->mutableViewItem(i);

        const int segColumn = i % m_segmentSize;
        if(segColumn == 0 && i > 0) {
            segPosition += deltaSegPosition;
            deltaSegPosition = 0;
        }

        if(autoFit) {
            const int left  = segColumn * fittedWidth / m_segmentSize;
            const int right = (segColumn + 1) * fittedWidth / m_segmentSize;

            item.x     = segStartPosition + left + (segColumn * m_itemSpacing);
            item.width = right - left;

            const int artworkWidth = iconSizeForWidth(item.width - artworkPadding).width();
            item.width             = std::max(item.width, artworkWidth + artworkPadding);
            item.decorationSize    = m_fittedIconSize;
            item.height            = measurements.heights[i];
        }
        else if(!useConfiguredGridSpacing) {
            item.x = segStartPosition + (segColumn * itmWidth);
        }
        else if(fixedGridSpacing) {
            item.x = gridStartPosition + (segColumn * (itmWidth + m_itemSpacing));
        }
        else {
            item.x = segStartPosition + (gridMargins ? 0 : m_itemSpacing) + (segColumn * (itmWidth + m_itemSpacing));
        }

        item.y = segPosition;
        if(!autoFit) {
            item.width = itmWidth;
        }

        const int currentHeight = itemHeight(i);
        if(autoFit) {
            measurements.heights[i] = currentHeight;
        }
        deltaSegPosition = std::max(deltaSegPosition, currentHeight + spacing());
        rect |= item.rect();

        if(i < m_segmentSize) {
            gridBounds |= item.rect();
        }

        if(i / m_segmentSize == expandedRow && (segColumn == m_segmentSize - 1 || i == count - 1)) {
            const int expansionLeft
                = m_p->m_expansionMatchGridMargins ? std::clamp(gridBounds.left(), 0, std::max(0, width - 1)) : 0;
            const int expansionRight = m_p->m_expansionMatchGridMargins
                                         ? std::min(segEndPosition - (gridBounds.left() - segStartPosition), width)
                                         : width;
            const int expansionWidth = std::max(1, expansionRight - expansionLeft);
            const int height = animating ? m_p->m_expansionAnimationHeight
                                         : std::max(1, m_p->m_expansionWidget->hasHeightForWidth()
                                                           ? m_p->m_expansionWidget->heightForWidth(expansionWidth)
                                                           : m_p->m_expansionWidget->sizeHint().height());
            int gap          = std::max(spacing(), IconRowSpacing);
            if(animating) {
                const int fullHeight = std::max(1, m_p->animationSnapshot().deviceIndependentSize().toSize().height());
                gap                  = static_cast<int>(std::lround(static_cast<double>(gap) * height / fullHeight));
            }
            const bool above = animating ? m_p->m_expansionAnimationAbove : m_p->m_expansionAbove;
            // Keep the minimum gap on the side away from the selected row
            const int expansionTop = above ? segPosition + gap - spacing() : segPosition + deltaSegPosition;
            m_p->m_expansionRect   = {expansionLeft, expansionTop, expansionWidth, height};
            if(above) {
                for(int rowItem{i - segColumn}; rowItem <= i; ++rowItem) {
                    m_p->mutableViewItem(rowItem).y += height + gap;
                    rect |= viewItem(rowItem).rect();
                }
            }
            deltaSegPosition += height + gap;
            rect |= m_p->m_expansionRect;
        }
    }

    m_contentsSize = rect.size();
    m_contentsSize.rheight() += effectiveMargins.bottom();
    if(gridMargins) {
        m_contentsSize.rwidth() = std::max(m_contentsSize.width(), gridBounds.right() + 1 + rightMargin);
    }
}

void IconView::resetGrid()
{
    m_segmentSize = 0;

    const bool useConfiguredGridSpacing = useIconGaps();
    m_itemSpacing
        = useConfiguredGridSpacing && m_p->m_iconHorizontalGap >= 0 ? m_p->m_iconHorizontalGap : MinItemSpacing;
    m_rowSpacing = useConfiguredGridSpacing ? m_p->m_iconVerticalGap : 0;
}

void IconView::drawItem(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const
{
    if(!index.isValid()) {
        return;
    }

    const QModelIndex iconIndex = iconItemIndex(index);
    if(!iconIndex.isValid()) {
        return;
    }

    QStyleOptionViewItem opt{option};

    const QModelIndex hover = m_p->m_hoverIndex;
    const bool hoverRow     = index.parent() == hover.parent() && index.row() == hover.row();

    opt.state.setFlag(QStyle::State_MouseOver, hoverRow);

    if(m_view->alternatingRowColors() && haveSideCaptions()) {
        const int visualRow = m_p->viewIndex(index) / m_segmentSize;
        opt.features.setFlag(QStyleOptionViewItem::Alternate, visualRow & 1);
    }

    if(m_view->selectionModel()->isSelected(index)) {
        opt.state |= QStyle::State_Selected;
        opt.features.setFlag(QStyleOptionViewItem::Alternate, false);
    }

    if(opt.state & QStyle::State_Enabled) {
        QPalette::ColorGroup cg;
        if((model()->flags(index) & Qt::ItemIsEnabled) == 0) {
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

    opt.rect = mapToViewport(indexToViewItem(index).rect());

    const auto bg = WidgetBackground::itemBackground(iconIndex, opt);
    if(WidgetBackground::hasTransparentRows(m_view) && !opt.state.testFlag(QStyle::State_Selected)
       && bg.style() == Qt::NoBrush) {
        WidgetBackground::makeRowPaletteTransparent(opt.palette);
    }

    QStyleOptionViewItem mainOpt{opt};
    mainOpt.decorationSize         = iconSize(m_p->viewIndex(iconIndex));
    mainOpt.showDecorationSelected = true;
    setupDecorationProps(&mainOpt);

    // The delegate paints the item background along with its contents
    painter->save();
    painter->setClipRect(itemPaintRect(index), Qt::IntersectClip);
    delegate(iconIndex)->paint(painter, mainOpt, iconIndex);
    painter->restore();
}

QModelIndex IconView::iconItemIndex(const QModelIndex& index) const
{
    return m_p->iconItemIndex(index);
}

void IconView::setupDecorationProps(QStyleOptionViewItem* opt) const
{
    if(!opt) {
        return;
    }

    switch(m_p->m_captionDisplay) {
        case ExpandedTreeView::CaptionDisplay::Right:
            opt->decorationPosition = QStyleOptionViewItem::Left;
            opt->displayAlignment   = Qt::AlignLeft;
            break;
        case ExpandedTreeView::CaptionDisplay::None:
        case ExpandedTreeView::CaptionDisplay::Bottom:
        case ExpandedTreeView::CaptionDisplay::Overlay:
            opt->decorationPosition = QStyleOptionViewItem::Top;
            opt->displayAlignment   = Qt::AlignCenter;
            break;
    }
}

QSize IconView::indexSizeHint(const QModelIndex& index, const QSize& decorationSize) const
{
    if(!m_p->isIndexValid(index) || !m_view->itemDelegate()) {
        return {};
    }

    const QModelIndex iconIndex = iconItemIndex(index);
    if(!iconIndex.isValid()) {
        return {};
    }

    QStyleOptionViewItem opt;
    m_view->initViewItemOption(&opt);
    opt.showDecorationSelected = true;
    setupDecorationProps(&opt);
    opt.decorationSize = decorationSize;

    QSize size = delegate(iconIndex)->sizeHint(opt, iconIndex);

    if(m_p->m_captionDisplay == ExpandedTreeView::CaptionDisplay::Bottom) {
        size.rwidth() = std::max(size.width(), decorationSize.width());
    }
    else if(m_p->m_captionDisplay == ExpandedTreeView::CaptionDisplay::Right) {
        size.rwidth() = std::max(size.width(), decorationSize.width() + (2 * MinItemSpacing) + RightCaptionWidth);
    }
    else {
        size.rheight() = std::max(size.height(), decorationSize.height());
    }

    return size;
}

int IconView::itemWidth(int item) const
{
    if(empty()) {
        return 0;
    }

    const QModelIndex& index = viewItem(item).index;
    if(!index.isValid()) {
        return 0;
    }

    int width = viewItem(item).width;

    if(width <= 0) {
        if(m_uniformRowWidth == 0) {
            const QSize hint  = indexSizeHint(index, iconSize());
            m_uniformRowWidth = hint.width();
        }
        width                            = m_uniformRowWidth;
        m_p->mutableViewItem(item).width = width;
    }

    return std::max(width, 0);
}

int IconView::rowHeight(int rowStart) const
{
    int height{0};
    const int rowEnd = std::min(rowStart + m_segmentSize, itemCount());
    for(int item{rowStart}; item < rowEnd; ++item) {
        height = std::max(height, itemHeight(item));
    }

    return height;
}

QSize IconView::iconSize(int item) const
{
    if(item >= 0 && item < itemCount() && viewItem(item).decorationSize.isValid()) {
        return viewItem(item).decorationSize;
    }
    return m_view->iconSize();
}

QSize IconView::iconSizeForWidth(int width) const
{
    const QSize preferred{iconSize()};
    const QSize min{m_view->minimumIconSize()};
    const QSize max{m_view->maximumIconSize()};
    const int minWidth = static_cast<int>(
        std::ceil(static_cast<double>(min.height()) * preferred.width() / std::max(1, preferred.height())));
    const int maxWidth = static_cast<int>(
        std::min(static_cast<double>(max.width()),
                 std::floor(static_cast<double>(max.height()) * preferred.width() / std::max(1, preferred.height()))));
    const int lowerWidth = std::max({1, min.width(), minWidth});
    const int upperWidth = std::max(lowerWidth, maxWidth);

    width            = std::clamp(width, lowerWidth, upperWidth);
    const int height = std::max(1, static_cast<int>(std::llround(static_cast<double>(width) * preferred.height()
                                                                 / std::max(1, preferred.width()))));
    return {width, height};
}

bool IconView::useAutoFitArtwork() const
{
    return m_p->m_autoFitArtwork && !haveSideCaptions();
}

bool IconView::haveSideCaptions() const
{
    return m_p->m_captionDisplay == ExpandedTreeView::CaptionDisplay::Right;
}

bool IconView::haveBottomCaptions() const
{
    return m_p->m_captionDisplay == ExpandedTreeView::CaptionDisplay::Bottom;
}

bool IconView::useIconGaps() const
{
    return useAutoFitArtwork() || !haveSideCaptions() || m_p->m_useIconGapsForSideCaptions;
}
} // namespace Fooyin
