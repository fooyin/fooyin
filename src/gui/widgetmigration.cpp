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

#include "widgetmigration.h"

#include "filters/filterconstants.h"
#include "filters/filterwidget.h"
#include "widgetpresets.h"

#include <utils/settings/settingsmanager.h>

#include <QDebug>
#include <QJsonObject>

using namespace Qt::StringLiterals;

constexpr auto MigrationVersionKey = u"Widgets/MigrationVersion";
constexpr auto MigrationVersion    = 1;

namespace Fooyin::WidgetMigration {
namespace {
bool migratePresets()
{
    const auto saved = WidgetPresets::readAll();
    if(!saved) {
        return false;
    }

    auto updated{*saved};
    for(auto source = saved->constBegin(); source != saved->constEnd(); ++source) {
        const auto presets = source->toObject();
        for(auto preset = presets.constBegin(); preset != presets.constEnd(); ++preset) {
            if(!preset->isObject()) {
                continue;
            }

            const auto target = resolveWidget(source.key(), preset->toObject());
            if(target == source.key()) {
                continue;
            }
            if(updated.contains(target) && !updated.value(target).isObject()) {
                return false;
            }

            auto destination = updated.value(target).toObject();
            auto name        = preset.key();
            for(int suffix{2}; destination.contains(name); ++suffix) {
                name = u"%1 (%2)"_s.arg(preset.key(), QString::number(suffix));
            }
            destination.insert(name, preset.value());
            updated.insert(target, destination);

            auto remaining = updated.value(source.key()).toObject();
            remaining.remove(preset.key());
            updated.insert(source.key(), remaining);
        }
    }

    return updated == *saved || WidgetPresets::writeAll(updated);
}

void migrateFilterDefaults(SettingsManager* settings)
{
    const auto display = settings->fileValue(Filters::Constants::DisplayKey);
    if(!display.isValid()) {
        return;
    }

    const auto source = u"LibraryFilter"_s;
    const auto target = resolveWidget(source, {{"Display"_L1, display.toInt()}});
    if(target == source) {
        return;
    }

    const auto key = target + u"/Defaults"_s;
    if(!settings->fileContains(key)) {
        QJsonObject config;
        Filters::FilterWidget::saveConfigToLayout(Filters::FilterWidget::libraryDefaults(settings), config);
        settings->fileSet(key, config.toVariantMap());
    }
    settings->fileRemove(Filters::Constants::DisplayKey);
}
} // namespace

QString resolveWidget(const QString& name, const QJsonObject& options)
{
    // Older layouts stored Cover Flow as a Library Filter display mode
    if(name == "LibraryFilter"_L1
       && options.value("Display"_L1).toInt() == static_cast<int>(ExpandedTreeView::ViewMode::CoverFlow)) {
        return u"CoverFlow"_s;
    }
    return name;
}

void migrateSettings(SettingsManager* settings)
{
    if(settings->fileValue(MigrationVersionKey, 0).toInt() >= MigrationVersion) {
        return;
    }

    migrateFilterDefaults(settings);
    if(!migratePresets()) {
        qWarning() << "Could not migrate widget presets";
        return;
    }

    settings->fileSet(MigrationVersionKey, MigrationVersion);
}
} // namespace Fooyin::WidgetMigration
