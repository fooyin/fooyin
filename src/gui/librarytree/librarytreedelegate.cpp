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

#include "librarytreedelegate.h"

#include "librarytreeitem.h"
#include "scripting/richtextdelegateutils.h"

#include <gui/guiutils.h>
#include <gui/iconloader.h>
#include <gui/scripting/richtext.h>
#include <gui/scripting/richtextutils.h>
#include <gui/widgets/widgetbackground.h>

#include <QApplication>
#include <QPainter>

constexpr auto RightContentPadding = 5;

namespace Fooyin {
namespace {
struct DrawTextResult
{
    int totalWidth{0};
    TextBaselineMetrics baseline;
};

struct PaintLine
{
    DrawTextResult measure;
    RichText text;
    int ascent{0};
    int height{0};
};

struct PaintBlock
{
    std::vector<PaintLine> lines;
    int width{0};
    int height{0};
};

RichText fallbackRichText(const QStyleOptionViewItem& option, const QModelIndex& index, const RichText& rightText)
{
    auto richText = index.data(LibraryTreeItem::RichTitle).value<RichText>();
    if(!richText.empty() || !rightText.empty()) {
        return richText;
    }

    RichText fallback;
    const QString text = index.data(Qt::DisplayRole).toString();
    if(text.isEmpty()) {
        return fallback;
    }

    RichTextBlock block;
    block.text        = text;
    block.format.font = option.font;
    fallback.blocks.push_back(std::move(block));
    return fallback;
}

RichText rightRichText(const QModelIndex& index)
{
    return index.data(LibraryTreeItem::RightRichTitle).value<RichText>();
}

DrawTextResult measureTextBlocks(const QStyleOptionViewItem& option, QRect rect,
                                 const std::vector<RichTextBlock>& blocks)
{
    DrawTextResult result;

    for(const auto& block : blocks) {
        if(block.text.isEmpty() || rect.width() <= 0) {
            continue;
        }

        const QFont font = resolvedRichTextFont(block.format, option.font);
        const QFontMetrics metrics{font};
        const QString text = metrics.elidedText(block.text, Qt::ElideRight, rect.width());
        if(text.isEmpty()) {
            continue;
        }

        const int width = metrics.horizontalAdvance(text);
        rect.setWidth(std::max(0, rect.width() - width));
        rect.moveLeft(rect.x() + width);
        result.totalWidth += width;
        result.baseline.expand(metrics);
    }

    return result;
}

void paintTextBlocks(QPainter* painter, const QStyleOptionViewItem& option, QRect rect, const DrawTextResult& measured,
                     const std::vector<RichTextBlock>& blocks)
{
    const auto defaultColour  = option.palette.color(QPalette::Text);
    const auto selectedColour = option.palette.color(Gui::itemViewSelectionTextRole(option));
    const auto linkColour     = option.palette.color(QPalette::Link);
    const bool highlighted    = Gui::itemViewUsesSelectionText(option);

    int x = rect.x();
    if(measured.totalWidth < rect.width() && option.displayAlignment & Qt::AlignHCenter) {
        x += (rect.width() - measured.totalWidth) / 2;
    }
    else if(measured.totalWidth < rect.width() && option.displayAlignment & Qt::AlignRight) {
        x += rect.width() - measured.totalWidth;
    }

    for(const auto& block : blocks) {
        if(block.text.isEmpty() || x > rect.right()) {
            continue;
        }

        const QFont font = resolvedRichTextFont(block.format, option.font);
        painter->setFont(font);

        QColor colour = resolvedRichTextColour(block.format, defaultColour, linkColour, option.palette);
        if(highlighted) {
            colour = selectedColour;
        }
        painter->setPen(colour);

        const QFontMetrics metrics{font};
        const QString text = metrics.elidedText(block.text, Qt::ElideRight, std::max(0, rect.right() - x + 1));
        if(text.isEmpty()) {
            continue;
        }

        painter->drawText(QPoint{x, rect.y()}, text);
        x += metrics.horizontalAdvance(text);
    }
}

PaintBlock measureDrawTextBlock(const QStyleOptionViewItem& option, const QRect& rect,
                                const std::vector<RichText>& lines)
{
    PaintBlock block;
    block.lines.reserve(lines.size());

    for(const auto& line : lines) {
        const DrawTextResult measure = measureTextBlocks(option, rect, line.blocks);
        TextBaselineMetrics baseline = textBaselineMetrics(option.font);
        baseline.ascent              = std::max(baseline.ascent, measure.baseline.ascent);
        baseline.descent             = std::max(baseline.descent, measure.baseline.descent);

        block.width = std::max(block.width, measure.totalWidth);
        block.height += baseline.height();
        block.lines.push_back(
            {.measure = measure, .text = line, .ascent = baseline.ascent, .height = baseline.height()});
    }

    return block;
}

void paintMeasuredBlock(QPainter* painter, const QStyleOptionViewItem& option, QRect rect, const PaintBlock& block)
{
    int y{rect.y()};

    for(const auto& line : block.lines) {
        if(line.measure.totalWidth > 0) {
            QRect lineRect{rect.x(), y + line.ascent, rect.width(), line.height};
            if(option.direction == Qt::RightToLeft) {
                lineRect.setLeft(rect.right() - line.measure.totalWidth + 1);
                lineRect.setWidth(line.measure.totalWidth);
            }
            paintTextBlocks(painter, option, lineRect, line.measure, line.text.blocks);
        }

        y += line.height;
        if(y > rect.bottom()) {
            break;
        }
    }
}

QSize richTextSize(const QStyleOptionViewItem& option, const QModelIndex& index, int textGap)
{
    const auto rightText = rightRichText(index);
    const auto richText  = fallbackRichText(option, index, rightText);
    if(richText.empty() && rightText.empty()) {
        const QFontMetrics metrics{option.font};
        return metrics.size(Qt::TextSingleLine, index.data(Qt::DisplayRole).toString());
    }

    const auto lines      = splitRichTextLines(richText);
    const auto rightLines = splitRichTextLines(rightText);
    const auto leftBlock  = measureRichTextBlock(lines, option.font, option.fontMetrics.height());
    const auto rightBlock = measureRichTextBlock(rightLines, option.font, option.fontMetrics.height());

    const int gap   = leftBlock.width > 0 && rightBlock.width > 0 ? textGap + RightContentPadding : 0;
    const int width = leftBlock.width + gap + rightBlock.width;
    const QSize result{width, std::max(leftBlock.height, rightBlock.height)};
    return result;
}
} // namespace

void LibraryTreeDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const
{
    QStyleOptionViewItem opt = option;
    initStyleOption(&opt, index);
    opt.backgroundBrush = WidgetBackground::itemBackground(index, opt);

    WidgetBackground::clearDelegateBackground(opt);

    const bool isPlaying = index.data(LibraryTreeItem::IsPlaying).toBool();
    const int iconSize   = opt.fontMetrics.height();
    opt.decorationSize   = isPlaying ? QSize{iconSize, std::min(iconSize, opt.rect.height())} : option.decorationSize;

    const auto decPos = index.data(LibraryTreeItem::Role::DecorationPosition).value<QStyleOptionViewItem::Position>();
    if(!opt.icon.isNull()) {
        opt.decorationPosition = decPos;
    }

    const QStyle* style   = option.widget ? option.widget->style() : QApplication::style();
    const auto rightText  = rightRichText(index);
    const auto richText   = fallbackRichText(opt, index, rightText);
    const bool hasArtwork = !isPlaying && !opt.icon.isNull();
    const QIcon itemIcon  = (isPlaying || hasArtwork) ? opt.icon : QIcon{};
    const QRect iconRect
        = !itemIcon.isNull() ? style->subElementRect(QStyle::SE_ItemViewItemDecoration, &opt, option.widget) : QRect{};

    painter->save();

    if(opt.backgroundBrush.style() != Qt::NoBrush && opt.state.testFlag(QStyle::State_MouseOver)
       && !opt.state.testFlag(QStyle::State_Selected)) {
        QStyleOptionViewItem background{opt};
        background.state.setFlag(QStyle::State_MouseOver, false);
        WidgetBackground::drawItemBackground(painter, background);
        opt.backgroundBrush = Qt::NoBrush;
    }

    opt.text.clear();
    if(isPlaying || hasArtwork) {
        opt.icon = {};
    }
    style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, option.widget);

