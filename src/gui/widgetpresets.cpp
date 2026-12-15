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

#include "widgetpresets.h"

#include <utils/fypaths.h>

#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>

using namespace Qt::StringLiterals;

namespace Fooyin::WidgetPresets {
std::optional<QJsonObject> readAll()
{
    QFile file{Utils::configPath() + "/widgetpresets.json"_L1};
    if(!file.exists()) {
        return QJsonObject{};
    }
    if(!file.open(QIODevice::ReadOnly)) {
        return {};
    }

    const auto document = QJsonDocument::fromJson(file.readAll());
    if(!document.isObject()) {
        return {};
    }
    return document.object();
}

bool writeAll(const QJsonObject& presets)
{
    QSaveFile file{Utils::configPath() + "/widgetpresets.json"_L1};
    const QByteArray data = QJsonDocument{presets}.toJson(QJsonDocument::Indented);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}

QJsonObject load(const QString& widgetType)
{
    const auto presets = readAll();
    return presets ? presets->value(widgetType).toObject() : QJsonObject{};
}

bool store(const QString& widgetType, const QJsonObject& presets)
{
    auto storedPresets = readAll();
    if(!storedPresets) {
        return false;
    }

    storedPresets->insert(widgetType, presets);
    return writeAll(*storedPresets);
}
} // namespace Fooyin::WidgetPresets
