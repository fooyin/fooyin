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

#pragma once

#include <gui/brushsource.h>

#include <QDataStream>
#include <QMetaType>

#include <optional>

namespace Fooyin::Oscilloscope {
struct Colours
{
    static constexpr qint32 Magic   = 0x4F53434F;
    static constexpr qint32 Version = 2;

    std::optional<BrushSource> background;
    std::optional<BrushSource> waveform;
    QColor zeroLine;

    [[nodiscard]] const BrushSource& backgroundBrush() const
    {
        static constexpr BrushSource fallback{QPalette::Window};
        return background ? *background : fallback;
    }

    [[nodiscard]] const BrushSource& waveformBrush() const
    {
        static constexpr BrushSource fallback{QPalette::Text};
        return waveform ? *waveform : fallback;
    }

    [[nodiscard]] QColor zeroLineColour(const QPalette& palette) const
    {
        if(zeroLine.isValid()) {
            return zeroLine;
        }

        const auto brush     = resolveBrush(waveformBrush(), palette, palette.currentColorGroup(), QRectF{0, 0, 1, 1});
        const auto* gradient = brush.gradient();
        QColor colour{brush.color()};
        if(gradient) {
            if(const QGradientStops stops = gradient->stops(); !stops.isEmpty()) {
                colour = stops.front().second;
            }
        }
        colour.setAlpha(96);
        return colour;
    }

    [[nodiscard]] bool isEmpty() const
    {
        return !background.has_value() && !waveform.has_value() && !zeroLine.isValid();
    }

    bool operator==(const Colours& other) const = default;

    friend QDataStream& operator<<(QDataStream& stream, const Colours& colours)
    {
        stream << Magic;
        stream << Version;
        stream << (colours.background ? brushSourceToJson(*colours.background) : QJsonObject{});
        stream << (colours.waveform ? brushSourceToJson(*colours.waveform) : QJsonObject{});
        stream << colours.zeroLine;
        return stream;
    }

    friend QDataStream& operator>>(QDataStream& stream, Colours& colours)
    {
        qint32 magic{0};
        qint32 version{0};

        stream.startTransaction();
        stream >> magic;
        stream >> version;

        if(magic != Magic || (version != 1 && version != Version)) {
            stream.rollbackTransaction();
            colours = {};
            return stream;
        }

        colours = {};

        if(version == 1) {
            QColor bg;
            QColor wave;
            stream >> bg;
            stream >> wave;
            if(bg.isValid()) {
                colours.background = bg;
            }
            if(wave.isValid()) {
                colours.waveform = wave;
            }
        }
        else {
            const auto readBrush = [&stream](std::optional<BrushSource>& target) {
                QJsonObject source;
                stream >> source;
                if(!source.isEmpty()) {
                    if(const auto brush = readBrushSource(source, QString{})) {
                        target = *brush;
                    }
                    else {
                        stream.setStatus(QDataStream::ReadCorruptData);
                    }
                }
            };
            readBrush(colours.background);
            readBrush(colours.waveform);
        }

        stream >> colours.zeroLine;

        if(!stream.commitTransaction()) {
            colours = {};
        }

        return stream;
    }
};
} // namespace Fooyin::Oscilloscope

Q_DECLARE_METATYPE(Fooyin::Oscilloscope::Colours)
