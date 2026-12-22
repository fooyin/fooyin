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

#include <QString>

#include <memory>

class QMimeData;
class QWidget;

namespace Fooyin {
class PluginInfo;

namespace PluginInstall {
[[nodiscard]] QString fileFromMimeData(const QMimeData* mimeData);
void promptForRestart(QWidget* parent, const QString& title);
std::unique_ptr<PluginInfo> install(const QString& filepath, QWidget* parent, bool promptRestart = true);
} // namespace PluginInstall
} // namespace Fooyin
