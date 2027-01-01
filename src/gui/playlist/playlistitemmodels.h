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

#pragma once

#include <core/playlist/playlist.h>
#include <core/scripting/scripttypes.h>
#include <core/track.h>
#include <gui/scripting/scriptformatter.h>

#include <QSize>

#include <deque>
#include <optional>
#include <unordered_map>
#include <variant>

namespace Fooyin {
class RichTextHeightCache;
class ScriptParser;

class PlaylistContainerItem
{
public:
    enum class LayoutKind : uint8_t
    {
        Header = 0,
        Subheader,
    };

    explicit PlaylistContainerItem(LayoutKind layoutKind);

    [[nodiscard]] const RichText& title() const;
    [[nodiscard]] const RichText& subtitle() const;
    [[nodiscard]] LayoutKind layoutKind() const;
    [[nodiscard]] int rowHeight() const;
    [[nodiscard]] QSize size() const;
    [[nodiscard]] int height() const;
    [[nodiscard]] int scriptIndex() const;
    [[nodiscard]] const std::optional<Track>& coverTrack() const;

    [[nodiscard]] bool sameDataAs(const PlaylistContainerItem& other) const;

    void setTitle(const RichText& title);
    void setSubtitle(const RichText& subtitle);
    void setShowCover(bool showCover);
    void setRowHeight(int height);
    void setScriptIndex(int index);
    void setCoverTrack(const Track& track);
    void clearCoverTrack();

    void calculateSize(RichTextHeightCache& cache);

private:
    [[nodiscard]] int paddedHeight(int textHeight) const;

    RichText m_title;
    RichText m_subtitle;

    LayoutKind m_layoutKind;
    mutable QSize m_size;
    mutable bool m_widthCalculated{false};
    int m_rowHeight{0};
    bool m_showCover{false};
    int m_scriptIndex{-1};
    std::optional<Track> m_coverTrack;
};

struct PlaylistAlignedText
{
    RichText left;
    RichText right;

    bool operator==(const PlaylistAlignedText&) const = default;
};

PlaylistAlignedText alignPlaylistText(const RichText& text);

// Keep the evaluated script output until it's drawn, unless layout needs the formatted blocks
using PlaylistColumnText = std::variant<QString, RichText>;
using PlaylistRowText    = std::variant<QString, PlaylistAlignedText, std::monostate>;

struct PlaylistTrackText
{
    std::vector<PlaylistColumnText> columns;
    PlaylistRowText row;

    static PlaylistTrackText deferredText()
    {
        return {.columns = {}, .row = std::monostate{}};
    }

    [[nodiscard]] bool deferred() const
    {
        return std::holds_alternative<std::monostate>(row);
    }

    bool operator==(const PlaylistTrackText&) const = default;
};

class PlaylistTextCache
{
public:
    void reset(const QFont& font);
    const RichText& column(const PlaylistColumnText& text);
    const PlaylistAlignedText& row(const PlaylistRowText& text);

private:
    template <typename T>
    struct Cache
    {
        std::unordered_map<QString, T> entries;
        std::deque<QString> order;

        const T& lookup(const QString& value, size_t limit, auto format);
    };

    ScriptFormatter m_formatter;
    Cache<RichText> m_columns;
    Cache<PlaylistAlignedText> m_rows;
};

class PlaylistTrackItem
{
public:
    PlaylistTrackItem() = default;
    PlaylistTrackItem(PlaylistTrack track, int depth, int rowHeight);

    [[nodiscard]] const PlaylistTrackText& text() const;
    [[nodiscard]] const PlaylistColumnText& column(int column) const;
    [[nodiscard]] bool hasInlineEditors() const;
    [[nodiscard]] const PlaylistTrack& track() const;
    [[nodiscard]] ScriptPlayingIcon playingIcon() const;
    [[nodiscard]] int index() const;
    [[nodiscard]] int rowHeight() const;
    [[nodiscard]] int depth() const;
    [[nodiscard]] QSize size(PlaylistTextCache& cache, int column = 0) const;
    [[nodiscard]] int heightWithInlineEditors(int loveSize, int ratingSize) const;

    [[nodiscard]] bool sameDataAs(const PlaylistTrackItem& other) const;

    void setText(PlaylistTrackText text);
    void setTrack(const PlaylistTrack& track);
    void setPlayingIcon(ScriptPlayingIcon icon);
    void setIndex(int index);

    void setRowHeight(int height);
    void setDepth(int depth);
    void removeColumn(int column);

    void calculateHeight() const;

private:
    struct InlineEditorSize
    {
        int height{0};
        int loveSize{0};
        int ratingSize{0};
    };

    [[nodiscard]] int textHeight() const;
    void invalidateSize();

    PlaylistTrackText m_text;
    PlaylistTrack m_track;
    ScriptPlayingIcon m_playingIcon{ScriptPlayingIcon::None};
    mutable std::vector<QSize> m_sizes;
    mutable std::optional<InlineEditorSize> m_inlineEditorSize;
    int m_rowHeight;
    int m_depth{0};
    mutable int m_calculatedHeight{-1};
};
} // namespace Fooyin