    if(isPlaying) {
        opt.icon = itemIcon;
        Gui::drawItemViewIcon(painter, opt, itemIcon, iconRect);
    }
    else if(hasArtwork) {
        const double dpr = opt.widget ? opt.widget->devicePixelRatioF() : 1.0;
        Gui::drawRoundedPixmap(*painter, iconRect, opt.decorationAlignment,
                               itemIcon.pixmap(iconRect.size(), dpr, Gui::itemViewIconMode(opt)),
                               m_artworkCornerRadius);
    }

    if(!richText.empty() || !rightText.empty()) {
        QRect textRect       = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, option.widget);
        const int textMargin = style->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, option.widget) * 2;
        textRect.adjust(textMargin, 0, -textMargin, 0);

        const auto lines      = splitRichTextLines(richText);
        const auto rightLines = splitRichTextLines(rightText);

        const PaintBlock rightBlock = measureDrawTextBlock(opt, textRect, rightLines);

        QRect leftMeasureRect{textRect};
        if(rightBlock.width > 0) {
            leftMeasureRect.setWidth(
                std::max(0, leftMeasureRect.width() - rightBlock.width - textMargin - RightContentPadding));
        }
        const PaintBlock leftBlock = measureDrawTextBlock(opt, leftMeasureRect, lines);
        const int totalHeight      = std::max(leftBlock.height, rightBlock.height);

        int y = textRect.y();
        if(totalHeight < textRect.height()) {
            y += (textRect.height() - totalHeight) / 2;
        }

        QRect leftRect{textRect.x(), y + ((totalHeight - leftBlock.height) / 2), textRect.width(), leftBlock.height};
        if(rightBlock.width > 0) {
            leftRect.setWidth(std::max(0, leftRect.width() - rightBlock.width - textMargin - RightContentPadding));
        }

        paintMeasuredBlock(painter, opt, leftRect, leftBlock);

        if(rightBlock.width > 0) {
            const QRect rightRect{textRect.right() - rightBlock.width + 1, y + ((totalHeight - rightBlock.height) / 2),
                                  rightBlock.width, rightBlock.height};
            paintMeasuredBlock(painter, opt, rightRect, rightBlock);
        }
    }

    painter->restore();
}

