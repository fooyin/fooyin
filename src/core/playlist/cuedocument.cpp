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

#include "cuedocument.h"

#include <core/coresettings.h>

#include <QDir>
#include <QRegularExpression>

#include <ranges>

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
std::vector<QString> tokens(const QString& text)
{
    std::vector<QString> result;

    qsizetype pos{0};
    while(pos < text.size()) {
        while(pos < text.size() && text[pos].isSpace()) {
            ++pos;
        }
        if(pos >= text.size()) {
            break;
        }

        // An unquoted REM value is the rest of the line, including its internal spacing and quotes
        if(result.size() == 2 && result.front().compare("REM"_L1, Qt::CaseInsensitive) == 0 && text[pos] != u'"') {
            result.push_back(text.sliced(pos).trimmed());
            break;
        }

        if(text[pos] == u'"') {
            const auto end = text.indexOf(u'"', ++pos);
            if(end < 0) {
                return {};
            }
            result.push_back(text.sliced(pos, end - pos));
            pos = end + 1;
        }
        else {
            const auto start{pos};
            while(pos < text.size() && !text[pos].isSpace()) {
                ++pos;
            }
            result.push_back(text.sliced(start, pos - start));
        }
    }

    return result;
}

QString metadataField(const QString& command, const QString& name, bool album)
{
    if(command == "TITLE"_L1) {
        return album ? u"ALBUM"_s : u"TITLE"_s;
    }
    if(command == "PERFORMER"_L1) {
        return album ? u"ALBUMARTIST"_s : u"ARTIST"_s;
    }
    if(command == "SONGWRITER"_L1 || command == "COMPOSER"_L1) {
        return u"COMPOSER"_s;
    }
    if(command == "REM"_L1) {
        return name;
    }
    if(command == "ISRC"_L1) {
        return command;
    }
    return {};
}

QString quotedValue(QString value)
{
    value.replace(u'"', u'\'');
    value.replace(u'\r', u' ');
    value.replace(u'\n', u' ');
    value.remove(QChar{0});
    return u'"' + value + u'"';
}

QString commandForField(const QString& field, bool global)
{
    if(field == "ALBUM"_L1) {
        return global ? u"TITLE"_s : u"REM ALBUM"_s;
    }
    if(field == "ALBUMARTIST"_L1) {
        return global ? u"PERFORMER"_s : u"REM ALBUMARTIST"_s;
    }
    if(field == "TITLE"_L1 || field == "ISRC"_L1) {
        return field;
    }
    if(field == "ARTIST"_L1) {
        return u"PERFORMER"_s;
    }
    if(field == "COMPOSER"_L1) {
        return u"SONGWRITER"_s;
    }
    return u"REM "_s + field;
}
} // namespace

QStringList CueMetadataScope::defaultGlobalFields()
{
    return {u"ALBUM"_s,     u"ALBUMARTIST"_s,           u"DISCNUMBER"_s,
            u"DISCTOTAL"_s, u"REPLAYGAIN_ALBUM_GAIN"_s, u"REPLAYGAIN_ALBUM_PEAK"_s};
}

QStringList CueMetadataScope::defaultInheritedFields()
{
    return {u"DATE"_s, u"GENRE"_s, u"COMPOSER"_s, u"PERFORMER"_s, u"COMMENT"_s};
}

QStringList CueMetadataScope::normaliseFields(const QStringList& fields)
{
    QStringList result;
    for(const auto& field : fields) {
        const QString name = field.trimmed().toUpper();
        if(!name.isEmpty() && !result.contains(name)) {
            result.append(name);
        }
    }
    return result;
}

bool CueMetadataScope::isProtectedField(const QString& field)
{
    // These fields either define identity or have CUE syntax that cannot represent album metadata
    return field == "TRACK"_L1 || field == "TRACKNUMBER"_L1 || field == "INDEX"_L1 || field == "INDEX00"_L1
        || field == "INDEX01"_L1 || field == "FILE"_L1 || field == "PREGAP"_L1 || field == "POSTGAP"_L1
        || field == "FLAGS"_L1 || field == "TITLE"_L1 || field == "ARTIST"_L1 || field == "ISRC"_L1
        || field == "REPLAYGAIN_TRACK_GAIN"_L1 || field == "REPLAYGAIN_TRACK_PEAK"_L1;
}

CueMetadataScope CueMetadataScope::fromSettings()
{
    const FySettings settings;
    return {.globalFields = normaliseFields(
                settings.value(QString::fromLatin1(CueGlobalFieldsKey), defaultGlobalFields()).toStringList()),
            .inheritedFields = normaliseFields(
                settings.value(QString::fromLatin1(CueInheritedFieldsKey), defaultInheritedFields()).toStringList())};
}

bool CueMetadataScope::isGlobalField(const QString& field) const
{
    return !isProtectedField(field) && globalFields.contains(field, Qt::CaseInsensitive);
}

bool CueMetadataScope::preservesScope(const QString& field) const
{
    return !isProtectedField(field) && inheritedFields.contains(field, Qt::CaseInsensitive);
}

