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

#pragma once

#include "baseview.h"

namespace Fooyin {
struct FlowLayoutItem
{
    QSize size;
    int children{0};
};

struct FlowLayoutColumn
{
    QRect rect;
    int first{0};
    int last{0};
};

struct FlowLayoutBlock
{
    QRect rect;
    std::vector<FlowLayoutColumn> columns;
};

struct FlowLayout
{
    QSize size;
    std::vector<QRect> rects;
    std::vector<int> columns;
    std::vector<int> blocks;
    std::vector<int> headers;
    std::vector<FlowLayoutBlock> sections;
};

class FlowView : public BaseView
{
public:
    using BaseView::BaseView;

    void invalidate() override;

    void doItemLayout() override;
    void drawView(QPainter* painter, const QRegion& region) const override;

    QRect visualRect(const QModelIndex& index, RectRule rule, bool includePadding) const override;
    ExpandedTreeViewItem indexToViewItem(const QModelIndex& index) const override;
    QModelIndex findIndexAt(const QPoint& point, bool incSpans, bool incPadding) const override;
    QModelIndex nearestSelectionIndex(const QPoint& point) const override;
    QModelIndexList visibleIndexes(int margin) const override;
    void dataChanged(const QModelIndex& topLeft, const QModelIndex& bottomRight, const QList<int>& roles) override;
    int sizeHintForColumn(int column) const override;
    QSize contentSizeForWidth(int width) const override;

    int firstVisibleItem(int* offset) const override;
    int lastVisibleItem(int first, int offset) const override;
    QPoint coordinateForItem(int item) const override;
    int itemAtCoordinate(QPoint point, bool includePadding) const override;
    int itemAbove(int item) const override;
    int itemBelow(int item) const override;
    int itemLeft(int item) const override;
    int itemRight(int item) const override;
    int pageUp(int item) const override;
    int pageDown(int item) const override;

    void renderToPixmap(QPainter* painter, const ItemViewPaintPairs& pairs, QRect& rect) const override;

    void updateScrollBars() override;

    int itemHeight(int item) const override;

private:
    const FlowLayout& measuredLayout(int width) const;
    void measure(const QModelIndex& parent, QStyleOptionViewItem& option) const;
    void drawItem(QPainter* painter, QStyleOptionViewItem option, const QModelIndex& index, const QRect& rect) const;

    [[nodiscard]] std::vector<int> itemsInRect(const QRect& rect) const;
    int adjacentColumn(int item, int direction) const;
    int pageItem(int item, int direction) const;

    mutable bool m_measured{false};
    mutable std::vector<FlowLayoutItem> m_measurements;
    mutable FlowLayout m_layout;
    FlowLayout m_applied;
};
} // namespace Fooyin
