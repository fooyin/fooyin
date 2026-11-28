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
constexpr auto MinItemSpacing = 10;

class IconView : public BaseView
{
public:
    using BaseView::BaseView;

    void invalidate() override;

    void doItemLayout() override;
    void doItemLayout(bool reuseMeasurements);
    void drawView(QPainter* painter, const QRegion& region) const override;

    [[nodiscard]] bool canReuseMeasurements() const;
    [[nodiscard]] QRect rowRect(const QModelIndex& index) const;
    [[nodiscard]] QRect itemPaintRect(const QModelIndex& index) const override;
    [[nodiscard]] int expansionRow(const QModelIndex& index, bool above) const;
    [[nodiscard]] int spacing() const override;
    [[nodiscard]] QSize effectiveIconSize() const override;
    bool resizeIcons(int steps) override;

    [[nodiscard]] QRect visualRect(const QModelIndex& index, RectRule rule, bool includePadding) const override;
    [[nodiscard]] ExpandedTreeViewItem indexToViewItem(const QModelIndex& index) const override;
    [[nodiscard]] QModelIndex findIndexAt(const QPoint& point, bool includeSpans, bool includePadding) const override;
    [[nodiscard]] QModelIndex nearestSelectionIndex(const QPoint& point) const override;
    [[nodiscard]] QModelIndexList visibleIndexes(int margin) const override;
    void dataChanged(const QModelIndex& topLeft, const QModelIndex& bottomRight, const QList<int>& roles) override;
    [[nodiscard]] int sizeHintForColumn(int column) const override;

    [[nodiscard]] int itemHeight(int item) const override;
    [[nodiscard]] int firstVisibleItem(int* offset = nullptr) const override;
    [[nodiscard]] int lastVisibleItem(int firstVisual, int offset) const override;
    [[nodiscard]] QPoint coordinateForItem(int item) const override;
    [[nodiscard]] int itemAtCoordinate(QPoint coordinate, bool includePadding) const override;
    [[nodiscard]] int itemAbove(int item) const override;
    [[nodiscard]] int itemBelow(int item) const override;
    [[nodiscard]] int itemLeft(int item) const override;
    [[nodiscard]] int itemRight(int item) const override;
    [[nodiscard]] int pageUp(int item) const override;
    [[nodiscard]] int pageDown(int item) const override;

    void renderToPixmap(QPainter* painter, const ItemViewPaintPairs& paintPairs, QRect& rect) const override;

    void updateScrollBars() override;

private:
    static constexpr auto IconRowSpacing = 10;

    struct FittedMeasurements
    {
        int width{-1};
        std::vector<int> heights;
    };

    void invalidateMeasurements();
    void layoutGrid(int width, FittedMeasurements& measurements);
    void resetGrid();
    void drawItem(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const;
    [[nodiscard]] QModelIndex iconItemIndex(const QModelIndex& index) const;

    void setupDecorationProps(QStyleOptionViewItem* opt) const;
    [[nodiscard]] QSize indexSizeHint(const QModelIndex& index, const QSize& decorationSize) const;
    [[nodiscard]] int itemWidth(int item) const;
    [[nodiscard]] int rowHeight(int rowStart) const;
    [[nodiscard]] QSize iconSize(int item = -1) const;
    [[nodiscard]] QSize iconSizeForWidth(int width) const;
    [[nodiscard]] bool useAutoFitArtwork() const;
    [[nodiscard]] bool haveSideCaptions() const;
    [[nodiscard]] bool haveBottomCaptions() const;
    [[nodiscard]] bool useIconGaps() const;

    QRect m_layoutBounds;
    int m_segmentSize{0};
    int m_itemSpacing{MinItemSpacing};
    int m_rowSpacing{IconRowSpacing};
    int m_horizontalMargins{0};
    bool m_needsVerticalScrollBar{false};
    QSize m_fittedIconSize;
    FittedMeasurements m_fullWidthMeasurements;
    FittedMeasurements m_viewportMeasurements;
    mutable int m_uniformRowWidth{0};
    mutable int m_uniformRowHeight{0};
};
} // namespace Fooyin
