/*
 * Fooyin
 * Copyright © 2025, Luke Taylor <luket@pm.me>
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

#include "expandedtreeview/treelayoutprovider.h"

#include <gui/widgets/expandedtreeview.h>

#include <QBasicTimer>
#include <QPointer>
#include <QVariantAnimation>

#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class QHeaderView;

namespace Fooyin {
class BaseView;

struct ModelIndexHash
{
    size_t operator()(const QModelIndex& index) const noexcept
    {
        return qHash(index);
    }
};

struct PersistentModelIndexHash
{
    size_t operator()(const QPersistentModelIndex& index) const noexcept
    {
        return qHash(index);
    }
};

struct ExpandedTreeViewItem
{
    QModelIndex index;
    int parentItem{-1};
    int level{0};
    bool hasChildren{false};
    bool expanded{false};
    bool hasMoreSiblings{false};
    int childCount{0};
    int columnCount{0};
    int height{0};  // Row height
    int padding{0}; // Padding at bottom of row

    // Icon mode
    int x{-1};
    int y{-1};
    int width{-1};
    QSize decorationSize;

    constexpr bool operator==(const ExpandedTreeViewItem& other) const
    {
        return (index == other.index);
    }

    constexpr bool operator!=(const ExpandedTreeViewItem& other) const
    {
        return !(*this == other);
    }

    [[nodiscard]] constexpr bool isValid() const
    {
        return rect().isValid();
    }

    [[nodiscard]] constexpr QRect rect() const
    {
        return {x, y, width, height};
    }
};

struct ViewportAnchor
{
    QPersistentModelIndex index;
    int top{0};
    bool expansion{false};
    bool atBottom{false};
};

struct BranchAnimationData
{
    QPersistentModelIndex index;
    QRect rect;
    QSize viewportSize;
    QPixmap expandedRows;
    QPixmap collapsedRows;
    int height{0};
};

class ExpandedTreeViewPrivate : public QObject
{
    Q_OBJECT

public:
    explicit ExpandedTreeViewPrivate(ExpandedTreeView* self);
    ~ExpandedTreeViewPrivate() override;

    void setHeader(QHeaderView* header);

    void appendRowRanges(std::vector<TreeLayoutProvider::RowRange> ranges);
    [[nodiscard]] const std::vector<TreeLayoutProvider::RowRange>& rowRanges() const;
    [[nodiscard]] const TreeLayoutProvider::RowRange& rowRange(int position) const;

    int itemCount() const;
    [[nodiscard]] ExpandedTreeViewItem viewItem(int i) const;
    ExpandedTreeViewItem& mutableViewItem(int i);
    QModelIndex modelIndex(int i, int column = 0) const;
    void select(const QModelIndex& topIndex, const QModelIndex& bottomIndex,
                QItemSelectionModel::SelectionFlags command) const;
    void selectIncludingChildren(const QModelIndex& firstIndex, const QModelIndex& secondIndex,
                                 QItemSelectionModel::SelectionFlags command) const;
    void resizeColumnToContents(int column) const;
    void columnCountChanged(int oldCount, int newCount) const;
    void columnResized(int logical, int oldSize, int newSize);

    void doDelayedItemsLayout(int delay = 0) const;
    void interruptDelayedItemsLayout() const;
    void layoutItems() const;
    void doItemsLayout(bool reuseIconMeasurements);

    ViewportAnchor viewportAnchor() const;
    void restoreViewportAnchor(const ViewportAnchor& anchor) const;
    ExpandedTreeViewItem indexToListViewItem(const QModelIndex& index) const;

    int viewIndex(const QModelIndex& index) const;
    void clearViewItems();
    void reserveViewItems(int count);
    ExpandedTreeViewItem& appendViewItem(const QModelIndex& index);
    bool appendTreeRows(const QModelIndex& parent, int first, int last);
    bool hasVisibleChildren(const QModelIndex& parent) const;
    bool isIndexEnabled(const QModelIndex& index) const;
    bool isItemDisabled(int i) const;
    bool itemHasChildren(int i) const;
    bool skipParent(int item) const;
    void relayoutBranches(const QModelIndex& anchor);
    std::optional<BranchAnimationData> prepareBranchAnimation(const QModelIndex& index);
    int branchHeight(const QModelIndex& index, int limit) const;
    QPixmap captureBranchRows(const QRect& rect) const;
    void startBranchAnimation(BranchAnimationData data, bool expanding);
    void drawBranchAnimation(QPainter* painter) const;
    void stopBranchAnimation();
    void invalidateHeightCache(int item);
    int itemForHomeKey() const;
    int itemForEndKey() const;
    void setHoverIndex(const QPersistentModelIndex& index);
    [[nodiscard]] int firstVisibleColumn(const QModelIndex& parent) const;
    [[nodiscard]] QModelIndex iconItemIndex(const QModelIndex& index) const;

    bool isIndexDropEnabled(const QModelIndex& index) const;
    bool isRowSelected(const QModelIndex& index) const;
    QModelIndexList selectedDraggableIndexes(bool fullRow = false) const;
    bool shouldAutoScroll() const;
    void startAutoScroll();
    void stopAutoScroll();
    void doAutoScroll();
    [[nodiscard]] QModelIndex indexAtDropPosition(const QPoint& pos) const;
    bool dropOn(QDropEvent* event, int& dropRow, int& dropCol, QModelIndex& dropIndex);
    std::vector<std::pair<int, int>> columnRanges(const QModelIndex& topIndex, const QModelIndex& bottomIndex) const;
    std::vector<QRect> rectsToPaint(const QModelIndex& index, const QStyleOptionViewItem& option, int y) const;

    [[nodiscard]] QMargins iconGridMargins() const;
    void updateExpansionGeometry();
    void updateExpansionAnimation(const QVariant& value);
    QPixmap captureExpansion() const;
    [[nodiscard]] const QPixmap& animationSnapshot() const;
    void stopExpansionAnimation();

    QPoint offset() const;
    void clearSelectionRubberBand();
    bool isIndexValid(const QModelIndex& index) const;

    ExpandedTreeView* m_self;

    QHeaderView* m_header;
    QAbstractItemModel* m_model{nullptr};
    std::unique_ptr<BaseView> m_view;

    using ViewMode       = ExpandedTreeView::ViewMode;
    using CaptionDisplay = ExpandedTreeView::CaptionDisplay;

    CoverFlowSettings m_coverFlow;
    ViewMode m_viewMode{ViewMode::Tree};
    CaptionDisplay m_captionDisplay{CaptionDisplay::Bottom};
    bool m_overlayCaptionsOnInteraction{false};
    int m_flowColumnGap{16};
    int m_flowMinimumRows{1};
    int m_flowMaximumColumns{0};
    int m_flowMinimumColumnWidth{0};
    bool m_flowStretchColumns{true};
    int m_iconItemColumn{-1};
    int m_iconHorizontalGap{-1};
    int m_iconVerticalGap{10};
    std::optional<QMargins> m_iconGridMargins;
    int m_iconItemCornerRadius{0};
    QMargins m_iconItemArtworkMargins;
    bool m_autoFitArtwork{false};
    QSize m_effectiveIconSize;
    QSize m_minIconSize{1, 1};
    QSize m_maxIconSize{QWIDGETSIZE_MAX, QWIDGETSIZE_MAX};
    bool m_useIconGapsForSideCaptions{false};
    bool m_uniformRowHeights{false};
    bool m_wordWrap{false};
    bool m_selectBeforeDrag{false};
    bool m_selectIgnoreParents{false};
    bool m_sortingEnabled{false};
    bool m_itemsExpandable{false};
    bool m_animated{false};
    QVariantAnimation m_branchAnimation;
    std::optional<BranchAnimationData> m_branchAnimationData;
    bool m_defaultExpanded{true};
    bool m_selectChildrenOnParentClick{true};
    bool m_delegateDrawsItemPanel{false};
    bool m_alternateRowsByVisualIndex{false};
    bool m_branchPressed{false};
    std::unordered_set<QPersistentModelIndex, PersistentModelIndexHash> m_expansionOverrides;

    mutable bool m_delayedPendingLayout{false};
    bool m_updatingGeometry{false};
    int m_hidingScrollbar{0};
    bool m_layingOutItems{false};
    bool m_preserveLayoutPosition{false};

    int m_rangeRowCount{0};
    mutable std::vector<int> m_itemOffsets;
    mutable bool m_itemOffsetsDirty{true};
    int m_defaultItemHeight{20};
    int m_indent{0};
    int m_uniformHeightRole{-1};
    std::unordered_map<int, int> m_uniformRoleHeights;
    std::set<int> m_spans;
    bool m_extendSpansIntoParents{false};

    mutable QBasicTimer m_delayedLayout;
    QPoint m_pressedPos;
    std::optional<QPoint> m_selectionOrigin;
    QPoint m_selectionEnd;
    QItemSelectionModel::SelectionFlags m_selectionToggleCommand{QItemSelectionModel::NoUpdate};
    bool m_selectionRubberBandEnabled{false};
    bool m_selectionRubberBandActive{false};
    QPersistentModelIndex m_pressedIndex;
    bool m_canStartDrag{true};
    QPersistentModelIndex m_hoverIndex;
    QPoint m_dragPos;
    QPointer<QWidget> m_expansionWidget;
    QPersistentModelIndex m_expandedIndex;
    QRect m_expansionRect;
    bool m_expansionAnimated{true};
    bool m_expansionMatchGridMargins{false};
    ExpandedTreeView::ExpansionPosition m_expansionPosition{ExpandedTreeView::ExpansionPosition::Below};
    bool m_expansionAbove{false};
    bool m_expansionAnimationAbove{false};
    QVariantAnimation m_expansionAnimation;
    QPersistentModelIndex m_expansionAnimationIndex;
    QPersistentModelIndex m_expansionAnimationNextIndex;
    QPixmap m_expansionSnapshot;
    QPixmap m_expansionPreviousSnapshot;
    QSize m_expansionAnimationViewSize;
    int m_expansionAnimationHeight{-1};
    int m_expansionAnimationScrollMax{0};
    int m_expansionAnimationScrollRemainder{0};
    QRect m_dropIndicatorRect;
    ExpandedTreeView::DropIndicatorPosition m_dropIndicatorPos{ExpandedTreeView::OnViewport};

    QBasicTimer m_autoScrollTimer;
    int m_autoScrollCount{0};
    QPoint m_scrollDelayOffset;

    int m_columnResizeTimerId{0};

private:
    struct LeafOffset
    {
        int row{0};
        int offset{0};
    };

    std::unordered_map<int, std::vector<LeafOffset>> m_leafOffsets;
    int m_rangeColumns{0};
    std::vector<TreeLayoutProvider::RowRange> m_rowRanges;
    std::vector<ExpandedTreeViewItem> m_viewItems;
    std::unordered_map<QModelIndex, int, ModelIndexHash> m_viewIndexes;
};
} // namespace Fooyin
