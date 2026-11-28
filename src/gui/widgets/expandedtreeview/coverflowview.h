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

#include <QVariantAnimation>

namespace Fooyin {
class CoverFlowView : public BaseView
{
public:
    CoverFlowView(ExpandedTreeView* view, ExpandedTreeViewPrivate* viewP);

    void invalidate() override;

    void doItemLayout() override;
    void drawView(QPainter* painter, const QRegion& region) const override;

    [[nodiscard]] QSize effectiveIconSize() const override;
    bool resizeIcons(int steps) override;

    [[nodiscard]] QRect visualRect(const QModelIndex& index, RectRule rule, bool includePadding) const override;
    [[nodiscard]] ExpandedTreeViewItem indexToViewItem(const QModelIndex& index) const override;
    [[nodiscard]] QModelIndex findIndexAt(const QPoint& point, bool includeSpans, bool includePadding) const override;
    [[nodiscard]] QModelIndexList visibleIndexes(int margin) const override;
    void dataChanged(const QModelIndex& topLeft, const QModelIndex& bottomRight, const QList<int>& roles) override;
    [[nodiscard]] int sizeHintForColumn(int column) const override;

    [[nodiscard]] int itemHeight(int item) const override;
    [[nodiscard]] int firstVisibleItem(int* offset) const override;
    [[nodiscard]] int lastVisibleItem(int firstVisual, int offset) const override;
    [[nodiscard]] QPoint coordinateForItem(int item) const override;
    [[nodiscard]] int itemAtCoordinate(QPoint point, bool includePadding) const override;
    [[nodiscard]] int itemAbove(int item) const override;
    [[nodiscard]] int itemBelow(int item) const override;
    [[nodiscard]] int itemLeft(int item) const override;
    [[nodiscard]] int itemRight(int item) const override;
    [[nodiscard]] int pageUp(int item) const override;
    [[nodiscard]] int pageDown(int item) const override;

    void renderToPixmap(QPainter* painter, const ItemViewPaintPairs& pairs, QRect& rect) const override;

    void wheelEvent(QWheelEvent* event) override;
    void updateScrollBars() override;

private:
    [[nodiscard]] QSize availableIconSize() const;
    [[nodiscard]] QPolygonF coverQuad(int item) const;
    [[nodiscard]] QRect captionRect() const;
    [[nodiscard]] std::vector<int> paintedItems() const;
    void drawItem(QPainter* painter, int item, ExpandedTreeView::CoverFlowStyleOption::Element element) const;
    [[nodiscard]] int captionHeight() const;
    [[nodiscard]] bool labelsOverlapReflections() const;
    [[nodiscard]] int coverTop() const;
    [[nodiscard]] int sideCoverCount() const;
    void updateCurrentIndex();
    void centreOn(int item);

    QVariantAnimation m_animation;
    qreal m_position{0.0};
    qreal m_wheelSteps{0.0};
    qreal m_zoomSteps{0.0};
    mutable int m_captionHeight{-1};
    mutable int m_captionWidth{-1};
    mutable QPersistentModelIndex m_captionIndex;
};
} // namespace Fooyin