void LibraryTreeDelegate::setArtworkCornerRadius(int radius)
{
    m_artworkCornerRadius = std::clamp(radius, 0, 100);
}

QSize LibraryTreeDelegate::sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const
{
    QStyleOptionViewItem opt{option};
    initStyleOption(&opt, index);
    const bool isPlaying = index.data(LibraryTreeItem::IsPlaying).toBool();
    opt.decorationSize = isPlaying ? QSize{opt.fontMetrics.height(), opt.fontMetrics.height()} : option.decorationSize;

    const auto decPos = index.data(LibraryTreeItem::Role::DecorationPosition).value<QStyleOptionViewItem::Position>();
    if(!opt.icon.isNull()) {
        opt.decorationPosition = decPos;
    }

    opt.text.clear();

    const QStyle* style  = opt.widget ? opt.widget->style() : QApplication::style();
    const int textGap    = style->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, opt.widget) * 2;
    const QSize textSize = richTextSize(opt, index, textGap);

    QSize size = isPlaying ? Utils::textSizeHintWithIcon(opt, textSize) : Gui::itemViewTextSizeHint(opt, textSize);
    const QSize sizeHint = index.data(Qt::SizeHintRole).toSize();
    if(sizeHint.height() > 0) {
        size.setHeight(sizeHint.height());
    }

    return size;
}
} // namespace Fooyin
