/*
 * Fooyin
 * Copyright © 2026, Luke Taylor <luket@pm.me>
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

#include <gui/scripting/richtextutils.h>

#include <QFontMetrics>
#include <QPalette>

using namespace Qt::StringLiterals;

namespace Fooyin {
void TextBaselineMetrics::expand(const QFontMetrics& metrics)
{
    ascent  = std::max(ascent, metrics.ascent());
    descent = std::max(descent, metrics.descent());
}

namespace {
RichTextMetrics measureRichTextLine(const RichText& richText, const QFont& baseFont)
{
    RichTextMetrics metrics;
    TextBaselineMetrics baseline = textBaselineMetrics(baseFont);

    for(const auto& block : richText.blocks) {
        const QFont font = resolvedRichTextFont(block.format, baseFont);
        const QFontMetrics fm{font};

        metrics.width
            += block.type == RichTextBlock::Type::PlayingIcon ? fm.height() : fm.horizontalAdvance(block.text);
        baseline.expand(fm);
    }

    metrics.height = baseline.height();
    return metrics;
}

QPalette::ColorRole paletteRole(RichColour::Type type)
{
    using enum RichColour::Type;
    switch(type) {
        case Foreground:
            return QPalette::WindowText;
        case Text:
            return QPalette::Text;
        case Placeholder:
            return QPalette::PlaceholderText;
        case Highlight:
            return QPalette::Highlight;
        case HighlightedText:
            return QPalette::HighlightedText;
        case Link:
            return QPalette::Link;
        case LinkVisited:
            return QPalette::LinkVisited;
        case Default:
        case Explicit:
            return QPalette::NoRole;
    }
    return QPalette::NoRole;
}

QString richTextSpansToHtml(const RichText& richText, const QColor& linkColour, const QPalette* palette)
{
    QString html;
    html.reserve(richText.joinedText().size() * 2);

    for(const auto& block : richText.blocks) {
        if(block.type == RichTextBlock::Type::Line) {
            html += u"<hr/>"_s;
            continue;
        }

        const auto& text   = block.text;
        const auto& format = block.format;

        QStringList styles;

        const bool isLink = !format.link.isEmpty();

        if(!format.font.family().isEmpty()) {
            styles.emplace_back(u"font-family:'%1'"_s.arg(format.font.family().toHtmlEscaped()));
        }
        if(format.font.pointSizeF() > 0) {
            styles.emplace_back(u"font-size:%1pt"_s.arg(format.font.pointSizeF()));
        }
        if(format.font.weight() == QFont::Bold) {
            styles.emplace_back(u"font-weight:bold"_s);
        }
        else if(format.font.resolveMask() & QFont::WeightResolved) {
            styles.emplace_back(u"font-weight:%1"_s.arg(format.font.weight()));
        }
        if(format.font.italic()) {
            styles.emplace_back(u"font-style:italic"_s);
        }

        QStringList decorations;
        if(format.font.underline()) {
            decorations.emplace_back(u"underline"_s);
        }
        if(format.font.strikeOut()) {
            decorations.emplace_back(u"line-through"_s);
        }
        if(!decorations.isEmpty()) {
            styles.emplace_back(u"text-decoration:%1"_s.arg(decorations.join(u' ')));
        }

        QColor colour;
        if(const auto role = paletteRole(format.colour.type); palette && role != QPalette::NoRole) {
            colour = palette->color(role);
        }
        else if(isLink && linkColour.isValid()) {
            colour = linkColour;
        }
        else if(format.colour.isExplicit()) {
            colour = format.colour.colour;
        }

        if(colour.isValid()) {
            if(format.colour.alpha >= 0) {
                colour.setAlpha(format.colour.alpha);
            }
            styles.emplace_back(u"color:%1"_s.arg(colour.name(QColor::HexArgb)));
        }

        QString htmlText = text.toHtmlEscaped();
        htmlText.replace(u'\n', u"<br/>"_s);

        const QString style = u"white-space:pre-wrap;%1"_s.arg(styles.join(u";"_s));

        if(!isLink) {
            html += u"<span style=\"%1\">%2</span>"_s.arg(style, htmlText);
        }
        else {
            html += u"<a href=\"%1\"><span style=\"%2\">%3</span></a>"_s.arg(format.link.toHtmlEscaped(), style,
                                                                             htmlText);
        }
    }

    return html;
}
} // namespace

QColor resolvedRichTextColour(const RichFormatting& formatting, const QColor& baseColour, const QColor& linkColour)
{
    QColor colour;
    if(formatting.colour.isExplicit()) {
        colour = formatting.colour.colour;
    }
    else if(!formatting.link.isEmpty() && linkColour.isValid()) {
        colour = linkColour;
    }
    else {
        colour = baseColour;
    }

    if(formatting.colour.alpha >= 0) {
        colour.setAlpha(formatting.colour.alpha);
    }
    return colour;
}

QColor resolvedRichTextColour(const RichFormatting& formatting, const QColor& baseColour, const QColor& linkColour,
                              const QPalette& palette)
{
    const auto role = paletteRole(formatting.colour.type);
    if(role != QPalette::NoRole) {
        // A colour tag takes precedence over the implicit link colour
        return resolvedRichTextColour(formatting, palette.color(role));
    }
    return resolvedRichTextColour(formatting, baseColour, linkColour);
}

QFont resolvedRichTextFont(const RichFormatting& formatting, const QFont& baseFont)
{
    return formatting.font == QFont{} ? baseFont : formatting.font.resolve(baseFont);
}

TextBaselineMetrics textBaselineMetrics(const QFont& font)
{
    TextBaselineMetrics metrics;
    metrics.expand(QFontMetrics{font});
    return metrics;
}

namespace {
QString richTextToHtmlImpl(const RichText& richText, const QColor& linkColour, int defaultAlignment,
                           const QPalette* palette)
{
    const bool hasAlignment = std::ranges::any_of(
        richText.blocks, [](const auto& block) { return block.format.alignment != RichAlignment::Default; });
    if(!hasAlignment) {
        return richTextSpansToHtml(richText, linkColour, palette);
    }

    const QString defaultAlign = (defaultAlignment & Qt::AlignRight) != 0   ? u"right"_s
                               : (defaultAlignment & Qt::AlignHCenter) != 0 ? u"center"_s
                                                                            : u"left"_s;

    QString html = u"<table width=\"100%\" border=\"0\" cellspacing=\"0\" cellpadding=\"0\">"_s;

    const auto appendLine = [&html, &linkColour, &defaultAlign, palette](const RichText& line) {
        const bool aligned = std::ranges::any_of(
            line.blocks, [](const auto& block) { return block.format.alignment != RichAlignment::Default; });
        if(!aligned) {
            const QString text = line.empty() ? u"&nbsp;"_s : richTextSpansToHtml(line, linkColour, palette);
            html += u"<tr><td colspan=\"2\" align=\"%1\">%2</td></tr>"_s.arg(defaultAlign, text);
            return;
        }

        const auto left  = richTextForAlignment(line, RichAlignment::Left);
        const auto right = richTextForAlignment(line, RichAlignment::Right);
        if(left.empty() || right.empty()) {
            const bool rightOnly = left.empty();
            html += u"<tr><td colspan=\"2\" align=\"%1\">%2</td></tr>"_s.arg(
                rightOnly ? u"right"_s : u"left"_s, richTextSpansToHtml(rightOnly ? right : left, linkColour, palette));
        }
        else {
            html
                += u"<tr><td align=\"left\" valign=\"top\">%1</td>"
                   "<td align=\"right\" valign=\"top\">%2</td></tr>"_s.arg(
                       richTextSpansToHtml(left, linkColour, palette), richTextSpansToHtml(right, linkColour, palette));
        }
    };

    const auto lines = splitRichTextLines(richText);
    for(const auto& line : lines) {
        RichText text;
        bool hasRule{false};
        for(const auto& block : line.blocks) {
            if(block.type == RichTextBlock::Type::Line) {
                if(!text.empty()) {
                    appendLine(text);
                    text.clear();
                }
                html += u"<tr><td colspan=\"2\"><hr/></td></tr>"_s;
                hasRule = true;
            }
            else {
                text.blocks.push_back(block);
            }
        }
        if(!text.empty() || !hasRule) {
            appendLine(text);
        }
    }

    html += u"</table>"_s;
    return html;
}
} // namespace

QString richTextToHtml(const RichText& richText, const QColor& linkColour, int defaultAlignment)
{
    return richTextToHtmlImpl(richText, linkColour, defaultAlignment, nullptr);
}

QString richTextToHtml(const RichText& richText, const QColor& linkColour, int defaultAlignment,
                       const QPalette& palette)
{
    return richTextToHtmlImpl(richText, linkColour, defaultAlignment, &palette);
}

bool richTextHasLineBreaks(const RichText& richText)
{
    for(const auto& block : richText.blocks) {
        for(const QChar character : block.text) {
            if(character == '\n'_L1 || character == QChar::LineSeparator || character == QChar::ParagraphSeparator) {
                return true;
            }
        }
    }

    return false;
}

int richTextHeight(const RichText& richText, const QFont& baseFont)
{
    int height{0};
    const auto baseMetrics = textBaselineMetrics(baseFont);
    for(const auto& line : splitRichTextLines(richText)) {
        auto baseline = baseMetrics;
        for(const auto& block : line.blocks) {
            baseline.expand(QFontMetrics{resolvedRichTextFont(block.format, baseFont)});
        }
        height += baseline.height();
    }
    return height;
}

int richTextExtraLineHeight(const RichText& richText, const QFont& baseFont)
{
    return measureRichText(richText, baseFont).extraLineHeight;
}

std::vector<RichText> splitRichTextLines(const RichText& richText)
{
    if(richText.empty()) {
        return {};
    }

    std::vector<RichText> lines(1);

    for(const auto& block : richText.blocks) {
        if(block.type != RichTextBlock::Type::Text) {
            lines.back().blocks.push_back(block);
            continue;
        }

        const QStringView text{block.text};
        if(text.isEmpty()) {
            continue;
        }

        qsizetype lineStart{0};
        for(qsizetype index{0}; index < text.size(); ++index) {
            const QChar character = text.at(index);
            if(character != '\n'_L1 && character != QChar::LineSeparator && character != QChar::ParagraphSeparator) {
                continue;
            }

            const QStringView segment = text.sliced(lineStart, index - lineStart);
            if(!segment.isEmpty()) {
                auto lineBlock = block;
                lineBlock.text = segment.toString();
                lines.back().blocks.push_back(std::move(lineBlock));
            }

            lines.emplace_back();
            lineStart = index + 1;
        }

        const QStringView trailingSegment = text.sliced(lineStart);
        if(!trailingSegment.isEmpty()) {
            auto lineBlock = block;
            lineBlock.text = trailingSegment.toString();
            lines.back().blocks.push_back(std::move(lineBlock));
        }
    }

    return lines;
}

RichTextMetrics measureRichText(const RichText& richText, const QFont& baseFont)
{
    RichTextMetrics metrics;
    bool isFirstLine{true};

    for(const auto& line : splitRichTextLines(richText)) {
        const auto lineMetrics = measureRichTextLine(line, baseFont);

        metrics.width = std::max(metrics.width, lineMetrics.width);
        metrics.height += lineMetrics.height;
        if(isFirstLine) {
            metrics.firstLineWidth  = lineMetrics.width;
            metrics.firstLineHeight = lineMetrics.height;
            isFirstLine             = false;
        }
        else {
            metrics.extraLineHeight += lineMetrics.height;
        }
    }

    return metrics;
}

RichTextBlockMetrics measureRichTextBlock(const RichText& richText, const QFont& baseFont, int minimumLineHeight)
{
    return measureRichTextBlock(splitRichTextLines(richText), baseFont, minimumLineHeight);
}

RichTextBlockMetrics measureRichTextBlock(const std::vector<RichText>& lines, const QFont& baseFont,
                                          int minimumLineHeight)
{
    RichTextBlockMetrics blockMetrics;
    blockMetrics.lines.reserve(lines.size());

    for(const auto& line : lines) {
        const auto metrics   = measureRichText(line, baseFont);
        const int lineHeight = std::max(metrics.height, minimumLineHeight);

        blockMetrics.width = std::max(blockMetrics.width, metrics.width);
        blockMetrics.height += lineHeight;
        blockMetrics.lines.push_back({.text = line, .metrics = metrics, .height = lineHeight});
    }

    return blockMetrics;
}

QString combineAlignedScripts(const QString& left, const QString& right)
{
    QString script;
    if(!left.isEmpty()) {
        script = u"<left>\n"_s + left + u"\n</left>\n"_s;
    }
    if(!right.isEmpty()) {
        script += u"<right>\n"_s + right + u"\n</right>\n"_s;
    }
    return script;
}

RichText richTextForAlignment(const RichText& richText, RichAlignment alignment)
{
    RichText alignedText;
    for(auto block : richText.blocks) {
        if(block.format.alignment == alignment
           || (alignment == RichAlignment::Left && block.format.alignment == RichAlignment::Default)) {
            block.format.alignment = RichAlignment::Left;
            alignedText.blocks.push_back(std::move(block));
        }
    }
    return alignedText;
}

RichText trimRichText(RichText richText)
{
    while(!richText.blocks.empty()) {
        auto& block = richText.blocks.front();
        if(block.type == RichTextBlock::Type::PlayingIcon) {
            break;
        }

        int firstNonSpace{0};
        while(firstNonSpace < block.text.size() && block.text.at(firstNonSpace).isSpace()) {
            ++firstNonSpace;
        }

        if(firstNonSpace > 0) {
            block.text.remove(0, firstNonSpace);
        }

        if(!block.text.isEmpty()) {
            break;
        }

        richText.blocks.erase(richText.blocks.begin());
    }

    while(!richText.blocks.empty()) {
        auto& block = richText.blocks.back();
        if(block.type == RichTextBlock::Type::PlayingIcon) {
            break;
        }

        int lastNonSpace = block.text.size() - 1;
        while(lastNonSpace >= 0 && block.text.at(lastNonSpace).isSpace()) {
            --lastNonSpace;
        }

        block.text.truncate(lastNonSpace + 1);
        if(!block.text.isEmpty()) {
            break;
        }

        richText.blocks.pop_back();
    }

    return richText;
}
} // namespace Fooyin
