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

#include "jellyfinsetupdialog.h"

#include "jellyfinconnectiondialog.h"

#include <utils/sharedqobject.h>

using namespace Qt::StringLiterals;

namespace Fooyin::Jellyfin {
JellyfinSetupDialog::JellyfinSetupDialog(const LibrarySourceSetupContext& context,
                                         std::shared_ptr<NetworkAccessManager> network, QWidget* parent)
    : LibrarySetupDialog{context, tr("Jellyfin"), true, parent}
    , m_network{std::move(network)}
{
    addPlaybackStatsOption();
    addOption(OptionGroup::Playback, u"reportPlayback"_s, tr("Report playback"),
              tr("Send the current track and playback position to Jellyfin for its dashboard and listening history."),
              true);
}

JellyfinSetupDialog::~JellyfinSetupDialog()
{
    if(m_client) {
        m_client->shutdown();
    }
}

LibraryConnectionDialog* JellyfinSetupDialog::createConnectionDialog(const LibraryConnectionChoice& choice,
                                                                     const QString& libraryId)
{
    auto* dialog = new JellyfinConnectionDialog(choice, libraryId, m_network, this);
    QObject::connect(dialog, &JellyfinConnectionDialog::sessionFinished, this,
                     [this](const QJsonObject& config, const QString& token, bool keep) {
                         if(!keep) {
                             Q_EMIT sessionDiscarded(config, token);
                             return;
                         }

                         // Editing another connection or cancelling setup can still discard this login
                         QObject::connect(this, &QDialog::finished, this, [this, config, token](int result) {
                             if(result != Accepted || JellyfinClient::accessToken(setupResult().credentials) != token) {
                                 Q_EMIT sessionDiscarded(config, token);
                             }
                         });
                     });
    return dialog;
}

QFuture<MusicFolderResult> JellyfinSetupDialog::fetchFolders(const LibraryConnectionChoice& choice)
{
    m_client = Utils::makeSharedQObject<JellyfinClient>(m_network, choice.connection.configuration,
                                                        JellyfinClient::accessToken(choice.credentials));
    return m_client->musicFolders();
}
} // namespace Fooyin::Jellyfin
