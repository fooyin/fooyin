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

#include "metadatadestinations.h"

#include <gui/guiconstants.h>
#include <gui/iconloader.h>

#include <QApplication>
#include <QMenu>
#include <QPalette>

#include <algorithm>
#include <map>

using namespace Qt::StringLiterals;

namespace Fooyin::Gui {
using Destination = MetadataEditDestination;

MetadataDestinations::MetadataDestinations(const AudioLoader& loader, const TrackList& tracks)
    : m_destinations{loader.metadataEditDestinations(tracks)}
{ }

void MetadataDestinations::add(Destination destination)
{
    m_destinations.push_back(destination);
}

bool MetadataDestinations::hasUnavailable() const
{
    return std::ranges::find(m_destinations, Destination::Unavailable) != m_destinations.end();
}

bool MetadataDestinations::hasLocalEdits() const
{
    return std::ranges::find(m_destinations, Destination::Database) != m_destinations.end();
}

bool MetadataDestinations::mixed() const
{
    return std::ranges::adjacent_find(m_destinations, std::not_equal_to{}) != m_destinations.end();
}

QString MetadataDestinations::label() const
{
    if(mixed()) {
        return tr("Mixed destinations");
    }

    if(m_destinations.empty()) {
        return {};
    }

    switch(m_destinations.front()) {
        case Destination::Database:
            return tr("fooyin only");
        case Destination::AudioFile:
            return tr("Audio files");
        case Destination::CueSheet:
            return tr("CUE sheet");
        case Destination::EmbeddedCueSheet:
            return tr("Embedded CUE sheet");
        case Destination::LibrarySource:
            return tr("Library source");
        case Destination::Automatic:
            return tr("Automatic");
        case Destination::Unavailable:
            return tr("Unavailable");
    }
    return {};
}

QString MetadataDestinations::toolTip() const
{
    if(!mixed() && hasLocalEdits()) {
        return tr("Changes are saved in fooyin’s database. The original metadata remains unchanged.");
    }

    std::map<Destination, int> counts;
    for(const auto destination : m_destinations) {
        ++counts[destination];
    }

    QStringList lines;
    for(const auto& [destination, count] : counts) {
        switch(destination) {
            case Destination::Database:
                lines << tr("Changes to %Ln track(s) will be saved in fooyin only.", nullptr, count);
                break;
            case Destination::AudioFile:
                lines << tr("Changes to %Ln track(s) will be written to audio files.", nullptr, count);
                break;
            case Destination::CueSheet:
                lines << tr("Changes to %Ln track(s) will be written to CUE sheets.", nullptr, count);
                break;
            case Destination::EmbeddedCueSheet:
                lines << tr("Changes to %Ln track(s) will be written to embedded CUE sheets.", nullptr, count);
                break;
            case Destination::LibrarySource:
                lines << tr("Changes to %Ln track(s) will be sent to the library source.", nullptr, count);
                break;
            case Destination::Automatic:
                break;
            case Destination::Unavailable:
                lines << tr("%Ln track(s) cannot be edited.", nullptr, count);
                break;
        }
    }
    return lines.join(u'\n');
}

std::shared_ptr<const MetadataDestinations> MetadataDestinations::forTaggingMenu(QMenu* menu, const AudioLoader& loader,
                                                                                 const TrackList& tracks)
{
    static constexpr auto Property = "fy_taggingDestinations";
    if(menu) {
        if(auto cached = menu->property(Property).value<std::shared_ptr<const MetadataDestinations>>()) {
            return cached;
        }
    }

    auto destinations = std::make_shared<const MetadataDestinations>(loader, tracks);
    if(menu) {
        menu->setProperty(Property, QVariant::fromValue(destinations));
        QObject::connect(
            menu, &QMenu::aboutToHide, menu, [menu] { menu->setProperty(Property, {}); }, Qt::SingleShotConnection);
    }
    return destinations;
}

QString MetadataDestinations::restoreToolTip(int count, int total, const QStringList& original)
{
    if(total > 1) {
        return tr("Restore original values for %Ln of %1 tracks", nullptr, count).arg(total);
    }
    return original.empty() ? tr("Remove this fooyin-only tag")
                            : tr("Restore original value\n%1").arg(original.join(u"; "_s));
}

QIcon MetadataDestinations::databaseIcon()
{
    return iconFromTheme(Constants::Icons::Database, QApplication::palette());
}
} // namespace Fooyin::Gui
