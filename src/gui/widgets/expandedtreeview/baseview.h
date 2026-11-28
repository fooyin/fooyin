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

#include <gui/widgets/expandedtreeview.h>

#include <vector>

namespace Fooyin {
class ExpandedTreeViewPrivate;
struct ExpandedTreeViewItem;

struct ItemViewPaintPair
{
    QRect rect;
    QModelIndex index;
};
using ItemViewPaintPairs = std::vector<ItemViewPaintPair>;

enum class RectRule : uint8_t
{
    FullRow = 0,
    SingleSection,
};

class BaseView
{
public:
    explicit BaseView(ExpandedTreeView* view, ExpandedTreeViewPrivate* viewP);

    virtual ~BaseView() = default;

    virtual void invalidate() = 0;

    virtual void doItemLayout()                                           = 0;
    virtual void drawView(QPainter* painter, const QRegion& region) const = 0;

    [[nodiscard]] virtual QRect visualRect(const QModelIndex& index, RectRule rule, bool includePadding) const = 0;
    [[nodiscard]] virtual QRect itemPaintRect(const QModelIndex& index) const;
    [[nodiscard]] virtual ExpandedTreeViewItem indexToViewItem(const QModelIndex& index) const               = 0;
    [[nodiscard]] virtual QModelIndex findIndexAt(const QPoint& point, bool incSpans, bool incPadding) const = 0;
    [[nodiscard]] virtual QModelIndex nearestSelectionIndex(const QPoint& point) const;
    [[nodiscard]] virtual QModelIndexList visibleIndexes(int margin) const                                        = 0;
    virtual void dataChanged(const QModelIndex& topLeft, const QModelIndex& bottomRight, const QList<int>& roles) = 0;
    [[nodiscard]] virtual int sizeHintForColumn(int column) const                                                 = 0;

    virtual QSize contentSizeForWidth(int width) const;
    [[nodiscard]] virtual int spacing() const;
    [[nodiscard]] virtual QSize effectiveIconSize() const;
    virtual bool resizeIcons(int steps);

    [[nodiscard]] virtual int itemHeight(int item) const                                     = 0;
    [[nodiscard]] virtual int firstVisibleItem(int* offset) const                            = 0;
    [[nodiscard]] virtual int lastVisibleItem(int firstVisual, int offset) const             = 0;
    [[nodiscard]] virtual QPoint coordinateForItem(int item) const                           = 0;
    [[nodiscard]] virtual int itemAtCoordinate(QPoint coordinate, bool includePadding) const = 0;
    [[nodiscard]] virtual int itemAbove(int item) const                                      = 0;
    [[nodiscard]] virtual int itemBelow(int item) const                                      = 0;
    [[nodiscard]] virtual int itemLeft(int item) const                                       = 0;
    [[nodiscard]] virtual int itemRight(int item) const                                      = 0;
    [[nodiscard]] virtual int pageUp(int item) const                                         = 0;
    [[nodiscard]] virtual int pageDown(int item) const                                       = 0;

    virtual void renderToPixmap(QPainter* painter, const ItemViewPaintPairs& paintPairs, QRect& rect) const = 0;

    virtual void wheelEvent(QWheelEvent* event);
    virtual void updateScrollBars() = 0;
    virtual void updateColumns();

    void layout(int i, bool afterIsUninitialised = false);

    [[nodiscard]] QRect mapToViewport(const QRect& rect) const;
    [[nodiscard]] int indexWidthHint(const QModelIndex& index, int hint, const QStyleOptionViewItem& option) const;
    [[nodiscard]] std::pair<int, int> startAndEndColumns(const QRect& rect) const;
    void calcLogicalIndexes(std::vector<int>& logicalIndexes,
                            std::vector<QStyleOptionViewItem::ViewItemPosition>& itemPositions, int left,
                            int right) const;
    [[nodiscard]] ItemViewPaintPairs draggablePaintPairs(const QModelIndexList& indexes, QRect& rect) const;
    [[nodiscard]] int findValidItem(int item, int step) const;
    [[nodiscard]] bool isIndexValid(const QModelIndex& index) const;

    [[nodiscard]] QScrollBar* verticalScrollBar() const;
    [[nodiscard]] QScrollBar* horizontalScrollBar() const;
    [[nodiscard]] Qt::ScrollBarPolicy verticalScrollBarPolicy() const;
    [[nodiscard]] Qt::ScrollBarPolicy horizontalScrollBarPolicy() const;

    [[nodiscard]] int itemCount() const;
    [[nodiscard]] std::vector<ExpandedTreeViewItem>& viewItems() const;
    [[nodiscard]] ExpandedTreeViewItem& viewItem(int i) const;
    [[nodiscard]] bool empty() const;

    [[nodiscard]] QWidget* viewport() const;
    [[nodiscard]] QSize viewportSize() const;
    [[nodiscard]] QAbstractItemModel* model() const;
    [[nodiscard]] QHeaderView* header() const;
    [[nodiscard]] QAbstractItemDelegate* delegate(const QModelIndex& idx) const;

    ExpandedTreeView* m_view;
    ExpandedTreeViewPrivate* m_p;

    mutable std::pair<int, int> m_leftAndRight;
    QSize m_contentsSize;
    mutable int m_uniformRowHeight{0};
};
} // namespace Fooyin
