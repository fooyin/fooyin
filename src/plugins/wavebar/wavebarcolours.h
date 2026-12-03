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
#include <QMap>
#include <QMetaType>
#include <QPalette>

#include <map>

namespace Fooyin::WaveBar {
struct Colours
{
    static constexpr qint32 Magic   = 0x57415645;
    static constexpr qint32 Version = 2;

    enum class Type : uint8_t
    {
        BgUnplayed = 0,
        BgPlayed,
        MaxUnplayed,
        MaxPlayed,
        MaxBorder,
        MinUnplayed,
        MinPlayed,
        MinBorder,
        RmsMaxUnplayed,
        RmsMaxPlayed,
        RmsMaxBorder,
        RmsMinUnplayed,
        RmsMinPlayed,
        RmsMinBorder,
        Cursor,
        SeekingCursor,
        PlayedThreshold
    };

    std::map<Type, BrushSource> waveBrushes;

    static QColor defaultColour(Type type, const QPalette& palette = QApplication::palette())
    {
        const QColor highlight = palette.color(QPalette::Active, QPalette::Highlight);
        const QColor rmsPlayed = highlight.darker(150);

        switch(type) {
            case Type::BgUnplayed:
            case Type::BgPlayed:
                return palette.color(QPalette::Window);
            case Type::MaxBorder:
            case Type::MinBorder:
            case Type::RmsMaxBorder:
            case Type::RmsMinBorder:
                return Qt::transparent;
            case Type::MaxUnplayed:
            case Type::MinUnplayed:
                return {140, 140, 140};
            case Type::MaxPlayed:
            case Type::MinPlayed:
            case Type::Cursor:
                return highlight;
            case Type::PlayedThreshold:
                return palette.color(QPalette::Active, QPalette::Text);
            case Type::RmsMaxUnplayed:
            case Type::RmsMinUnplayed:
                return {65, 65, 65};
            case Type::RmsMaxPlayed:
            case Type::RmsMinPlayed:
            case Type::SeekingCursor:
                return rmsPlayed;
        }

        return {};
    }

    [[nodiscard]] QColor colour(Type type, const QPalette& palette = QApplication::palette()) const
    {
        const auto source = brush(type, palette);
        if(const auto* colour = std::get_if<QColor>(&source)) {
            return *colour;
        }
        if(const auto* role = std::get_if<QPalette::ColorRole>(&source)) {
            return palette.color(*role);
        }
        return defaultColour(type, palette);
    }

    [[nodiscard]] BrushSource brush(Type type, const QPalette& palette = QApplication::palette()) const
    {
        const auto found = waveBrushes.find(type);
        return found != waveBrushes.end() ? found->second : BrushSource{defaultColour(type, palette)};
    }

    static bool supportsGradient(Type type)
    {
        switch(type) {
            case Type::BgUnplayed:
            case Type::BgPlayed:
            case Type::MaxUnplayed:
            case Type::MaxPlayed:
            case Type::MinUnplayed:
            case Type::MinPlayed:
            case Type::RmsMaxUnplayed:
            case Type::RmsMaxPlayed:
            case Type::RmsMinUnplayed:
            case Type::RmsMinPlayed:
                return true;
            default:
                return false;
        }
    }

    [[nodiscard]] bool hasWaveformGradient() const
    {
        return std::ranges::any_of(waveBrushes, [](const auto& entry) {
            return entry.first != Type::BgUnplayed && entry.first != Type::BgPlayed
                && std::holds_alternative<LinearGradientSource>(entry.second);
        });
    }

    [[nodiscard]] bool hasOverride(Type type) const
    {
        return waveBrushes.contains(type);
    }

    [[nodiscard]] bool isEmpty() const
    {
        return waveBrushes.empty();
    }

    void setBrush(Type type, const BrushSource& brush)
    {
        if(supportsGradient(type) || !std::holds_alternative<LinearGradientSource>(brush)) {
            waveBrushes[type] = brush;
        }
    }

    void setColour(Type type, const QColor& colour)
    {
        if(colour.isValid()) {
            setBrush(type, colour);
        }
        else {
            waveBrushes.erase(type);
        }
    }

