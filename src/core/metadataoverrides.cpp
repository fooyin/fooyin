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

#include "metadataoverrides.h"

#include <core/constants.h>
#include <core/scripting/scripttrackwriter.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <limits>
#include <ranges>

using namespace Qt::StringLiterals;

constexpr auto Property = "_FY_METADATA_OVERRIDES"_L1;

namespace Fooyin::MetadataOverrides {
namespace {
struct ReplayGainField
{
    QLatin1StringView name;
    float (Track::*get)() const;
    void (Track::*set)(float);
    float missing;
};

constexpr ReplayGainField ReplayGainFields[]{
    {.name    = "REPLAYGAIN_TRACK_GAIN"_L1,
     .get     = &Track::rgTrackGain,
     .set     = &Track::setRGTrackGain,
     .missing = Constants::InvalidGain},
    {.name    = "REPLAYGAIN_TRACK_PEAK"_L1,
     .get     = &Track::rgTrackPeak,
     .set     = &Track::setRGTrackPeak,
     .missing = Constants::InvalidPeak},
    {.name    = "REPLAYGAIN_ALBUM_GAIN"_L1,
     .get     = &Track::rgAlbumGain,
     .set     = &Track::setRGAlbumGain,
     .missing = Constants::InvalidGain},
    {.name    = "REPLAYGAIN_ALBUM_PEAK"_L1,
     .get     = &Track::rgAlbumPeak,
     .set     = &Track::setRGAlbumPeak,
     .missing = Constants::InvalidPeak},
};

const ReplayGainField* replayGainField(const QString& field)
{
    const auto* it = std::ranges::find(ReplayGainFields, field, &ReplayGainField::name);
    return it == std::end(ReplayGainFields) ? nullptr : it;
}

QStringList fieldValues(const Track& track, const QString& field)
{
    if(const auto* rg = replayGainField(field)) {
        const float value = (track.*rg->get)();
        return value == rg->missing
                 ? QStringList{}
                 : QStringList{QString::number(value, 'g', std::numeric_limits<float>::max_digits10)};
    }
    return track.metaValues(field);
}

void store(Track& track, const Values& originals)
{
    if(originals.empty()) {
        track.removeExtraProperty(Property);
        return;
    }

    QJsonObject object;
    for(const auto& [field, values] : originals) {
        object.insert(field, QJsonArray::fromStringList(values));
    }
    track.setExtraProperty(Property, QString::fromUtf8(QJsonDocument{object}.toJson(QJsonDocument::Compact)),
                           Track::ExtraPropertyReloadPolicy::Preserve);
}

void applyValues(Track& track, const Values& changes)
{
    for(const auto& [field, values] : changes) {
        if(const auto* rg = replayGainField(field)) {
            (track.*rg->set)(values.isEmpty() ? rg->missing : values.front().toFloat());
        }
        else if(Track::isExtraTag(field)) {
            track.replaceExtraTag(field, values);
        }
        else if(Track::isMultiValueTag(field)) {
            setTrackScriptValue(field, values, track);
        }
        else {
            setTrackScriptValue(field, values.value(0), track);
        }
    }
}

Values editableValues(const Track& track)
{
    Values values;

    for(const auto field :
        {"TITLE"_L1, "ARTIST"_L1, "ALBUM"_L1, "ALBUMARTIST"_L1, "GENRE"_L1, "COMPOSER"_L1, "PERFORMER"_L1, "COMMENT"_L1,
         "DATE"_L1, "TRACK"_L1, "TRACKTOTAL"_L1, "DISC"_L1, "DISCTOTAL"_L1}) {
        values.emplace(field, track.metaValues(field));
    }

    const auto tags = track.extraTags();
    for(const auto& [field, valuesList] : tags) {
        if(Track::isExtraTag(field) && field != "CUESHEET"_L1 && !field.startsWith("CUE_TRACK"_L1)
           && !field.startsWith("REPLAYGAIN_"_L1)) {
            values.emplace(field, valuesList);
        }
    }

    return values;
}
} // namespace

std::set<QString> changedReplayGainFields(const Track& previous, const Track& edited)
{
    std::set<QString> fields;
    for(const auto& field : ReplayGainFields) {
        if((previous.*field.get)() != (edited.*field.get)()) {
            fields.emplace(field.name);
        }
    }

    return fields;
}

std::set<QString> changedFields(const Track& previous, const Track& edited)
{
    auto before = editableValues(previous);
    auto after  = editableValues(edited);
    for(const auto& field : after | std::views::keys) {
        before.try_emplace(field);
    }

    auto fields = changedReplayGainFields(previous, edited);
    for(const auto& [field, values] : before) {
        if(after[field] != values) {
            fields.insert(field);
        }
    }

    const auto retained = originalValues(edited);
    for(const auto& [field, values] : originalValues(previous)) {
        if(!retained.contains(field)) {
            fields.insert(field);
        }
    }

    return fields;
}

bool hasOverrides(const Track& track)
{
    return track.hasExtraProperty(Property);
}

Values originalValues(const Track& track)
{
    if(!hasOverrides(track)) {
        return {};
    }

    Values originals;

    const auto properties = track.extraProperties();
    if(const auto* encoded = properties.find(Property)) {
        const auto object = QJsonDocument::fromJson(encoded->toUtf8()).object();
        for(auto it = object.begin(); it != object.end(); ++it) {
            auto& values        = originals[it.key()];
            const auto valArray = it.value().toArray();
            for(const auto value : valArray) {
                values.push_back(value.toString());
            }
        }
    }

    return originals;
}

void restoreAll(Track& track)
{
    applyValues(track, originalValues(track));
    track.removeExtraProperty(Property);
}

bool restore(Track& track, const QString& field)
{
    auto originals = originalValues(track);
    if(const auto entry = originals.extract(field.toUpper()); !entry.empty()) {
        applyValues(track, {{entry.key(), entry.mapped()}});
        store(track, originals);
        return true;
    }
    return false;
}

bool hasReplayGain(const Track& track)
{
    const auto originals = originalValues(track);
    return std::ranges::any_of(ReplayGainFields,
                               [&originals](const auto& field) { return originals.contains(field.name); });
}

bool restoreReplayGain(Track& track)
{
    auto originals = originalValues(track);

    Values changes;
    for(const auto& field : ReplayGainFields) {
        if(auto entry = originals.extract(field.name); !entry.empty()) {
            changes.insert(std::move(entry));
        }
    }
    if(changes.empty()) {
        return false;
    }

    applyValues(track, changes);
    store(track, originals);
    return true;
}

bool save(Track& track, const LocalEdit& edit, const Track& current)
{
    const auto& previous = edit.previous;
    auto originals       = originalValues(current);
    const auto prior     = originalValues(previous);
    const auto retained  = originalValues(track);
    Values changes;
    const auto fields = edit.changedFields ? *edit.changedFields : changedFields(previous, track);
    for(const auto& field : fields) {
        if(replayGainField(field) && current.isOpus()) {
            return false;
        }
        const auto edited = fieldValues(track, field);
        if(prior.contains(field) && !retained.contains(field) && prior.at(field) == edited) {
            if(const auto entry = originals.extract(field); !entry.empty()) {
                changes.emplace(field, entry.mapped());
            }
        }
        else if(edited != fieldValues(previous, field)) {
            const auto it = originals.try_emplace(field, fieldValues(current, field)).first;
            if(it->second == edited) {
                originals.erase(it);
            }
            changes.emplace(field, edited);
        }
    }

    track = current;
    applyValues(track, changes);
    store(track, originals);
    return true;
}

void mergeReloaded(Track& track, const Track& previous)
{
    if(!hasOverrides(previous)) {
        return;
    }

    auto originals = originalValues(previous);

    Values overrides;
    for(auto& [field, values] : originals) {
        values = fieldValues(track, field);
        overrides.emplace(field, fieldValues(previous, field));
    }
    applyValues(track, overrides);
    store(track, originals);
}
} // namespace Fooyin::MetadataOverrides
