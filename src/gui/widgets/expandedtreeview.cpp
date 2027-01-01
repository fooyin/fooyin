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

#include <gui/widgets/expandedtreeview.h>

#include "expandedtreeview/coverflowview.h"
#include "expandedtreeview/flowview.h"
#include "expandedtreeview/iconview.h"
#include "expandedtreeview/treeview.h"
#include "expandedtreeview_p.h"

#include <gui/contextmenuutils.h>
#include <gui/guiutils.h>
#include <utils/scopeguard.h>
#include <utils/treemodel.h>
#include <utils/utils.h>

#include <QApplication>
#include <QDrag>
#include <QHeaderView>
#include <QJsonObject>
#include <QKeyEvent>
#include <QRubberBand>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStack>
#include <QStyleOptionRubberBand>
#include <QStylePainter>
#include <QWheelEvent>

#include <cmath>
#include <limits>
#include <ranges>
#include <set>
#include <unordered_set>

using namespace Qt::StringLiterals;

namespace {
void selectChildren(QAbstractItemModel* model, const QModelIndex& parentIndex, QItemSelection& selection)
{
    if(model->hasChildren(parentIndex)) {
        const int rowCount = model->rowCount(parentIndex);

        const QModelIndex firstChild = model->index(0, 0, parentIndex);
        const QModelIndex lastChild  = model->index(rowCount - 1, 0, parentIndex);
        selection.append({firstChild, lastChild});

        for(int row{0}; row < rowCount; ++row) {
            selectChildren(model, model->index(row, 0, parentIndex), selection);
        }
    }
}

QItemSelection selectRecursively(QAbstractItemModel* model, const QItemSelection& selection)
{
    QItemSelection newSelection;
    newSelection.reserve(selection.size());

    for(const auto& range : selection) {
        for(int row = range.top(); row <= range.bottom(); ++row) {
            const QModelIndex index = model->index(row, 0, range.parent());
            if(model->hasChildren(index)) {
                selectChildren(model, index, newSelection);
            }
        }
        newSelection.append(range);
    }

    return newSelection;
}
} // namespace

