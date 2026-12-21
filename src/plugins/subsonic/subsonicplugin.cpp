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

#include "subsonicplugin.h"
#include "subsonicsetupdialog.h"
#include "subsonicsource.h"

#include <core/library/librarysourceregistry.h>
#include <utils/sharedqobject.h>

using namespace Qt::StringLiterals;

namespace Fooyin::Subsonic {
void SubsonicPlugin::initialiseSources(LibrarySourceRegistry& registry, const CorePluginContext& context)
{
    m_network = context.networkAccess;

    const auto factory = [this](const LibrarySourceInfo& info, const AccountStore::Values& credentials) {
        auto& cached = m_clients[info.connection.uuid];
        auto client  = cached.lock();
        if(!client || !client->matches(info.connection.configuration, credentials)) {
            client = Utils::makeSharedQObject<SubsonicClient>(info.connection.configuration, credentials, m_network);
            cached = client;
        }
        return Utils::makeSharedQObject<SubsonicSource>(info, credentials, std::move(client));
    };

    const auto registerSource = [&](const QString& id, const QString& name) {
        registry.registerProvider(this, {.id = id, .name = name, .credentialKeys = {u"password"_s, u"apiKey"_s}},
                                  factory);
    };

    registerSource(QLatin1String{NavidromeId}, tr("Navidrome"));
    registerSource(u"subsonic"_s, tr("Subsonic"));
}

void SubsonicPlugin::configureSource(const LibrarySourceSetupContext& context, QWidget* parent, Accepted accepted)
{
    auto* dialog = new SubsonicSetupDialog(context, m_network, parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    QObject::connect(dialog, &QDialog::accepted, parent,
                     [dialog, accepted = std::move(accepted)] { accepted(dialog->setupResult()); });
    dialog->open();
}
} // namespace Fooyin::Subsonic
