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

#include <gui/brushsource.h>

#include <QApplication>
#include <QColor>
#include <QDataStream>
#include <QMetaType>
#include <QPalette>

#include <optional>

namespace Fooyin::Lyrics {
struct Colours
{
    static constexpr qint32 Magic   = 0x4C595243;
    static constexpr qint32 Version = 1;

    enum class Type : uint8_t
    {
        LineUnplayed = 1,
        LinePlayed,
        LineSynced,
        WordLineSynced,
        WordSynced,
        LineUnsynced
    };

    QMap<Type, QColor> lyricsColours;
    std::optional<BrushSource> background;

    [[nodiscard]] const BrushSource& backgroundBrush() const
    {
        static constexpr BrushSource fallback{QPalette::Base};
        return background ? *background : fallback;
    }

    [[nodiscard]] static QColor dimmedTextColour(const QPalette& palette = QApplication::palette())
    {
        QColor colour = palette.color(QPalette::Active, QPalette::Text);
        colour.setAlpha(std::max(1, colour.alpha() / 2));
        return colour;
    }

    [[nodiscard]] static QColor defaultColour(Type type, const QPalette& palette = QApplication::palette())
    {
        switch(type) {
            case Type::LineUnplayed:
            case Type::LinePlayed:
            case Type::WordLineSynced:
                return dimmedTextColour(palette);
            case Type::LineSynced:
            case Type::WordSynced:
            case Type::LineUnsynced:
                return palette.color(QPalette::Active, QPalette::Text);
            default:
                return {};
        }
    }

    [[nodiscard]] QColor colour(Type type, const QPalette& palette = QApplication::palette()) const
    {
        const QColor override = lyricsColours.value(type);
        if(override.isValid()) {
            return override;
        }

        return defaultColour(type, palette);
    }

    [[nodiscard]] bool hasOverride(Type type) const
    {
        return lyricsColours.contains(type);
    }

    [[nodiscard]] bool isEmpty() const
    {
        return lyricsColours.isEmpty() && !background;
    }

    void setColour(Type type, const QColor& colour)
    {
        if(colour.isValid()) {
            lyricsColours[type] = colour;
        }
        else {
            lyricsColours.remove(type);
        }
    }

    bool operator==(const Colours& other) const = default;

    friend QDataStream& operator<<(QDataStream& stream, const Colours& colours)
    {
        stream << Magic << Version << colours.lyricsColours;
        stream << (colours.background ? brushSourceToJson(*colours.background) : QJsonObject{});
        return stream;
    }

    friend QDataStream& operator>>(QDataStream& stream, Colours& colours)
    {
        colours = {};
        stream.startTransaction();

        qint32 magic{0};
        stream >> magic;
        if(magic == Magic) {
            qint32 version{0};
            stream >> version;
            if(version != Version) {
                stream.abortTransaction();
                return stream;
            }

            QJsonObject background;
            stream >> colours.lyricsColours >> background;
            if(!background.isEmpty()) {
                if(const auto brush = readBrushSource(background, QString{})) {
                    colours.background = *brush;
                }
                else {
                    stream.setStatus(QDataStream::ReadCorruptData);
                }
            }
        }
        else {
            stream.rollbackTransaction();
            stream.resetStatus();
            stream.startTransaction();

            QMap<quint8, QColor> savedColours;
            stream >> savedColours;
            for(auto it = savedColours.cbegin(); it != savedColours.cend(); ++it) {
                if(it.key() == 0) {
                    if(it.value().isValid()) {
                        colours.background = it.value();
                    }
                }
                else {
                    colours.setColour(static_cast<Type>(it.key()), it.value());
                }
            }
        }

        if(!stream.commitTransaction()) {
            colours = {};
        }
        return stream;
    }
};
} // namespace Fooyin::Lyrics
