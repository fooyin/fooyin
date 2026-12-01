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

#include "fycore_export.h"

#include <QString>
#include <QStringList>

#include <map>
#include <optional>
#include <vector>

namespace Fooyin {
using CueMetadata = std::map<QString, QStringList>;

enum class CueSourceKind : uint8_t
{
    IndividualFile = 0,
    SharedFile,
    Embedded,
};

enum class CueMetadataPriority : uint8_t
{
    Automatic = 0,
    AudioFiles,
    CueSheet,
};

enum class CueEditDestination : uint8_t
{
    Automatic = 0,
    AudioFiles,
    CueSheet,
};

constexpr auto CueSourceKindProperty      = "_CUE_SOURCE_KIND";
constexpr auto CueTrackNumberProperty     = "_CUE_TRACK_NUMBER";
constexpr auto CueEditDestinationProperty = "_CUE_EDIT_DESTINATION";

constexpr auto CueMetadataPriorityKey = "Library/CueMetadataPriority";
constexpr auto CueEditDestinationKey  = "Library/CueEditDestination";
constexpr auto CueGlobalFieldsKey     = "Library/CueGlobalFields";
constexpr auto CueInheritedFieldsKey  = "Library/CueInheritedFields";

struct FYCORE_EXPORT CueMetadataScope
{
    static QStringList defaultGlobalFields();
    static QStringList defaultInheritedFields();

    static QStringList normaliseFields(const QStringList& fields);
    static bool isProtectedField(const QString& field);
    static CueMetadataScope fromSettings();

    [[nodiscard]] bool isGlobalField(const QString& field) const;
    [[nodiscard]] bool preservesScope(const QString& field) const;

    QStringList globalFields{defaultGlobalFields()};
    QStringList inheritedFields{defaultInheritedFields()};
};

struct CueDocumentTrack
{
    QString number;
    QString file;
    QString type;
    std::optional<uint64_t> index01{};
    CueMetadata metadata{};
    size_t line{0};
};

class FYCORE_EXPORT CueDocument
{
public:
    static CueDocument parse(const QString& text);

    [[nodiscard]] const CueMetadata& metadata() const;
    [[nodiscard]] const std::vector<CueDocumentTrack>& tracks() const;
    [[nodiscard]] CueSourceKind sourceKind(size_t track) const;
    [[nodiscard]] QString text() const;

    bool updateTrack(size_t track, const CueMetadata& changes);
    bool updateTrack(size_t track, const CueMetadata& changes, const CueMetadataScope& scope);

    static bool isAlbumField(const QString& field);

private:
    struct Line
    {
        QString text;
        QString field{};
        std::optional<size_t> track{};
    };

    std::vector<Line> m_lines;
    CueMetadata m_metadata;
    std::vector<CueDocumentTrack> m_tracks;
};
} // namespace Fooyin
