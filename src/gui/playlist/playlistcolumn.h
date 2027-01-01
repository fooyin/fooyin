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

#include <core/constants.h>
#include <core/track.h>

#include <QDataStream>
#include <QString>

#include <array>
#include <optional>
#include <tuple>
#include <vector>

namespace Fooyin {
struct DefaultPlaylistColumn
{
    int id;
    Qt::Alignment alignment;
    double width;
};

inline constexpr std::array DefaultPlaylistColumns{
    DefaultPlaylistColumn{.id = 8, .alignment = Qt::AlignCenter, .width = 0.06},
    DefaultPlaylistColumn{.id = 3, .alignment = Qt::AlignLeft, .width = 0.38},
    DefaultPlaylistColumn{.id = 0, .alignment = Qt::AlignRight, .width = 0.08},
    DefaultPlaylistColumn{.id = 1, .alignment = Qt::AlignLeft, .width = 0.38},
    DefaultPlaylistColumn{.id = 7, .alignment = Qt::AlignRight, .width = 0.10},
};

struct PlaylistColumn
{
    static constexpr qint32 Magic   = -0x50434F4C;
    static constexpr qint32 Version = 2;

    int id{-1};
    bool isEnabled{true};
    int index{-1};
    bool isDefault{false};
    QString name;
    QString field;
    QString sortField;
    QString writeField;

    bool operator==(const PlaylistColumn& other) const
    {
        return std::tie(id, isEnabled, index, name, field, sortField, writeField)
            == std::tie(other.id, other.isEnabled, other.index, other.name, other.field, other.sortField,
                        other.writeField);
    }

    [[nodiscard]] bool isListIndex() const
    {
        return field.compare(QLatin1StringView{"%list_index%"}, Qt::CaseInsensitive) == 0;
    }

    [[nodiscard]] std::optional<Track::Cover> artworkType() const
    {
        if(field == QLatin1StringView{Constants::FrontCover}) {
            return Track::Cover::Front;
        }
        if(field == QLatin1StringView{Constants::BackCover}) {
            return Track::Cover::Back;
        }
        if(field == QLatin1StringView{Constants::ArtistPicture}) {
            return Track::Cover::Artist;
        }
        return {};
    }

    [[nodiscard]] bool isArtwork() const
    {
        return artworkType().has_value();
    }

    [[nodiscard]] bool isValid() const
    {
        return id >= 0 && !name.isEmpty() && !field.isEmpty();
    }

    friend QDataStream& operator<<(QDataStream& stream, const PlaylistColumn& column)
    {
        stream << Magic;
        stream << Version;
        stream << column.id;
        stream << column.isEnabled;
        stream << column.index;
        stream << column.name;
        stream << column.field;
        stream << column.sortField;
        stream << column.writeField;
        return stream;
    }

    friend QDataStream& operator>>(QDataStream& stream, PlaylistColumn& column)
    {
        qint32 magicOrId{-1};
        stream >> magicOrId;

        if(magicOrId == Magic) {
            qint32 version{0};
            stream >> version;

            stream >> column.id;
            stream >> column.isEnabled;
            stream >> column.index;
            stream >> column.name;
            stream >> column.field;
            if(version >= 2) {
                stream >> column.sortField;
            }
            stream >> column.writeField;
        }
        else {
            column.id = magicOrId;
            stream >> column.index;
            stream >> column.name;
            stream >> column.field;
        }

        return stream;
    }
};
using PlaylistColumnList = std::vector<PlaylistColumn>;
using ColumnIds          = std::vector<int>;
} // namespace Fooyin