CueDocument CueDocument::parse(const QString& text)
{
    CueDocument document;
    QString file;
    std::optional<size_t> currentTrack;
    bool indentedTrackLines{false};

    qsizetype pos{0};
    while(pos < text.size()) {
        const auto newline = text.indexOf(u'\n', pos);
        const auto end     = newline < 0 ? text.size() : newline + 1;

        Line line{.text = text.sliced(pos, end - pos)};
        pos = end;

        const auto parts = tokens(line.text);
        if(parts.size() < 2) {
            document.m_lines.push_back(std::move(line));
            continue;
        }

        const QString command = parts[0].toUpper();
        const bool indented   = line.text.front().isSpace();
        if(indented && (currentTrack || command == "TRACK"_L1)) {
            indentedTrackLines = true;
        }
        if(command == "FILE"_L1) {
            file = parts[1];
        }
        else if(command == "TRACK"_L1 && parts.size() >= 3) {
            currentTrack = document.m_tracks.size();
            document.m_tracks.push_back(
                {.number = parts[1], .file = file, .type = parts[2], .line = document.m_lines.size()});
        }
        else if(command == "INDEX"_L1 && currentTrack && parts.size() >= 3 && parts[1] == "01"_L1) {
            static const QRegularExpression time{u"^(\\d{1,3}):(\\d{2}):(\\d{2})$"_s};
            const auto match = time.match(parts[2]);
            if(match.hasMatch()) {
                const auto minutes = match.captured(1).toUInt();
                const auto seconds = match.captured(2).toUInt();
                const auto frames  = match.captured(3).toUInt();
                if(seconds < 60 && frames < 75) {
                    auto& track   = document.m_tracks[*currentTrack];
                    track.index01 = (static_cast<uint64_t>(minutes) * 60 + seconds) * 75 + frames;
                    track.file    = file;
                }
            }
        }
        else {
            // Some writers append album fields after the final track. Preserve that convention
            // while accepting sheets whose TRACK and metadata lines have no indentation at all.
            const bool album
                = !currentTrack
               || (indentedTrackLines && !indented && document.m_tracks[*currentTrack].index01.has_value());
            const QString field = metadataField(command, parts[1].toUpper(), album);
            const size_t first  = command == "REM"_L1 ? 2 : 1;
            if(!field.isEmpty() && parts.size() > first) {
                QString value = parts[first];
                for(size_t i = first + 1; i < parts.size(); ++i) {
                    value += u' ' + parts[i];
                }
                line.field = field;
                line.track = album ? std::nullopt : currentTrack;

                auto& metadata = album ? document.m_metadata : document.m_tracks[*currentTrack].metadata;
                metadata[field].append(value);
            }
        }
        document.m_lines.push_back(std::move(line));
    }

    return document;
}

const CueMetadata& CueDocument::metadata() const
{
    return m_metadata;
}

const std::vector<CueDocumentTrack>& CueDocument::tracks() const
{
    return m_tracks;
}

CueSourceKind CueDocument::sourceKind(size_t track) const
{
    const auto& entry     = m_tracks.at(track);
    const auto references = std::ranges::count_if(m_tracks, [&entry](const auto& candidate) {
        return QDir::cleanPath(candidate.file) == QDir::cleanPath(entry.file);
    });
    return references == 1 && entry.index01 == 0 ? CueSourceKind::IndividualFile : CueSourceKind::SharedFile;
}

QString CueDocument::text() const
{
    QString result;
    for(const auto& line : m_lines) {
        result += line.text;
    }
    return result;
}

bool CueDocument::updateTrack(size_t track, const CueMetadata& changes)
{
    return updateTrack(track, changes, CueMetadataScope{});
}

bool CueDocument::updateTrack(size_t track, const CueMetadata& changes, const CueMetadataScope& scope)
{
    if(track >= m_tracks.size() || !m_tracks[track].index01) {
        return false;
    }
    // TODO: Support reordering CUE tracks?
    if(changes.contains(u"TRACKNUMBER"_s) || changes.contains(u"TRACK"_s)) {
        return false;
    }

    for(const auto& field : changes | std::views::keys) {
        if(field.isEmpty()
           || !std::ranges::all_of(field, [](QChar ch) { return ch.isLetterOrNumber() || ch == u'_'; })) {
            return false;
        }
    }

    QString newline{u"\n"_s};
    for(const auto& line : m_lines) {
        if(line.text.endsWith(u"\r\n"_s)) {
            newline = u"\r\n"_s;
            break;
        }
    }

    const auto fieldsText = [&newline](const CueMetadata& fields, const QString& indent) {
        QString result;
        for(const auto& [field, values] : fields) {
            if(values.isEmpty()) {
                result += indent + commandForField(field, indent.isEmpty()) + u" \"\""_s + newline;
            }
            else {
                for(const auto& value : values) {
                    result += indent + commandForField(field, indent.isEmpty()) + u' ' + quotedValue(value) + newline;
                }
            }
        }
        return result;
    };

    CueMetadata albumChanges;
    CueMetadata trackChanges;
    for(const auto& [field, values] : changes) {
        const bool inherited
            = scope.preservesScope(field) && m_metadata.contains(field) && !m_tracks[track].metadata.contains(field);
        (scope.isGlobalField(field) || inherited ? albumChanges : trackChanges)[field] = values;
    }

    QString result = fieldsText(albumChanges, {});
    for(size_t i{0}; i < m_lines.size(); ++i) {
        const auto& line = m_lines[i];
        // Remove obsolete overrides too, so every track inherits the edited album field
        if((albumChanges.contains(line.field) && (!line.track || scope.isGlobalField(line.field)))
           || (line.track == track && trackChanges.contains(line.field))) {
            continue;
        }

        result += line.text;
        if(i == m_tracks[track].line && !trackChanges.empty()) {
            if(!result.endsWith(u'\n')) {
                result += newline;
            }
            result += fieldsText(trackChanges, u"    "_s);
        }
    }

    *this = parse(result);
    return true;
}

bool CueDocument::isAlbumField(const QString& field)
{
    return CueMetadataScope{}.isGlobalField(field);
}
} // namespace Fooyin
