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

#include <core/plugins/librarysourceplugin.h>
#include <core/plugins/plugin.h>
#include <gui/plugins/librarysourceguiplugin.h>

#include <QObject>

#include <map>

namespace Fooyin::Jellyfin {
class JellyfinClient;

class JellyfinPlugin : public QObject,
                       public Plugin,
                       public LibrarySourcePlugin,
                       public LibrarySourceGuiPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FOOYIN_PLUGIN_IID FILE "jellyfin.json")
    Q_INTERFACES(Fooyin::Plugin Fooyin::LibrarySourcePlugin Fooyin::LibrarySourceGuiPlugin)

public:
    void initialiseSources(LibrarySourceRegistry& registry, const CorePluginContext& context) override;
    void configureSource(const LibrarySourceSetupContext& context, QWidget* parent, Accepted accepted) override;

private:
    std::shared_ptr<NetworkAccessManager> m_network;
    std::map<QString, std::weak_ptr<JellyfinClient>> m_clients;
};
} // namespace Fooyin::Jellyfin
