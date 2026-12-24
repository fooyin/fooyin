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

#include "jellyfinplugin.h"
#include "jellyfinsetupdialog.h"
#include "jellyfinsource.h"

#include <core/library/librarysourceregistry.h>
#include <utils/sharedqobject.h>

using namespace Qt::StringLiterals;

namespace Fooyin::Jellyfin {
void JellyfinPlugin::initialiseSources(LibrarySourceRegistry& registry, const CorePluginContext& context)
{
    m_network = context.networkAccess;

    registry.registerProvider(this, {.id = u"jellyfin"_s, .name = tr("Jellyfin"), .credentialKeys = {u"accessToken"_s}},
                              [this](const LibrarySourceInfo& info, const AccountStore::Values& credentials) {
                                  auto& cached     = m_clients[info.connection.uuid];
                                  auto client      = cached.lock();
                                  const auto token = JellyfinClient::accessToken(credentials);
                                  if(!client || !client->matches(info.connection.configuration, token)) {
                                      if(client) {
                                          client->logoutIfReplaced(this, info.connection.configuration, token);
                                      }
                                      client = Utils::makeSharedQObject<JellyfinClient>(
                                          m_network, info.connection.configuration, token);
                                      cached = client;
                                  }
                                  return Utils::makeSharedQObject<JellyfinSource>(info, std::move(client));
                              });
}

void JellyfinPlugin::configureSource(const LibrarySourceSetupContext& context, QWidget* parent, Accepted accepted)
{
    auto* dialog = new JellyfinSetupDialog(context, m_network, parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    QObject::connect(dialog, &JellyfinSetupDialog::sessionDiscarded, this,
                     [this](const QJsonObject& config, const QString& token) {
                         JellyfinClient::logout(this, m_network, config, token);
                     });
    QObject::connect(dialog, &QDialog::accepted, parent,
                     [dialog, accepted = std::move(accepted)] { accepted(dialog->setupResult()); });
    dialog->open();
}
} // namespace Fooyin::Jellyfin
