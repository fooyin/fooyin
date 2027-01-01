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

#include "playlistitemmodels.h"

#include "scripting/inlinetrackeditors.h"
#include "scripting/richtextlayout.h"

#include <gui/scripting/richtextutils.h>

#include <QFontMetrics>

constexpr auto ContainerVerticalPadding = 8;
constexpr size_t CachedTrackRows        = 1024;
constexpr size_t CachedTrackColumns     = 4096;

namespace Fooyin {
namespace {
int trackTextWidth(const RichText& richText)
{
    if(richTextHasLineBreaks(richText)) {
        return measureRichText(richText).width;
    }

    QSize blockSize;
    for(const auto& block : richText.blocks) {
        const QFontMetrics fm{block.format.font};
        blockSize.rwidth()
            += block.type == RichTextBlock::Type::PlayingIcon ? fm.height() : fm.horizontalAdvance(block.text);
    }
    return blockSize.width();
}

int singleLineTrackHeight(const RichText& richText)
{
    TextBaselineMetrics baseline = textBaselineMetrics({});

    for(const auto& block : richText.blocks) {
        const QFont font = resolvedRichTextFont(block.format, {});
        const QFontMetrics fm{font};
        baseline.expand(fm);
    }

    return baseline.height();
}

int trackExtraLineHeight(const RichText& richText)
{
    if(richText.empty()) {
        return 0;
    }

    if(!richTextHasLineBreaks(richText)) {
        return 0;
    }

    const auto lines = splitRichTextLines(richText);
    int height{0};
    for(size_t i{1}; i < lines.size(); ++i) {
        height += singleLineTrackHeight(lines.at(i));
    }
    return height;
}
} // namespace

PlaylistContainerItem::PlaylistContainerItem(LayoutKind layoutKind)
    : m_layoutKind{layoutKind}
{ }

const RichText& PlaylistContainerItem::title() const
{
    return m_title;
}

const RichText& PlaylistContainerItem::subtitle() const
{
    return m_subtitle;
}

PlaylistContainerItem::LayoutKind PlaylistContainerItem::layoutKind() const
{
    return m_layoutKind;
}

int PlaylistContainerItem::rowHeight() const
{
    return m_rowHeight;
}

QSize PlaylistContainerItem::size() const
{
    if(!m_widthCalculated) {
        const auto layout = prepareRichTextLayout(m_title);
        m_size            = {layout.width, paddedHeight(layout.height)};
        m_widthCalculated = true;
    }
    return m_size;
}

int PlaylistContainerItem::height() const
{
    return m_size.height();
}

int PlaylistContainerItem::scriptIndex() const
{
    return m_scriptIndex;
}

const std::optional<Track>& PlaylistContainerItem::coverTrack() const
{
    return m_coverTrack;
}

bool PlaylistContainerItem::sameDataAs(const PlaylistContainerItem& other) const
{
    return m_title == other.m_title && m_subtitle == other.m_subtitle && m_layoutKind == other.m_layoutKind
        && m_rowHeight == other.m_rowHeight && m_showCover == other.m_showCover && m_scriptIndex == other.m_scriptIndex
        && m_coverTrack.has_value() == other.m_coverTrack.has_value()
        && (!m_coverTrack || m_coverTrack->sameDataAs(*other.m_coverTrack));
}

void PlaylistContainerItem::setTitle(const RichText& title)
{
    m_title = title;
}

void PlaylistContainerItem::setSubtitle(const RichText& subtitle)
{
    m_subtitle = subtitle;
}

void PlaylistContainerItem::setShowCover(bool showCover)
{
    m_showCover = showCover;
}

void PlaylistContainerItem::setRowHeight(int height)
{
    m_rowHeight = height;
}

void PlaylistContainerItem::setScriptIndex(int index)
{
    m_scriptIndex = index;
}

void PlaylistContainerItem::setCoverTrack(const Track& track)
{
    m_coverTrack = track;
}

void PlaylistContainerItem::clearCoverTrack()
{
    m_coverTrack.reset();
}

void PlaylistContainerItem::calculateSize(RichTextHeightCache& cache)
{
    m_widthCalculated = m_rowHeight > 0;
    if(m_rowHeight > 0) {
        m_size.setHeight(m_rowHeight);
        return;
    }
    m_size = {0, paddedHeight(cache.height(m_title))};
}

int PlaylistContainerItem::paddedHeight(int textHeight) const
{
    const int height = textHeight + ContainerVerticalPadding;
    if(m_layoutKind == LayoutKind::Header) {
        return std::max(m_showCover ? 50 : 0, height);
    }

    const bool hasLeftText = std::ranges::any_of(
        m_title.blocks, [](const auto& block) { return block.format.alignment != RichAlignment::Right; });
    return height + (hasLeftText ? 4 : 0);
}

PlaylistAlignedText alignPlaylistText(const RichText& text)
{
    return {.left  = richTextForAlignment(text, RichAlignment::Left),
            .right = richTextForAlignment(text, RichAlignment::Right)};
}

template <typename T>
const T& PlaylistTextCache::Cache<T>::lookup(const QString& value, size_t limit, auto format)
{
    if(const auto it = entries.find(value); it != entries.end()) {
        return it->second;
    }

    if(order.size() >= limit) {
        entries.erase(order.front());
        order.pop_front();
    }
    order.push_back(value);
    return entries.emplace(value, format(value)).first->second;
}

void PlaylistTextCache::reset(const QFont& font)
{
    m_formatter.setBaseFont(font);
    m_columns = {};
    m_rows    = {};
}

const RichText& PlaylistTextCache::column(const PlaylistColumnText& text)
{
    if(const auto* formatted = std::get_if<RichText>(&text)) {
        return *formatted;
    }
    return m_columns.lookup(std::get<QString>(text), CachedTrackColumns,
                            [this](const QString& value) { return m_formatter.evaluate(value); });
}

const PlaylistAlignedText& PlaylistTextCache::row(const PlaylistRowText& text)
{
    if(const auto* formatted = std::get_if<PlaylistAlignedText>(&text)) {
        return *formatted;
    }
    return m_rows.lookup(std::get<QString>(text), CachedTrackRows,
                         [this](const QString& value) { return alignPlaylistText(m_formatter.evaluate(value)); });
}

PlaylistTrackItem::PlaylistTrackItem(PlaylistTrack track, int depth, int rowHeight)
    : m_track{std::move(track)}
    , m_rowHeight{rowHeight}
    , m_depth{depth}
{ }

const PlaylistTrackText& PlaylistTrackItem::text() const
{
    return m_text;
}

const PlaylistColumnText& PlaylistTrackItem::column(int column) const
{
    static const PlaylistColumnText EmptyText;

    if(column < 0 || std::cmp_greater_equal(column, m_text.columns.size())) {
        return EmptyText;
    }

    return m_text.columns.at(column);
}

bool PlaylistTrackItem::hasInlineEditors() const
{
    const auto* row = std::get_if<PlaylistAlignedText>(&m_text.row);
    return row && (hasInlineTrackEditors(row->left) || hasInlineTrackEditors(row->right));
}

const PlaylistTrack& PlaylistTrackItem::track() const
{
    return m_track;
}

ScriptPlayingIcon PlaylistTrackItem::playingIcon() const
{
    return m_playingIcon;
}

int PlaylistTrackItem::index() const
{
    return m_track.indexInPlaylist;
}

int PlaylistTrackItem::rowHeight() const
{
    return m_rowHeight;
}

int PlaylistTrackItem::depth() const
{
    return m_depth;
}

QSize PlaylistTrackItem::size(PlaylistTextCache& cache, int column) const
{
    if(m_text.deferred()) {
        return {0, m_rowHeight};
    }

    const auto count = m_text.columns.empty() ? 1 : m_text.columns.size();
    if(column < 0 || std::cmp_greater_equal(column, count)) {
        return {};
    }

    if(m_calculatedHeight >= 0) {
        return {0, m_calculatedHeight};
    }

    // Width measurements after a refresh only need the requested column
    if(m_sizes.empty()) {
        m_sizes.resize(count);
    }
    auto& size = m_sizes.at(column);
    if(size.height() < 0) {
        if(m_text.columns.empty()) {
            const auto& row = cache.row(m_text.row);
            size            = {trackTextWidth(row.left) + trackTextWidth(row.right), textHeight()};
        }
        else {
            size = {trackTextWidth(cache.column(m_text.columns.at(column))), textHeight()};
        }
    }
    return size;
}

int PlaylistTrackItem::heightWithInlineEditors(int loveSize, int ratingSize) const
{
    if(m_inlineEditorSize && m_inlineEditorSize->loveSize == loveSize && m_inlineEditorSize->ratingSize == ratingSize) {
        return m_inlineEditorSize->height;
    }

    // After an edit the view may request every height key before any widths are needed
    const int height = m_calculatedHeight >= 0 ? m_calculatedHeight : textHeight();
    if(m_rowHeight > 0 || !hasInlineEditors()) {
        return height;
    }

    const auto& row        = std::get<PlaylistAlignedText>(m_text.row);
    const int normalHeight = std::max(richTextHeight(row.left), richTextHeight(row.right));
    const int editorHeight = std::max(inlineTrackEditorTextHeight(row.left, loveSize, ratingSize),
                                      inlineTrackEditorTextHeight(row.right, loveSize, ratingSize));
    m_inlineEditorSize     = InlineEditorSize{
        .height = height + editorHeight - normalHeight, .loveSize = loveSize, .ratingSize = ratingSize};
    return m_inlineEditorSize->height;
}

bool PlaylistTrackItem::sameDataAs(const PlaylistTrackItem& other) const
{
    return m_text == other.m_text && m_playingIcon == other.m_playingIcon && m_rowHeight == other.m_rowHeight
        && m_depth == other.m_depth && m_track.playlistId == other.m_track.playlistId
        && m_track.entryId == other.m_track.entryId && m_track.indexInPlaylist == other.m_track.indexInPlaylist
        && m_track.track.sameDataAs(other.m_track.track);
}

void PlaylistTrackItem::setText(PlaylistTrackText text)
{
    if(m_text == text) {
        return;
    }
    m_text = std::move(text);
    invalidateSize();
}

void PlaylistTrackItem::setTrack(const PlaylistTrack& track)
{
    m_track = track;
}

void PlaylistTrackItem::setPlayingIcon(ScriptPlayingIcon icon)
{
    m_playingIcon = icon;
}

void PlaylistTrackItem::setIndex(int index)
{
    m_track.indexInPlaylist = index;
}

void PlaylistTrackItem::setRowHeight(int height)
{
    if(std::exchange(m_rowHeight, height) == height) {
        return;
    }
    invalidateSize();
}

void PlaylistTrackItem::setDepth(int depth)
{
    m_depth = depth;
}

void PlaylistTrackItem::removeColumn(int column)
{
    if(column < 0 || std::cmp_greater_equal(column, m_text.columns.size())) {
        return;
    }

    m_text.columns.erase(m_text.columns.cbegin() + column);
    invalidateSize();
}

void PlaylistTrackItem::calculateHeight() const
{
    m_sizes.clear();
    m_inlineEditorSize.reset();

    m_calculatedHeight = textHeight();
}

int PlaylistTrackItem::textHeight() const
{
    if(m_rowHeight > 0) {
        return m_rowHeight;
    }

    if(const auto* row = std::get_if<PlaylistAlignedText>(&m_text.row)) {
        return std::max(trackExtraLineHeight(row->left), trackExtraLineHeight(row->right));
    }

    int height{0};
    for(const auto& column : m_text.columns) {
        if(const auto* formatted = std::get_if<RichText>(&column)) {
            height = std::max(height, trackExtraLineHeight(*formatted));
        }
    }
    return height;
}

void PlaylistTrackItem::invalidateSize()
{
    m_calculatedHeight = -1;
    m_sizes.clear();
    m_inlineEditorSize.reset();
}
} // namespace Fooyin
