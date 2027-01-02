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

#include "coverflowview.h"

#include "widgets/expandedtreeview_p.h"

#include <QAbstractItemDelegate>
#include <QPainter>
#include <QScrollBar>
#include <QWheelEvent>

#include <cmath>
#include <numbers>
#include <ranges>

namespace Fooyin {
CoverFlowView::CoverFlowView(ExpandedTreeView* view, ExpandedTreeViewPrivate* viewP)
    : BaseView{view, viewP}
{
    m_animation.setEasingCurve(QEasingCurve::OutCubic);

    QObject::connect(&m_animation, &QVariantAnimation::valueChanged, &m_animation, [this](const QVariant& value) {
        m_position = value.toReal();
        viewport()->update();
    });
    QObject::connect(horizontalScrollBar(), &QScrollBar::valueChanged, &m_animation,
                     [this](int value) { centreOn(value); });
}

void CoverFlowView::invalidate()
{
    m_captionHeight = -1;
}

void CoverFlowView::doItemLayout()
{
    layout(-1);

    m_animation.stop();
    m_position     = std::clamp(horizontalScrollBar()->value(), 0, std::max(0, itemCount() - 1));
    m_contentsSize = viewport()->size();

    QMetaObject::invokeMethod(&m_animation, [this] { updateCurrentIndex(); }, Qt::QueuedConnection);
}

void CoverFlowView::drawView(QPainter* painter, const QRegion& /*region*/) const
{
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setRenderHint(QPainter::SmoothPixmapTransform);

    const auto items = paintedItems();
    // Queue artwork from the centre outwards before painting back to front
    for(const int item : items | std::views::reverse) {
        if(coverQuad(item).boundingRect().intersects(viewport()->rect())) {
            viewItem(item).index.data(Qt::DecorationRole);
        }
    }

    if(m_p->m_coverFlow.showReflection) {
        for(const int item : items) {
            drawItem(painter, item, ExpandedTreeView::CoverFlowStyleOption::Element::Reflection);
        }
    }

    for(const int item : items) {
        drawItem(painter, item, ExpandedTreeView::CoverFlowStyleOption::Element::Cover);
    }

    const int centre = static_cast<int>(std::llround(m_position));
    if(centre >= 0 && centre < itemCount() && captionRect().height() > 0) {
        ExpandedTreeView::CoverFlowStyleOption opt;
        m_view->initViewItemOption(&opt);

        opt.settings         = m_p->m_coverFlow;
        opt.element          = ExpandedTreeView::CoverFlowStyleOption::Element::Caption;
        opt.rect             = captionRect();
        opt.decorationSize   = {0, 0};
        opt.displayAlignment = Qt::AlignHCenter | Qt::AlignTop;
        opt.state &= ~(QStyle::State_Selected | QStyle::State_HasFocus | QStyle::State_MouseOver);

        const auto index = viewItem(centre).index;
        delegate(index)->paint(painter, opt, index);
    }
}

QSize CoverFlowView::effectiveIconSize() const
{
    const auto available = availableIconSize();
    QSize size           = m_view->iconSize().expandedTo({1, 1});
    if(m_p->m_coverFlow.style != CoverStyle::Cover) {
        const int diameter = std::min(size.width(), size.height());
        size               = {diameter, diameter};
    }
    if(m_p->m_coverFlow.autoFitArtwork || size.width() > available.width() || size.height() > available.height()) {
        size.scale(available, Qt::KeepAspectRatio);
    }
    return size.expandedTo({1, 1});
}

bool CoverFlowView::resizeIcons(int steps)
{
    if(m_p->m_coverFlow.autoFitArtwork) {
        return true;
    }

    const QSize current    = effectiveIconSize();
    const QSize max        = current.scaled(availableIconSize(), Qt::KeepAspectRatio);
    const int extent       = std::max(current.width(), current.height());
    const int maxExtent    = std::min(2048, std::max(max.width(), max.height()));
    const int targetExtent = static_cast<int>(std::llround(std::clamp(
        extent * std::pow(1.1, steps), static_cast<double>(std::min(16, maxExtent)), static_cast<double>(maxExtent))));
    if((steps < 0 && targetExtent >= extent) || (steps > 0 && targetExtent <= extent)) {
        return true;
    }

    const QSize target = current.scaled(targetExtent, targetExtent, Qt::KeepAspectRatio).expandedTo({1, 1});
    if(target == m_view->iconSize()) {
        return true;
    }

    m_view->changeIconSize(target);
    m_p->doDelayedItemsLayout();
    return true;
}

QRect CoverFlowView::visualRect(const QModelIndex& index, RectRule /*rule*/, bool /*includePadding*/) const
{
    if(!isIndexValid(index)) {
        return {};
    }

    m_p->layoutItems();

    const int item = m_p->viewIndex(index);
    QRect rect     = coverQuad(item).boundingRect().toAlignedRect();
    if(!rect.isEmpty() && item == static_cast<int>(std::llround(m_position)) && captionRect().height() > 0) {
        rect |= captionRect();
    }
    return rect;
}

ExpandedTreeViewItem CoverFlowView::indexToViewItem(const QModelIndex& index) const
{
    const int item = m_p->viewIndex(index);
    if(item < 0) {
        return {};
    }

    const auto rect = visualRect(index, RectRule::FullRow, false);
    auto result     = viewItem(item);
    result.x        = rect.x();
    result.y        = rect.y();
    result.width    = rect.width();
    result.height   = rect.height();
    return result;
}

QModelIndex CoverFlowView::findIndexAt(const QPoint& point, bool /*includeSpans*/, bool /*includePadding*/) const
{
    const int item = itemAtCoordinate(point, false);
    return item >= 0 ? viewItem(item).index : QModelIndex{};
}

QModelIndexList CoverFlowView::visibleIndexes(int margin) const
{
    QModelIndexList indexes;

    const auto appendItem = [this, &indexes](int item) {
        if(item >= 0 && item < itemCount()) {
            const auto index = viewItem(item).index;
            if(!indexes.contains(index)) {
                indexes.append(index);
            }
        }
    };

    const int target = horizontalScrollBar()->value();
    const int radius = sideCoverCount();

    if(margin > 0) {
        appendItem(target);
        for(int offset{1}; offset <= radius; ++offset) {
            appendItem(target - offset);
            appendItem(target + offset);
        }
    }

    const auto area  = viewport()->rect().adjusted(-margin, -margin, margin, margin);
    const auto items = paintedItems();
    for(const int item : items | std::views::reverse) {
        if(coverQuad(item).boundingRect().intersects(area)) {
            appendItem(item);
        }
    }

    if(margin > 0 && m_p->m_coverFlow.sideSpacing > 0) {
        const qreal step = std::max(1.0, effectiveIconSize().width() * m_p->m_coverFlow.sideSpacing / 100.0);
        const int extra  = std::clamp(static_cast<int>(std::ceil(margin / step)), 1, 8);
        for(int offset{radius + 1}; offset <= radius + extra; ++offset) {
            appendItem(target - offset);
            appendItem(target + offset);
        }
    }

    return indexes;
}

void CoverFlowView::dataChanged(const QModelIndex& /*topLeft*/, const QModelIndex& /*bottomRight*/,
                                const QList<int>& roles)
{
    // Relayout stops scrolling, so only rebuild when the caption or item size can change
    if(roles.empty() || std::ranges::any_of(roles, [](int role) {
           return role == Qt::SizeHintRole || role == Qt::DisplayRole || role == Qt::FontRole
               || role == Qt::TextAlignmentRole;
       })) {
        invalidate();
        m_p->doDelayedItemsLayout();
    }
    viewport()->update();
}

int CoverFlowView::sizeHintForColumn(int /*column*/) const
{
    return effectiveIconSize().width();
}

int CoverFlowView::itemHeight(int /*item*/) const
{
    return effectiveIconSize().height();
}

int CoverFlowView::firstVisibleItem(int* offset) const
{
    if(offset) {
        *offset = 0;
    }
    return empty() ? -1 : std::max(0, static_cast<int>(std::ceil(m_position - sideCoverCount())));
}

int CoverFlowView::lastVisibleItem(int /*firstVisual*/, int /*offset*/) const
{
    return std::min(itemCount() - 1, static_cast<int>(std::floor(m_position + sideCoverCount())));
}

QPoint CoverFlowView::coordinateForItem(int item) const
{
    return coverQuad(item).boundingRect().topLeft().toPoint();
}

int CoverFlowView::itemAtCoordinate(QPoint point, bool /*includePadding*/) const
{
    if(captionRect().height() > 0 && captionRect().contains(point) && !empty()) {
        return std::clamp(static_cast<int>(std::llround(m_position)), 0, itemCount() - 1);
    }

    const auto items = paintedItems();
    for(const int item : std::views::reverse(items)) {
        if(coverQuad(item).containsPoint(point, Qt::OddEvenFill)) {
            return item;
        }
    }

    return -1;
}

int CoverFlowView::itemAbove(int item) const
{
    return findValidItem(item, -1);
}

int CoverFlowView::itemBelow(int item) const
{
    return findValidItem(item, 1);
}

int CoverFlowView::itemLeft(int item) const
{
    return findValidItem(item, m_view->isRightToLeft() ? 1 : -1);
}

int CoverFlowView::itemRight(int item) const
{
    return findValidItem(item, m_view->isRightToLeft() ? -1 : 1);
}

int CoverFlowView::pageUp(int item) const
{
    return std::max(0, item - sideCoverCount());
}

int CoverFlowView::pageDown(int item) const
{
    return std::min(itemCount() - 1, item + sideCoverCount());
}

void CoverFlowView::renderToPixmap(QPainter* painter, const ItemViewPaintPairs& pairs, QRect& rect) const
{
    painter->translate(-rect.topLeft());

    for(const auto& pair : pairs) {
        const int item = m_p->viewIndex(pair.index);
        if(item >= 0) {
            drawItem(painter, item, ExpandedTreeView::CoverFlowStyleOption::Element::Cover);
        }
    }
}

void CoverFlowView::wheelEvent(QWheelEvent* event)
{
    const bool zoom = event->modifiers() & Qt::ControlModifier;
    auto& remainder = zoom ? m_zoomSteps : m_wheelSteps;
    if(event->phase() == Qt::ScrollBegin) {
        remainder = 0.0;
    }

    const bool pixels       = !event->pixelDelta().isNull();
    const QPoint delta      = pixels ? event->pixelDelta() : event->angleDelta();
    const int travel        = delta.y() != 0 ? delta.y() : delta.x();
    const qreal sensitivity = zoom ? 1.0 : m_p->m_coverFlow.scrollSensitivity / 100.0;

    remainder += travel * sensitivity / (pixels ? 40.0 : 120.0);

    const int steps = static_cast<int>(remainder + std::copysign(1e-6, remainder));
    if(steps != 0) {
        if(zoom) {
            resizeIcons(steps);
        }
        else {
            horizontalScrollBar()->setValue(horizontalScrollBar()->value() - steps);
        }
        remainder -= steps;
    }

    event->accept();
}

void CoverFlowView::updateScrollBars()
{
    horizontalScrollBar()->setRange(0, std::max(0, itemCount() - 1));
    horizontalScrollBar()->setPageStep(1);
    horizontalScrollBar()->setSingleStep(1);
    verticalScrollBar()->setRange(0, 0);
}

QSize CoverFlowView::availableIconSize() const
{
    const int caption         = captionHeight();
    const int captionSpace    = caption > 0 ? caption + m_p->m_coverFlow.labelSpacing : 0;
    const qreal reflection    = m_p->m_coverFlow.showReflection ? m_p->m_coverFlow.reflectionHeight / 100.0 : 0.0;
    const int gap             = reflection > 0.0 ? m_p->m_coverFlow.reflectionGap : 0;
    const bool overlay        = labelsOverlapReflections();
    const int frameSpace      = 2 * m_p->m_coverFlow.frameWidth;
    const int availableHeight = viewport()->height() - 16 - frameSpace;
    const int height = static_cast<int>((availableHeight - (overlay ? 0 : captionSpace) - gap) / (1.0 + reflection));

    return {std::max(1, static_cast<int>(viewport()->width() * 0.45) - frameSpace),
            std::max(1, overlay ? std::min(height, availableHeight - captionSpace) : height)};
}

QPolygonF CoverFlowView::coverQuad(int item) const
{
    const qreal distance = (item - m_position) * (m_view->isRightToLeft() ? -1.0 : 1.0);
    const qreal depth    = std::abs(distance);
    if(item < 0 || item >= itemCount() || depth > sideCoverCount()) {
        return {};
    }

    const auto& settings = m_p->m_coverFlow;

    const auto size     = effectiveIconSize();
    const qreal scale   = std::max(settings.minArtworkSize / 100.0, std::pow(settings.sizeProgression / 100.0, depth));
    const qreal turn    = std::min(1.0, depth);
    const qreal angle   = turn * settings.sideArtworkTilt * std::numbers::pi / 180.0 * (distance < 0.0 ? -1.0 : 1.0);
    const qreal shift   = std::copysign((std::min(depth, 1.0) * settings.centreSpacing / 100.0)
                                            + (std::max(0.0, depth - 1.0) * settings.sideSpacing / 100.0),
                                        distance);
    const qreal centreX = (viewport()->width() / 2.0) + (shift * size.width());
    const qreal top     = coverTop();
    const qreal centreY = top + (size.height() / 2.0);
    const qreal focal   = size.width() * 2.8;

    QPolygonF quad;
    for(const auto& corner : {QPointF{-0.5, -0.5}, QPointF{0.5, -0.5}, QPointF{0.5, 0.5}, QPointF{-0.5, 0.5}}) {
        const qreal x           = corner.x() * size.width() * scale;
        const qreal y           = corner.y() * size.height() * scale;
        const qreal perspective = focal / (focal - (x * std::sin(angle) * settings.perspective / 100.0));
        quad.append({centreX + (x * std::cos(angle) * perspective), centreY + (y * perspective)});
    }

    return quad;
}

QRect CoverFlowView::captionRect() const
{
    const auto& settings = m_p->m_coverFlow;

    const int height        = captionHeight();
    const int artworkHeight = effectiveIconSize().height();
    const int reflection
        = !labelsOverlapReflections() && settings.showReflection && settings.reflectionHeight > 0
            ? static_cast<int>(artworkHeight * settings.reflectionHeight / 100.0) + settings.reflectionGap
            : 0;

    const int top = settings.labelsAboveArtwork
                      ? coverTop() - settings.frameWidth - settings.labelSpacing - height
                      : coverTop() + artworkHeight + std::max(reflection, settings.frameWidth) + settings.labelSpacing;
    return {8, top, std::max(0, viewport()->width() - 16), height};
}

std::vector<int> CoverFlowView::paintedItems() const
{
    std::vector<int> items;

    const int first = std::max(0, static_cast<int>(std::ceil(m_position - sideCoverCount())));
    const int last  = std::min(itemCount() - 1, static_cast<int>(std::floor(m_position + sideCoverCount())));

    for(int item{first}; item <= last; ++item) {
        items.push_back(item);
    }
    std::ranges::stable_sort(
        items, [this](int lhs, int rhs) { return std::abs(lhs - m_position) > std::abs(rhs - m_position); });

    return items;
}

void CoverFlowView::drawItem(QPainter* painter, int item, ExpandedTreeView::CoverFlowStyleOption::Element element) const
{
    auto quad = coverQuad(item);
    if(quad.isEmpty() || !quad.boundingRect().intersects(viewport()->rect())) {
        return;
    }

    const auto index = m_p->iconItemIndex(viewItem(item).index);

    ExpandedTreeView::CoverFlowStyleOption opt;
    m_view->initViewItemOption(&opt);

    opt.settings              = m_p->m_coverFlow;
    opt.settings.itemsPerSide = sideCoverCount();
    opt.element               = element;
    opt.depth                 = std::abs(item - m_position);
    opt.cornerRadius          = m_p->m_iconItemCornerRadius;
    opt.decorationSize        = effectiveIconSize();
    opt.rect                  = {QPoint{}, opt.decorationSize};

    opt.state.setFlag(QStyle::State_Selected, m_view->selectionModel()->isSelected(index));
    opt.state.setFlag(QStyle::State_HasFocus,
                      m_view->hasFocus() && m_view->currentIndex().siblingAtColumn(0) == index.siblingAtColumn(0));
    opt.state.setFlag(QStyle::State_MouseOver, index.siblingAtColumn(0) == m_p->m_hoverIndex);
    opt.state.setFlag(QStyle::State_Enabled, m_view->isEnabled() && (index.flags() & Qt::ItemIsEnabled));

    if(element == ExpandedTreeView::CoverFlowStyleOption::Element::Reflection) {
        const QPointF gap{0, static_cast<qreal>(opt.settings.reflectionGap)};
        quad = {quad[3] + gap, quad[2] + gap, 2 * quad[2] - quad[1] + gap, 2 * quad[3] - quad[0] + gap};
    }
    const QSizeF size{opt.decorationSize};
    const QPolygonF source{QPointF{0, 0}, QPointF{size.width(), 0}, QPointF{size.width(), size.height()},
                           QPointF{0, size.height()}};

    QTransform transform;
    if(QTransform::quadToQuad(source, quad, transform)) {
        painter->save();
        painter->setTransform(transform, true);
        delegate(index)->paint(painter, opt, index);
        painter->restore();
    }
}

int CoverFlowView::captionHeight() const
{
    if(!m_p->m_coverFlow.showLabels || m_p->m_coverFlow.labelsOnArtwork
       || m_p->m_captionDisplay == ExpandedTreeView::CaptionDisplay::None || empty()) {
        return 0;
    }

    const int item   = std::clamp(static_cast<int>(std::llround(m_position)), 0, itemCount() - 1);
    const auto index = viewItem(item).index;
    if(m_captionHeight >= 0 && m_captionWidth == viewport()->width() && m_captionIndex == index) {
        return m_captionHeight;
    }

    m_captionIndex = index;
    m_captionWidth = viewport()->width();

    ExpandedTreeView::CoverFlowStyleOption opt;
    m_view->initViewItemOption(&opt);

    opt.element        = ExpandedTreeView::CoverFlowStyleOption::Element::Caption;
    opt.settings       = m_p->m_coverFlow;
    opt.rect           = {0, 0, std::max(1, viewport()->width() - 16), viewport()->height()};
    opt.decorationSize = {0, 0};

    m_captionHeight = std::min(delegate(index)->sizeHint(opt, index).height(), std::max(1, viewport()->height() / 3));
    return m_captionHeight;
}

bool CoverFlowView::labelsOverlapReflections() const
{
    const auto& settings = m_p->m_coverFlow;

    return settings.overlayLabelsOnReflections && !settings.labelsAboveArtwork && !settings.labelsOnArtwork
        && settings.showReflection && settings.reflectionHeight > 0;
}

int CoverFlowView::coverTop() const
{
    const auto& settings = m_p->m_coverFlow;

    const int caption      = captionHeight();
    const int captionSpace = caption > 0 ? caption + settings.labelSpacing : 0;
    const int height       = effectiveIconSize().height();
    const int reflection   = settings.showReflection && settings.reflectionHeight > 0
                               ? static_cast<int>(height * settings.reflectionHeight / 100.0) + settings.reflectionGap
                               : 0;
    const int reservedSpace
        = labelsOverlapReflections() ? std::max(reflection, captionSpace) : reflection + captionSpace;

    const int top = std::max(8, (viewport()->height() - height - reservedSpace - (2 * settings.frameWidth)) / 2)
                  + settings.frameWidth;
    return top + (settings.labelsAboveArtwork ? captionSpace : 0);
}

int CoverFlowView::sideCoverCount() const
{
    const auto& settings = m_p->m_coverFlow;

    if(settings.itemsPerSide > 0) {
        return settings.itemsPerSide;
    }
    if(settings.sideSpacing == 0) {
        return 1;
    }

    const int width   = effectiveIconSize().width();
    const qreal space = (viewport()->width() / 2.0) - (width * settings.centreSpacing / 100.0);
    const qreal step  = std::max(1.0, width * settings.sideSpacing / 100.0);
    return std::clamp(static_cast<int>(std::ceil(space / step)) + 1, 1, 100);
}

void CoverFlowView::updateCurrentIndex()
{
    if(m_p->m_layingOutItems || !m_view->selectionModel()) {
        return;
    }

    m_p->layoutItems();

    const int item = horizontalScrollBar()->value();
    if(item < 0 || item >= itemCount() || m_p->viewIndex(m_view->currentIndex()) == item) {
        return;
    }

    m_view->setCurrentIndex(m_p->iconItemIndex(viewItem(item).index));
}

void CoverFlowView::centreOn(int item)
{
    m_animation.stop();

    const int duration = m_p->m_coverFlow.animateScrolling
                              && m_view->style()->styleHint(QStyle::SH_Widget_Animation_Duration, nullptr, m_view) > 0
                           ? m_p->m_coverFlow.animationDuration
                           : 0;
    if(duration == 0 || !m_view->isVisible()) {
        m_position = item;
        viewport()->update();
        updateCurrentIndex();
        return;
    }

    m_animation.setDuration(duration);
    m_animation.setStartValue(m_position);
    m_animation.setEndValue(static_cast<qreal>(item));
    m_animation.start();

    updateCurrentIndex();
}
} // namespace Fooyin
