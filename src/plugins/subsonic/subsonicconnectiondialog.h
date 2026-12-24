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

#include "subsonicclient.h"

#include <gui/settings/library/libraryconnectiondialog.h>

class QCheckBox;

namespace Fooyin::Subsonic {
class SubsonicConnectionDialog : public LibraryConnectionDialog
{
    Q_OBJECT

public:
    SubsonicConnectionDialog(const LibraryConnectionChoice& choice, QString libraryId,
                             std::shared_ptr<QNetworkAccessManager> network, QWidget* parent);
    ~SubsonicConnectionDialog() override;

    [[nodiscard]] LibraryConnectionChoice connection() const override;

private:
    [[nodiscard]] QUrl serverUrl(const QString& address) const override;
    [[nodiscard]] bool credentialsValid() const override;
    [[nodiscard]] bool usingAlternative() const override;
    QFuture<MusicFolderResult> fetchFolders() override;
    QFuture<LibraryPlaylistResult> fetchPlaylists() override;

    void updateAuthentication();
    void prepareClient();

    std::shared_ptr<QNetworkAccessManager> m_network;
    std::shared_ptr<SubsonicClient> m_testClient;
    bool m_navidrome;
    QCheckBox* m_legacy;
    QLineEdit* m_apiKey;
};
} // namespace Fooyin::Subsonic
