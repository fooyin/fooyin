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

#include "subsonicsetupdialog.h"

#include "subsonicconnectiondialog.h"

#include <utils/sharedqobject.h>

using namespace Qt::StringLiterals;

namespace Fooyin::Subsonic {
SubsonicSetupDialog::SubsonicSetupDialog(const LibrarySourceSetupContext& context,
                                         std::shared_ptr<QNetworkAccessManager> network, QWidget* parent)
    : LibrarySetupDialog{context,
                         context.providerId == QLatin1StringView{NavidromeId} ? tr("Navidrome") : tr("Subsonic"),
                         context.providerId == QLatin1StringView{NavidromeId}, parent}
    , m_network{std::move(network)}
{
    addOption(OptionGroup::Synchronisation, u"syncRatings"_s, tr("Synchronise ratings"),
              tr("Import ratings during scans and send changes to the server. Ratings use whole stars."), true);
    addPlaybackStatsOption();
    addOption(OptionGroup::Playback, u"nowPlaying"_s, tr("Report now playing"), {}, true);
    addOption(OptionGroup::Playback, u"scrobble"_s, tr("Scrobble played tracks"),
              tr("The server may also forward plays to a connected scrobbling service."), true);
}

SubsonicSetupDialog::~SubsonicSetupDialog()
{
    if(m_client) {
        m_client->shutdown();
    }
}

LibraryConnectionDialog* SubsonicSetupDialog::createConnectionDialog(const LibraryConnectionChoice& choice,
                                                                     const QString& libraryId)
{
    return new SubsonicConnectionDialog(choice, libraryId, m_network, this);
}

QFuture<MusicFolderResult> SubsonicSetupDialog::fetchFolders(const LibraryConnectionChoice& choice)
{
    m_client = Utils::makeSharedQObject<SubsonicClient>(choice.connection.configuration, choice.credentials, m_network);
    return m_client->musicFolders(choice.connection.providerId == QLatin1StringView{NavidromeId});
}
} // namespace Fooyin::Subsonic