    bool operator==(const Colours& other) const = default;

    friend QDataStream& operator<<(QDataStream& stream, const Colours& colours)
    {
        QMap<Type, QJsonObject> sources;
        for(const auto& [type, brush] : colours.waveBrushes) {
            sources.insert(type, brushSourceToJson(brush));
        }
        stream << Magic;
        stream << Version;
        stream << sources;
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

            QMap<Type, QJsonObject> sources;
            stream >> sources;
            for(auto it = sources.cbegin(); it != sources.cend(); ++it) {
                const auto brush = readBrushSource(it.value(), QString{});
                if(!brush || it.key() > Type::PlayedThreshold
                   || (!supportsGradient(it.key()) && std::holds_alternative<LinearGradientSource>(*brush))) {
                    stream.setStatus(QDataStream::ReadCorruptData);
                    break;
                }
                colours.setBrush(it.key(), *brush);
            }
            if(!stream.commitTransaction()) {
                colours = {};
            }
            return stream;
        }

        stream.rollbackTransaction();
        stream.resetStatus();

        stream.startTransaction();

        quint8 version{0};
        stream >> version;

        QMap<Type, QColor> savedColours;

        if(version == 1) {
            stream >> savedColours;
            if(stream.status() == QDataStream::Ok && (!savedColours.isEmpty() || stream.atEnd())) {
                stream.commitTransaction();
                for(auto it = savedColours.cbegin(); it != savedColours.cend(); ++it) {
                    colours.setColour(it.key(), it.value());
                }
                return stream;
            }
            stream.resetStatus();
            stream.rollbackTransaction();
        }
        else {
            stream.rollbackTransaction();
        }

        stream.resetStatus();
        stream.startTransaction();

        QColor bgUnplayed;
        QColor bgPlayed;
        QColor maxUnplayed;
        QColor maxPlayed;
        QColor maxBorder;
        QColor minUnplayed;
        QColor minPlayed;
        QColor minBorder;
        QColor rmsMaxUnplayed;
        QColor rmsMaxPlayed;
        QColor rmsMaxBorder;
        QColor rmsMinUnplayed;
        QColor rmsMinPlayed;
        QColor rmsMinBorder;
        QColor cursor;

        stream >> bgUnplayed;
        stream >> bgPlayed;
        stream >> maxUnplayed;
        stream >> maxPlayed;
        stream >> maxBorder;
        stream >> minUnplayed;
        stream >> minPlayed;
        stream >> minBorder;
        stream >> rmsMaxUnplayed;
        stream >> rmsMaxPlayed;
        stream >> rmsMaxBorder;
        stream >> rmsMinUnplayed;
        stream >> rmsMinPlayed;
        stream >> rmsMinBorder;
        stream >> cursor;

        colours.setColour(Type::BgUnplayed, bgUnplayed);
        colours.setColour(Type::BgPlayed, bgPlayed);
        colours.setColour(Type::MaxUnplayed, maxUnplayed);
        colours.setColour(Type::MaxPlayed, maxPlayed);
        colours.setColour(Type::MaxBorder, maxBorder);
        colours.setColour(Type::MinUnplayed, minUnplayed);
        colours.setColour(Type::MinPlayed, minPlayed);
        colours.setColour(Type::MinBorder, minBorder);
        colours.setColour(Type::RmsMaxUnplayed, rmsMaxUnplayed);
        colours.setColour(Type::RmsMaxPlayed, rmsMaxPlayed);
        colours.setColour(Type::RmsMaxBorder, rmsMaxBorder);
        colours.setColour(Type::RmsMinUnplayed, rmsMinUnplayed);
        colours.setColour(Type::RmsMinPlayed, rmsMinPlayed);
        colours.setColour(Type::RmsMinBorder, rmsMinBorder);
        colours.setColour(Type::Cursor, cursor);

        if(!stream.commitTransaction()) {
            colours = {};
        }
        return stream;
    }
};
} // namespace Fooyin::WaveBar

Q_DECLARE_METATYPE(Fooyin::WaveBar::Colours)
