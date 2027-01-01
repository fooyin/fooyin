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

#include "flowview.h"

#include "widgets/expandedtreeview_p.h"

#include <gui/widgets/widgetbackground.h>

#include <QAbstractItemDelegate>
#include <QPainter>
#include <QScrollBar>

#include <cmath>
#include <deque>
#include <limits>
#include <numeric>
#include <ranges>
#include <span>

namespace Fooyin {
namespace {
struct FlowLayoutOptions
{
    int width{1};
    int gap{16};
    int minimumRows{1};
    int maximumColumns{0};
    int minimumColumnWidth{0};
    bool stretchColumns{true};
    bool rightToLeft{false};
};

class FlowLayoutBuilder
{
public:
    FlowLayoutBuilder(std::span<const FlowLayoutItem> items, const FlowLayoutOptions& options);

    FlowLayout build();

private:
    int layoutRange(int first, int last, int y);
    int layoutBlock(int first, int last, int y);

    std::span<const FlowLayoutItem> m_items;
    int m_width;
    int m_gap;
    int m_minimumRows;
    bool m_stretchColumns;
    bool m_rightToLeft;
    int m_columnWidth;
    int m_columns{1};
    FlowLayout m_result;
};

FlowLayoutBuilder::FlowLayoutBuilder(std::span<const FlowLayoutItem> items, const FlowLayoutOptions& options)
    : m_items{items}
    , m_width{std::max(1, options.width)}
    , m_gap{std::max(0, options.gap)}
    , m_minimumRows{std::max(1, options.minimumRows)}
    , m_stretchColumns{options.stretchColumns}
    , m_rightToLeft{options.rightToLeft}
    , m_columnWidth{std::max(1, options.minimumColumnWidth)}
{
    int longestBlock{1};
    int run{0};

    for(const auto& item : items) {
        if(item.children == 0) {
            m_columnWidth = std::max(m_columnWidth, item.size.width());
            longestBlock  = std::max(longestBlock, ++run);
        }
        else {
            run = 0;
        }
    }

    const int rowLimit   = (longestBlock + m_minimumRows - 1) / m_minimumRows;
    const int widthLimit = std::max(1, (m_width + m_gap) / (m_columnWidth + m_gap));

    m_columns = std::min(rowLimit, widthLimit);

    if(options.maximumColumns > 0) {
        m_columns = std::min(m_columns, options.maximumColumns);
    }

    m_result.rects.resize(items.size());
    m_result.columns.assign(items.size(), -1);
    m_result.blocks.assign(items.size(), -1);
}

FlowLayout FlowLayoutBuilder::build()
{
    const int height = layoutRange(0, static_cast<int>(m_items.size()), 0);
    m_result.size    = {m_width, height};
    return std::move(m_result);
}

int FlowLayoutBuilder::layoutRange(int first, int last, int y)
{
    while(first < last) {
        const auto& item = m_items[first];
        if(item.children > 0) {
            const int height = std::max(0, item.size.height());

            m_result.rects[first] = {0, y, m_width, height};
            if(height > 0) {
                m_result.headers.push_back(first);
            }

            const int end = std::min(last, first + item.children + 1);
            y             = layoutRange(first + 1, end, y + height);

            if(!m_stretchColumns) {
                int contentWidth = std::max(1, item.size.width());
                for(int child{first + 1}; child < end; ++child) {
                    const auto& rect = m_result.rects[child];
                    contentWidth     = std::max(contentWidth, m_rightToLeft ? m_width - rect.left() : rect.right() + 1);
                }

                const int width = std::min(m_width, contentWidth);
                auto& rect      = m_result.rects[first];
                rect.setRect(m_rightToLeft ? m_width - width : 0, rect.y(), width, height);
            }

            first = end;
        }
        else {
            int end{first + 1};
            while(end < last && m_items[end].children == 0) {
                ++end;
            }
            y     = layoutBlock(first, end, y);
            first = end;
        }
    }

    return y;
}

int FlowLayoutBuilder::layoutBlock(int first, int last, int y)
{
    const int count = last - first;

    std::vector<int> prefixHeights(count + 1);
    std::vector<int> columnCounts(count + 1);
    std::vector<int> columnStarts(count + 1);
    std::deque<int> candidates;

    int minHeight{0};
    for(int i{0}; i < count; ++i) {
        const int height     = std::max(0, m_items[first + i].size.height());
        minHeight            = std::max(minHeight, height);
        prefixHeights[i + 1] = prefixHeights[i] + height;
    }
    int maxHeight     = prefixHeights[count];
    const int columns = std::min(m_columns, (count + m_minimumRows - 1) / m_minimumRows);

    const auto requiredColumns = [&](int limit) {
        candidates.clear();
        int nextStart{0};

        for(int end{1}; end <= count; ++end) {
            // Only the final column may contain fewer than the min number of rows
            const int minimumRows = end == count ? 1 : m_minimumRows;
            while(nextStart <= end - minimumRows) {
                if(columnCounts[nextStart] < columns) {
                    while(!candidates.empty() && columnCounts[candidates.back()] >= columnCounts[nextStart]) {
                        candidates.pop_back();
                    }
                    candidates.push_back(nextStart);
                }
                ++nextStart;
            }

            while(!candidates.empty() && prefixHeights[end] - prefixHeights[candidates.front()] > limit) {
                candidates.pop_front();
            }

            columnCounts[end] = columns + 1;
            if(!candidates.empty()) {
                columnStarts[end] = candidates.front();
                columnCounts[end] = columnCounts[columnStarts[end]] + 1;
            }
        }

        return columnCounts[count];
    };

    while(minHeight < maxHeight) {
        const int limit = std::midpoint(minHeight, maxHeight);
        if(requiredColumns(limit) <= columns) {
            maxHeight = limit;
        }
        else {
            minHeight = limit + 1;
        }
    }

    const int usedColumns = requiredColumns(minHeight);
    std::vector<int> columnEnds(usedColumns);
    int end{count};
    for(int column = usedColumns - 1; column >= 0; --column) {
        columnEnds[column] = first + end;
        end                = columnStarts[end];
    }

    const int block = static_cast<int>(m_result.sections.size());
    m_result.sections.push_back({});

    const int availableWidth = std::max(1, (m_width - ((m_columns - 1) * m_gap)) / m_columns);
    const int columnWidth    = m_stretchColumns ? availableWidth : std::min(availableWidth, m_columnWidth);

    int bottom{y};
    int next{first};
    for(int column{0}; column < usedColumns; ++column) {
        const int logicalX = column * (columnWidth + m_gap);
        const int x        = m_rightToLeft ? m_width - logicalX - columnWidth : logicalX;

        int height{0};
        const int start{next};
        while(next < columnEnds[column]) {
            const int rowHeight = std::max(0, m_items[next].size.height());

            m_result.rects[next]   = {x, y + height, columnWidth, rowHeight};
            m_result.columns[next] = column;
            m_result.blocks[next]  = block;
            height += rowHeight;

            ++next;
        }

        m_result.sections[block].columns.push_back({.rect = {x, y, columnWidth, height}, .first = start, .last = next});
        bottom = std::max(bottom, y + height);
    }

    m_result.sections[block].rect = {0, y, m_width, bottom - y};
    return bottom;
}
} // namespace

void FlowView::invalidate()
{
    m_measurements.clear();
    m_measured = false;
    m_layout   = {};
    m_applied  = {};
}

void FlowView::doItemLayout()
{
    layout(-1);
    m_applied      = measuredLayout(viewport()->width());
    m_contentsSize = m_applied.size;

    const int count = itemCount();
    for(int i{0}; i < count; ++i) {
        const auto& rect = m_applied.rects.at(i);
        auto& item       = m_p->mutableViewItem(i);
        item.x           = rect.x();
        item.y           = rect.y();
        item.width       = rect.width();
        item.height      = rect.height();
    }
}

void FlowView::drawView(QPainter* painter, const QRegion& region) const
{
    QStyleOptionViewItem opt;
    m_view->initViewItemOption(&opt);

    const auto area = region.boundingRect().translated(m_view->horizontalOffset(), m_view->verticalOffset());
    for(const int item : itemsInRect(area)) {
        const auto rect = mapToViewport(viewItem(item).rect());

        if(region.intersects(rect)) {
            drawItem(painter, opt, viewItem(item).index, rect);
        }
    }
}

QRect FlowView::visualRect(const QModelIndex& index, RectRule /*rule*/, bool /*includePadding*/) const
{
    if(!isIndexValid(index)) {
        return {};
    }

    m_p->layoutItems();
    return mapToViewport(indexToViewItem(index).rect());
}

ExpandedTreeViewItem FlowView::indexToViewItem(const QModelIndex& index) const
{
    const int item = m_p->viewIndex(index);
    return item >= 0 ? viewItem(item) : ExpandedTreeViewItem{};
}

QModelIndex FlowView::findIndexAt(const QPoint& point, bool /*incSpans*/, bool /*incPadding*/) const
{
    const int item = itemAtCoordinate(point + QPoint{m_view->horizontalOffset(), m_view->verticalOffset()}, false);
    return item >= 0 ? viewItem(item).index : QModelIndex{};
}

QModelIndex FlowView::nearestSelectionIndex(const QPoint& point) const
{
    QModelIndex nearest;
    std::pair nearestDistance{std::numeric_limits<int>::max(), std::numeric_limits<int>::max()};

    const int count = itemCount();
    for(int i{0}; i < count; ++i) {
        const auto& item = viewItem(i);
        const QRect rect = mapToViewport(item.rect());
        if(!rect.isValid() || m_p->isItemDisabled(i) || (m_view->selectIgnoreParents() && item.hasChildren)) {
            continue;
        }

        // Prefer the same flow column before choosing the nearest row
        const std::pair distance{std::max({rect.left() - point.x(), 0, point.x() - rect.right()}),
                                 std::max({rect.top() - point.y(), 0, point.y() - rect.bottom()})};
        if(distance < nearestDistance) {
            nearestDistance = distance;
            nearest         = item.index;
        }
    }

    return nearest;
}

QModelIndexList FlowView::visibleIndexes(int margin) const
{
    QModelIndexList indexes;

    const auto area  = viewport()
                           ->rect()
                           .adjusted(-margin, -margin, margin, margin)
                           .translated(m_view->horizontalOffset(), m_view->verticalOffset());
    const auto items = itemsInRect(area);
    for(const int item : items) {
        indexes.emplace_back(viewItem(item).index);
    }

    return indexes;
}

void FlowView::dataChanged(const QModelIndex& /*topLeft*/, const QModelIndex& /*bottomRight*/, const QList<int>& roles)
{
    if(roles.empty() || roles.contains(Qt::SizeHintRole)) {
        invalidate();
        m_p->doDelayedItemsLayout();
    }
}

int FlowView::sizeHintForColumn(int /*column*/) const
{
    return m_contentsSize.width();
}

QSize FlowView::contentSizeForWidth(int width) const
{
    return measuredLayout(width).size;
}

int FlowView::firstVisibleItem(int* offset) const
{
    for(int i{0}; i < itemCount(); ++i) {
        const auto rect = mapToViewport(viewItem(i).rect());
        if(rect.isValid() && rect.intersects(viewport()->rect())) {
            if(offset) {
                *offset = rect.top();
            }
            return i;
        }
    }
    return -1;
}

int FlowView::lastVisibleItem(int /*first*/, int /*offset*/) const
{
    for(int i{itemCount() - 1}; i >= 0; --i) {
        if(mapToViewport(viewItem(i).rect()).intersects(viewport()->rect())) {
            return i;
        }
    }
    return -1;
}

QPoint FlowView::coordinateForItem(int item) const
{
    return viewItem(item).rect().topLeft();
}

int FlowView::itemAtCoordinate(QPoint point, bool /*includePadding*/) const
{
    const auto found = itemsInRect({point, QSize{1, 1}});
    return found.empty() ? -1 : found.front();
}

int FlowView::itemAbove(int item) const
{
    return findValidItem(item, -1);
}

int FlowView::itemBelow(int item) const
{
    return findValidItem(item, 1);
}

int FlowView::itemLeft(int item) const
{
    return adjacentColumn(item, m_view->isRightToLeft() ? 1 : -1);
}

int FlowView::itemRight(int item) const
{
    return adjacentColumn(item, m_view->isRightToLeft() ? -1 : 1);
}

int FlowView::pageUp(int item) const
{
    return pageItem(item, -1);
}

int FlowView::pageDown(int item) const
{
    return pageItem(item, 1);
}

void FlowView::renderToPixmap(QPainter* painter, const ItemViewPaintPairs& pairs, QRect& rect) const
{
    QStyleOptionViewItem opt;
    m_view->initViewItemOption(&opt);

    for(const auto& pair : pairs) {
        drawItem(painter, opt, pair.index, pair.rect.translated(-rect.topLeft()));
    }
}

void FlowView::updateScrollBars()
{
    verticalScrollBar()->setRange(0, std::max(0, m_contentsSize.height() - viewport()->height()));
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(std::max(1, m_view->fontMetrics().height()));

    horizontalScrollBar()->setRange(0, 0);
}

int FlowView::itemHeight(int item) const
{
    return viewItem(item).height;
}

const FlowLayout& FlowView::measuredLayout(int width) const
{
    if(!m_measured) {
        QStyleOptionViewItem opt;
        m_view->initViewItemOption(&opt);
        measure(m_view->rootIndex(), opt);
        m_measured = true;
    }

    width = std::max(1, width);

    if(m_layout.size.width() != width) {
        const FlowLayoutOptions options{
            .width              = width,
            .gap                = m_p->m_flowColumnGap,
            .minimumRows        = m_p->m_flowMinimumRows,
            .maximumColumns     = m_p->m_flowMaximumColumns,
            .minimumColumnWidth = m_p->m_flowMinimumColumnWidth,
            .stretchColumns     = m_p->m_flowStretchColumns,
            .rightToLeft        = m_view->isRightToLeft(),
        };
        m_layout = FlowLayoutBuilder{m_measurements, options}.build();
    }

    return m_layout;
}

void FlowView::measure(const QModelIndex& parent, QStyleOptionViewItem& option) const
{
    const auto rowCount = model()->rowCount(parent);
    for(int row{0}; row < rowCount; ++row) {
        const auto index  = model()->index(row, 0, parent);
        const size_t item = m_measurements.size();
        const QSize size  = delegate(index)->sizeHint(option, index);

        m_measurements.emplace_back(size, 0);

        if(model()->hasChildren(index)) {
            measure(index, option);
            m_measurements[item].children = static_cast<int>(m_measurements.size() - item - 1);
        }
    }
}

void FlowView::drawItem(QPainter* painter, QStyleOptionViewItem option, const QModelIndex& index,
                        const QRect& rect) const
{
    option.rect                   = rect;
    option.showDecorationSelected = true;
    option.viewItemPosition       = QStyleOptionViewItem::OnlyOne;
    const bool currentHasFocus    = m_view->hasFocus() && index == m_view->currentIndex();

    option.state.setFlag(QStyle::State_Selected, m_view->selectionModel()->isSelected(index));
    option.state.setFlag(QStyle::State_MouseOver, index == m_p->m_hoverIndex);
    option.state.setFlag(QStyle::State_HasFocus, false);
    option.state.setFlag(QStyle::State_Enabled, m_view->isEnabled() && (index.flags() & Qt::ItemIsEnabled));

    const bool alternateRow = index.parent().isValid() ? index.row() % 2 == 0 : index.row() % 2 != 0;
    option.features.setFlag(QStyleOptionViewItem::Alternate, m_view->alternatingRowColors()
                                                                 && !option.state.testFlag(QStyle::State_Selected)
                                                                 && !model()->hasChildren(index) && alternateRow);

    option.palette.setCurrentColorGroup(!(option.state & QStyle::State_Enabled) ? QPalette::Disabled
                                        : option.state & QStyle::State_Active   ? QPalette::Active
                                                                                : QPalette::Inactive);

    const auto background = WidgetBackground::itemBackground(index, option);
    if(WidgetBackground::hasTransparentRows(m_view) && !option.state.testFlag(QStyle::State_Selected)) {
        WidgetBackground::makeRowPaletteTransparent(option.palette);
    }

    QStyleOptionViewItem rowOption{option};
    rowOption.state.setFlag(QStyle::State_Selected, false);
    rowOption.state.setFlag(QStyle::State_MouseOver, false);
    m_view->style()->drawPrimitive(QStyle::PE_PanelItemViewRow, &rowOption, painter, m_view);

    if(background.style() != Qt::NoBrush) {
        option.features.setFlag(QStyleOptionViewItem::Alternate, false);
    }
    delegate(index)->paint(painter, option, index);

    if(currentHasFocus) {
        m_view->drawFocus(painter, option, index, rect.top());
    }
}

std::vector<int> FlowView::itemsInRect(const QRect& rect) const
{
    std::vector<int> found;
    auto header = std::ranges::lower_bound(m_applied.headers, rect.top(),
                                           [this](int item, int y) { return m_applied.rects[item].bottom() < y; });
    for(; header != m_applied.headers.cend() && m_applied.rects[*header].top() <= rect.bottom(); ++header) {
        if(m_applied.rects[*header].intersects(rect)) {
            found.push_back(*header);
        }
    }

    auto section = std::lower_bound(m_applied.sections.cbegin(), m_applied.sections.cend(), rect.top(),
                                    [](const auto& block, int y) { return block.rect.bottom() < y; });
    for(; section != m_applied.sections.cend() && section->rect.top() <= rect.bottom(); ++section) {
        for(const auto& column : section->columns) {
            if(!column.rect.intersects(rect)) {
                continue;
            }

            const auto begin = m_applied.rects.cbegin() + column.first;
            const auto end   = m_applied.rects.cbegin() + column.last;
            auto row = std::lower_bound(begin, end, rect.top(), [](const QRect& r, int y) { return r.bottom() < y; });
            for(; row != end && row->top() <= rect.bottom(); ++row) {
                if(row->intersects(rect)) {
                    found.push_back(static_cast<int>(row - m_applied.rects.cbegin()));
                }
            }
        }
    }

    std::ranges::sort(found);
    return found;
}

int FlowView::adjacentColumn(int item, int direction) const
{
    const int column = m_applied.columns.at(item) + direction;
    const int block  = m_applied.blocks.at(item);

    int nearest{item};

    int distance = std::numeric_limits<int>::max();
    for(int i{0}; i < itemCount(); ++i) {
        if(m_applied.blocks[i] == block && m_applied.columns[i] == column && !m_p->isItemDisabled(i)) {
            const int delta = std::abs(viewItem(i).rect().center().y() - viewItem(item).rect().center().y());
            if(delta < distance) {
                nearest  = i;
                distance = delta;
            }
        }
    }

    return nearest;
}

int FlowView::pageItem(int item, int direction) const
{
    const auto rect = viewItem(item).rect();
    const int y     = rect.center().y() + (direction * viewport()->height());

    int nearest{item};

    int distance = std::numeric_limits<int>::max();
    for(int i{0}; i < itemCount(); ++i) {
        if(viewItem(i).hasChildren || m_p->isItemDisabled(i)) {
            continue;
        }

        const auto target = viewItem(i).rect();
        if(target.left() != rect.left()) {
            continue;
        }

        const int delta = std::abs(target.center().y() - y);
        if(delta < distance) {
            nearest  = i;
            distance = delta;
        }
    }

    return nearest;
}
} // namespace Fooyin