namespace Fooyin {
ExpandedTreeViewPrivate::ExpandedTreeViewPrivate(ExpandedTreeView* self)
    : m_self{self}
    , m_header{new QHeaderView(Qt::Horizontal, m_self)}
    , m_branchAnimation{this}
    , m_expansionAnimation{this}
{
    QObject::connect(&m_branchAnimation, &QVariantAnimation::valueChanged, this, [this] {
        if(m_branchAnimationData) {
            m_self->viewport()->update(m_branchAnimationData->rect);
        }
    });
    QObject::connect(&m_branchAnimation, &QVariantAnimation::finished, this,
                     &ExpandedTreeViewPrivate::stopBranchAnimation);
    QObject::connect(&m_expansionAnimation, &QVariantAnimation::valueChanged, this,
                     &ExpandedTreeViewPrivate::updateExpansionAnimation);
    QObject::connect(&m_expansionAnimation, &QVariantAnimation::finished, this, [this] {
        stopExpansionAnimation();
        m_self->refreshExpansion();
    });
}

ExpandedTreeViewPrivate::~ExpandedTreeViewPrivate() = default;

void ExpandedTreeViewPrivate::setHeader(QHeaderView* header)
{
    m_header = header;
    m_header->setParent(m_self);

    if(!m_header->model()) {
        m_header->setModel(m_self->model());
        if(m_self->selectionModel()) {
            m_header->setSelectionModel(m_self->selectionModel());
        }
    }

    QObject::connect(m_header, &QHeaderView::sectionResized, this, &ExpandedTreeViewPrivate::columnResized);
    QObject::connect(m_header, &QHeaderView::sectionMoved, this, [this] { m_self->viewport()->update(); });
    QObject::connect(m_header, &QHeaderView::sectionCountChanged, this, &ExpandedTreeViewPrivate::columnCountChanged);
    QObject::connect(m_header, &QHeaderView::sectionHandleDoubleClicked, this,
                     &ExpandedTreeViewPrivate::resizeColumnToContents);
    QObject::connect(m_header, &QHeaderView::geometriesChanged, this, [this] { m_self->updateGeometries(); });
    QObject::connect(m_header, &QHeaderView::sortIndicatorChanged, this, [this](int section, Qt::SortOrder order) {
        if(m_sortingEnabled && m_model && section >= 0) {
            m_model->sort(section, order);
        }
    });

    m_header->setSectionsClickable(m_sortingEnabled);
    m_header->setSortIndicatorShown(m_sortingEnabled);

    m_self->updateGeometries();
}

void ExpandedTreeViewPrivate::appendRowRanges(std::vector<TreeLayoutProvider::RowRange> ranges)
{
    m_rangeColumns = Utils::visibleSectionCount(m_header);

    const int count = ranges.back().first + ranges.back().count;
    for(int parent = ranges.front().parent; parent >= 0;) {
        auto& branch
            = *std::prev(std::ranges::upper_bound(m_rowRanges, parent, {}, &TreeLayoutProvider::RowRange::first));
        branch.descendants += count - m_rangeRowCount;
        parent = branch.parent;
    }

    m_rangeRowCount = count;
    m_viewIndexes.reserve(m_viewIndexes.size() + (ranges.size() / 2));

    for(const auto& range : ranges) {
        if(range.descendants > 0) {
            m_viewIndexes.emplace(range.index, range.first);
        }
        else if(range.first != range.parent + 1 + range.index.row()) {
            // Only tracks following a subheader need an offset for earlier descendants
            auto& offsets    = m_leafOffsets[range.parent];
            const int offset = range.first - range.index.row();
            if(offsets.empty() || offsets.back().offset != offset) {
                offsets.push_back({.row = range.index.row(), .offset = offset});
            }
        }
    }
    if(m_rowRanges.empty()) {
        m_rowRanges = std::move(ranges);
    }
    else {
        m_rowRanges.insert(m_rowRanges.end(), ranges.begin(), ranges.end());
    }
}

const std::vector<TreeLayoutProvider::RowRange>& ExpandedTreeViewPrivate::rowRanges() const
{
    return m_rowRanges;
}

const TreeLayoutProvider::RowRange& ExpandedTreeViewPrivate::rowRange(int position) const
{
    return *std::prev(std::ranges::upper_bound(m_rowRanges, position, {}, &TreeLayoutProvider::RowRange::first));
}

int ExpandedTreeViewPrivate::itemCount() const
{
    return m_rangeRowCount > 0 ? m_rangeRowCount : static_cast<int>(m_viewItems.size());
}

ExpandedTreeViewItem ExpandedTreeViewPrivate::viewItem(int i) const
{
    if(m_rangeRowCount > 0) {
        const auto& range = rowRange(i);

        ExpandedTreeViewItem item;
        item.index           = range.index.siblingAtRow(range.index.row() + i - range.first);
        item.parentItem      = range.parent;
        item.level           = range.level;
        item.childCount      = range.descendants;
        item.hasChildren     = range.descendants > 0;
        item.expanded        = item.hasChildren;
        item.hasMoreSiblings = item.index.row() + 1 < m_model->rowCount(item.index.parent());
        item.columnCount     = m_rangeColumns;
        item.height          = m_view->itemHeight(i);
        item.padding         = static_cast<TreeView*>(m_view.get())->itemPadding(i);
        return item;
    }

    return m_viewItems.at(i);
}

ExpandedTreeViewItem& ExpandedTreeViewPrivate::mutableViewItem(int i)
{
    return m_viewItems.at(i);
}

QModelIndex ExpandedTreeViewPrivate::modelIndex(int i, int column) const
{
    if(i < 0 || i >= itemCount()) {
        return {};
    }

    if(m_rangeRowCount > 0) {
        const auto& range = rowRange(i);
        return range.index.sibling(range.index.row() + i - range.first, column);
    }

    QModelIndex index = m_viewItems.at(i).index;
    if(column > 0) {
        index = index.sibling(index.row(), column);
    }
    return index;
}

void ExpandedTreeViewPrivate::select(const QModelIndex& topIndex, const QModelIndex& bottomIndex,
                                     QItemSelectionModel::SelectionFlags command) const
{
    QItemSelection selection;
    const int top    = viewIndex(topIndex);
    const int bottom = viewIndex(bottomIndex);

    const bool fullRows = command.testFlag(QItemSelectionModel::Rows);
    command.setFlag(QItemSelectionModel::Rows, false);

    std::vector<std::pair<int, int>> colRanges;
    if(fullRows) {
        colRanges = {{0, m_header->count() - 1}};
    }
    else {
        colRanges = columnRanges(topIndex, bottomIndex);
    }

    for(const auto& [left, right] : colRanges) {
        QModelIndex previous;
        QItemSelectionRange currentRange;
        QStack<QItemSelectionRange> rangeStack;

        for(int i{top}; i <= bottom; ++i) {
            QModelIndex index         = modelIndex(i);
            const auto parent         = index.parent();
            const auto previousParent = previous.parent();

            if(previous.isValid() && parent == previousParent) {
                if(std::abs(previous.row() - index.row()) > 1) {
                    if(currentRange.isValid()) {
                        selection.append(currentRange);
                    }
                    currentRange = {index.sibling(index.row(), left), index.sibling(index.row(), right)};
                }
                else {
                    const auto tl = m_model->index(currentRange.top(), currentRange.left(), currentRange.parent());
                    currentRange  = {tl, index.sibling(index.row(), right)};
                }
            }
            else if(previous.isValid() && parent == m_model->index(previous.row(), 0, previousParent)) {
                rangeStack.push(currentRange);
                currentRange = {index.sibling(index.row(), left), index.sibling(index.row(), right)};
            }
            else {
                if(currentRange.isValid()) {
                    selection.append(currentRange);
                }

                if(rangeStack.empty()) {
                    currentRange = {index.sibling(index.row(), left), index.sibling(index.row(), right)};
                }
                else {
                    currentRange = rangeStack.pop();
                    index        = currentRange.bottomRight();
                    --i;
                }
            }
            previous = index;
        }

        if(currentRange.isValid()) {
            selection.append(currentRange);
        }

        for(int i{0}; i < rangeStack.size(); ++i) {
            selection.append(rangeStack.at(i));
        }
    }

    if(m_viewMode == ViewMode::Tree && m_selectChildrenOnParentClick
       && (!m_defaultExpanded || !m_expansionOverrides.empty())) {
        QItemSelection descendants;

        const auto appendDescendants = [&](const QModelIndex& index) {
            if(index.isValid() && selection.contains(index)) {
                selectChildren(m_model, index, descendants);
            }
        };

        if(m_defaultExpanded) {
            for(const auto& index : m_expansionOverrides) {
                appendDescendants(index);
            }
        }
        else {
            for(int i{0}; i < itemCount(); ++i) {
                const auto& item = viewItem(i);
                if(item.hasChildren && !item.expanded) {
                    appendDescendants(item.index);
                }
            }
        }

        if(fullRows) {
            for(auto& range : descendants) {
                range = {range.topLeft(),
                         m_model->index(range.bottom(), m_model->columnCount(range.parent()) - 1, range.parent())};
            }
        }

        selection.append(descendants);
    }

    m_self->selectionModel()->select(selection, command);
}

void ExpandedTreeViewPrivate::selectIncludingChildren(const QModelIndex& firstIndex, const QModelIndex& secondIndex,
                                                      QItemSelectionModel::SelectionFlags command) const
{
    const int first  = viewIndex(firstIndex);
    const int second = viewIndex(secondIndex);

    if(first < 0 || second < 0) {
        return;
    }

    const int firstEnd  = first + viewItem(first).childCount;
    const int secondEnd = second + viewItem(second).childCount;

    const int top    = std::min(first, second);
    const int bottom = std::max(firstEnd, secondEnd);

    select(modelIndex(top), modelIndex(bottom), command);
}

void ExpandedTreeViewPrivate::resizeColumnToContents(int column) const
{
    layoutItems();

    if(column < 0 || column >= m_header->count()) {
        return;
    }

    const int contents = m_self->sizeHintForColumn(column);
    const int header   = m_header->isHidden() ? 0 : m_header->sectionSizeHint(column);
    m_header->resizeSection(column, std::max(contents, header));
}

void ExpandedTreeViewPrivate::columnCountChanged(int oldCount, int newCount) const
{
    if(oldCount == 0 && newCount > 0) {
        layoutItems();
    }

    if(m_self->isVisible()) {
        m_self->updateGeometries();
    }

    m_self->viewport()->update();
}

void ExpandedTreeViewPrivate::columnResized(int logical, int oldSize, int newSize)
{
    if(m_delayedPendingLayout) {
        return;
    }

    if(m_viewMode == ViewMode::Tree) {
        if(m_wordWrap && oldSize != newSize) {
            doDelayedItemsLayout();
            return;
        }
        if(m_spans.contains(logical)) {
            m_view->updateColumns();
        }
        if(m_columnResizeTimerId == 0) {
            m_columnResizeTimerId = m_self->startTimer(20);
        }
    }
    else if(Utils::visibleSectionCount(m_header) > 1 || newSize == 0 || (oldSize == 0 && newSize > 0)) {
        doDelayedItemsLayout();
    }
}

void ExpandedTreeViewPrivate::doDelayedItemsLayout(int delay) const
{
    m_delayedPendingLayout = true;
    m_delayedLayout.start(delay, m_self);
}

void ExpandedTreeViewPrivate::interruptDelayedItemsLayout() const
{
    m_delayedLayout.stop();
    m_delayedPendingLayout = false;
}

void ExpandedTreeViewPrivate::layoutItems() const
{
    if(m_delayedPendingLayout && !m_layingOutItems) {
        interruptDelayedItemsLayout();
        m_self->doItemsLayout();
    }
}

void ExpandedTreeViewPrivate::doItemsLayout(bool reuseIconMeasurements)
{
    if(m_layingOutItems) {
        return;
    }

    interruptDelayedItemsLayout();
    stopBranchAnimation();

    auto* iconView        = m_viewMode == ViewMode::Icon ? static_cast<IconView*>(m_view.get()) : nullptr;
    reuseIconMeasurements = reuseIconMeasurements && iconView && iconView->canReuseMeasurements();

    const auto anchor        = std::exchange(m_preserveLayoutPosition, false) ? viewportAnchor() : ViewportAnchor{};
    const QSize previousSize = m_view->m_contentsSize;
    m_layingOutItems         = true;
    if(!reuseIconMeasurements) {
        clearViewItems();
    }

    if(reuseIconMeasurements) {
        iconView->doItemLayout(true);
    }
    else if(m_model && m_model->hasChildren(m_self->rootIndex())) {
        m_view->doItemLayout();
    }
    else {
        m_view->m_contentsSize = {};
    }

    m_self->QAbstractItemView::doItemsLayout();

    m_header->doItemsLayout();
    m_layingOutItems = false;

    restoreViewportAnchor(anchor);
    updateExpansionGeometry();

    if(previousSize != m_view->m_contentsSize) {
        Q_EMIT m_self->contentSizeChanged();
    }

    const QSize effectiveSize = m_view->effectiveIconSize();
    if(std::exchange(m_effectiveIconSize, effectiveSize) != effectiveSize) {
        Q_EMIT m_self->effectiveIconSizeChanged(effectiveSize);
    }
}

ViewportAnchor ExpandedTreeViewPrivate::viewportAnchor() const
{
    if(m_viewMode == ViewMode::Tree && m_self->verticalScrollMode() == QAbstractItemView::ScrollPerPixel) {
        const auto* bar = m_self->verticalScrollBar();
        if(bar->value() == 0 || itemCount() == 0) {
            return {};
        }

        int offset{0};
        const int first = m_view->firstVisibleItem(&offset);
        return {.index = modelIndex(first), .top = offset, .atBottom = bar->value() == bar->maximum()};
    }

    if(m_viewMode != ViewMode::Icon || itemCount() == 0) {
        return {};
    }

    const int scroll     = m_self->verticalScrollBar()->value();
    const auto isVisible = [this, scroll](const QRect& rect) {
        return rect.isValid() && rect.bottom() >= scroll && rect.top() < scroll + m_self->viewport()->height();
    };

    if(m_expansionWidget && m_expandedIndex.isValid() && isVisible(m_expansionRect)) {
        return {.index = m_expandedIndex, .top = m_expansionRect.top() - scroll, .expansion = true};
    }

    const QModelIndex current = m_self->currentIndex();
    const int currentItem     = viewIndex(current);
    if(currentItem >= 0 && isRowSelected(current) && isVisible(viewItem(currentItem).rect())) {
        return {.index = current, .top = viewItem(currentItem).y - scroll};
    }

    const auto visible = m_view->visibleIndexes(0);
    if(visible.isEmpty()) {
        return {};
    }

    QModelIndex anchor{visible.front()};
    for(const auto& index : visible) {
        if(isRowSelected(index)) {
            anchor = index;
            break;
        }
    }

    return {.index = anchor, .top = viewItem(viewIndex(anchor)).y - scroll};
}

void ExpandedTreeViewPrivate::restoreViewportAnchor(const ViewportAnchor& anchor) const
{
    const int item = viewIndex(anchor.index);
    if(item < 0) {
        return;
    }

    auto* bar = m_self->verticalScrollBar();
    if(m_viewMode == ViewMode::Tree) {
        bar->setValue(anchor.atBottom ? bar->maximum()
                                      : bar->value() + m_view->coordinateForItem(item).y() - anchor.top);
        return;
    }

    const int top = anchor.expansion && m_expandedIndex == anchor.index && m_expansionRect.isValid()
                      ? m_expansionRect.top()
                      : viewItem(item).y;
    bar->setValue(top - anchor.top);
}

ExpandedTreeViewItem ExpandedTreeViewPrivate::indexToListViewItem(const QModelIndex& index) const
{
    if(!index.isValid()) {
        return {};
    }

    return m_view->indexToViewItem(index);
}

int ExpandedTreeViewPrivate::viewIndex(const QModelIndex& index) const
{
    if(!index.isValid() || index.model() != m_model || itemCount() == 0) {
        return -1;
    }

    if(const auto item = m_viewIndexes.find(index.siblingAtColumn(0)); item != m_viewIndexes.end()) {
        return item->second;
    }

    if(m_rangeRowCount == 0) {
        return -1;
    }

    const auto parent = index.parent();
    int parentItem{-1};
    if(parent.isValid()) {
        const auto branch = m_viewIndexes.find(parent);
        if(branch == m_viewIndexes.end()) {
            return -1;
        }
        parentItem = branch->second;
    }

    int offset = parentItem + 1;
    if(const auto it = m_leafOffsets.find(parentItem); it != m_leafOffsets.end()) {
        const auto& offsets = it->second;
        const auto next     = std::ranges::upper_bound(offsets, index.row(), {}, &LeafOffset::row);
        if(next != offsets.begin()) {
            offset = std::prev(next)->offset;
        }
    }

    const int position = offset + index.row();
    return position < m_rangeRowCount && rowRange(position).parent == parentItem ? position : -1;
}

void ExpandedTreeViewPrivate::clearViewItems()
{
    stopBranchAnimation();
    m_rangeRowCount = 0;
    m_rowRanges.clear();
    m_leafOffsets.clear();
    m_viewIndexes.clear();
    m_viewItems.clear();
    if(m_view) {
        m_view->invalidate();
    }
}

void ExpandedTreeViewPrivate::reserveViewItems(int count)
{
    m_viewItems.reserve(count);
    m_viewIndexes.reserve(count);
}

ExpandedTreeViewItem& ExpandedTreeViewPrivate::appendViewItem(const QModelIndex& index)
{
    m_viewIndexes.insert_or_assign(index, itemCount());
    auto& item = m_viewItems.emplace_back();
    item.index = index;
    return item;
}

bool ExpandedTreeViewPrivate::appendTreeRows(const QModelIndex& parent, int first, int last)
{
    if(m_viewMode != ViewMode::Tree || itemCount() == 0 || m_model->rowCount(parent) != last + 1
       || m_expandedIndex.isValid()) {
        return false;
    }
    if(m_rangeRowCount > 0) {
        return static_cast<TreeView*>(m_view.get())->layoutRowRanges(parent, first);
    }

    // Flat appends leave existing indexes, measurements and row offsets intact
    if(parent != m_self->rootIndex() || first != itemCount() || !m_spans.empty()) {
        return false;
    }

    for(int row{first}; row <= last; ++row) {
        if(m_model->hasChildren(m_model->index(row, 0, parent))) {
            return false;
        }
    }

    const int columns                          = Utils::visibleSectionCount(m_header);
    mutableViewItem(first - 1).hasMoreSiblings = true;
    for(int row{first}; row <= last; ++row) {
        auto& item           = appendViewItem(m_model->index(row, 0, parent));
        item.columnCount     = columns;
        item.hasMoreSiblings = row < last;
    }

    return true;
}

bool ExpandedTreeViewPrivate::hasVisibleChildren(const QModelIndex& parent) const
{
    if(parent.flags() & Qt::ItemNeverHasChildren) {
        return false;
    }

    return m_model->hasChildren(parent);
}

bool ExpandedTreeViewPrivate::isIndexEnabled(const QModelIndex& index) const
{
    return m_model->flags(index) & Qt::ItemIsEnabled;
}

bool ExpandedTreeViewPrivate::isItemDisabled(int i) const
{
    if(i < 0 || i >= itemCount()) {
        return false;
    }

    return !isIndexEnabled(modelIndex(i));
}

bool ExpandedTreeViewPrivate::itemHasChildren(int i) const
{
    if(i < 0 || i >= itemCount()) {
        return false;
    }

    return viewItem(i).hasChildren;
}

bool ExpandedTreeViewPrivate::skipParent(int item) const
{
    return m_selectIgnoreParents && itemHasChildren(item)
        && (m_viewMode != ViewMode::Tree || !m_itemsExpandable || viewItem(item).expanded);
}

void ExpandedTreeViewPrivate::relayoutBranches(const QModelIndex& anchor)
{
    if(m_viewMode != ViewMode::Tree) {
        return;
    }

    layoutItems();

    QPersistentModelIndex savedAnchor{anchor};
    QRect anchorRect = m_self->visualRect(savedAnchor);
    if(!anchorRect.intersects(m_self->viewport()->rect())) {
        const auto visible = m_view->visibleIndexes(0);
        savedAnchor        = visible.isEmpty() ? QModelIndex{} : visible.front();
        anchorRect         = m_self->visualRect(savedAnchor);
    }

    const bool perItem = m_self->verticalScrollMode() == QAbstractItemView::ScrollPerItem;
    const int offset   = perItem ? viewIndex(savedAnchor) - m_self->verticalScrollBar()->value() : anchorRect.top();

    // Keep the current item visible without discarding selected descendants
    QModelIndex current = m_self->currentIndex();
    for(auto parent = current.parent(); parent.isValid() && parent != m_self->rootIndex(); parent = parent.parent()) {
        if(!m_self->isExpanded(parent)) {
            current = parent;
        }
    }
    if(current.isValid() && current != m_self->currentIndex()) {
        m_self->selectionModel()->setCurrentIndex(current, QItemSelectionModel::NoUpdate);
    }

    interruptDelayedItemsLayout();
    m_self->doItemsLayout();
    if(savedAnchor.isValid() && viewIndex(savedAnchor) >= 0) {
        auto* scroll = m_self->verticalScrollBar();
        scroll->setValue(perItem ? viewIndex(savedAnchor) - offset
                                 : scroll->value() + m_self->visualRect(savedAnchor).top() - offset);
    }

    m_self->viewport()->update();
}

std::optional<BranchAnimationData> ExpandedTreeViewPrivate::prepareBranchAnimation(const QModelIndex& index)
{
    if(!m_animated || m_viewMode != ViewMode::Tree || !m_self->isVisible() || !m_self->updatesEnabled()
       || m_self->state() != ExpandedTreeView::NoState
       || m_self->style()->styleHint(QStyle::SH_Widget_Animation_Duration, nullptr, m_self) <= 0) {
        return {};
    }

    // Live editors can't follow a transition rendered from row snapshots
    for(const auto* child : m_self->viewport()->children()) {
        if(const auto* widget = qobject_cast<const QWidget*>(child); widget && widget->isVisible()) {
            return {};
        }
    }

    const QRect row      = m_view->visualRect(index, RectRule::FullRow, false);
    const QRect viewport = m_self->viewport()->rect();
    if(!row.intersects(viewport) || row.bottom() + 1 >= viewport.height()) {
        return {};
    }

    BranchAnimationData data;
    data.index = index;
    data.rect  = viewport;
    data.rect.setTop(row.bottom() + 1);
    data.viewportSize = viewport.size();
    if(m_self->isExpanded(index)) {
        data.height = branchHeight(index, data.rect.height());
        if(data.height <= 0) {
            return {};
        }
        data.expandedRows = captureBranchRows(data.rect);
    }
    else {
        data.collapsedRows = captureBranchRows(data.rect);
    }
    return data;
}

int ExpandedTreeViewPrivate::branchHeight(const QModelIndex& index, int limit) const
{
    const int item = viewIndex(index);
    if(item < 0) {
        return 0;
    }

    int height{0};
    const int end = item + viewItem(item).childCount;
    for(int i{item + 1}; i <= end && height < limit; ++i) {
        height += m_view->itemHeight(i) + viewItem(i).padding;
    }
    return std::min(height, limit);
}

QPixmap ExpandedTreeViewPrivate::captureBranchRows(const QRect& rect) const
{
    const qreal dpr = m_self->devicePixelRatioF();
    QPixmap snapshot{rect.size() * dpr};
    if(snapshot.isNull()) {
        return {};
    }
    snapshot.setDevicePixelRatio(dpr);
    snapshot.fill(Qt::transparent);

    QPainter painter{&snapshot};
    painter.setLayoutDirection(m_self->layoutDirection());
    painter.translate(-rect.topLeft());
    m_view->drawView(&painter, QRegion{rect});
    return snapshot;
}

void ExpandedTreeViewPrivate::startBranchAnimation(BranchAnimationData data, bool expanding)
{
    layoutItems();
    if(!m_animated || m_viewMode != ViewMode::Tree || !data.index.isValid()
       || m_self->state() != ExpandedTreeView::NoState || m_self->isExpanded(data.index) != expanding
       || m_self->viewport()->height() != data.viewportSize.height()
       || m_view->visualRect(data.index, RectRule::FullRow, false).bottom() + 1 != data.rect.top()) {
        return;
    }

    // Showing a vertical scrollbar may change the width while the branch remains anchored
    data.rect.setWidth(m_self->viewport()->width());
    if(expanding) {
        data.height       = branchHeight(data.index, data.rect.height());
        data.expandedRows = captureBranchRows(data.rect);
    }
    else {
        data.collapsedRows = captureBranchRows(data.rect);
    }
    const int duration = m_self->style()->styleHint(QStyle::SH_Widget_Animation_Duration, nullptr, m_self);
    if(data.height <= 0 || data.expandedRows.isNull() || data.collapsedRows.isNull() || duration <= 0) {
        return;
    }

    const int height      = data.height;
    m_branchAnimationData = std::move(data);
    m_branchAnimation.setDuration(duration);
    m_branchAnimation.setEasingCurve(QEasingCurve::InOutQuad);
    m_branchAnimation.setStartValue(expanding ? 0 : height);
    m_branchAnimation.setEndValue(expanding ? height : 0);
    m_self->setState(ExpandedTreeView::AnimatingState);
    m_branchAnimation.start();
}

void ExpandedTreeViewPrivate::drawBranchAnimation(QPainter* painter) const
{
    const auto& data = *m_branchAnimationData;
    const int height = m_branchAnimation.currentValue().toInt();

    painter->save();
    painter->setClipRect(data.rect, Qt::IntersectClip);
    if(height > 0) {
        painter->save();
        painter->setClipRect(QRect{data.rect.topLeft(), QSize{data.rect.width(), height}}, Qt::IntersectClip);
        painter->drawPixmap(data.rect.topLeft() - QPoint{0, data.height - height}, data.expandedRows);
        painter->restore();
    }
    painter->drawPixmap(data.rect.topLeft() + QPoint{0, height}, data.collapsedRows);
    painter->restore();
}

void ExpandedTreeViewPrivate::stopBranchAnimation()
{
    if(!m_branchAnimationData) {
        return;
    }
    const QRect rect = m_branchAnimationData->rect;
    m_branchAnimation.stop();
    m_branchAnimationData.reset();
    if(m_self->state() == ExpandedTreeView::AnimatingState) {
        m_self->setState(ExpandedTreeView::NoState);
    }
    m_self->viewport()->update(rect);
}

void ExpandedTreeViewPrivate::invalidateHeightCache(int item)
{
    mutableViewItem(item).height = 0;
}

int ExpandedTreeViewPrivate::itemForHomeKey() const
{
    int index{0};
    const bool expandable = m_viewMode == ViewMode::Tree && m_itemsExpandable;
    while(index < itemCount() && (isItemDisabled(index) || (expandable ? skipParent(index) : itemHasChildren(index)))) {
        index++;
    }
    return index >= itemCount() ? 0 : index;
}

int ExpandedTreeViewPrivate::itemForEndKey() const
{
    int index = itemCount() - 1;
    while(isItemDisabled(index)) {
        index--;
    }
    return index == -1 ? itemCount() - 1 : index;
}

void ExpandedTreeViewPrivate::setHoverIndex(const QPersistentModelIndex& index)
{
    if(m_hoverIndex == index) {
        return;
    }

    auto* viewport = m_self->viewport();

    if(m_viewMode == ViewMode::CoverFlow) {
        m_hoverIndex = index;
        viewport->update();
        return;
    }

    const QRect oldHoverRect = m_viewMode == ViewMode::Icon
                                 ? m_self->iconItemPaintRect(m_hoverIndex)
                                 : m_view->visualRect(m_hoverIndex, RectRule::FullRow, false);
    const QRect newHoverRect = m_viewMode == ViewMode::Icon ? m_self->iconItemPaintRect(index)
                                                            : m_view->visualRect(index, RectRule::FullRow, false);

    viewport->update(QRect{0, newHoverRect.y(), viewport->width(), newHoverRect.height()});
    viewport->update(QRect{0, oldHoverRect.y(), viewport->width(), oldHoverRect.height()});

    m_hoverIndex = index;
}

int ExpandedTreeViewPrivate::firstVisibleColumn(const QModelIndex& parent) const
{
    if(!m_header) {
        return -1;
    }

    const int columnCount = m_model ? m_model->columnCount(parent) : 0;
    const int headerCount = std::min(m_header->count(), columnCount);

    for(int visual{0}; visual < headerCount; ++visual) {
        const int logical = m_header->logicalIndex(visual);
        if(logical >= 0 && logical < columnCount && !m_header->isSectionHidden(logical)) {
            return logical;
        }
    }

    return -1;
}

QModelIndex ExpandedTreeViewPrivate::iconItemIndex(const QModelIndex& index) const
{
    if(!isIndexValid(index)) {
        return {};
    }

    const QModelIndex parent = index.parent();
    const int columnCount    = m_model ? m_model->columnCount(parent) : 0;

    if(m_iconItemColumn >= 0 && m_iconItemColumn < columnCount) {
        return index.siblingAtColumn(m_iconItemColumn);
    }

    const int firstVisible = firstVisibleColumn(parent);
    if(firstVisible >= 0) {
        return index.siblingAtColumn(firstVisible);
    }

    return index.siblingAtColumn(0);
}

bool ExpandedTreeViewPrivate::isIndexDropEnabled(const QModelIndex& index) const
{
    return m_model->flags(index) & Qt::ItemIsDropEnabled;
}

bool ExpandedTreeViewPrivate::isRowSelected(const QModelIndex& index) const
{
    if(!index.isValid()) {
        return false;
    }

    const QModelIndex parent = index.parent();
    const int row            = index.row();

    const auto selection = m_self->selectionModel()->selection();
    return std::ranges::any_of(selection, [&](const auto& range) {
        return range.isValid() && range.parent() == parent && row >= range.top() && row <= range.bottom();
    });
}

QModelIndexList ExpandedTreeViewPrivate::selectedDraggableIndexes(bool fullRow) const
{
    QModelIndexList indexes;

    if(fullRow) {
        const auto selection = m_self->selectionModel()->selection();

        qsizetype indexCount{0};
        for(const QItemSelectionRange& range : selection) {
            if(range.isValid()) {
                indexCount += range.bottom() - range.top() + 1;
            }
        }
        indexes.reserve(indexCount);

        const bool mayOverlap = selection.size() > 1;
        std::unordered_set<QModelIndex, ModelIndexHash> seenIndexes;
        if(mayOverlap) {
            seenIndexes.reserve(indexCount);
        }

        for(const QItemSelectionRange& range : selection) {
            if(!range.isValid()) {
                continue;
            }

            const QModelIndex parent = range.parent();
            const int column         = std::max(0, firstVisibleColumn(parent));

            for(int row{range.top()}; row <= range.bottom(); ++row) {
                const QModelIndex index = m_model->index(row, column, parent);
                if(index.isValid() && (m_model->flags(index) & Qt::ItemIsDragEnabled)
                   && (!mayOverlap || seenIndexes.emplace(index).second)) {
                    indexes.append(index);
                }
            }
        }
    }
    else {
        const QModelIndexList visibleIndexes = m_view->visibleIndexes(0);
        indexes.reserve(visibleIndexes.size() * m_header->count());

        for(const QModelIndex& visibleIndex : visibleIndexes) {
            const QModelIndex parent = visibleIndex.parent();
            const int columnCount    = m_model->columnCount(parent);

            for(int column{0}; column < columnCount; ++column) {
                const QModelIndex index = visibleIndex.siblingAtColumn(column);
                if(!m_self->isIndexHidden(index) && m_self->selectionModel()->isSelected(index)
                   && (m_model->flags(index) & Qt::ItemIsDragEnabled)) {
                    indexes.append(index);
                }
            }
        }
    }

    return indexes;
}

bool ExpandedTreeViewPrivate::shouldAutoScroll() const
{
    const QRect area       = m_self->viewport()->rect();
    const int scrollMargin = m_self->autoScrollMargin();

    return (m_dragPos.y() - area.top() < scrollMargin) || (area.bottom() - m_dragPos.y() < scrollMargin)
        || (m_dragPos.x() - area.left() < scrollMargin) || (area.right() - m_dragPos.x() < scrollMargin);
}

void ExpandedTreeViewPrivate::startAutoScroll()
{
    m_autoScrollTimer.start(50, m_self);
    m_autoScrollCount = 0;
}

void ExpandedTreeViewPrivate::stopAutoScroll()
{
    m_autoScrollTimer.stop();
    m_autoScrollCount = 0;
}

void ExpandedTreeViewPrivate::doAutoScroll()
{
    QScrollBar* scroll = m_self->verticalScrollBar();

    if(m_autoScrollCount < scroll->pageStep()) {
        ++m_autoScrollCount;
    }

    const int value        = scroll->value();
    const QPoint pos       = m_dragPos;
    const QRect area       = m_self->viewport()->rect();
    const int scrollMargin = m_self->autoScrollMargin();

    if(pos.y() - area.top() < scrollMargin) {
        scroll->setValue(value - m_autoScrollCount);
    }
    else if(area.bottom() - pos.y() < scrollMargin) {
        scroll->setValue(value + m_autoScrollCount);
    }

    const bool verticalUnchanged = value == scroll->value();

    if(verticalUnchanged) {
        stopAutoScroll();
    }
    else {
        m_dropIndicatorRect = {};
        m_dropIndicatorPos  = ExpandedTreeView::OnViewport;
    }
}

QModelIndex ExpandedTreeViewPrivate::indexAtDropPosition(const QPoint& pos) const
{
    QModelIndex index = m_self->findIndexAt(pos, true);
    if(index.isValid() || m_viewMode != ViewMode::Icon || itemCount() == 0) {
        return index;
    }

    layoutItems();

    qint64 nearestDistance               = std::numeric_limits<qint64>::max();
    const QModelIndexList visibleIndexes = m_view->visibleIndexes(0);
    for(const QModelIndex& visibleIndex : visibleIndexes) {
        const QRect rect = m_view->visualRect(visibleIndex, RectRule::FullRow, false);
        if(!rect.isValid()) {
            continue;
        }

        const int dx          = std::max({rect.left() - pos.x(), 0, pos.x() - rect.right()});
        const int dy          = std::max({rect.top() - pos.y(), 0, pos.y() - rect.bottom()});
        const qint64 distance = (static_cast<qint64>(dx) * dx) + (static_cast<qint64>(dy) * dy);
        if(distance < nearestDistance) {
            nearestDistance = distance;
            index           = iconItemIndex(visibleIndex);
        }
    }

    return index;
}

bool ExpandedTreeViewPrivate::dropOn(QDropEvent* event, int& dropRow, int& dropCol, QModelIndex& dropIndex)
{
    if(event->isAccepted()) {
        return false;
    }

    QModelIndex index{dropIndex};
    const QPoint pos = event->position().toPoint();

    if(!(m_model->supportedDropActions() & event->dropAction())) {
        return false;
    }

    int row{-1};
    int col{-1};

    if(index.isValid()) {
        m_dropIndicatorPos = m_self->dropPosition(pos, m_view->visualRect(index, RectRule::FullRow, false), index);
        switch(m_dropIndicatorPos) {
            case ExpandedTreeView::AboveItem:
                row   = index.row();
                col   = index.column();
                index = index.parent();
                break;
            case ExpandedTreeView::BelowItem:
                row   = index.row() + 1;
                col   = index.column();
                index = index.parent();
                break;
            case ExpandedTreeView::OnItem:
            case ExpandedTreeView::OnViewport:
                break;
        }
    }
    else {
        m_dropIndicatorPos = ExpandedTreeView::OnViewport;
        row                = m_model->rowCount({});
    }

    dropIndex = index;
    dropRow   = row;
    dropCol   = col;

    return true;
}

std::vector<std::pair<int, int>> ExpandedTreeViewPrivate::columnRanges(const QModelIndex& topIndex,
                                                                       const QModelIndex& bottomIndex) const
{
    const int topVisual    = m_header->visualIndex(topIndex.column());
    const int bottomVisual = m_header->visualIndex(bottomIndex.column());

    const int start = qMin(topVisual, bottomVisual);
    const int end   = qMax(topVisual, bottomVisual);

    std::vector<int> logicalIndexes;

    for(int c{start}; c <= end; c++) {
        const int logical = m_header->logicalIndex(c);
        if(!m_header->isSectionHidden(logical)) {
            logicalIndexes.emplace_back(logical);
        }
    }
    std::ranges::sort(logicalIndexes);

    std::vector<std::pair<int, int>> ret;
    std::pair<int, int> current{-2, -2};
    const auto count = static_cast<int>(logicalIndexes.size());

    for(int i{0}; i < count; ++i) {
        const int logicalColumn = logicalIndexes.at(i);
        if(current.second + 1 != logicalColumn) {
            if(current.first != -2) {
                ret.emplace_back(current);
            }
            current.first = current.second = logicalColumn;
        }
        else {
            current.second++;
        }
    }

    if(current.first != -2) {
        ret.emplace_back(current);
    }

    return ret;
}

std::vector<QRect> ExpandedTreeViewPrivate::rectsToPaint(const QModelIndex& index, const QStyleOptionViewItem& option,
                                                         int y) const
{
    std::vector<QRect> rects;

    QRect currRect{0, y, 0, option.rect.height()};

    const int offset = m_header->offset();
    const int count  = m_header->count();
    const int first  = Utils::firstVisualIndex(m_header);

    int level{0};
    if(const int viewIdx = viewIndex(index); viewIdx >= 0) {
        level = viewItem(viewIdx).level;
    }

    for(int section{0}; section < count; ++section) {
        const int logical = m_header->logicalIndex(section);
        int position      = m_header->sectionPosition(logical) - offset;

        if(m_header->isSectionHidden(logical)) {
            continue;
        }

        int indent{0};
        if(section == first) {
            indent = level * m_indent;
            position += indent;
        }

        if(m_self->isSpanning(logical)) {
            if(currRect.width() > 0) {
                rects.emplace_back(currRect);
            }
            currRect.setWidth(0);
        }
        else {
            if(currRect.width() == 0) {
                currRect.setX(position);
            }
            currRect.setWidth(position + m_header->sectionSize(logical) - currRect.x());
        }
    }

    if(currRect.width() > 0) {
        rects.emplace_back(currRect);
    }

    return rects;
}

QMargins ExpandedTreeViewPrivate::iconGridMargins() const
{
    if(m_iconGridMargins) {
        return *m_iconGridMargins;
    }
    return m_captionDisplay == CaptionDisplay::Right
             ? QMargins{}
             : QMargins{MinItemSpacing, MinItemSpacing, MinItemSpacing, MinItemSpacing};
}

void ExpandedTreeViewPrivate::updateExpansionGeometry()
{
    if(!m_expansionWidget || m_layingOutItems) {
        return;
    }

    const bool animating = m_expansionAnimationHeight >= 0;
    const auto index     = animating ? m_expansionAnimationIndex : m_expandedIndex;
    const bool expanded  = m_viewMode == ViewMode::Icon && index.isValid() && m_expansionRect.isValid();
    if(expanded) {
        m_expansionWidget->setProperty("expansionAbove", m_expansionAbove);
        if(const int item = viewIndex(index); item >= 0) {
            const QRect anchor = m_view->mapToViewport(viewItem(item).rect());
            m_expansionWidget->setProperty("expansionAnchor", anchor.center().x() - m_expansionRect.left());
        }
        if(!animating) {
            m_expansionWidget->setGeometry(m_expansionRect.translated(0, -m_self->verticalScrollBar()->value()));
            m_expansionWidget->update();
            m_expansionWidget->raise();
        }
    }

    m_expansionWidget->setVisible(expanded && !animating);
}

void ExpandedTreeViewPrivate::updateExpansionAnimation(const QVariant& value)
{
    if(!m_expansionAnimationIndex.isValid()) {
        stopExpansionAnimation();
        m_self->refreshExpansion();
        return;
    }

    const QModelIndex anchorIndex = m_expandedIndex.isValid() ? m_expandedIndex : m_expansionAnimationIndex;
    const QRect anchor            = m_self->visualRect(anchorIndex);

    if(m_expansionAnimationNextIndex.isValid() && !m_expansionSnapshot.isNull()
       && m_expansionAnimation.currentTime() >= m_expansionAnimation.duration() / 2) {
        m_expansionAnimationIndex = m_expansionAnimationNextIndex;
        m_expansionAnimationAbove = m_expansionAbove;
    }

    m_expansionAnimationHeight = value.toInt();
    m_self->refreshExpansion();

    auto* bar = m_self->verticalScrollBar();
    if(anchor.isValid()) {
        const QRect updated = m_self->visualRect(anchorIndex);
        const int scroll    = bar->value() + updated.top() - anchor.top() + m_expansionAnimationScrollRemainder;
        bar->setValue(scroll);
        m_expansionAnimationScrollRemainder = scroll - bar->value();
    }

    if(m_expandedIndex.isValid() && !m_expansionSnapshot.isNull()) {
        // Artwork and prepared backgrounds can arrive after the opening animation starts
        auto snapshot = captureExpansion();
        if(snapshot.isNull()) {
            stopExpansionAnimation();
            m_self->refreshExpansion();
            return;
        }
        m_expansionSnapshot = std::move(snapshot);
        const QRect icon    = m_self->visualRect(m_expandedIndex);
        const int topMargin = m_self->iconScrollTopMargin(m_expandedIndex);
        int scroll          = 0;
        if(m_expansionAnimationIndex == m_expandedIndex) {
            scroll = m_expansionAbove
                       ? std::clamp(m_expansionRect.top() - bar->value(),
                                    -std::max(0, m_self->viewport()->height() - icon.bottom() - 1 - topMargin), 0)
                       : std::clamp(m_expansionRect.bottom() + 1 - bar->value() - m_self->viewport()->height(), 0,
                                    std::max(0, icon.top() - topMargin));
        }
        bar->setValue(bar->value() + scroll);
    }
    else {
        bar->setValue(
            std::min(bar->value(), std::max(0, m_view->m_contentsSize.height() - m_self->viewport()->height())));
    }
}

QPixmap ExpandedTreeViewPrivate::captureExpansion() const
{
    const QSize size = m_expansionWidget->size();
    if(size.isEmpty() || size.width() > m_self->viewport()->width() || size.height() > m_self->viewport()->height()) {
        // A full snapshot in this case with offscreen rows could allocate a significant amount of memory
        return {};
    }

    const qreal dpr = m_expansionWidget->devicePixelRatioF();
    QPixmap snapshot{size * dpr};
    if(snapshot.isNull()) {
        return {};
    }

    snapshot.setDevicePixelRatio(dpr);
    snapshot.fill(Qt::transparent);
    m_expansionWidget->render(&snapshot, {}, {}, QWidget::DrawChildren);
    return snapshot;
}

const QPixmap& ExpandedTreeViewPrivate::animationSnapshot() const
{
    return m_expansionAnimationNextIndex.isValid() && m_expansionAnimationIndex != m_expansionAnimationNextIndex
             ? m_expansionPreviousSnapshot
             : m_expansionSnapshot;
}

void ExpandedTreeViewPrivate::stopExpansionAnimation()
{
    m_expansionAnimation.stop();
    m_expansionAnimationIndex           = QModelIndex{};
    m_expansionAnimationNextIndex       = QModelIndex{};
    m_expansionSnapshot                 = {};
    m_expansionPreviousSnapshot         = {};
    m_expansionAnimationHeight          = -1;
    m_expansionAnimationScrollRemainder = 0;
}

void CoverFlowSettings::normalise()
{
    style              = coverStyleFromInt(static_cast<int>(style));
    sideArtworkTilt    = std::clamp(sideArtworkTilt, -85, 85);
    centreSpacing      = std::clamp(centreSpacing, 20, 200);
    sideSpacing        = std::clamp(sideSpacing, 0, 100);
    itemsPerSide       = std::clamp(itemsPerSide, 0, 20);
    sizeProgression    = std::clamp(sizeProgression, 20, 100);
    minArtworkSize     = std::clamp(minArtworkSize, 0, 100);
    perspective        = std::clamp(perspective, 0, 200);
    backgroundBlending = std::clamp(backgroundBlending, 0, 100);
    reflectionHeight   = std::clamp(reflectionHeight, 0, 100);
    reflectionOpacity  = std::clamp(reflectionOpacity, 0, 100);
    reflectionGap      = std::clamp(reflectionGap, 0, 100);
    labelSpacing       = std::clamp(labelSpacing, 0, 100);
    animationDuration  = std::clamp(animationDuration, 0, 500);
    scrollSensitivity  = std::clamp(scrollSensitivity, 10, 500);
    frameWidth         = std::clamp(frameWidth, 0, 20);
    if(labelsOnArtwork) {
        labelsAboveArtwork = false;
    }
}

QJsonObject CoverFlowSettings::toJson() const
{
    return {
        {"Style"_L1, static_cast<int>(style)},
        {"AutoFitArtwork"_L1, autoFitArtwork},
        {"SideArtworkTilt"_L1, sideArtworkTilt},
        {"CentreSpacing"_L1, centreSpacing},
        {"SideSpacing"_L1, sideSpacing},
        {"ItemsPerSide"_L1, itemsPerSide},
        {"SizeProgression"_L1, sizeProgression},
        {"MinimumArtworkSize"_L1, minArtworkSize},
        {"Perspective"_L1, perspective},
        {"BackgroundBlending"_L1, backgroundBlending},
        {"ShowReflection"_L1, showReflection},
        {"ReflectionHeight"_L1, reflectionHeight},
        {"ReflectionOpacity"_L1, reflectionOpacity},
        {"ReflectionGap"_L1, reflectionGap},
        {"ShowLabels"_L1, showLabels},
        {"LabelsAboveArtwork"_L1, labelsAboveArtwork},
        {"LabelsOnArtwork"_L1, labelsOnArtwork},
        {"OverlayLabelsOnReflections"_L1, overlayLabelsOnReflections},
        {"LabelSpacing"_L1, labelSpacing},
        {"AnimateScrolling"_L1, animateScrolling},
        {"AnimationDuration"_L1, animationDuration},
        {"ScrollSensitivity"_L1, scrollSensitivity},
        {"FrameWidth"_L1, frameWidth},
    };
}

void CoverFlowSettings::load(const QJsonObject& object)
{
    style                      = coverStyleFromInt(object.value("Style"_L1).toInt(static_cast<int>(style)));
    autoFitArtwork             = object.value("AutoFitArtwork"_L1).toBool(autoFitArtwork);
    sideArtworkTilt            = object.value("SideArtworkTilt"_L1).toInt(sideArtworkTilt);
    centreSpacing              = object.value("CentreSpacing"_L1).toInt(centreSpacing);
    sideSpacing                = object.value("SideSpacing"_L1).toInt(sideSpacing);
    itemsPerSide               = object.value("ItemsPerSide"_L1).toInt(itemsPerSide);
    sizeProgression            = object.value("SizeProgression"_L1).toInt(sizeProgression);
    minArtworkSize             = object.value("MinimumArtworkSize"_L1).toInt(minArtworkSize);
    perspective                = object.value("Perspective"_L1).toInt(perspective);
    backgroundBlending         = object.value("BackgroundBlending"_L1).toInt(backgroundBlending);
    showReflection             = object.value("ShowReflection"_L1).toBool(showReflection);
    reflectionHeight           = object.value("ReflectionHeight"_L1).toInt(reflectionHeight);
    reflectionOpacity          = object.value("ReflectionOpacity"_L1).toInt(reflectionOpacity);
    reflectionGap              = object.value("ReflectionGap"_L1).toInt(reflectionGap);
    showLabels                 = object.value("ShowLabels"_L1).toBool(showLabels);
    labelsAboveArtwork         = object.value("LabelsAboveArtwork"_L1).toBool(labelsAboveArtwork);
    labelsOnArtwork            = object.value("LabelsOnArtwork"_L1).toBool(labelsOnArtwork);
    overlayLabelsOnReflections = object.value("OverlayLabelsOnReflections"_L1).toBool(overlayLabelsOnReflections);
    labelSpacing               = object.value("LabelSpacing"_L1).toInt(labelSpacing);
    animateScrolling           = object.value("AnimateScrolling"_L1).toBool(animateScrolling);
    animationDuration          = object.value("AnimationDuration"_L1).toInt(animationDuration);
    scrollSensitivity          = object.value("ScrollSensitivity"_L1).toInt(scrollSensitivity);
    frameWidth                 = object.value("FrameWidth"_L1).toInt(frameWidth);
    normalise();
}

ExpandedTreeView::ExpandedTreeView(QWidget* parent)
    : QAbstractItemView{parent}
    , p{std::make_unique<ExpandedTreeViewPrivate>(this)}
{
    setObjectName(u"ExpandedTreeView"_s);

    viewport()->setAttribute(Qt::WA_Hover, true);

    p->setHeader(p->m_header);
    setViewMode(ViewMode::Tree);

    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
}

ExpandedTreeView::~ExpandedTreeView()
{
    p->stopBranchAnimation();
    p->m_autoScrollTimer.stop();
    p->m_delayedLayout.stop();
}

QHeaderView* ExpandedTreeView::header() const
{
    return p->m_header;
}

void ExpandedTreeView::setHeader(QHeaderView* header)
{
    if(p->m_header == header) {
        return;
    }

    if(p->m_header && p->m_header->parent() == this) {
        delete p->m_header;
    }

    p->setHeader(header);
}

bool ExpandedTreeView::isHeaderHidden() const
{
    return p->m_header->isHidden();
}

void ExpandedTreeView::setHeaderHidden(bool hide)
{
    if(p->m_header->isHidden() == hide) {
        return;
    }

    p->m_header->setHidden(hide);
    updateGeometries();
    viewport()->update();
}

void ExpandedTreeView::setModel(QAbstractItemModel* model)
{
    if(!model || p->m_model == model) {
        return;
    }

    if(p->m_model) {
        QObject::disconnect(p->m_model, nullptr, this, nullptr);
    }

    p->clearViewItems();
    p->m_updatingGeometry = true;
    p->m_header->setModel(model);
    p->m_updatingGeometry = false;
    p->m_model            = model;
    QAbstractItemView::setModel(model);

    QObject::disconnect(p->m_model, &QAbstractItemModel::rowsRemoved, this, nullptr);
    // Do header layout after the tree
    QObject::disconnect(p->m_model, &QAbstractItemModel::layoutChanged, p->m_header, nullptr);

    QObject::connect(p->m_model, &QAbstractItemModel::modelAboutToBeReset, this, [this] {
        p->interruptDelayedItemsLayout();
        p->clearViewItems();
    });
    QObject::connect(p->m_model, &QAbstractItemModel::rowsRemoved, this, &ExpandedTreeView::rowsRemoved);

    if(p->m_sortingEnabled) {
        sortByColumn(p->m_header->sortIndicatorSection(), p->m_header->sortIndicatorOrder());
    }
}

bool ExpandedTreeView::isSortingEnabled() const
{
    return p->m_sortingEnabled;
}

void ExpandedTreeView::setSortingEnabled(bool enabled)
{
    if(std::exchange(p->m_sortingEnabled, enabled) == enabled) {
        return;
    }

    p->m_header->setSectionsClickable(enabled);
    p->m_header->setSortIndicatorShown(enabled);

    if(enabled) {
        sortByColumn(p->m_header->sortIndicatorSection(), p->m_header->sortIndicatorOrder());
    }
}

void ExpandedTreeView::sortByColumn(int column, Qt::SortOrder order)
{
    p->m_header->setSortIndicator(column, order);

    if(p->m_sortingEnabled && p->m_model && column >= 0) {
        p->m_model->sort(column, order);
    }
}

bool ExpandedTreeView::isSpanning(int column) const
{
    return p->m_spans.contains(column);
}

void ExpandedTreeView::setSpan(int column, bool span)
{
    const bool changed = span ? p->m_spans.emplace(column).second : p->m_spans.erase(column) > 0;
    if(changed && p->m_rangeRowCount > 0) {
        p->doDelayedItemsLayout();
    }
}

bool ExpandedTreeView::extendSpansIntoParents() const
{
    return p->m_extendSpansIntoParents;
}

void ExpandedTreeView::setExtendSpansIntoParents(bool enabled)
{
    if(std::exchange(p->m_extendSpansIntoParents, enabled) != enabled) {
        viewport()->update();
    }
}

ExpandedTreeView::ViewMode ExpandedTreeView::viewMode() const
{
    return p->m_viewMode;
}

void ExpandedTreeView::setViewMode(ViewMode mode)
{
    if(p->m_view && p->m_viewMode == mode) {
        return;
    }

    p->clearSelectionRubberBand();
    p->stopExpansionAnimation();
    p->interruptDelayedItemsLayout();
    p->clearViewItems();
    p->m_viewMode      = mode;
    p->m_expansionRect = {};
    p->updateExpansionGeometry();

    p->m_view.reset();

    if(mode == ViewMode::Tree) {
        p->m_view = std::make_unique<TreeView>(this, p.get());
    }
    else if(mode == ViewMode::Icon) {
        p->m_view = std::make_unique<IconView>(this, p.get());
    }
    else if(mode == ViewMode::CoverFlow) {
        p->m_view = std::make_unique<CoverFlowView>(this, p.get());
    }
    else {
        p->m_view = std::make_unique<FlowView>(this, p.get());
        setVerticalScrollMode(ScrollPerPixel);
    }

    p->doDelayedItemsLayout();

    Q_EMIT viewModeChanged(mode);
}

CoverFlowSettings ExpandedTreeView::coverFlowSettings() const
{
    return p->m_coverFlow;
}

void ExpandedTreeView::setCoverFlowSettings(const CoverFlowSettings& settings)
{
    auto validated{settings};
    validated.normalise();

    if(std::exchange(p->m_coverFlow, validated) == validated) {
        return;
    }

    if(p->m_viewMode == ViewMode::CoverFlow) {
        p->doDelayedItemsLayout();
        viewport()->update();
    }
}

void ExpandedTreeView::setFlowColumnGap(int gap)
{
    gap = std::max(0, gap);
    if(std::exchange(p->m_flowColumnGap, gap) != gap && p->m_viewMode == ViewMode::Flow) {
        p->m_view->invalidate();
        p->doDelayedItemsLayout();
    }
}

void ExpandedTreeView::setFlowMinimumRows(int rows)
{
    rows = std::max(1, rows);
    if(std::exchange(p->m_flowMinimumRows, rows) != rows && p->m_viewMode == ViewMode::Flow) {
        p->m_view->invalidate();
        p->doDelayedItemsLayout();
    }
}

void ExpandedTreeView::setFlowMaximumColumns(int columns)
{
    columns = std::max(0, columns);
    if(std::exchange(p->m_flowMaximumColumns, columns) != columns && p->m_viewMode == ViewMode::Flow) {
        p->m_view->invalidate();
        p->doDelayedItemsLayout();
    }
}

void ExpandedTreeView::setFlowMinimumColumnWidth(int width)
{
    width = std::max(0, width);
    if(std::exchange(p->m_flowMinimumColumnWidth, width) != width && p->m_viewMode == ViewMode::Flow) {
        p->m_view->invalidate();
        p->doDelayedItemsLayout();
    }
}

void ExpandedTreeView::setFlowStretchColumns(bool stretch)
{
    if(std::exchange(p->m_flowStretchColumns, stretch) != stretch && p->m_viewMode == ViewMode::Flow) {
        p->m_view->invalidate();
        p->doDelayedItemsLayout();
    }
}

QSize ExpandedTreeView::contentSizeForWidth(int width) const
{
    return p->m_view->contentSizeForWidth(std::max(1, width));
}

ExpandedTreeView::CaptionDisplay ExpandedTreeView::captionDisplay() const
{
    return p->m_captionDisplay;
}

void ExpandedTreeView::setCaptionDisplay(CaptionDisplay display)
{
    if(std::exchange(p->m_captionDisplay, display) == display) {
        return;
    }

    p->doDelayedItemsLayout();
    viewport()->update();
}

bool ExpandedTreeView::overlayCaptionsOnInteraction() const
{
    return p->m_overlayCaptionsOnInteraction;
}

void ExpandedTreeView::setOverlayCaptionsOnInteraction(bool enabled)
{
    if(std::exchange(p->m_overlayCaptionsOnInteraction, enabled) != enabled) {
        viewport()->update();
    }
}

int ExpandedTreeView::iconItemColumn() const
{
    return p->m_iconItemColumn;
}

void ExpandedTreeView::setIconItemColumn(int column)
{
    if(p->m_iconItemColumn == column) {
        return;
    }

    p->m_iconItemColumn = column;
    p->doDelayedItemsLayout();
    viewport()->update();
}

bool ExpandedTreeView::uniformRowHeights() const
{
    return p->m_uniformRowHeights;
}

void ExpandedTreeView::setUniformRowHeights(bool enabled)
{
    if(std::exchange(p->m_uniformRowHeights, enabled) != enabled) {
        p->doDelayedItemsLayout();
        viewport()->update();
    }
}

bool ExpandedTreeView::wordWrap() const
{
    return p->m_wordWrap;
}

void ExpandedTreeView::setWordWrap(bool enabled)
{
    if(std::exchange(p->m_wordWrap, enabled) != enabled) {
        p->doDelayedItemsLayout();
    }
}

int ExpandedTreeView::uniformHeightRole() const
{
    return p->m_uniformHeightRole;
}

void ExpandedTreeView::setUniformHeightRole(int role)
{
    if(std::exchange(p->m_uniformHeightRole, role) != role && p->m_rangeRowCount > 0) {
        p->doDelayedItemsLayout();
    }
}

bool ExpandedTreeView::selectIgnoreParents() const
{
    return p->m_selectIgnoreParents;
}

void ExpandedTreeView::setSelectIgnoreParents(bool enabled)
{
    p->m_selectIgnoreParents = enabled;
}

int ExpandedTreeView::indentation() const
{
    return p->m_indent;
}

void ExpandedTreeView::setIndentation(int indent)
{
    if(std::exchange(p->m_indent, indent) != indent) {
        viewport()->update();
    }
}

void ExpandedTreeView::resetIndentation()
{
    p->m_indent = 0;
}

bool ExpandedTreeView::itemsExpandable() const
{
    return p->m_itemsExpandable;
}

void ExpandedTreeView::setItemsExpandable(bool enabled)
{
    if(std::exchange(p->m_itemsExpandable, enabled) != enabled && p->m_viewMode == ViewMode::Tree) {
        p->doDelayedItemsLayout();
        viewport()->update();
    }
}

bool ExpandedTreeView::isAnimated() const
{
    return p->m_animated;
}

void ExpandedTreeView::setAnimated(bool enabled)
{
    p->m_animated = enabled;
    if(!enabled) {
        p->stopBranchAnimation();
    }
}

bool ExpandedTreeView::defaultExpanded() const
{
    return p->m_defaultExpanded;
}

void ExpandedTreeView::setDefaultExpanded(bool expanded)
{
    if(std::exchange(p->m_defaultExpanded, expanded) == expanded) {
        return;
    }
    p->m_expansionOverrides.clear();
    p->relayoutBranches({});
}

bool ExpandedTreeView::isExpanded(const QModelIndex& index) const
{
    return p->isIndexValid(index) && p->hasVisibleChildren(index.siblingAtColumn(0))
        && (p->m_expansionOverrides.empty()
                ? p->m_defaultExpanded
                : p->m_defaultExpanded != p->m_expansionOverrides.contains(index.siblingAtColumn(0)));
}

void ExpandedTreeView::setExpanded(const QModelIndex& index, bool expanded)
{
    if(!p->isIndexValid(index) || index == rootIndex()) {
        return;
    }

    const QPersistentModelIndex branch{index.siblingAtColumn(0)};
    if(!p->hasVisibleChildren(branch) || isExpanded(branch) == expanded) {
        return;
    }

    p->stopBranchAnimation();
    p->layoutItems();

    auto animation = p->prepareBranchAnimation(branch);
    if(expanded == p->m_defaultExpanded) {
        p->m_expansionOverrides.erase(branch);
    }
    else {
        p->m_expansionOverrides.insert(branch);
    }

    p->relayoutBranches(branch);

    if(expanded) {
        Q_EMIT this->expanded(branch);
    }
    else {
        Q_EMIT collapsed(branch);
    }

    if(animation && branch.isValid()) {
        p->startBranchAnimation(std::move(*animation), expanded);
    }
}

void ExpandedTreeView::expand(const QModelIndex& index)
{
    setExpanded(index, true);
}

void ExpandedTreeView::collapse(const QModelIndex& index)
{
    setExpanded(index, false);
}

void ExpandedTreeView::expandAll()
{
    p->stopBranchAnimation();

    if(!p->m_defaultExpanded) {
        if(!model()) {
            return;
        }

        p->layoutItems();

        std::vector<QPersistentModelIndex> changed;
        std::vector<QPersistentModelIndex> parents{rootIndex()};
        while(!parents.empty()) {
            const QModelIndex parent = parents.back();
            parents.pop_back();

            int previousCount{-1};
            while(model()->canFetchMore(parent) && model()->rowCount(parent) != previousCount) {
                previousCount = model()->rowCount(parent);
                model()->fetchMore(parent);
            }

            const int count = model()->rowCount(parent);
            for(int row{0}; row < count; ++row) {
                const auto index = model()->index(row, 0, parent);
                if(p->hasVisibleChildren(index)) {
                    parents.emplace_back(index);
                    if(p->m_expansionOverrides.emplace(index).second) {
                        changed.emplace_back(index);
                    }
                }
            }
        }

        p->relayoutBranches({});

        for(const auto& index : changed) {
            if(index.isValid()) {
                Q_EMIT expanded(index);
            }
        }
        return;
    }

    if(p->m_expansionOverrides.empty()) {
        return;
    }

    p->layoutItems();

    const auto collapsedIndexes = std::exchange(p->m_expansionOverrides, {});
    p->relayoutBranches({});
    for(const auto& index : collapsedIndexes) {
        if(index.isValid()) {
            Q_EMIT expanded(index);
        }
    }
}

void ExpandedTreeView::collapseAll()
{
    p->stopBranchAnimation();
    if(!model()) {
        return;
    }

    std::vector<QPersistentModelIndex> changed;
    std::vector parents{rootIndex()};
    while(!parents.empty()) {
        const auto parent = parents.back();
        parents.pop_back();

        const int rows = model()->rowCount(parent);
        for(int row{0}; row < rows; ++row) {
            const auto index = model()->index(row, 0, parent);
            if(p->hasVisibleChildren(index)) {
                parents.push_back(index);
                const bool wasExpanded = isExpanded(index);
                if(p->m_defaultExpanded) {
                    p->m_expansionOverrides.emplace(index);
                }
                else {
                    p->m_expansionOverrides.erase(index);
                }

                if(wasExpanded) {
                    changed.emplace_back(index);
                }
            }
        }
    }

    if(!changed.empty()) {
        p->relayoutBranches({});
        for(const auto& index : changed) {
            if(index.isValid()) {
                Q_EMIT collapsed(index);
            }
        }
    }
}

bool ExpandedTreeView::delegateDrawsItemPanel() const
{
    return p->m_delegateDrawsItemPanel;
}

void ExpandedTreeView::setDelegateDrawsItemPanel(bool enabled)
{
    if(std::exchange(p->m_delegateDrawsItemPanel, enabled) != enabled && p->m_viewMode == ViewMode::Tree) {
        p->stopBranchAnimation();
        viewport()->update();
    }
}

bool ExpandedTreeView::alternateRowsByVisualIndex() const
{
    return p->m_alternateRowsByVisualIndex;
}

void ExpandedTreeView::setAlternateRowsByVisualIndex(bool enabled)
{
    if(std::exchange(p->m_alternateRowsByVisualIndex, enabled) != enabled && p->m_viewMode == ViewMode::Tree) {
        p->stopBranchAnimation();
        viewport()->update();
    }
}

bool ExpandedTreeView::selectChildrenOnParentClick() const
{
    return p->m_selectChildrenOnParentClick;
}

void ExpandedTreeView::setSelectChildrenOnParentClick(bool enabled)
{
    p->m_selectChildrenOnParentClick = enabled;
}

bool ExpandedTreeView::selectBeforeDrag() const
{
    return p->m_selectBeforeDrag;
}

void ExpandedTreeView::setSelectBeforeDrag(bool enabled)
{
    p->m_selectBeforeDrag = enabled;
}

bool ExpandedTreeView::selectionRubberBandEnabled() const
{
    return p->m_selectionRubberBandEnabled;
}

void ExpandedTreeView::setSelectionRubberBandEnabled(bool enabled)
{
    p->m_selectionRubberBandEnabled = enabled;
    if(!enabled) {
        p->clearSelectionRubberBand();
    }
}

int ExpandedTreeView::iconHorizontalGap() const
{
    return p->m_iconHorizontalGap;
}

void ExpandedTreeView::setIconHorizontalGap(int gap)
{
    gap = std::max(gap, -1);

    if(std::exchange(p->m_iconHorizontalGap, gap) == gap) {
        return;
    }

    p->doDelayedItemsLayout();
    viewport()->update();
}

int ExpandedTreeView::iconVerticalGap() const
{
    return p->m_iconVerticalGap;
}

void ExpandedTreeView::setIconVerticalGap(int gap)
{
    gap = std::max(gap, 0);

    if(std::exchange(p->m_iconVerticalGap, gap) == gap) {
        return;
    }

    p->doDelayedItemsLayout();
    viewport()->update();
}

QRect ExpandedTreeView::iconItemPaintRect(const QModelIndex& index) const
{
    p->layoutItems();
    return p->m_view->itemPaintRect(index);
}

int ExpandedTreeView::iconScrollTopMargin(const QModelIndex& index) const
{
    if(p->m_viewMode != ViewMode::Icon || !p->isIndexValid(index)) {
        return 0;
    }

    p->layoutItems();
    const int item = p->viewIndex(index);
    if(item < 0) {
        return 0;
    }

    return p->viewItem(item).y == p->viewItem(0).y ? p->iconGridMargins().top() : p->m_view->spacing();
}

void ExpandedTreeView::setIconGridMargins(const QMargins& margins)
{
    const QMargins clamped{std::clamp(margins.left(), 0, 999), std::clamp(margins.top(), 0, 999),
                           std::clamp(margins.right(), 0, 999), std::clamp(margins.bottom(), 0, 999)};
    if(p->m_iconGridMargins == clamped) {
        return;
    }

    p->stopExpansionAnimation();
    p->m_iconGridMargins = clamped;
    p->doDelayedItemsLayout();
    viewport()->update();
}

void ExpandedTreeView::resetIconGridMargins()
{
    if(!p->m_iconGridMargins) {
        return;
    }

    p->stopExpansionAnimation();
    p->m_iconGridMargins.reset();
    p->doDelayedItemsLayout();
    viewport()->update();
}

int ExpandedTreeView::iconItemCornerRadius() const
{
    const auto& margins = p->m_iconItemArtworkMargins;
    switch(p->m_captionDisplay) {
        case CaptionDisplay::Bottom:
            if(margins.top() != 0 || margins.left() != 0 || margins.right() != 0) {
                return 0;
            }
            break;
        case CaptionDisplay::Right:
            if(margins.top() != 0 || margins.bottom() != 0
               || (layoutDirection() == Qt::RightToLeft ? margins.right() : margins.left()) != 0) {
                return 0;
            }
            break;
        case CaptionDisplay::Overlay:
        case CaptionDisplay::None:
            if(!margins.isNull()) {
                return 0;
            }
            break;
    }
    return p->m_iconItemCornerRadius;
}

void ExpandedTreeView::setIconItemCornerRadius(int radius)
{
    setIconItemCornerRadius(radius, {});
}

void ExpandedTreeView::setIconItemCornerRadius(int radius, const QMargins& artworkMargins)
{
    radius = std::clamp(radius, 0, 100);
    if(p->m_iconItemCornerRadius != radius || p->m_iconItemArtworkMargins != artworkMargins) {
        p->m_iconItemCornerRadius   = radius;
        p->m_iconItemArtworkMargins = artworkMargins;
        viewport()->update();
    }
}

bool ExpandedTreeView::autoFitArtwork() const
{
    return p->m_autoFitArtwork;
}

void ExpandedTreeView::setAutoFitArtwork(bool enabled)
{
    if(std::exchange(p->m_autoFitArtwork, enabled) == enabled) {
        return;
    }
    p->m_preserveLayoutPosition = true;
    p->doDelayedItemsLayout();
    viewport()->update();
}

QSize ExpandedTreeView::effectiveIconSize() const
{
    return p->m_view->effectiveIconSize();
}

bool ExpandedTreeView::useIconGapsForSideCaptions() const
{
    return p->m_useIconGapsForSideCaptions;
}

void ExpandedTreeView::setUseIconGapsForSideCaptions(bool enabled)
{
    if(std::exchange(p->m_useIconGapsForSideCaptions, enabled) == enabled) {
        return;
    }

    p->doDelayedItemsLayout();
    viewport()->update();
}

QSize ExpandedTreeView::minimumIconSize() const
{
    return p->m_minIconSize;
}

void ExpandedTreeView::setMinimumIconSize(const QSize& size)
{
    const QSize minimum = size.expandedTo({1, 1});
    if(std::exchange(p->m_minIconSize, minimum) == minimum) {
        return;
    }

    p->m_maxIconSize = p->m_maxIconSize.expandedTo(minimum);
    changeIconSize(iconSize());
    p->doDelayedItemsLayout();
    viewport()->update();
}

QSize ExpandedTreeView::maximumIconSize() const
{
    return p->m_maxIconSize;
}

void ExpandedTreeView::setMaximumIconSize(const QSize& size)
{
    const QSize maximum = size.expandedTo(p->m_minIconSize);
    if(std::exchange(p->m_maxIconSize, maximum) == maximum) {
        return;
    }

    changeIconSize(iconSize());
    p->doDelayedItemsLayout();
    viewport()->update();
}

void ExpandedTreeView::changeIconSize(const QSize& size)
{
    const QSize boundedSize = size.expandedTo(p->m_minIconSize).boundedTo(p->m_maxIconSize);
    if(iconSize() != boundedSize) {
        p->m_preserveLayoutPosition = true;
        setIconSize(boundedSize);
        p->doDelayedItemsLayout(100);
    }
}

QModelIndex ExpandedTreeView::expandedIndex() const
{
    return p->m_expandedIndex;
}

void ExpandedTreeView::prepareExpansionChange()
{
    if(!p->m_expansionAnimated || !p->m_expandedIndex.isValid() || !p->m_expansionWidget) {
        return;
    }
    // Preserve the old contents before switching
    if(p->m_expansionAnimationNextIndex.isValid() && p->m_expansionAnimationIndex != p->m_expansionAnimationNextIndex) {
        return;
    }
    p->m_expansionPreviousSnapshot = p->captureExpansion();
}

void ExpandedTreeView::setExpandedIndex(const QModelIndex& index)
{
    const QModelIndex expanded = index.isValid() && index.model() == model() ? index.siblingAtColumn(0) : QModelIndex{};
    if(p->m_expandedIndex == expanded) {
        return;
    }

    const QRect anchor         = visualRect(expanded);
    const auto* iconView       = p->m_viewMode == ViewMode::Icon ? static_cast<IconView*>(p->m_view.get()) : nullptr;
    const QRect row            = iconView ? iconView->rowRect(expanded) : QRect{};
    const int viewportHeight   = viewport()->height();
    const QModelIndex previous = p->m_expansionAnimationHeight >= 0 ? p->m_expansionAnimationIndex : p->m_expandedIndex;
    const int previousHeight   = std::max(0, p->m_expansionRect.height());
    const bool previousAbove = p->m_expansionAnimationHeight >= 0 ? p->m_expansionAnimationAbove : p->m_expansionAbove;
    const int previousRow    = iconView ? iconView->expansionRow(previous, previousAbove) : -1;
    const int duration       = style()->styleHint(QStyle::SH_Widget_Animation_Duration, nullptr, this);

    const bool switching  = expanded.isValid() && p->m_expandedIndex.isValid() && anchor.isValid();
    const bool closing    = !expanded.isValid() && previous.isValid() && previousHeight > 0;
    const bool canAnimate = p->m_expansionAnimated && isVisible() && p->m_viewMode == ViewMode::Icon
                         && p->m_expansionWidget && duration > 0
                         && style()->styleHint(QStyle::SH_Widget_Animate, nullptr, this);

    QPixmap snapshot;
    QPixmap previousSnapshot;
    if(canAnimate && switching) {
        previousSnapshot
            = p->m_expansionPreviousSnapshot.isNull() ? p->captureExpansion() : p->m_expansionPreviousSnapshot;
    }
    if(canAnimate && closing) {
        snapshot = p->m_expansionAnimationHeight >= 0 ? p->animationSnapshot() : p->captureExpansion();
    }

    const bool changingRow = switching && visualRect(p->m_expandedIndex).top() != anchor.top();
    const bool opening     = expanded.isValid() && !p->m_expandedIndex.isValid();

    p->stopExpansionAnimation();
    p->m_expandedIndex = expanded;

    if(opening || changingRow) {
        p->m_expansionAbove = p->m_expansionPosition == ExpansionPosition::Above;
    }
    if(expanded.isValid() || !canAnimate || !closing) {
        refreshExpansion();
    }

    if((opening || changingRow) && p->m_expansionPosition == ExpansionPosition::Automatic && row.isValid()) {
        const int below = std::max(0, viewportHeight - row.bottom() - 1 - p->m_view->spacing());
        const int above = std::max(0, row.top() - p->m_view->spacing());
        if(p->m_expansionRect.height() > below && above > below) {
            p->m_expansionAbove = true;
            refreshExpansion();
        }
    }

    const int targetHeight = expanded.isValid() ? std::max(0, p->m_expansionRect.height()) : 0;
    if(canAnimate && expanded.isValid() && targetHeight > 0) {
        snapshot = p->captureExpansion();
    }

    // Opposite sides of adjacent icon rows share an insertion point
    const bool relocating
        = switching && iconView && previousRow != iconView->expansionRow(expanded, p->m_expansionAbove);
    // Animate whichever side has a snapshot when the other expansion is too large
    const bool closingOnly = relocating && !previousSnapshot.isNull() && snapshot.isNull();
    const bool animate     = canAnimate && (opening || closing || relocating);

    if(animate && (!snapshot.isNull() || closingOnly)) {
        const bool closePrevious         = relocating && !previousSnapshot.isNull();
        p->m_expansionSnapshot           = std::move(snapshot);
        p->m_expansionPreviousSnapshot   = std::move(previousSnapshot);
        p->m_expansionAnimationViewSize  = size();
        p->m_expansionAnimationScrollMax = verticalScrollBar()->maximum();
        p->m_expansionAnimationIndex     = closePrevious || !expanded.isValid() ? previous : expanded;
        p->m_expansionAnimationNextIndex = closePrevious ? expanded : QModelIndex{};
        p->m_expansionAnimationAbove     = closePrevious || !expanded.isValid() ? previousAbove : p->m_expansionAbove;
        p->m_expansionAnimationHeight
            = closePrevious || !expanded.isValid() || expanded == previous ? previousHeight : 0;

        {
            const QSignalBlocker blocker{&p->m_expansionAnimation};
            p->m_expansionAnimation.setEasingCurve(QEasingCurve::InOutQuad);
            p->m_expansionAnimation.setKeyValues(
                {{0.0, p->m_expansionAnimationHeight}, {1.0, closingOnly ? 0 : targetHeight}});
            if(closePrevious && !closingOnly) {
                p->m_expansionAnimation.setKeyValueAt(0.5, 0);
            }
            p->m_expansionAnimation.setCurrentTime(0);
        }
        p->m_expansionAnimation.start();
    }

    refreshExpansion();

    if(anchor.isValid()) {
        const QRect updated = visualRect(expanded);
        verticalScrollBar()->setValue(verticalScrollBar()->value() + updated.top() - anchor.top());
    }
}

void ExpandedTreeView::setExpansionPosition(ExpansionPosition position)
{
    p->m_expansionPosition = position;
}

void ExpandedTreeView::setExpansionWidget(QWidget* widget)
{
    if(p->m_expansionWidget == widget) {
        return;
    }

    p->stopExpansionAnimation();
    if(p->m_expansionWidget) {
        p->m_expansionWidget->hide();
    }
    p->m_expansionWidget = widget;

    if(widget) {
        widget->setParent(viewport());
        widget->hide();
    }

    if(p->m_expandedIndex.isValid() || p->m_expansionRect.isValid()) {
        refreshExpansion();
    }
}

void ExpandedTreeView::setExpansionAnimated(bool enabled)
{
    p->m_expansionAnimated = enabled;
    if(!enabled && p->m_expansionAnimationHeight >= 0) {
        p->stopExpansionAnimation();
        refreshExpansion();
    }
}

void ExpandedTreeView::setExpansionAnimationDuration(int duration)
{
    p->m_expansionAnimation.setDuration(std::clamp(duration, 50, 2000));
}

void ExpandedTreeView::setExpansionMatchGridMargins(bool enabled)
{
    if(p->m_expansionMatchGridMargins == enabled) {
        return;
    }

    p->stopExpansionAnimation();
    p->m_expansionMatchGridMargins = enabled;
    refreshExpansion();
}

void ExpandedTreeView::refreshExpansion()
{
    executeDelayedItemsLayout();
    const bool reuseMeasurements = !p->m_delayedPendingLayout;
    p->interruptDelayedItemsLayout();
    p->doItemsLayout(reuseMeasurements);
    viewport()->update();
}

QRect ExpandedTreeView::visualRect(const QModelIndex& index) const
{
    return p->m_view->visualRect(index, RectRule::SingleSection, true);
}

int ExpandedTreeView::sizeHintForColumn(int column) const
{
    p->layoutItems();

    if(p->itemCount() == 0) {
        return -1;
    }

    ensurePolished();

    return p->m_view->sizeHintForColumn(column);
}

void ExpandedTreeView::scrollTo(const QModelIndex& index, ScrollHint hint)
{
    if(!p->isIndexValid(index)) {
        return;
    }

    if(const auto* treeModel = qobject_cast<TreeModelBase*>(p->m_model); treeModel && treeModel->isDirty()) {
        // Prevent scrolling when invalidating model
        return;
    }

    if(state() == DraggingState || state() == DragSelectingState) {
        // Prevent scrolling to index during drag-n-drop
        return;
    }

    if(p->m_viewMode == ViewMode::Tree && (!p->m_defaultExpanded || !p->m_expansionOverrides.empty())) {
        std::vector<QPersistentModelIndex> ancestors;
        for(auto parent = index.parent(); parent.isValid() && parent != rootIndex(); parent = parent.parent()) {
            ancestors.emplace_back(parent);
        }
        for(const auto& parent : ancestors | std::views::reverse) {
            expand(parent);
        }
    }

    p->layoutItems();
    if(p->m_view) {
        p->m_view->updateScrollBars();
    }

    if(p->m_viewMode == ViewMode::CoverFlow) {
        const int item = p->viewIndex(index);
        if(item >= 0 && (hint != EnsureVisible || !viewport()->rect().intersects(visualRect(index)))) {
            horizontalScrollBar()->setValue(item);
        }
        return;
    }

    QRect rect = visualRect(index);
    if(!rect.isValid()) {
        return;
    }

    if(p->m_viewMode == ViewMode::Icon) {
        rect.adjust(0, -iconScrollTopMargin(index), 0, p->m_view->spacing());
    }

    int item = p->viewIndex(index);
    if(item < 0) {
        return;
    }

    const QRect area = viewport()->rect();

    if(p->m_viewMode == ViewMode::Tree && verticalScrollMode() == ScrollPerItem) {
        const int top    = verticalScrollBar()->value();
        const int bottom = top + verticalScrollBar()->pageStep();
        if(hint == EnsureVisible && item >= top && item < bottom) {
            // Already visible
        }
        else if(hint == PositionAtTop || (hint == EnsureVisible && item < top)) {
            verticalScrollBar()->setValue(item);
        }
        else { // PositionAtBottom or PositionAtCenter
            const int currentItemHeight = p->m_view->itemHeight(item);
            int y = (hint == PositionAtCenter ? (area.height() / 2) + currentItemHeight - 1 : area.height());
            if(y > currentItemHeight) {
                while(item >= 0) {
                    y -= p->m_view->itemHeight(item);
                    if(y < 0) {
                        item++;
                        break;
                    }
                    item--;
                }
            }
            verticalScrollBar()->setValue(item);
        }
    }
    else if(!rect.isEmpty()) {
        if(hint == EnsureVisible && area.contains(rect)) {
            viewport()->update(rect);
        }
        else {
            const bool above = (hint == EnsureVisible && (rect.top() < area.top() || area.height() < rect.height()));
            const bool below
                = (hint == EnsureVisible && rect.bottom() > area.bottom() && rect.height() < area.height());
            int verticalValue = verticalScrollBar()->value();

            if(hint == PositionAtTop || above) {
                verticalValue += rect.top();
            }
            else if(hint == PositionAtBottom || below) {
                verticalValue += rect.bottom() - area.bottom();
            }
            else if(hint == PositionAtCenter) {
                verticalValue += rect.top() - ((area.height() - rect.height()) / 2);
            }

            verticalScrollBar()->setValue(verticalValue);
        }
    }

    const int viewportWidth      = viewport()->width();
    const int horizontalPosition = p->m_header->sectionPosition(index.column());
    const int sectionWidth       = p->m_header->sectionSize(index.column());

    if(hint == PositionAtCenter) {
        horizontalScrollBar()->setValue(horizontalPosition - ((viewportWidth - sectionWidth) / 2));
    }
    else {
        const int horizontalOffset = p->m_header->offset();

        if(horizontalPosition - horizontalOffset < 0 || sectionWidth > viewportWidth) {
            horizontalScrollBar()->setValue(horizontalPosition);
        }
        else if(horizontalPosition - horizontalOffset + sectionWidth > viewportWidth) {
            horizontalScrollBar()->setValue(horizontalPosition - viewportWidth + sectionWidth);
        }
    }
}

QModelIndex ExpandedTreeView::indexAt(const QPoint& point) const
{
    return findIndexAt(point, false, true);
}

QModelIndexList ExpandedTreeView::visibleIndexes(int margin) const
{
    p->layoutItems();

    return p->m_view->visibleIndexes(margin);
}

QModelIndex ExpandedTreeView::findIndexAt(const QPoint& point, bool includeSpans, bool includePadding) const
{
    p->layoutItems();

    return p->m_view->findIndexAt(point, includeSpans, includePadding);
}

QModelIndex ExpandedTreeView::indexAbove(const QModelIndex& index) const
{
    if(!p->isIndexValid(index)) {
        return {};
    }

    p->layoutItems();

    const int i = p->viewIndex(index) - 1;
    if(i < 0) {
        return {};
    }

    return p->modelIndex(i, index.column());
}

QModelIndex ExpandedTreeView::indexBelow(const QModelIndex& index) const
{
    if(!p->isIndexValid(index)) {
        return {};
    }

    p->layoutItems();

    const int i = p->viewIndex(index) + 1;
    if(i >= p->itemCount()) {
        return {};
    }

    return p->modelIndex(i, index.column());
}

void ExpandedTreeView::doItemsLayout()
{
    p->doItemsLayout(false);
}

QPoint ExpandedTreeViewPrivate::offset() const
{
    return {m_self->isRightToLeft() ? -m_self->horizontalOffset() : m_self->horizontalOffset(),
            m_self->verticalOffset()};
}

void ExpandedTreeViewPrivate::clearSelectionRubberBand()
{
    m_selectionRubberBandActive = false;
    m_selectionToggleCommand    = QItemSelectionModel::NoUpdate;
    if(m_selectionOrigin) {
        m_selectionOrigin.reset();
        m_self->viewport()->update();
    }
}

void ExpandedTreeView::reset()
{
    p->m_expansionOverrides.clear();
    p->m_branchPressed = false;
    p->clearSelectionRubberBand();
    p->stopExpansionAnimation();
    p->m_preserveLayoutPosition = false;
    p->interruptDelayedItemsLayout();
    p->clearViewItems();
    QAbstractItemView::reset();
    p->doDelayedItemsLayout();
}

void ExpandedTreeView::selectAll()
{
    if(!selectionModel()) {
        return;
    }

    p->layoutItems();

    const SelectionMode mode = selectionMode();
    if(mode != SingleSelection && mode != NoSelection && p->itemCount() > 0) {
        const QModelIndex first         = p->modelIndex(0);
        const QModelIndex last          = p->modelIndex(p->itemCount() - 1);
        const QModelIndex lastItemIndex = last.sibling(last.row(), p->m_model->columnCount(last.parent()) - 1);
        static constexpr auto command   = QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows;

        if(first.parent() == last.parent() && p->itemCount() == last.row() - first.row() + 1
           && (p->m_viewMode != ViewMode::Tree || !p->m_selectChildrenOnParentClick
               || (p->m_defaultExpanded && p->m_expansionOverrides.empty()))) {
            selectionModel()->select({first, lastItemIndex}, command);
        }
        else {
            p->select(first, lastItemIndex, command);
        }
    }
}

void ExpandedTreeView::updateGeometries()
{
    if(p->m_updatingGeometry) {
        return;
    }

    p->m_updatingGeometry = true;
    int height{0};

    if(!p->m_header->isHidden()) {
        height = std::max(p->m_header->minimumHeight(), p->m_header->sizeHint().height());
        height = std::min(height, p->m_header->maximumHeight());
    }

    setViewportMargins(0, height, 0, 0);

    if(!p->m_layingOutItems && p->m_hidingScrollbar > 0) {
        --p->m_hidingScrollbar;
    }
    else if(p->m_view) {
        p->m_view->updateScrollBars();
    }

    QAbstractItemView::updateGeometries();

    const QRect geometry = viewport()->geometry();
    const QRect headerGeometry{geometry.left(), geometry.top() - height, geometry.width(), height};

    p->m_header->setGeometry(headerGeometry);
    QMetaObject::invokeMethod(p->m_header, "updateGeometries");

    if(p->m_view) {
        p->m_view->updateScrollBars();
    }

    p->m_updatingGeometry = false;
    p->updateExpansionGeometry();
}

void ExpandedTreeView::initViewItemOption(QStyleOptionViewItem* option) const
{
    QAbstractItemView::initViewItemOption(option);
    option->features.setFlag(QStyleOptionViewItem::WrapText, p->m_wordWrap);
    if(p->m_wordWrap) {
        option->textElideMode = Qt::ElideNone;
    }
}

void ExpandedTreeView::dataChanged(const QModelIndex& topLeft, const QModelIndex& bottomRight, const QList<int>& roles)
{
    if(!roles.empty() && std::ranges::all_of(roles, [](int role) {
           return role == Qt::ForegroundRole || role == Qt::BackgroundRole;
       })) {
        viewport()->update();
        return;
    }

    p->m_view->dataChanged(topLeft, bottomRight, roles);

    const bool appearanceOnly = !roles.empty() && std::ranges::all_of(roles, [](int role) {
        return role == Qt::DecorationRole || role == Qt::FontRole || role == Qt::TextAlignmentRole
            || role == Qt::SizeHintRole || role == Qt::ForegroundRole || role == Qt::BackgroundRole;
    });
    if(appearanceOnly) {
        updateEditorGeometries();
        updateGeometry();
        viewport()->update();
    }
    else {
        QAbstractItemView::dataChanged(topLeft, bottomRight, roles);
    }

    if(!p->m_extendSpansIntoParents) {
        return;
    }

    const int firstColumn = std::min(topLeft.column(), bottomRight.column());
    const int lastColumn  = std::max(topLeft.column(), bottomRight.column());

    const auto updateExtendedSpanParents = [this](const QModelIndex& index) {
        if(!index.isValid() || !index.parent().isValid()) {
            return;
        }

        QModelIndex topLevelContainer = index.parent();
        while(topLevelContainer.parent().isValid()) {
            topLevelContainer = topLevelContainer.parent();
        }

        QModelIndex firstLeaf = topLevelContainer;
        while(model()->hasChildren(firstLeaf)) {
            firstLeaf = model()->index(0, 0, firstLeaf);
        }

        if(index.row() != firstLeaf.row() || index.parent() != firstLeaf.parent()) {
            return;
        }

        for(QModelIndex ancestor = index.parent(); ancestor.parent().isValid(); ancestor = ancestor.parent()) {
            viewport()->update(p->m_view->visualRect(ancestor, RectRule::FullRow, false));
        }
    };

    for(int column = firstColumn; column <= lastColumn; ++column) {
        if(isSpanning(column)) {
            updateExtendedSpanParents(topLeft);
            return;
        }
    }
}

void ExpandedTreeView::changeEvent(QEvent* event)
{
    p->stopBranchAnimation();

    if(event->type() == QEvent::EnabledChange && !isEnabled()) {
        p->clearSelectionRubberBand();
    }

    QAbstractItemView::changeEvent(event);

    if((p->m_viewMode == ViewMode::Flow || p->m_viewMode == ViewMode::Icon || p->m_viewMode == ViewMode::CoverFlow
        || p->m_wordWrap)
       && (event->type() == QEvent::LayoutDirectionChange || event->type() == QEvent::FontChange
           || event->type() == QEvent::StyleChange)) {
        p->m_view->invalidate();
        p->doDelayedItemsLayout();
    }
}

bool ExpandedTreeView::viewportEvent(QEvent* event)
{
    if(p->m_branchAnimationData) {
        switch(event->type()) {
            case QEvent::MouseButtonPress:
            case QEvent::MouseButtonDblClick: {
                const bool movingRows
                    = p->m_branchAnimationData->rect.contains(static_cast<QMouseEvent*>(event)->position().toPoint());
                p->stopBranchAnimation();
                if(movingRows) {
                    event->accept();
                    return true;
                }
                break;
            }
            case QEvent::Wheel:
            case QEvent::DragEnter:
            case QEvent::DragMove:
            case QEvent::Resize:
            case QEvent::Hide:
            case QEvent::WindowDeactivate:
                p->stopBranchAnimation();
                break;
            case QEvent::MouseMove:
            case QEvent::HoverMove:
                return true;
            default:
                break;
        }
    }
    switch(event->type()) {
        case QEvent::UngrabMouse:
        case QEvent::WindowDeactivate:
        case QEvent::Hide:
            p->m_branchPressed = false;
            [[fallthrough]];
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
            p->clearSelectionRubberBand();
            break;
        case QEvent::HoverEnter:
        case QEvent::HoverMove: {
            if(const auto* hoverEvent = static_cast<QHoverEvent*>(event)) {
                p->setHoverIndex(indexAt(hoverEvent->position().toPoint()));
            }
            break;
        }
        case QEvent::HoverLeave:
        case QEvent::Leave:
            p->setHoverIndex({});
            break;
        default:
            break;
    }

    return QAbstractItemView::viewportEvent(event);
}

void ExpandedTreeView::dragMoveEvent(QDragMoveEvent* event)
{
    const QPoint pos = event->position().toPoint();
    p->m_dragPos     = pos;

    event->ignore();

    bool changedAction{false};

    const auto acceptAction = [&changedAction, event] {
        if(changedAction) {
            event->accept();
        }
        else {
            event->acceptProposedAction();
        }
    };

    if(event->source() != this || event->modifiers() & Qt::ControlModifier) {
        changedAction = true;
        event->setDropAction(Qt::CopyAction);
    }

    QModelIndex index = p->indexAtDropPosition(pos);
    p->m_hoverIndex   = index;

    if(!index.isValid() && p->itemCount() > 0) {
        index = p->modelIndex(p->itemCount() - 1);
        index = index.siblingAtColumn(Utils::firstVisualIndex(p->m_header));
    }

    if(index.isValid() && showDropIndicator()) {
        const QRect rect      = p->m_view->visualRect(index, RectRule::FullRow, false);
        p->m_dropIndicatorPos = dropPosition(pos, rect, index);

        switch(p->m_dropIndicatorPos) {
            case AboveItem: {
                if(p->isIndexDropEnabled(index.parent())) {
                    p->m_dropIndicatorRect = p->m_viewMode != ViewMode::Tree
                                               ? QRect{rect.left(), rect.top(), 0, rect.height()}
                                               : QRect{rect.left(), rect.top(), rect.width(), 0};
                    acceptAction();
                }
                else {
                    p->m_dropIndicatorRect = {};
                }
                break;
            }
            case BelowItem: {
                if(p->isIndexDropEnabled(index.parent())) {
                    p->m_dropIndicatorRect = p->m_viewMode != ViewMode::Tree
                                               ? QRect{rect.right(), rect.top(), 0, rect.height()}
                                               : QRect{rect.left(), rect.bottom(), rect.width(), 0};
                    acceptAction();
                }
                else {
                    p->m_dropIndicatorRect = {};
                }
                break;
            }
            case OnItem: {
                p->m_dropIndicatorRect = {};
                event->ignore();
                break;
            }
            case OnViewport: {
                p->m_dropIndicatorRect = {};

                if(p->isIndexDropEnabled({})) {
                    acceptAction();
                }
                break;
            }
        }
    }
    else {
        p->m_dropIndicatorRect = {};
        p->m_dropIndicatorPos  = OnViewport;

        if(p->isIndexDropEnabled({})) {
            acceptAction();
        }
    }

    viewport()->update();

    if(p->shouldAutoScroll()) {
        p->startAutoScroll();
    }
}

void ExpandedTreeView::dragLeaveEvent(QDragLeaveEvent* /*event*/)
{
    setState(NoState);
    p->stopAutoScroll();
    p->m_hoverIndex        = QModelIndex{};
    p->m_dropIndicatorRect = {};
    p->m_dropIndicatorPos  = OnViewport;
    viewport()->update();
}

void ExpandedTreeView::dropEvent(QDropEvent* event)
{
    if(dragDropMode() == InternalMove && (event->source() != this || !(event->possibleActions() & Qt::MoveAction))) {
        return;
    }

    int col{-1};
    int row{-1};
    QModelIndex index = p->indexAtDropPosition(event->position().toPoint());

    if(!index.isValid() && p->itemCount() > 0) {
        index = p->modelIndex(p->itemCount() - 1);
    }

    if(p->dropOn(event, row, col, index)) {
        const Qt::DropAction action = dragDropMode() == InternalMove ? Qt::MoveAction : event->dropAction();

        if(p->m_model->dropMimeData(event->mimeData(), action, row, col, index)) {
            if(action != event->dropAction()) {
                event->setDropAction(action);
                event->accept();
            }
            else {
                event->acceptProposedAction();
            }
        }
    }

    p->stopAutoScroll();
    setState(NoState);
    viewport()->update();
}

void ExpandedTreeView::keyPressEvent(QKeyEvent* event)
{
    p->stopBranchAnimation();

    if(p->m_viewMode == ViewMode::Tree && p->m_itemsExpandable && event->modifiers() == Qt::NoModifier) {
        p->layoutItems();

        const QModelIndex current = currentIndex().siblingAtColumn(0);
        const int collapseKey     = isRightToLeft() ? Qt::Key_Right : Qt::Key_Left;
        const int expandKey       = isRightToLeft() ? Qt::Key_Left : Qt::Key_Right;
        if(current.isValid() && (event->key() == collapseKey || event->key() == expandKey)) {
            QModelIndex target;
            if(event->key() == collapseKey) {
                if(isExpanded(current)) {
                    collapse(current);
                }
                else if(current.parent() != rootIndex()) {
                    target = current.parent();
                }
            }
            else if(p->hasVisibleChildren(current)) {
                if(!isExpanded(current)) {
                    expand(current);
                }
                else {
                    target = model()->index(0, 0, current);
                }
            }

            if(target.isValid()) {
                if(p->m_selectChildrenOnParentClick) {
                    selectionModel()->setCurrentIndex(target, QItemSelectionModel::NoUpdate);
                }
                else {
                    setCurrentIndex(target);
                }
                scrollTo(target, EnsureVisible);
            }
            event->accept();
            return;
        }
    }
    QAbstractItemView::keyPressEvent(event);
}

void ExpandedTreeView::mousePressEvent(QMouseEvent* event)
{
    const auto modifierGuard = ContextMenuUtils::normaliseContextMenuModifiers(event);

    if(event->button() > Qt::MiddleButton) {
        event->ignore();
        return;
    }

    const QPoint pos            = event->position().toPoint();
    const QModelIndex index     = indexAt(pos);
    const QModelIndex prevIndex = currentIndex().siblingAtColumn(0);

    p->m_branchPressed = false;
    if(event->button() == Qt::LeftButton && p->m_viewMode == ViewMode::Tree && p->m_itemsExpandable
       && static_cast<TreeView*>(p->m_view.get())->branchRect(index).contains(pos)) {
        p->clearSelectionRubberBand();
        p->m_branchPressed = true;
        setExpanded(index, !isExpanded(index));
        event->accept();
        return;
    }

    if(p->m_selectionRubberBandEnabled && event->button() == Qt::LeftButton && selectionMode() != SingleSelection
       && selectionMode() != NoSelection) {
        // Keep the origin in content coordinates and the pointer end in viewport coordinates
        p->m_selectionOrigin = pos + p->offset();
        p->m_selectionEnd    = pos;

        if(selectionModel() && index.isValid() && index.flags().testFlag(Qt::ItemIsEnabled)
           && selectionCommand(index, event).testFlag(QItemSelectionModel::Toggle)) {
            p->m_selectionToggleCommand
                = selectionModel()->isSelected(index) ? QItemSelectionModel::Deselect : QItemSelectionModel::Select;
        }
    }

    if(p->m_viewMode == ViewMode::CoverFlow || (p->m_viewMode == ViewMode::Icon && p->m_expansionWidget)) {
        p->m_pressedIndex = index;
    }

    if(!index.isValid()) {
        QAbstractItemView::mousePressEvent(event);
        if(p->m_viewMode != ViewMode::CoverFlow && (!p->m_selectionOrigin || event->modifiers() == Qt::NoModifier)) {
            clearSelection();
        }
        return;
    }

    auto* selectModel            = selectionModel();
    const QModelIndex modelIndex = index.siblingAtColumn(0);

    p->m_pressedPos   = pos + p->offset();
    p->m_canStartDrag = true;

    if(event->button() == Qt::MiddleButton) {
        QMetaObject::invokeMethod(this, [this, index] { Q_EMIT middleClicked(index); }, Qt::QueuedConnection);
    }

    if(p->m_selectBeforeDrag && !model()->hasChildren(modelIndex)) {
        p->m_canStartDrag = p->isRowSelected(modelIndex);
        QAbstractItemView::mousePressEvent(event);
        return;
    }

    const auto command = selectionCommand(index, event);

    QAbstractItemView::mousePressEvent(event);

    if(p->m_selectChildrenOnParentClick && p->m_model->hasChildren(modelIndex)) {
        if(event->modifiers().testFlag(Qt::ShiftModifier) && prevIndex.isValid()) {
            p->selectIncludingChildren(prevIndex, modelIndex, command);
            return;
        }

        const QItemSelection selection = selectRecursively(p->m_model, {modelIndex, modelIndex});
        selectModel->select(selection, command);
    }
}

void ExpandedTreeView::mouseReleaseEvent(QMouseEvent* event)
{
    if(event->button() == Qt::LeftButton && std::exchange(p->m_branchPressed, false)) {
        event->accept();
        return;
    }
    QAbstractItemView::mouseReleaseEvent(event);
}

void ExpandedTreeView::mouseMoveEvent(QMouseEvent* event)
{
    if(p->m_branchPressed) {
        event->accept();
        return;
    }
    if(p->m_selectionOrigin && (event->buttons() & Qt::LeftButton)) {
        p->m_selectionEnd = event->position().toPoint();
    }

    if(p->m_canStartDrag) {
        QAbstractItemView::mouseMoveEvent(event);
    }
    else {
        const bool enabled     = dragEnabled();
        const auto restoreDrag = scopeGuard([this, enabled] { setDragEnabled(enabled); });
        setDragEnabled(false);
        QAbstractItemView::mouseMoveEvent(event);
    }

    if(isEnabled() && (state() == NoState || state() == DragSelectingState) && p->m_selectionOrigin
       && (event->buttons() & Qt::LeftButton) && selectionMode() != SingleSelection && selectionMode() != NoSelection) {
        if(state() == DragSelectingState
           || (p->m_selectionEnd + p->offset() - *p->m_selectionOrigin).manhattanLength()
                  >= QApplication::startDragDistance()) {
            p->m_selectionRubberBandActive = true;
        }
        if(p->m_selectionRubberBandActive) {
            const QModelIndex hovered = indexAt(p->m_selectionEnd);
            if(p->m_viewMode != ViewMode::CoverFlow && selectionModel()
               && (!hovered.isValid() || !hovered.flags().testFlag(Qt::ItemIsSelectable))) {
                setState(DragSelectingState);
                auto command = selectionCommand(hovered, event);
                if(command.testFlag(QItemSelectionModel::Toggle)
                   && p->m_selectionToggleCommand != QItemSelectionModel::NoUpdate) {
                    command.setFlag(QItemSelectionModel::Toggle, false);
                    command |= p->m_selectionToggleCommand;
                }
                setSelection(QRect{*p->m_selectionOrigin - p->offset(), p->m_selectionEnd}, command);
            }
            viewport()->update();
        }
    }
}

void ExpandedTreeView::mouseDoubleClickEvent(QMouseEvent* event)
{
    if(event->button() != Qt::LeftButton) {
        event->ignore();
        return;
    }

    if(p->m_viewMode == ViewMode::Tree && p->m_itemsExpandable
       && static_cast<TreeView*>(p->m_view.get())
              ->branchRect(indexAt(event->position().toPoint()))
              .contains(event->position().toPoint())) {
        p->m_branchPressed = true;
        event->accept();
        return;
    }

    if(p->m_pressedIndex.isValid()
       && (p->m_viewMode == ViewMode::CoverFlow || (p->m_viewMode == ViewMode::Icon && p->m_expansionWidget))) {
        // Cover flow or group expansion may have moved the pressed item away from the cursor
        // Note: This only works reliably with animation enabled
        const QPoint pos = visualRect(p->m_pressedIndex).center();
        QMouseEvent mapped{event->type(),          QPointF{pos},     QPointF{viewport()->mapToGlobal(pos)},
                           event->button(),        event->buttons(), event->modifiers(),
                           event->pointingDevice()};
        QAbstractItemView::mouseDoubleClickEvent(&mapped);
        return;
    }

    QAbstractItemView::mouseDoubleClickEvent(event);
}

void ExpandedTreeView::wheelEvent(QWheelEvent* event)
{
    if(p->m_viewMode == ViewMode::CoverFlow) {
        p->layoutItems();
        p->m_view->wheelEvent(event);
        return;
    }

    if(!(event->modifiers() & Qt::ControlModifier)) {
        QAbstractItemView::wheelEvent(event);
        return;
    }

    const int delta = event->angleDelta().y();
    if(delta == 0) {
        event->ignore();
        return;
    }

    const int increment = (delta > 0) ? 1 : -1;
    p->layoutItems();
    if(p->m_view->resizeIcons(increment)) {
        event->accept();
        return;
    }

    const int minSize = std::max({16, p->m_minIconSize.width(), p->m_minIconSize.height()});
    const int maxSize = std::max(minSize, std::min({1024, p->m_maxIconSize.width(), p->m_maxIconSize.height()}));
    int newSize       = iconSize().width() + (increment * 2);
    newSize           = std::clamp(newSize, minSize, maxSize);
    changeIconSize({newSize, newSize});

    event->accept();
}

void ExpandedTreeView::resizeEvent(QResizeEvent* event)
{
    p->stopBranchAnimation();

    const QSize delta = event->size() - event->oldSize();
    if(delta.isNull()) {
        return;
    }

    if(p->m_expansionAnimationHeight >= 0 && size() != p->m_expansionAnimationViewSize) {
        p->stopExpansionAnimation();
        refreshExpansion();
    }

    if(p->m_viewMode == ViewMode::Icon && (delta.width() != 0 || p->m_expansionWidget)) {
        p->m_preserveLayoutPosition = true;
    }
    if(p->m_delayedPendingLayout) {
        return;
    }

    if(p->m_viewMode == ViewMode::CoverFlow || (p->m_viewMode == ViewMode::Flow && delta.width() != 0)) {
        p->doDelayedItemsLayout();
    }
    else if(p->m_viewMode == ViewMode::Icon && (delta.width() != 0 || p->m_expansionWidget)) {
        p->doDelayedItemsLayout(100);
    }
    else {
        QAbstractItemView::resizeEvent(event);
    }
}

void ExpandedTreeView::paintEvent(QPaintEvent* event)
{
    p->layoutItems();

    QStylePainter painter{viewport()};

    QRegion region{event->region()};
    if(p->m_branchAnimationData) {
        region -= p->m_branchAnimationData->rect;
    }
    if(!region.isEmpty()) {
        painter.save();
        if(p->m_branchAnimationData) {
            painter.setClipRegion(region);
        }
        p->m_view->drawView(&painter, region);
        painter.restore();
    }

    if(p->m_branchAnimationData) {
        p->drawBranchAnimation(&painter);
    }

    if(p->m_expansionAnimationHeight >= 0 && p->m_expansionRect.isValid()) {
        const QRect rect = p->m_expansionRect.translated(0, -verticalScrollBar()->value());
        painter.save();
        painter.setClipRect(rect);
        const auto& snapshot = p->animationSnapshot();
        const int top        = p->m_expansionAnimationAbove
                                 ? rect.bottom() + 1 - snapshot.deviceIndependentSize().toSize().height()
                                 : rect.top();
        painter.drawPixmap(QPoint{rect.left(), top}, snapshot);
        painter.restore();
    }

    if(isEnabled() && (state() == NoState || state() == DragSelectingState) && p->m_selectionRubberBandActive
       && p->m_selectionOrigin && selectionMode() != SingleSelection && selectionMode() != NoSelection) {
        QStyleOptionRubberBand opt;
        opt.initFrom(this);
        opt.shape  = QRubberBand::Rectangle;
        opt.opaque = false;
        opt.rect   = QRect{*p->m_selectionOrigin - p->offset(), p->m_selectionEnd}.normalized();
        painter.save();
        painter.setClipRect(viewport()->rect(), Qt::IntersectClip);
        style()->drawControl(QStyle::CE_RubberBand, &opt, &painter, this);
        painter.restore();
    }

    if(p->itemCount() > 0 && state() == DraggingState) {
        QStyleOptionFrame opt;
        initStyleOption(&opt);
        opt.rect = p->m_dropIndicatorRect;
        style()->drawPrimitive(QStyle::PE_IndicatorItemViewItemDrop, &opt, &painter);
    }
}

void ExpandedTreeView::timerEvent(QTimerEvent* event)
{
    if(event->timerId() == p->m_delayedLayout.timerId()) {
        p->m_delayedLayout.stop();
        p->m_delayedPendingLayout = false;
        doItemsLayout();
    }
    else if(event->timerId() == p->m_autoScrollTimer.timerId()) {
        p->doAutoScroll();
    }
    else if(event->timerId() == p->m_columnResizeTimerId) {
        killTimer(p->m_columnResizeTimerId);
        p->m_columnResizeTimerId = 0;
        updateGeometries();
        viewport()->update();
    }

    QAbstractItemView::timerEvent(event);
}

void ExpandedTreeView::scrollContentsBy(int dx, int dy)
{
    p->stopBranchAnimation();

    if(p->m_viewMode == ViewMode::CoverFlow) {
        viewport()->update();
        updateEditorGeometries();
        return;
    }

    p->updateExpansionGeometry();

    if(dx) {
        const int oldOffset = p->m_header->offset();
        p->m_header->setOffset(horizontalScrollBar()->value());
        if(horizontalScrollMode() == ScrollPerItem) {
            const int newOffset = p->m_header->offset();
            dx                  = isRightToLeft() ? newOffset - oldOffset : oldOffset - newOffset;
        }
    }

    const int itemHeight = p->m_defaultItemHeight <= 0 ? sizeHintForRow(0) : p->m_defaultItemHeight;
    if(p->itemCount() == 0 || itemHeight == 0) {
        updateEditorGeometries();
        return;
    }

    // Guess the number of items in the viewport
    const int viewCount = viewport()->height() / itemHeight;
    const int maxDeltaY = std::min(p->itemCount(), viewCount);

    if(std::abs(dy) > std::abs(maxDeltaY)) {
        verticalScrollBar()->update();
        viewport()->update();
        updateEditorGeometries();
        return;
    }

    if(dy && p->m_viewMode == ViewMode::Tree && verticalScrollMode() == ScrollPerItem) {
        const int currentScrollbarValue  = verticalScrollBar()->value();
        const int previousScrollbarValue = currentScrollbarValue + dy;
        const int currentViewIndex       = currentScrollbarValue; // First visible item
        const int previousViewIndex      = previousScrollbarValue;
        dy                               = 0;

        if(previousViewIndex < currentViewIndex) { // Scrolling down
            for(int i = previousViewIndex; i < currentViewIndex; ++i) {
                if(i < itemCount()) {
                    dy -= p->m_view->itemHeight(i);
                }
            }
        }
        else if(previousViewIndex > currentViewIndex) { // Scrolling up
            for(int i{previousViewIndex - 1}; i >= currentViewIndex; --i) {
                if(i < itemCount()) {
                    dy += p->m_view->itemHeight(i);
                }
            }
        }
    }

    p->m_scrollDelayOffset = {-dx, -dy};
    viewport()->update();
    p->m_scrollDelayOffset = {0, 0};
    updateEditorGeometries();
}

void ExpandedTreeView::rowsInserted(const QModelIndex& parent, int start, int end)
{
    if(p->m_delayedPendingLayout) {
        QAbstractItemView::rowsInserted(parent, start, end);
        return;
    }

    if(parent.column() != 0 && parent.isValid()) {
        QAbstractItemView::rowsInserted(parent, start, end);
        return;
    }

    if(p->appendTreeRows(parent, start, end)) {
        QAbstractItemView::rowsInserted(parent, start, end);
        updateGeometries();
        viewport()->update();
        return;
    }

    const int parentRowCount = model()->rowCount(parent);
    const int delta          = end - start + 1;
    const int parentItem     = p->viewIndex(parent);

    if(parentItem != -1 || parent == rootIndex()) {
        p->doDelayedItemsLayout();
    }
    else if(parentItem != -1 && parentRowCount == delta) {
        p->mutableViewItem(parentItem).hasChildren = true;
        viewport()->update();
    }

    QAbstractItemView::rowsInserted(parent, start, end);
}

bool ExpandedTreeViewPrivate::isIndexValid(const QModelIndex& index) const
{
    return (index.row() >= 0) && (index.column() >= 0) && (index.model() == m_model);
}

void ExpandedTreeView::rowsAboutToBeRemoved(const QModelIndex& parent, int start, int end)
{
    p->clearViewItems();
    QAbstractItemView::rowsAboutToBeRemoved(parent, start, end);
}

void ExpandedTreeView::rowsRemoved(const QModelIndex& /*parent*/, int /*first*/, int /*last*/)
{
    std::erase_if(p->m_expansionOverrides, [](const auto& index) { return !index.isValid(); });
    p->clearViewItems();
    p->doDelayedItemsLayout();

    setState(NoState);
    updateGeometry();
}

void ExpandedTreeView::startDrag(Qt::DropActions supportedActions)
{
    p->stopBranchAnimation();
    p->clearSelectionRubberBand();
    if(!dragEnabled() || !p->m_canStartDrag) {
        return;
    }

    const QModelIndexList indexes = p->selectedDraggableIndexes(true);
    if(indexes.empty()) {
        return;
    }

    QMimeData* mimeData = p->m_model->mimeData(indexes);
    if(!mimeData) {
        return;
    }

    QRect rect;
    const ItemViewPaintPairs paintPairs = p->m_view->draggablePaintPairs(p->selectedDraggableIndexes(), rect);
    if(paintPairs.empty()) {
        return;
    }

    const qreal dpr = devicePixelRatioF();
    const auto size = rect.size() * dpr;
    QPixmap pixmap{size};
    pixmap.setDevicePixelRatio(dpr);

    pixmap.fill(Qt::transparent);
    {
        QPainter painter{&pixmap};
        p->m_view->renderToPixmap(&painter, paintPairs, rect);
    }

    rect.adjust(horizontalOffset(), verticalOffset(), 0, 0);

    auto* drag = new QDrag(this);
    drag->setPixmap(pixmap);
    drag->setMimeData(mimeData);
    drag->setHotSpot(p->m_pressedPos - rect.topLeft());

    Qt::DropAction dropAction = Qt::IgnoreAction;
    if(supportedActions & defaultDropAction()) {
        dropAction = defaultDropAction();
    }
    else if(supportedActions & Qt::CopyAction) {
        dropAction = Qt::CopyAction;
    }

    drag->exec(supportedActions, dropAction);

    p->m_dropIndicatorRect = {};
    p->m_dropIndicatorPos  = OnViewport;
}

void ExpandedTreeView::verticalScrollbarValueChanged(int value)
{
    QAbstractItemView::verticalScrollbarValueChanged(value);

    if(state() == DraggingState) {
        p->setHoverIndex({});
        return;
    }

    const QPoint pos = viewport()->mapFromGlobal(QCursor::pos());
    if(viewport()->rect().contains(pos)) {
        p->setHoverIndex(indexAt(pos));
    }
}

QAbstractItemView::DropIndicatorPosition ExpandedTreeView::dropPosition(const QPoint& pos, const QRect& rect,
                                                                        const QModelIndex& index)
{
    if(p->m_viewMode == ViewMode::Icon) {
        if(pos.y() < rect.top()) {
            return AboveItem;
        }
        if(pos.y() > rect.bottom()) {
            return BelowItem;
        }
        return pos.x() < rect.center().x() ? AboveItem : BelowItem;
    }

    DropIndicatorPosition dropPos{OnViewport};
    const int margin = std::clamp(static_cast<int>(std::round(static_cast<double>(rect.height()) / 5.5)), 2, 12);

    if(pos.y() - rect.top() < margin) {
        dropPos = AboveItem;
    }
    else if(rect.bottom() - pos.y() < margin) {
        dropPos = BelowItem;
    }
    else if(rect.contains(pos, true)) {
        dropPos = OnItem;
    }

    if(dropPos == OnItem && (!(p->m_model->flags(index) & Qt::ItemIsDropEnabled))) {
        dropPos = pos.y() < rect.center().y() ? AboveItem : BelowItem;
    }

    return dropPos;
}

int ExpandedTreeView::itemCount() const
{
    return p->itemCount();
}

std::set<int> ExpandedTreeView::spans() const
{
    return p->m_spans;
}

void ExpandedTreeView::drawFocus(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index,
                                 int y) const
{
    QStyleOptionFocusRect focusOpt;
    focusOpt.QStyleOption::operator=(option);
    focusOpt.state |= QStyle::State_KeyboardFocusChange;
    const QPalette::ColorGroup cg = (option.state & QStyle::State_Enabled) ? QPalette::Normal : QPalette::Disabled;
    focusOpt.backgroundColor
        = option.palette.color(cg, selectionModel()->isSelected(index) ? QPalette::Highlight : QPalette::Window);

    const bool flow       = p->m_viewMode == ViewMode::Flow;
    const auto paintRects = flow ? std::vector{option.rect} : p->rectsToPaint(index, option, y);

    for(const auto& rect : paintRects) {
        if(rect.width() > 0) {
            focusOpt.rect = flow ? rect : QStyle::visualRect(layoutDirection(), viewport()->rect(), rect);
            style()->drawPrimitive(QStyle::PE_FrameFocusRect, &focusOpt, painter);
        }
    }
}

QRect ExpandedTreeView::drawSpan(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const
{
    itemDelegateForIndex(index)->paint(painter, option, index);
    return option.rect;
}

int ExpandedTreeView::spanHeight(const QModelIndex& index) const
{
    return header()->sectionSize(index.column());
}

int ExpandedTreeView::adjustVerticalScrollMaximum(int maximum) const
{
    return maximum;
}

QModelIndex ExpandedTreeView::moveCursor(CursorAction cursorAction, Qt::KeyboardModifiers /*modifiers*/)
{
    p->layoutItems();

    QModelIndex current = currentIndex();
    if(p->m_viewMode == ViewMode::CoverFlow && p->itemCount() > 0) {
        current = p->modelIndex(horizontalScrollBar()->value(), current.isValid() ? current.column() : 0);
    }
    if(!current.isValid()) {
        const int count = p->m_header->count();
        const int i     = p->m_view->itemBelow(-1);
        int column{0};

        while(column < count && p->m_header->isSectionHidden(p->m_header->logicalIndex(column))) {
            ++column;
        }

        if(i < p->itemCount() && column < count) {
            return p->modelIndex(i, p->m_header->logicalIndex(column));
        }

        return {};
    }

    const int viewIndex = std::max(0, p->viewIndex(current));

    switch(cursorAction) {
        case MoveNext:
        case MoveDown:
            return p->modelIndex(p->m_view->itemBelow(viewIndex), current.column());
        case MovePrevious:
        case MoveUp:
            return p->modelIndex(p->m_view->itemAbove(viewIndex), current.column());
        case MovePageUp:
            return p->modelIndex(p->m_view->pageUp(viewIndex), current.column());
        case MovePageDown:
            return p->modelIndex(p->m_view->pageDown(viewIndex), current.column());
        case MoveHome:
            return p->modelIndex(p->itemForHomeKey(), current.column());
        case MoveEnd:
            return p->modelIndex(p->itemForEndKey(), current.column());
        case MoveLeft:
            return p->modelIndex(p->m_view->itemLeft(viewIndex), current.column());
        case MoveRight:
            return p->modelIndex(p->m_view->itemRight(viewIndex), current.column());
    }

    return current;
}

int ExpandedTreeView::horizontalOffset() const
{
    return p->m_viewMode == ViewMode::CoverFlow ? 0 : p->m_header->offset();
}

int ExpandedTreeView::verticalOffset() const
{
    if(p->m_viewMode == ViewMode::Tree && verticalScrollMode() == ScrollPerItem) {
        if(p->m_uniformRowHeights) {
            return verticalScrollBar()->value() * p->m_view->m_uniformRowHeight;
        }

        p->layoutItems();
        return -p->m_view->coordinateForItem(0).y();
    }

    return verticalScrollBar()->value();
}

bool ExpandedTreeView::isIndexHidden(const QModelIndex& index) const
{
    if(p->m_header->isSectionHidden(index.column())) {
        return true;
    }
    if(p->m_viewMode == ViewMode::Tree && (!p->m_defaultExpanded || !p->m_expansionOverrides.empty())) {
        for(auto parent = index.parent(); parent.isValid() && parent != rootIndex(); parent = parent.parent()) {
            if(!isExpanded(parent)) {
                return true;
            }
        }
    }
    return false;
}

QItemSelectionModel::SelectionFlags ExpandedTreeView::selectionCommand(const QModelIndex& index,
                                                                       const QEvent* event) const
{
    if(p->m_viewMode == ViewMode::CoverFlow && !index.isValid() && event && event->isPointerEvent()) {
        return QItemSelectionModel::NoUpdate;
    }

    // if we right click on a group header
    const QModelIndex clicked = index.siblingAtColumn(0);
    if(event && event->type() == QEvent::MouseButtonPress
       && static_cast<const QMouseEvent*>(event)->button() == Qt::RightButton && index.isValid() && selectionModel()
       && model()->hasChildren(clicked)) {
        QModelIndex first = clicked;
        QModelIndex last  = clicked;
        while(model()->rowCount(first) > 0) {
            first = model()->index(0, 0, first);
        }
        while(model()->rowCount(last) > 0) {
            last = model()->index(model()->rowCount(last) - 1, 0, last);
        }

        // find the track just before the group header
        QModelIndex previous;
        for(QModelIndex node = clicked; node.isValid(); node = node.parent()) {
            if(node.row() > 0) {
                previous = node.siblingAtRow(node.row() - 1);
                while(model()->rowCount(previous) > 0) {
                    previous = model()->index(model()->rowCount(previous) - 1, 0, previous);
                }
                break;
            }
        }
        // keep the selection either:
        // - if the group header is in the middle of a selection
        // - if the group header is at the top of a multi-group selection
        //   (e.g. shift-click multiple albums and right-click at the top)
        if(selectionModel()->isSelected(first)
           && (selectionModel()->isSelected(last) || (previous.isValid() && selectionModel()->isSelected(previous)))) {
            return QItemSelectionModel::NoUpdate;
        }
    }

    return QAbstractItemView::selectionCommand(index, event);
}

void ExpandedTreeView::setSelection(const QRect& rect, QItemSelectionModel::SelectionFlags command)
{
    if(!selectionModel() || rect.isNull()) {
        return;
    }

    p->layoutItems();

    if(state() == DragSelectingState && p->m_selectionOrigin && p->m_viewMode != ViewMode::CoverFlow) {
        const QRect selectionRect = QRect{*p->m_selectionOrigin - p->offset(), p->m_selectionEnd}.normalized();
        QItemSelection selection;

        const bool treeMode = p->m_viewMode == ViewMode::Tree;

        int first{0};
        if(treeMode && p->itemCount() > 0) {
            first = p->m_view->itemAtCoordinate(selectionRect.topLeft(), false);
            if(first < 0) {
                first = selectionRect.top() < p->m_view->coordinateForItem(0).y() ? 0 : p->itemCount();
            }
        }
        for(int i{first}; i < p->itemCount(); ++i) {
            const auto& item     = p->viewItem(i);
            const QRect itemRect = treeMode ? p->m_view->visualRect(item.index, RectRule::FullRow, false)
                                            : item.rect().translated(-p->offset());
            if(treeMode && itemRect.top() > selectionRect.bottom()) {
                break;
            }
            if(!itemRect.intersects(selectionRect) || (p->m_selectIgnoreParents && item.hasChildren)) {
                continue;
            }

            if(treeMode && !command.testFlag(QItemSelectionModel::Rows)) {
                for(int column{0}; column < p->m_header->count(); ++column) {
                    const QModelIndex index = item.index.siblingAtColumn(column);
                    const auto flags        = index.flags();
                    if(!isSpanning(column) && flags.testFlag(Qt::ItemIsEnabled) && flags.testFlag(Qt::ItemIsSelectable)
                       && p->m_view->visualRect(index, RectRule::SingleSection, false).intersects(selectionRect)) {
                        selection.select(index, index);
                    }
                }
                continue;
            }

            const QModelIndex index = p->m_viewMode == ViewMode::Icon ? p->iconItemIndex(item.index) : item.index;
            const auto flags        = index.flags();
            if(flags.testFlag(Qt::ItemIsEnabled) && flags.testFlag(Qt::ItemIsSelectable)) {
                selection.select(index, index);
            }
        }
        selectionModel()->select(selection, command);
        return;
    }

    // Icon ranges can wrap onto another row, so keep the original points
    const bool iconMode = (p->m_viewMode != ViewMode::Tree);
    const QPoint tl
        = iconMode ? rect.topLeft() : QPoint{std::min(rect.left(), rect.right()), std::min(rect.top(), rect.bottom())};
    const QPoint br = iconMode ? rect.bottomRight()
                               : QPoint{std::max(rect.left(), rect.right()), std::max(rect.top(), rect.bottom())};

    QModelIndex topLeft     = findIndexAt(tl, false);
    QModelIndex bottomRight = findIndexAt(br, false);

    if(p->m_viewMode == ViewMode::CoverFlow && currentIndex().isValid()) {
        // Keyboard selection can target a cover before it has animated into view
        if(rect.size() == QSize{1, 1}) {
            topLeft = bottomRight = currentIndex();
        }
        else if(command & QItemSelectionModel::Current) {
            if(!topLeft.isValid()) {
                topLeft = currentIndex();
            }
            if(!bottomRight.isValid()) {
                bottomRight = currentIndex();
            }
        }
    }

    if(iconMode && p->m_expansionRect.isValid()) {
        if(p->m_expansionRect.contains(tl + p->offset())) {
            topLeft = p->modelIndex(p->m_view->itemAtCoordinate(tl, true));
        }
        if(p->m_expansionRect.contains(br + p->offset())) {
            bottomRight = p->modelIndex(p->m_view->itemAtCoordinate(br, true));
        }
    }

    if(!topLeft.isValid() && !bottomRight.isValid()) {
        if(command & QItemSelectionModel::Clear) {
            selectionModel()->clear();
        }
        return;
    }
    if(!topLeft.isValid()) {
        topLeft = p->m_view->nearestSelectionIndex(tl);
    }
    if(!bottomRight.isValid()) {
        bottomRight = p->m_view->nearestSelectionIndex(br);
    }
    if(!topLeft.isValid() && p->itemCount() > 0) {
        topLeft = p->modelIndex(0);
    }
    if(!bottomRight.isValid() && p->itemCount() > 0) {
        const int column        = p->m_header->logicalIndex(p->m_header->count() - 1);
        const QModelIndex index = p->modelIndex(p->itemCount() - 1);
        bottomRight             = index.sibling(index.row(), column);
    }

    if(!p->isIndexEnabled(topLeft) || !p->isIndexEnabled(bottomRight)) {
        return;
    }

    if(iconMode && p->viewIndex(topLeft) > p->viewIndex(bottomRight)) {
        std::swap(topLeft, bottomRight);
    }

    p->select(topLeft, bottomRight, command);
}

void ExpandedTreeView::currentChanged(const QModelIndex& current, const QModelIndex& previous)
{
    QAbstractItemView::currentChanged(current, previous);

    if(p->m_viewMode == ViewMode::CoverFlow) {
        scrollTo(current, PositionAtCenter);
        viewport()->update();
        return;
    }

    if(previous.isValid()) {
        viewport()->update(p->m_viewMode == ViewMode::Icon ? iconItemPaintRect(previous)
                                                           : p->m_view->visualRect(previous, RectRule::FullRow, false));
    }
    if(current.isValid()) {
        viewport()->update(p->m_viewMode == ViewMode::Icon ? iconItemPaintRect(current)
                                                           : p->m_view->visualRect(current, RectRule::FullRow, false));
    }
}

QRegion ExpandedTreeView::visualRegionForSelection(const QItemSelection& selection) const
{
    QRegion selectionRegion;

    const QRect viewportRect = viewport()->rect();
    if(p->m_viewMode == ViewMode::CoverFlow && !selection.isEmpty()) {
        return viewportRect;
    }

    if(p->m_viewMode != ViewMode::Tree) {
        const auto indexes = selection.indexes();
        for(const auto& index : indexes) {
            const auto rect = p->m_viewMode == ViewMode::Icon ? iconItemPaintRect(index) : visualRect(index);
            if(viewportRect.intersects(rect)) {
                selectionRegion += rect;
            }
        }
        return selectionRegion;
    }

    if(p->m_delayedPendingLayout) {
        return viewportRect;
    }

    p->layoutItems();

    int firstOffset{0};
    const int firstVisible = p->m_view->firstVisibleItem(&firstOffset);
    if(firstVisible < 0) {
        return selectionRegion;
    }

    const int lastVisible = p->m_view->lastVisibleItem(firstVisible, firstOffset);
    if(lastVisible < firstVisible) {
        return selectionRegion;
    }

    int y{firstOffset};
    for(int item{firstVisible}; item <= lastVisible && item < p->itemCount(); ++item) {
        const auto& viewItem     = p->viewItem(item);
        const QModelIndex& index = viewItem.index;
        const int height         = p->m_view->itemHeight(item) + viewItem.padding;

        if(!index.isValid()) {
            y += height;
            continue;
        }

        const QModelIndex parent = index.parent();
        const int row            = index.row();

        for(const auto& range : selection) {
            if(!range.isValid() || range.parent() != parent || row < range.top() || row > range.bottom()) {
                continue;
            }

            if(p->m_header->sectionsMoved()) {
                for(int column{range.left()}; column <= range.right(); ++column) {
                    if(isIndexHidden(p->m_model->index(row, column, parent))) {
                        continue;
                    }

                    const QRect rangeRect{p->m_header->sectionViewportPosition(column), y,
                                          p->m_header->sectionSize(column), height};
                    if(viewportRect.intersects(rangeRect)) {
                        selectionRegion += rangeRect;
                    }
                }
            }
            else {
                int leftColumn{-1};
                for(int column{range.left()}; column <= range.right(); ++column) {
                    if(!isIndexHidden(p->m_model->index(row, column, parent))) {
                        leftColumn = column;
                        break;
                    }
                }

                if(leftColumn < 0) {
                    continue;
                }

                int rightColumn{-1};
                for(int column{range.right()}; column >= range.left(); --column) {
                    if(!isIndexHidden(p->m_model->index(row, column, parent))) {
                        rightColumn = column;
                        break;
                    }
                }

                const int left = p->m_header->sectionViewportPosition(leftColumn);
                const int right
                    = p->m_header->sectionViewportPosition(rightColumn) + p->m_header->sectionSize(rightColumn);
                const QRect rangeRect{std::min(left, right), y, std::abs(right - left), height};
                if(viewportRect.intersects(rangeRect)) {
                    selectionRegion += rangeRect;
                }
            }
        }

        y += height;
    }

    return selectionRegion;
}

QModelIndexList ExpandedTreeView::selectedIndexes() const
{
    QModelIndexList viewSelected;
    QModelIndexList modelSelected;

    if(selectionModel()) {
        modelSelected = selectionModel()->selectedIndexes();
    }

    const auto count = static_cast<int>(modelSelected.size());
    for(int i{0}; i < count; ++i) {
        QModelIndex index = modelSelected.at(i);
        while(index.isValid() && !isIndexHidden(index)) {
            index = index.parent();
        }
        if(index.isValid()) {
            continue;
        }
        viewSelected.append(modelSelected.at(i));
    }
    return viewSelected;
}
} // namespace Fooyin

#include "gui/widgets/moc_expandedtreeview.cpp"
