/*
 * Fooyin
 * Copyright © 2023, Luke Taylor <luket@pm.me>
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

#include "filterdelegate.h"

#include "artwork/discartwork.h"
#include "filteritem.h"
#include "internalguisettings.h"

#include <gui/guiutils.h>
#include <gui/scripting/richtext.h>
#include <gui/scripting/richtextutils.h>
#include <gui/widgets/expandedtreeview.h>
#include <gui/widgets/widgetbackground.h>

#include <QApplication>
#include <QPainter>
#include <QPainterPath>

#include <cmath>
#include <cstddef>

constexpr auto IconCaptionMargin     = 20;
constexpr auto RightCaptionTextWidth = 180;
constexpr auto MaxOverlayWidthRatio  = 1.0;

using namespace Qt::StringLiterals;

namespace Fooyin::Filters {
namespace {
QPixmap createArtworkLayer(const QRect& rect, qreal dpr)
{
    QPixmap layer{
        QSize{static_cast<int>(std::ceil(rect.width() * dpr)), static_cast<int>(std::ceil(rect.height() * dpr))}};
    layer.setDevicePixelRatio(dpr);
    layer.fill(Qt::transparent);
    return layer;
}

bool labelsOverlapReflections(const CoverFlowSettings& settings)
{
    return settings.overlayLabelsOnReflections && !settings.labelsAboveArtwork && !settings.labelsOnArtwork
        && settings.showReflection && settings.reflectionHeight > 0;
}

struct PreparedTextBlock
{
    QString text;
    QFont font;
    QColor colour;
    int width{0};
};

struct PreparedTextLine
{
    std::vector<PreparedTextBlock> blocks;
    int totalWidth{0};
    TextBaselineMetrics baseline;
    int maxHeight{0};
};

int alignedLineX(const QRect& rect, int lineWidth, Qt::Alignment alignment)
{
    if(lineWidth < rect.width()) {
        if(alignment & Qt::AlignHCenter) {
            return rect.x() + ((rect.width() - lineWidth) / 2);
        }
        if(alignment & Qt::AlignRight) {
            return rect.right() - lineWidth + 1;
        }
    }

    return rect.x();
}

QColor selectionTextColour(const QStyleOptionViewItem& option)
{
    const auto* view = qobject_cast<const ExpandedTreeView*>(option.widget);
    if(view && view->viewMode() == ExpandedTreeView::ViewMode::Icon) {
        const QStyle* style = view->style();
        if(style && Gui::styleName(style).compare("windows11"_L1, Qt::CaseInsensitive) == 0) {
            if(view->alternatingRowColors() || view->captionDisplay() == ExpandedTreeView::CaptionDisplay::Overlay) {
                return QApplication::palette().color(option.palette.currentColorGroup(), QPalette::HighlightedText);
            }
            return option.palette.color(QPalette::Text);
        }
        if(style && Gui::styleName(style).compare("windowsvista"_L1, Qt::CaseInsensitive) == 0) {
            return option.palette.color(QPalette::Text);
        }
        if(view->captionDisplay() == ExpandedTreeView::CaptionDisplay::Overlay) {
            return QApplication::palette().color(option.palette.currentColorGroup(), QPalette::HighlightedText);
        }
    }
    return option.palette.color(Gui::itemViewSelectionTextRole(option));
}

bool hasAccentHover(const QStyleOptionViewItem& option)
{
    const auto* view = qobject_cast<const ExpandedTreeView*>(option.widget);
    if(!view
       || (view->viewMode() != ExpandedTreeView::ViewMode::Icon && view->viewMode() != ExpandedTreeView::ViewMode::Tree)
       || (view->viewMode() == ExpandedTreeView::ViewMode::Icon
           && view->captionDisplay() == ExpandedTreeView::CaptionDisplay::Overlay)) {
        return false;
    }

    return (option.state & QStyle::State_MouseOver) && Gui::itemViewUsesSelectionText(option);
}

PreparedTextLine prepareTextBlocks(const QStyleOptionViewItem& option, int maxWidth,
                                   const std::vector<RichTextBlock>& blocks)
{
    PreparedTextLine result;
    result.baseline = textBaselineMetrics(option.font);

    const auto selectedColour = selectionTextColour(option);
    const auto defaultColour  = option.palette.color(QPalette::Text);
    const auto linkColour     = option.palette.color(QPalette::Link);
    const bool highlighted    = (option.state & QStyle::State_Selected) || hasAccentHover(option);
    int remainingWidth        = maxWidth;

    for(const auto& block : blocks) {
        if(block.text.isEmpty() || remainingWidth <= 0) {
            continue;
        }

        const QFont font = resolvedRichTextFont(block.format, option.font);
        QColor colour    = resolvedRichTextColour(block.format, defaultColour, linkColour, option.palette);
        if(highlighted) {
            colour = selectedColour;
        }

        const QFontMetrics metrics{font};
        const QString text = metrics.elidedText(block.text, Qt::ElideRight, remainingWidth);
        if(text.isEmpty()) {
            continue;
        }

        PreparedTextBlock prepared;
        prepared.text   = text;
        prepared.font   = font;
        prepared.colour = colour;
        prepared.width  = metrics.horizontalAdvance(text);

        remainingWidth -= prepared.width;
        result.totalWidth += prepared.width;
        result.baseline.expand(metrics);
        result.blocks.push_back(std::move(prepared));

        if(text != block.text) {
            break;
        }
    }

    result.maxHeight = result.baseline.height();

    return result;
}

void drawPreparedTextLine(QPainter* painter, QRect rect, Qt::Alignment alignment, const PreparedTextLine& line)
{
    if(line.blocks.empty() || rect.width() <= 0 || rect.height() <= 0) {
        return;
    }

    int x = alignedLineX(rect, line.totalWidth, alignment);

    for(const auto& block : line.blocks) {
        painter->setFont(block.font);
        painter->setPen(block.colour);
        painter->drawText(QPoint{x, rect.y() + line.baseline.ascent}, block.text);

        x += block.width;
    }
}

QSize richLineSize(const QStyleOptionViewItem& option, int maxWidth, const RichText& richText)
{
    QSize size{0, 0};
    const auto lines = splitRichTextLines(richText);

    for(const auto& line : lines) {
        const PreparedTextLine preparedLine = prepareTextBlocks(option, maxWidth, line.blocks);
        size.setWidth(std::max(size.width(), preparedLine.totalWidth));
        size.rheight() += preparedLine.maxHeight;
    }

    return size;
}

QSize richTextNaturalSize(const QStyleOptionViewItem& option, const RichText& richText)
{
    const auto metrics = measureRichText(richText, option.font);
    return {metrics.width, metrics.firstLineHeight + metrics.extraLineHeight};
}
} // namespace

FilterDelegate::FilterDelegate(QObject* parent)
    : QStyledItemDelegate{parent}
    , m_artworkCornerRadius{0}
    , m_artworkScaling{ArtworkScaling::Fit}
    , m_artworkSelectionFrame{.width = 2}
    , m_highlightHoveredCaptions{true}
    , m_highlightSelectedCaptions{true}
    , m_coverFlowPixmaps{static_cast<qsizetype>(Settings::Gui::Internal::DefaultCoverFlowCacheSize * 1024 * 1024)}
{ }

void FilterDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const
{
    if(const auto* flow = qstyleoption_cast<const ExpandedTreeView::CoverFlowStyleOption*>(&option)) {
        paintCoverFlow(painter, *flow, index);
        return;
    }

    QStyleOptionViewItem opt{option};
    initStyleOption(&opt, index);
    setupFilterOption(&opt, index);

    // initStyleOption will override decorationSize when converting the QPixmap to a QIcon, so restore it here
    opt.decorationSize  = option.decorationSize;
    const QStyle* style = opt.widget ? opt.widget->style() : QApplication::style();

    const auto* view          = qobject_cast<const ExpandedTreeView*>(opt.widget);
    const bool iconMode       = view && view->viewMode() == ExpandedTreeView::ViewMode::Icon;
    const bool hasArtwork     = iconMode && !opt.icon.isNull();
    const bool overlayCaption = iconMode && view->captionDisplay() == ExpandedTreeView::CaptionDisplay::Overlay;
    const bool showCaptions   = !overlayCaption || !view->overlayCaptionsOnInteraction()
                             || (opt.state & (QStyle::State_MouseOver | QStyle::State_Selected))
                             || (view->hasFocus() && index.siblingAtColumn(0) == view->currentIndex().siblingAtColumn(0));
    const QIcon artworkIcon   = hasArtwork ? opt.icon : QIcon{};

    if(view && view->viewMode() != ExpandedTreeView::ViewMode::Flow) {
        WidgetBackground::clearDelegateBackground(opt);
    }

    // Caption highlighting is independent of artwork frames
    QStyleOptionViewItem captionOpt{opt};
    if(iconMode && view->captionDisplay() != ExpandedTreeView::CaptionDisplay::None) {
        if(!m_highlightHoveredCaptions) {
            captionOpt.state &= ~QStyle::State_MouseOver;
        }
        if(!m_highlightSelectedCaptions) {
            captionOpt.state &= ~QStyle::State_Selected;
        }
    }

    Qt::Edges squareEdges;
    if(iconMode) {
        if(view->captionDisplay() == ExpandedTreeView::CaptionDisplay::Bottom) {
            squareEdges = Qt::BottomEdge;
        }
        else if(view->captionDisplay() == ExpandedTreeView::CaptionDisplay::Right) {
            squareEdges = opt.direction == Qt::RightToLeft ? Qt::LeftEdge : Qt::RightEdge;
        }
    }

    const int backgroundRadius = iconMode ? view->iconItemCornerRadius() : 0;

    const auto drawBackground = [&](QStyleOptionViewItem backgroundOpt) {
        painter->save();
        painter->setClipRect(backgroundOpt.rect, Qt::IntersectClip);

        const bool hasBgBrush = backgroundOpt.backgroundBrush.style() != Qt::NoBrush;

        if(backgroundRadius > 0) {
            Gui::clipRoundedRect(*painter, backgroundOpt.rect, backgroundRadius, squareEdges);
        }
        if(!(backgroundOpt.state & QStyle::State_Selected) && hasBgBrush) {
            painter->fillRect(backgroundOpt.rect, backgroundOpt.backgroundBrush);
            backgroundOpt.backgroundBrush = Qt::NoBrush;
        }
        if(iconMode) {
            backgroundOpt.state &= ~QStyle::State_HasFocus;
        }

        Gui::drawRoundedStyleControl(painter, QStyle::CE_ItemViewItem, backgroundOpt, backgroundOpt.widget,
                                     backgroundRadius, squareEdges);
        if(!(backgroundOpt.state & (QStyle::State_Selected | QStyle::State_MouseOver)) && !hasBgBrush
           && backgroundOpt.features.testFlag(QStyleOptionViewItem::Alternate) && backgroundOpt.text.isEmpty()) {
            painter->fillRect(backgroundOpt.rect, backgroundOpt.palette.brush(QPalette::AlternateBase));
        }

        painter->restore();
    };

    const QRect decorationRect = iconMode ? artworkRect(opt) : QRect{};
    QPixmap scaledArtwork;
    if(hasArtwork) {
        const double dpr = opt.widget ? opt.widget->devicePixelRatioF() : 1.0;
        const auto mode  = opt.state.testFlag(QStyle::State_Enabled) ? QIcon::Normal : QIcon::Disabled;
        QSize sourceSize = decorationRect.size();
        if(m_artworkScaling != ArtworkScaling::Fit) {
            const QSize available = artworkIcon.actualSize(sourceSize, mode);
            if(!available.isEmpty() && !sourceSize.isEmpty()) {
                sourceSize = available.scaled(sourceSize, Qt::KeepAspectRatioByExpanding);
            }
        }
        scaledArtwork = Gui::scaleArtworkPixmap(artworkIcon.pixmap(sourceSize, dpr, mode), decorationRect.size(), dpr,
                                                m_artworkScaling);
    }

    const auto drawArtwork = [&]() {
        if(iconMode) {
            drawIconArtwork(painter, opt, decorationRect, scaledArtwork);
        }
    };

    const bool richTreeMode = view && view->viewMode() == ExpandedTreeView::ViewMode::Tree;
    const auto richText     = richTreeMode ? fallbackRichText(opt, index) : RichText{};

    IconCaptionLineList richLines;
    if(!richTreeMode && showCaptions) {
        richLines = iconRichLines(index, captionOpt);
    }

    if(!richText.empty()) {
        painter->save();

        QStyleOptionViewItem backgroundOpt{opt};
        if(opt.state & QStyle::State_Selected) {
            // ExpandedTreeView has already painted the selected row, including its hover state
            backgroundOpt.state &= ~(QStyle::State_Selected | QStyle::State_MouseOver);
            backgroundOpt.backgroundBrush = Qt::NoBrush;
        }

        backgroundOpt.text.clear();
        if(hasArtwork) {
            backgroundOpt.icon = {};
        }

        drawBackground(backgroundOpt);
        drawArtwork();

        const QRect textRect = Gui::itemViewTextRect(opt);
        drawTextBlocks(painter, Gui::itemViewPanelTextOption(opt), textRect, richText.blocks);

        painter->restore();
        return;
    }

    if(!richLines.empty()) {
        painter->save();

        QStyleOptionViewItem backgroundOpt{captionOpt};
        backgroundOpt.text.clear();
        if(hasArtwork) {
            backgroundOpt.icon = {};
        }
        drawBackground(backgroundOpt);

        if(overlayCaption) {
            drawOverlayItem(painter, opt, scaledArtwork, richLines, captionOpt);
        }
        else {
            drawArtwork();
            drawRichTextLines(painter, captionOpt, iconTextRect(opt), richLines, {});
        }

        painter->restore();
        return;
    }

    if(hasArtwork) {
        opt.icon        = {};
        captionOpt.icon = {};
    }
    if(iconMode) {
        drawBackground(captionOpt);
    }
    else {
        style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, opt.widget);
    }
    drawArtwork();
}

QSize FilterDelegate::sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const
{
    if(const auto* flow = qstyleoption_cast<const ExpandedTreeView::CoverFlowStyleOption*>(&option);
       flow && flow->element == ExpandedTreeView::CoverFlowStyleOption::Element::Caption) {
        QStyleOptionViewItem opt{option};
        opt.type    = QStyleOptionViewItem::Type;
        opt.version = QStyleOptionViewItem::Version;
        initStyleOption(&opt, index);
        setupFilterOption(&opt, index);

        int height{0};
        auto lines = iconRichLines(index, opt);
        if(lines.empty() && !opt.text.isEmpty()) {
            lines.emplace_back(fallbackRichText(opt, index));
        }

        const int padding
            = labelsOverlapReflections(flow->settings) ? std::max(4, Gui::itemViewTextMargin(opt.widget, &opt)) : 0;
        for(const auto& line : lines) {
            height += richLineSize(opt, std::max(0, option.rect.width() - (2 * padding)), line.text).height();
        }

        return {option.rect.width(), height > 0 ? height + (2 * padding) : 0};
    }

    QStyleOptionViewItem opt{option};
    const auto* view = qobject_cast<const ExpandedTreeView*>(option.widget);

    // In icon mode ExpandedTreeView asks sizeHint() for every row during layout. Use a
    // layout-only option setup here so we don't fetch Qt::DecorationRole
    // and eagerly start cover loads for every row.
    if(view && view->viewMode() == ExpandedTreeView::ViewMode::Icon) {
        initLayoutOnlyOption(&opt, index);
    }
    else {
        initStyleOption(&opt, index);
        setupFilterOption(&opt, index);
    }

    opt.decorationSize = option.decorationSize;

    const bool iconMode  = view && view->viewMode() == ExpandedTreeView::ViewMode::Icon;
    const QSize textSize = iconMode ? QSize{} : richTextSize(opt, index);
    QSize size           = iconMode ? iconItemSize(opt, index) : Gui::itemViewTextSizeHint(opt, textSize);

    const QSize sizeHint = index.data(Qt::SizeHintRole).toSize();
    if(sizeHint.height() > 0) {
        size.setHeight(sizeHint.height());
    }

    return size;
}

void FilterDelegate::setArtworkCornerRadius(int radius)
{
    m_artworkCornerRadius = std::clamp(radius, 0, 100);
}

void FilterDelegate::setArtworkMargins(const QMargins& margins)
{
    m_artworkMargins = margins;
}

void FilterDelegate::setArtworkScaling(ArtworkScaling scaling)
{
    m_artworkScaling = scaling;
}

void FilterDelegate::setArtworkFrames(const ArtworkFrame& hover, const ArtworkFrame& selection)
{
    m_artworkHoverFrame     = hover;
    m_artworkSelectionFrame = selection;
}

void FilterDelegate::setCaptionHighlighting(bool hover, bool selection)
{
    m_highlightHoveredCaptions  = hover;
    m_highlightSelectedCaptions = selection;
}

void FilterDelegate::setCoverFlowCacheSize(int sizeMb)
{
    m_coverFlowPixmaps.setMaxCost(std::clamp(sizeMb, 1, 1024) * 1024LL * 1024LL);
}

QRect FilterDelegate::artworkRect(const QStyleOptionViewItem& option) const
{
    const auto* view = qobject_cast<const ExpandedTreeView*>(option.widget);

    QStyleOptionViewItem artworkOpt{option};
    artworkOpt.rect = option.rect.marginsRemoved(m_artworkMargins);

    if(view && view->captionDisplay() == ExpandedTreeView::CaptionDisplay::Right) {
        return QStyle::alignedRect(option.direction, Qt::AlignLeft | Qt::AlignVCenter, option.decorationSize,
                                   artworkOpt.rect);
    }

    return QStyle::alignedRect(option.direction, Qt::AlignTop | Qt::AlignHCenter, option.decorationSize,
                               artworkOpt.rect);
}

QRect FilterDelegate::iconTextRect(const QStyleOptionViewItem& option) const
{
    const auto* view = qobject_cast<const ExpandedTreeView*>(option.widget);
    if(!view) {
        return option.rect;
    }

    const QStyle* style = option.widget ? option.widget->style() : QApplication::style();
    QRect rect          = option.rect;
    const int margin    = style->pixelMetric(QStyle::PM_FocusFrameHMargin, &option, option.widget) + 1;

    switch(view->captionDisplay()) {
        case ExpandedTreeView::CaptionDisplay::Right: {
            rect.adjust(margin, 0, -margin, 0);
            const QRect artwork = artworkRect(option);
            if(option.direction == Qt::RightToLeft) {
                rect.setRight(artwork.left() - m_artworkMargins.left() - margin - 1);
            }
            else {
                rect.setLeft(artwork.right() + m_artworkMargins.right() + margin + 1);
            }
            break;
        }
        case ExpandedTreeView::CaptionDisplay::Bottom: {
            const int verticalMargin
                = std::max(2, style->pixelMetric(QStyle::PM_FocusFrameVMargin, &option, option.widget));
            rect.setTop(rect.top() + m_artworkMargins.top() + option.decorationSize.height() + m_artworkMargins.bottom()
                        + verticalMargin);
            rect.adjust(0, 0, 0, -verticalMargin);
            const int horizontalMargin = std::max(4, margin);
            rect.adjust(horizontalMargin, 0, -horizontalMargin, 0);
            break;
        }
        case ExpandedTreeView::CaptionDisplay::Overlay:
            rect = artworkRect(option).adjusted(std::max(4, margin), 0, -std::max(4, margin), 0);
            break;
        case ExpandedTreeView::CaptionDisplay::None:
            break;
    }

    return rect;
}

int FilterDelegate::iconTextWidth(const QStyleOptionViewItem& option) const
{
    const auto* view = qobject_cast<const ExpandedTreeView*>(option.widget);
    if(!view) {
        return -1;
    }

    switch(view->captionDisplay()) {
        case ExpandedTreeView::CaptionDisplay::Right: {
            const int width = iconTextRect(option).width();
            return width > 0 ? width : RightCaptionTextWidth;
        }
        case ExpandedTreeView::CaptionDisplay::Bottom:
        case ExpandedTreeView::CaptionDisplay::Overlay: {
            const int width = iconTextRect(option).width();
            return width > 0 ? width : -1;
        }
        case ExpandedTreeView::CaptionDisplay::None:
            break;
    }

    return -1;
}

IconCaptionLineList FilterDelegate::iconRichLines(const QModelIndex& index, const QStyleOptionViewItem& option)
{
    const auto* view = qobject_cast<const ExpandedTreeView*>(option.widget);
    if(!view
       || (view->viewMode() != ExpandedTreeView::ViewMode::Icon
           && view->viewMode() != ExpandedTreeView::ViewMode::CoverFlow)) {
        return {};
    }

    auto lines = index.data(FilterItem::IconCaptionLines).value<IconCaptionLineList>();
    std::erase_if(lines, [](const auto& line) { return line.text.empty(); });
    return lines;
}

RichText FilterDelegate::fallbackRichText(const QStyleOptionViewItem& option, const QModelIndex& index)
{
    const auto* view = qobject_cast<const ExpandedTreeView*>(option.widget);
    if(view && view->viewMode() == ExpandedTreeView::ViewMode::Tree) {
        const auto richText = index.data(FilterItem::RichColumn).value<RichText>();
        if(!richText.empty()) {
            return richText;
        }
    }

    RichText fallback;

    const QString text = option.text;
    if(text.isEmpty()) {
        return fallback;
    }

    RichTextBlock block;
    block.text        = text;
    block.format.font = option.font;

    fallback.blocks.push_back(std::move(block));
    return fallback;
}

QSize FilterDelegate::richTextSize(const QStyleOptionViewItem& option, const QModelIndex& index) const
{
    const auto richLines = iconRichLines(index, option);
    if(!richLines.empty()) {
        QSize size{0, 0};
        const auto* view    = qobject_cast<const ExpandedTreeView*>(option.widget);
        const int textWidth = iconTextWidth(option);
        const bool constrainWidth
            = view && view->captionDisplay() == ExpandedTreeView::CaptionDisplay::Right && textWidth > 0;

        for(const auto& line : richLines) {
            const QSize lineSize
                = constrainWidth ? richLineSize(option, textWidth, line.text) : richTextNaturalSize(option, line.text);

            size.setWidth(std::max(size.width(), lineSize.width()));
            size.setHeight(size.height() + lineSize.height());
        }

        if(constrainWidth) {
            size.setWidth(textWidth);
        }

        return size;
    }

    const auto richText = fallbackRichText(option, index);
    if(richText.empty()) {
        const QFontMetrics metrics{option.font};
        return metrics.size(Qt::TextSingleLine, option.text);
    }

    return richTextNaturalSize(option, richText);
}

QSize FilterDelegate::iconItemSize(const QStyleOptionViewItem& option, const QModelIndex& index) const
{
    const auto* view = qobject_cast<const ExpandedTreeView*>(option.widget);
    if(!view || view->viewMode() != ExpandedTreeView::ViewMode::Icon) {
        return {};
    }

    const QSize artworkSize
        = option.decorationSize
        + QSize{m_artworkMargins.left() + m_artworkMargins.right(), m_artworkMargins.top() + m_artworkMargins.bottom()};

    if(view->captionDisplay() == ExpandedTreeView::CaptionDisplay::None
       || view->captionDisplay() == ExpandedTreeView::CaptionDisplay::Overlay) {
        return artworkSize;
    }

    const QStyle* style       = option.widget ? option.widget->style() : QApplication::style();
    const QSize textSize      = richTextSize(option, index);
    const int verticalMargin  = std::max(2, style->pixelMetric(QStyle::PM_FocusFrameVMargin, &option, option.widget));
    const int verticalPadding = 2 * verticalMargin;

    switch(view->captionDisplay()) {
        case ExpandedTreeView::CaptionDisplay::Bottom: {
            return {artworkSize.width(), artworkSize.height() + textSize.height() + verticalPadding};
        }
        case ExpandedTreeView::CaptionDisplay::Right: {
            const int itemWidth  = option.rect.width() > 0
                                     ? option.rect.width()
                                     : artworkSize.width() + IconCaptionMargin + RightCaptionTextWidth;
            const int itemHeight = std::max(artworkSize.height(), textSize.height()) + verticalPadding;
            return {itemWidth, itemHeight};
        }
        case ExpandedTreeView::CaptionDisplay::None:
        case ExpandedTreeView::CaptionDisplay::Overlay:
            return artworkSize;
    }

    return {};
}

void FilterDelegate::initLayoutOnlyOption(QStyleOptionViewItem* option, const QModelIndex& index) const
{
    if(!option) {
        return;
    }

    option->index = index;
    option->features &= ~(QStyleOptionViewItem::HasDisplay | QStyleOptionViewItem::HasDecoration
                          | QStyleOptionViewItem::HasCheckIndicator);
    option->text.clear();
    option->icon = {};

    const QVariant fontRole = index.data(Qt::FontRole);
    if(fontRole.isValid() && !fontRole.isNull()) {
        option->font        = qvariant_cast<QFont>(fontRole).resolve(option->font);
        option->fontMetrics = QFontMetrics(option->font);
    }

    const QVariant foregroundRole = index.data(Qt::ForegroundRole);
    if(foregroundRole.canConvert<QBrush>()) {
        option->palette.setBrush(QPalette::Text, qvariant_cast<QBrush>(foregroundRole));
    }

    const QVariant alignmentRole = index.data(Qt::TextAlignmentRole);
    if(alignmentRole.isValid() && !alignmentRole.isNull()) {
        option->displayAlignment = static_cast<Qt::Alignment>(alignmentRole.toInt());
    }

    const QVariant checkStateRole = index.data(Qt::CheckStateRole);
    if(checkStateRole.isValid() && !checkStateRole.isNull()) {
        option->features |= QStyleOptionViewItem::HasCheckIndicator;
        option->checkState = static_cast<Qt::CheckState>(checkStateRole.toInt());
    }

    const QVariant displayRole = index.data(Qt::DisplayRole);
    if(displayRole.isValid() && !displayRole.isNull()) {
        option->text = displayText(displayRole, option->locale);
        if(!option->text.isEmpty()) {
            option->features |= QStyleOptionViewItem::HasDisplay;
        }
    }

    const QVariant backgroundRole = index.data(Qt::BackgroundRole);
    option->backgroundBrush       = qvariant_cast<QBrush>(backgroundRole);

    option->features |= QStyleOptionViewItem::HasDecoration;
    setupFilterOption(option, index);
    option->styleObject = nullptr;
}

void FilterDelegate::setupFilterOption(QStyleOptionViewItem* option, const QModelIndex& index)
{
    if(!option) {
        return;
    }

    const auto* view = qobject_cast<const ExpandedTreeView*>(option->widget);
    if(!view || view->viewMode() != ExpandedTreeView::ViewMode::Icon) {
        return;
    }

    const QString iconLabel = index.data(FilterItem::IconLabel).toString();
    if(!iconLabel.isNull()) {
        option->text = iconLabel;
    }
}

const ArtworkFrame* FilterDelegate::artworkFrame(const QStyleOptionViewItem& option) const
{
    if(m_artworkSelectionFrame.enabled && option.state & QStyle::State_Selected) {
        return &m_artworkSelectionFrame;
    }
    if(m_artworkHoverFrame.enabled && option.state & QStyle::State_MouseOver) {
        return &m_artworkHoverFrame;
    }
    return nullptr;
}

FilterDelegate::ArtworkFrameGeometry FilterDelegate::artworkFrameGeometry(const QStyleOptionViewItem& option,
                                                                          const QRectF& artwork, int cornerRadius) const
{
    const auto* frame = artworkFrame(option);
    if(!frame) {
        return {.rect = artwork, .radius = std::min(artwork.width(), artwork.height()) * cornerRadius / 200.0};
    }

    const QRectF rect  = artwork.intersected(QRectF{option.rect});
    const qreal radius = std::min(rect.width(), rect.height()) * cornerRadius / 200.0;
    const auto* view   = qobject_cast<const ExpandedTreeView*>(option.widget);
    if(view && view->viewMode() == ExpandedTreeView::ViewMode::CoverFlow && !rect.isEmpty()) {
        const int width = std::clamp(frame->width, 1, 20);
        return {.rect = rect.adjusted(-width, -width, width, width), .radius = radius > 0.0 ? radius + width : 0.0};
    }
    if(!view || view->viewMode() != ExpandedTreeView::ViewMode::Icon || rect.isEmpty()) {
        return {.rect = rect, .radius = radius};
    }

    const int width = std::clamp(frame->width, 1, 20);

    QRectF available{option.rect};
    if(option.index.isValid() && option.index.model() == view->model()
       && view->visualRect(option.index) == option.rect) {
        available = view->iconItemPaintRect(option.index).intersected(view->viewport()->rect());
    }

    const QRect textRect = iconTextRect(option);
    if(view->captionDisplay() == ExpandedTreeView::CaptionDisplay::Bottom) {
        available.setBottom(std::min(available.bottom(), static_cast<qreal>(textRect.top())));
    }
    else if(view->captionDisplay() == ExpandedTreeView::CaptionDisplay::Right) {
        if(option.direction == Qt::RightToLeft) {
            available.setLeft(std::max(available.left(), static_cast<qreal>(textRect.right() + 1)));
        }
        else {
            available.setRight(std::min(available.right(), static_cast<qreal>(textRect.left())));
        }
    }

    const qreal outset = std::clamp(std::min({rect.left() - available.left(), available.right() - rect.right(),
                                              rect.top() - available.top(), available.bottom() - rect.bottom()}),
                                    0.0, static_cast<qreal>(width));
    return {.rect = rect.adjusted(-outset, -outset, outset, outset), .radius = radius > 0.0 ? radius + outset : 0.0};
}

void FilterDelegate::drawArtworkFrame(QPainter* painter, const QStyleOptionViewItem& option,
                                      const ArtworkFrameGeometry& geometry) const
{
    const QRectF rect = geometry.rect;
    if(rect.isEmpty()) {
        return;
    }

    const auto* frame = artworkFrame(option);
    if(!frame) {
        return;
    }

    const auto group  = !(option.state & QStyle::State_Enabled) ? QPalette::Disabled
                      : option.state & QStyle::State_Active     ? QPalette::Active
                                                                : QPalette::Inactive;
    const qreal width = std::min<qreal>(std::clamp(frame->width, 1, 20), std::min(rect.width(), rect.height()) / 2.0);

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);

    if(frame) {
        QColor colour = frame->colour.isValid() ? frame->colour : option.palette.color(group, QPalette::Highlight);
        if(frame == &m_artworkHoverFrame && !frame->colour.isValid()) {
            colour.setAlphaF(colour.alphaF() * 0.65F);
        }

        QPainterPath border;
        border.setFillRule(Qt::OddEvenFill);
        border.addRect(rect.adjusted(-1.0, -1.0, 1.0, 1.0));

        const QRectF inner = rect.adjusted(width, width, -width, -width);
        if(!inner.isEmpty()) {
            const qreal radius = std::max(0.0, geometry.radius - width);
            border.addRoundedRect(inner, radius, radius);
        }

        painter->fillPath(border, colour);
    }

    painter->restore();
}

void FilterDelegate::drawArtworkLayer(QPainter* painter, const ArtworkFrameGeometry& geometry, const QPointF& position,
                                      const QPixmap& layer)
{
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    QPainterPath mask;
    mask.addRoundedRect(geometry.rect, geometry.radius, geometry.radius);
    painter->setClipPath(mask, Qt::IntersectClip);
    painter->drawPixmap(position, layer);
    painter->restore();
}

void FilterDelegate::drawIconArtwork(QPainter* painter, const QStyleOptionViewItem& option, const QRect& rect,
                                     const QPixmap& artwork) const
{
    const auto* view = qobject_cast<const ExpandedTreeView*>(option.widget);
    painter->save();

    const Qt::Alignment alignment = view && view->captionDisplay() == ExpandedTreeView::CaptionDisplay::Bottom
                                      ? Qt::AlignHCenter | Qt::AlignBottom
                                      : Qt::AlignCenter;
    const QRect imageRect = artwork.isNull() ? rect
                                             : QStyle::alignedRect(Qt::LeftToRight, alignment,
                                                                   artwork.deviceIndependentSize().toSize(), rect);
    if(artworkFrame(option)) {
        const auto geometry   = artworkFrameGeometry(option, imageRect, m_artworkCornerRadius);
        const QRect layerRect = geometry.rect.toAlignedRect();
        const qreal dpr       = option.widget ? option.widget->devicePixelRatioF() : 1.0;
        QPixmap layer         = createArtworkLayer(layerRect, dpr);
        {
            QPainter layerPainter{&layer};
            layerPainter.setRenderHints(painter->renderHints());
            layerPainter.translate(-layerRect.topLeft());
            layerPainter.save();
            layerPainter.setClipRect(option.rect);

            layerPainter.drawPixmap(imageRect.topLeft(), artwork);

            layerPainter.restore();
            drawArtworkFrame(&layerPainter, option, geometry);
        }

        drawArtworkLayer(painter, geometry, layerRect.topLeft(), layer);
    }
    else {
        painter->setClipRect(option.rect, Qt::IntersectClip);
        Gui::drawRoundedPixmap(*painter, rect, alignment, artwork, m_artworkCornerRadius);
    }

    painter->restore();
}

void FilterDelegate::drawOverlayItem(QPainter* painter, const QStyleOptionViewItem& option, const QPixmap& artwork,
                                     const IconCaptionLineList& lines, QStyleOptionViewItem captionOption) const
{
    const QRect decorationRect = artworkRect(option);
    const QRectF imageRect     = artwork.isNull()
                                   ? decorationRect
                                   : QStyle::alignedRect(Qt::LeftToRight, Qt::AlignHCenter | Qt::AlignBottom,
                                                         artwork.deviceIndependentSize().toSize(), decorationRect);

    const qreal dpr       = option.widget ? option.widget->devicePixelRatioF() : 1.0;
    const auto geometry   = artworkFrameGeometry(option, imageRect, m_artworkCornerRadius);
    const QRect layerRect = geometry.rect.toAlignedRect();

    QPixmap layer = createArtworkLayer(layerRect, dpr);
    {
        QPainter layerPainter{&layer};
        layerPainter.setRenderHints(painter->renderHints());
        layerPainter.translate(-layerRect.topLeft());
        layerPainter.save();
        layerPainter.setClipRect(option.rect);
        layerPainter.drawPixmap(imageRect.topLeft(), artwork);

        for(const auto role : {QPalette::Text, QPalette::Link}) {
            if(captionOption.palette.color(role).lightness() < 128) {
                captionOption.palette.setColor(role, Qt::white);
            }
        }
        const int margin     = std::max(4, Gui::itemViewTextMargin(option.widget, &option));
        const QRect textRect = imageRect.adjusted(margin, 0, -margin, 0).toAlignedRect();
        drawRichTextLines(&layerPainter, captionOption, textRect, lines, imageRect);

        layerPainter.restore();
        drawArtworkFrame(&layerPainter, option, geometry);
    }

    // Mask artwork, captions and the frame together to avoid seams at antialiased edges
    drawArtworkLayer(painter, geometry, layerRect.topLeft(), layer);
}

void FilterDelegate::drawRichTextLines(QPainter* painter, const QStyleOptionViewItem& option, QRect rect,
                                       const IconCaptionLineList& lines, const QRectF& artwork) const
{
    if(lines.empty() || rect.width() <= 0 || rect.height() <= 0) {
        return;
    }

    const auto* view = qobject_cast<const ExpandedTreeView*>(option.widget);
    const bool coverFlowOverlay
        = view && view->viewMode() == ExpandedTreeView::ViewMode::CoverFlow && !artwork.isEmpty();
    const bool overlayCaption = coverFlowOverlay
                             || (view && view->viewMode() == ExpandedTreeView::ViewMode::Icon
                                 && view->captionDisplay() == ExpandedTreeView::CaptionDisplay::Overlay);
    const int cornerRadius
        = coverFlowOverlay ? (view->coverFlowSettings().style == CoverStyle::Cover ? view->iconItemCornerRadius() : 100)
                           : m_artworkCornerRadius;
    const qreal radius = overlayCaption ? std::min(artwork.width(), artwork.height()) * cornerRadius / 200.0 : 0.0;
    const int maxWidth = rect.width();

    struct CaptionLine
    {
        PreparedTextLine prepared;
        Qt::Alignment alignment;
        RichText text;
    };

    int totalHeight{0};
    std::vector<CaptionLine> preparedLines;

    for(const auto& line : lines) {
        auto logicalLines = splitRichTextLines(line.text);
        if(logicalLines.empty()) {
            PreparedTextLine prepared;
            prepared.baseline  = textBaselineMetrics(option.font);
            prepared.maxHeight = prepared.baseline.height();
            totalHeight += prepared.maxHeight;
            preparedLines.push_back({.prepared = std::move(prepared), .alignment = line.alignment, .text = {}});
            continue;
        }

        for(auto& logicalLine : logicalLines) {
            auto prepared = prepareTextBlocks(option, maxWidth, logicalLine.blocks);
            totalHeight += prepared.maxHeight;
            preparedLines.push_back(
                {.prepared = std::move(prepared), .alignment = line.alignment, .text = std::move(logicalLine)});
        }
    }

    painter->save();
    painter->setClipRect(option.rect, Qt::IntersectClip);

    if(overlayCaption) {
        const QStyle* style = option.widget ? option.widget->style() : QApplication::style();

        const int padding = std::max(2, style->pixelMetric(QStyle::PM_FocusFrameVMargin, &option, option.widget));
        const QRectF visibleArtwork = coverFlowOverlay ? artwork : artwork.intersected(QRectF{artworkRect(option)});
        const qreal height = std::min(visibleArtwork.height(), static_cast<qreal>(totalHeight + (2 * padding)));

        const QRectF background{visibleArtwork.left(), visibleArtwork.bottom() - height, visibleArtwork.width(),
                                height};
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setClipRect(visibleArtwork, Qt::IntersectClip);

        const bool selected     = option.state & QStyle::State_Selected;
        QColor backgroundColour = selected ? option.palette.color(QPalette::Highlight) : QColor{Qt::black};
        backgroundColour.setAlpha(selected ? 230 : 180);

        painter->fillRect(background, backgroundColour);
        if(!coverFlowOverlay && !selected && option.state & QStyle::State_MouseOver) {
            QStyleOptionViewItem hoverOpt{option};
            hoverOpt.rect            = background.toAlignedRect();
            hoverOpt.backgroundBrush = Qt::NoBrush;
            hoverOpt.palette.setBrush(QPalette::Base, Qt::NoBrush);
            hoverOpt.features.setFlag(QStyleOptionViewItem::Alternate, false);
            style->drawPrimitive(QStyle::PE_PanelItemViewItem, &hoverOpt, painter, option.widget);
        }
        rect.setTop(static_cast<int>(std::ceil(background.top() + padding)));
        rect.setBottom(static_cast<int>(std::ceil(background.bottom() - padding)) - 1);
        painter->setClipRect(rect, Qt::IntersectClip);
    }

    int y = rect.y();
    if(view && view->captionDisplay() == ExpandedTreeView::CaptionDisplay::Right && totalHeight < rect.height()) {
        y += (rect.height() - totalHeight) / 2;
    }

    for(const auto& [prepared, alignment, text] : preparedLines) {
        if(y > rect.bottom()) {
            break;
        }

        QRect lineRect{rect.x(), y, rect.width(), prepared.maxHeight};
        if(radius > 0.0) {
            // Elide against the narrowest part of the curve spanned by this line
            // TODO: Add option to adjust height of inline captions? Otherwise, text at the bottom won't be usable
            //       with circular icons configured
            const qreal distance
                = std::clamp(std::max(artwork.top() + radius - lineRect.top(),
                                      lineRect.bottom() + 1 - (artwork.y() + artwork.height() - radius)),
                             0.0, radius);
            const auto inset
                = static_cast<int>(std::ceil(radius - std::sqrt((radius * radius) - (distance * distance))));
            lineRect.adjust(inset, 0, -inset, 0);

            auto fittedLine     = prepareTextBlocks(option, lineRect.width(), text.blocks);
            fittedLine.baseline = prepared.baseline;
            drawPreparedTextLine(painter, lineRect, alignment, fittedLine);
        }
        else {
            drawPreparedTextLine(painter, lineRect, alignment, prepared);
        }
        y += prepared.maxHeight;
    }

    painter->restore();
}

void FilterDelegate::drawTextBlocks(QPainter* painter, const QStyleOptionViewItem& option, QRect rect,
                                    const std::vector<RichTextBlock>& blocks)
{
    RichText richText;
    richText.blocks = blocks;

    const auto logicalLines = splitRichTextLines(richText);
    if(logicalLines.empty()) {
        return;
    }

    std::vector<PreparedTextLine> preparedLines;
    preparedLines.reserve(logicalLines.size());

    int totalHeight{0};
    for(const auto& logicalLine : logicalLines) {
        auto preparedLine = prepareTextBlocks(option, rect.width(), logicalLine.blocks);
        totalHeight += preparedLine.maxHeight;
        preparedLines.push_back(std::move(preparedLine));
    }

    int y = rect.y();
    if(totalHeight < rect.height()) {
        y += (rect.height() - totalHeight) / 2;
    }

    for(const auto& preparedLine : preparedLines) {
        if(y > rect.bottom()) {
            break;
        }

        drawPreparedTextLine(painter, {rect.x(), y, rect.width(), preparedLine.maxHeight}, option.displayAlignment,
                             preparedLine);
        y += preparedLine.maxHeight;
    }
}

void FilterDelegate::paintCoverFlow(QPainter* painter, const ExpandedTreeView::CoverFlowStyleOption& option,
                                    const QModelIndex& index) const
{
    QStyleOptionViewItem opt{option};
    initStyleOption(&opt, index);
    setupFilterOption(&opt, index);

    opt.decorationSize = option.decorationSize;
    opt.state &= ~(QStyle::State_Selected | QStyle::State_HasFocus);

    if(option.element == ExpandedTreeView::CoverFlowStyleOption::Element::Caption) {
        paintCoverFlowCaption(painter, opt, option.settings, index);
        return;
    }

    const auto& settings  = option.settings;
    const bool reflection = option.element == ExpandedTreeView::CoverFlowStyleOption::Element::Reflection;
    if(reflection && (!settings.showReflection || settings.reflectionHeight == 0 || settings.reflectionOpacity == 0)) {
        return;
    }

    // At 100% fading, each step away from the centre halves the opacity
    const double fadeStrength = std::clamp(settings.backgroundBlending / 100.0, 0.0, 1.0);
    const double opacity      = std::exp2(-fadeStrength * std::max(0.0, option.depth));
    QPixmap pixmap            = coverFlowPixmap(opt, index, settings.style);
    QRectF pixmapRect{opt.rect};
    const bool disc                = (settings.style != CoverStyle::Cover);
    const QPainterPath discOutline = disc ? Gui::discArtworkPath(pixmapRect, settings.style) : QPainterPath{};

    if(reflection && !pixmap.isNull()) {
        const QString key       = u"fooyin-cover-flow-%1-%2-%3"_s.arg(pixmap.cacheKey())
                                      .arg(settings.reflectionHeight)
                                      .arg(settings.reflectionOpacity);
        const int sourceHeight  = pixmap.height();
        const qreal height      = sourceHeight * settings.reflectionHeight / 100.0;
        const int croppedHeight = std::min(sourceHeight, static_cast<int>(std::ceil(height)) + 1);

        QPixmap mirror;
        if(const auto* cached = m_coverFlowPixmaps.object(key)) {
            mirror = *cached;
        }
        else {
            QImage image = pixmap.toImage()
                               .copy(0, sourceHeight - croppedHeight, pixmap.width(), croppedHeight)
                               .transformed(QTransform::fromScale(1, -1))
                               .convertToFormat(QImage::Format_ARGB32_Premultiplied);
            image.setDevicePixelRatio(1.0);

            QPainter mask{&image};
            mask.setCompositionMode(QPainter::CompositionMode_DestinationIn);

            QLinearGradient fade{0, 0, 0, height};
            fade.setColorAt(0, QColor::fromRgbF(0, 0, 0, static_cast<float>(settings.reflectionOpacity) / 100.0F));
            fade.setColorAt(1, Qt::transparent);

            mask.fillRect(image.rect(), fade);
            mask.end();

            mirror = QPixmap::fromImage(image);
            mirror.setDevicePixelRatio(pixmap.devicePixelRatio());
            cacheCoverFlowPixmap(key, mirror);
        }
        pixmapRect.setHeight(pixmapRect.height() * mirror.height() / sourceHeight);
        pixmap = std::move(mirror);
    }

    painter->save();

    if(disc) {
        painter->setRenderHint(QPainter::Antialiasing);
    }
    painter->setOpacity(painter->opacity() * (reflection ? opacity : 1.0));

    const bool inlineCaption = !reflection && settings.showLabels && settings.labelsOnArtwork && option.depth < 0.5;
    const auto drawArtwork   = [&](QPainter* target) {
        if(!pixmap.isNull()) {
            target->drawPixmap(pixmapRect, pixmap, pixmap.rect());
        }
        else if(!reflection) {
            if(disc) {
                target->fillPath(discOutline, opt.palette.brush(QPalette::AlternateBase));
            }
            else {
                target->fillRect(opt.rect, opt.palette.brush(QPalette::AlternateBase));
            }
        }

        if(!reflection) {
            QColor shade = opt.palette.color(QPalette::Base);
            shade.setAlphaF(static_cast<float>(1.0 - opacity));
            if(disc) {
                target->fillPath(discOutline, shade);
            }
            else {
                target->fillRect(opt.rect, shade);
            }
        }

        if(inlineCaption) {
            target->save();
            if(disc) {
                target->setClipPath(discOutline, Qt::IntersectClip);
            }
            paintCoverFlowCaption(target, opt, settings, index);
            target->restore();
        }
    };

    if(inlineCaption || (!reflection && artworkFrame(option))) {
        const auto geometry   = artworkFrameGeometry(option, opt.rect, disc ? 100 : option.cornerRadius);
        const QRect layerRect = geometry.rect.toAlignedRect();
        const qreal dpr       = painter->device()->devicePixelRatioF();

        QPixmap layer = createArtworkLayer(layerRect, dpr);
        {
            QPainter layerPainter{&layer};
            layerPainter.setRenderHints(painter->renderHints());
            layerPainter.translate(-layerRect.topLeft());
            drawArtwork(&layerPainter);

            drawArtworkFrame(&layerPainter, option, geometry);
        }
        drawArtworkLayer(painter, geometry, layerRect.topLeft(), layer);
    }
    else {
        if(!disc) {
            Gui::clipRoundedRect(*painter, opt.rect, option.cornerRadius);
        }
        drawArtwork(painter);
    }

    painter->restore();
}

void FilterDelegate::paintCoverFlowCaption(QPainter* painter, QStyleOptionViewItem option,
                                           const CoverFlowSettings& settings, const QModelIndex& index) const
{
    auto lines = iconRichLines(index, option);
    if(lines.empty() && !option.text.isEmpty()) {
        lines.emplace_back(fallbackRichText(option, index));
    }
    for(auto& line : lines) {
        line.alignment = Qt::AlignHCenter;
    }

    if(settings.labelsOnArtwork) {
        for(const auto role : {QPalette::Text, QPalette::Link}) {
            if(option.palette.color(role).lightness() < 128) {
                option.palette.setColor(role, Qt::white);
            }
        }

        const int margin = std::max(4, Gui::itemViewTextMargin(option.widget, &option));
        drawRichTextLines(painter, option, option.rect.adjusted(margin, 0, -margin, 0), lines, option.rect);
        return;
    }

    QRect textRect{option.rect};

    if(!lines.empty() && labelsOverlapReflections(settings)) {
        int width{0};
        for(const auto& line : lines) {
            width = std::max(width, richTextNaturalSize(option, line.text).width());
        }

        const auto* view = qobject_cast<const ExpandedTreeView*>(option.widget);
        const int maximumWidth
            = view ? static_cast<int>(view->effectiveIconSize().width() * MaxOverlayWidthRatio) : option.rect.width();
        const int padding = std::max(4, Gui::itemViewTextMargin(option.widget, &option));

        const QRect background = QStyle::alignedRect(
            option.direction, Qt::AlignHCenter | Qt::AlignTop,
            {std::min({option.rect.width(), maximumWidth, width + (4 * padding)}), option.rect.height()}, option.rect);

        painter->save();
        painter->setClipRect(option.rect, Qt::IntersectClip);
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor{0, 0, 0, 180});
        painter->drawRoundedRect(background, padding, padding);

        if(option.palette.color(QPalette::Text).lightness() < 128) {
            option.palette.setColor(QPalette::Text, Qt::white);
        }

        textRect = background.adjusted(padding, padding, -padding, -padding);
        drawRichTextLines(painter, option, textRect, lines, {});
        painter->restore();
        return;
    }

    drawRichTextLines(painter, option, textRect, lines, {});
}

QPixmap FilterDelegate::coverFlowPixmap(const QStyleOptionViewItem& option, const QModelIndex& index,
                                        CoverStyle style) const
{
    const bool placeholder    = style != CoverStyle::Cover && index.data(FilterItem::IsPlaceholderCover).toBool();
    const QVariant decoration = placeholder ? QVariant{} : index.data(Qt::DecorationRole);
    qint64 sourceKey{0};
    switch(decoration.userType()) {
        case QMetaType::QPixmap:
            sourceKey = decoration.value<QPixmap>().cacheKey();
            break;
        case QMetaType::QImage:
            sourceKey = decoration.value<QImage>().cacheKey();
            break;
        case QMetaType::QIcon:
            sourceKey = decoration.value<QIcon>().cacheKey();
            break;
        default:
            break;
    }

    const qreal dpr = option.widget ? option.widget->devicePixelRatioF() : 1.0;
    const auto mode = Gui::itemViewIconMode(option);
    if(sourceKey == 0 && !placeholder) {
        sourceKey = option.icon.cacheKey();
    }

    const QColor fallbackColour = option.palette.color(QPalette::Mid);
    const QString key           = u"cover-%1-%2-%3-%4-%5-%6-%7-%8-%9-%10-%11"_s.arg(decoration.userType())
                                      .arg(sourceKey)
                                      .arg(option.decorationSize.width())
                                      .arg(option.decorationSize.height())
                                      .arg(dpr)
                                      .arg(static_cast<int>(mode))
                                      .arg(option.palette.cacheKey())
                                      .arg(QIcon::themeName())
                                      .arg(reinterpret_cast<quintptr>(QApplication::style()))
                                      .arg(static_cast<int>(style))
                                      .arg(fallbackColour.rgba());
    if(const auto* cached = m_coverFlowPixmaps.object(key)) {
        return *cached;
    }

    QPixmap pixmap = placeholder ? QPixmap{} : option.icon.pixmap(option.decorationSize, dpr, mode);
    if(style != CoverStyle::Cover) {
        pixmap = Gui::renderDiscArtwork(pixmap, option.decorationSize, dpr, style, fallbackColour);
    }
    cacheCoverFlowPixmap(key, pixmap);
    return pixmap;
}

void FilterDelegate::cacheCoverFlowPixmap(const QString& key, const QPixmap& pixmap) const
{
    if(pixmap.isNull()) {
        return;
    }

    const auto bytes = static_cast<qsizetype>(pixmap.width()) * pixmap.height() * pixmap.depth() / 8;
    m_coverFlowPixmaps.insert(key, new QPixmap(pixmap), bytes);
}
} // namespace Fooyin::Filters

#include "moc_filterdelegate.cpp"
