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

#include "jellyfinclient.h"

#include <gui/settings/library/libraryconnectiondialog.h>

namespace Fooyin::Jellyfin {
class JellyfinConnectionDialog : public LibraryConnectionDialog
{
    Q_OBJECT

public:
    JellyfinConnectionDialog(const LibraryConnectionChoice& choice, QString libraryId,
                             std::shared_ptr<NetworkAccessManager> network, QWidget* parent);
    ~JellyfinConnectionDialog() override;

    [[nodiscard]] LibraryConnectionChoice connection() const override;

    void accept() override;

Q_SIGNALS:
    void sessionFinished(const QJsonObject& config, const QString& token, bool keep);

protected:
    void connectionChanged() override;

private:
    [[nodiscard]] QUrl serverUrl(const QString& address) const override;
    [[nodiscard]] bool credentialsValid() const override;
    [[nodiscard]] bool usingAlternative() const override;
    QFuture<MusicFolderResult> fetchFolders() override;
    QFuture<LibraryPlaylistResult> fetchPlaylists() override;

    void updateAuthentication();
    void quickConnect();
    void updateAccount();
    [[nodiscard]] QString savedToken() const;
    QFuture<Response> signIn();
    Response useSession(const Response& response, const QJsonObject& login);

    std::shared_ptr<NetworkAccessManager> m_network;
    std::shared_ptr<JellyfinClient> m_testClient;
    QLabel* m_account;
    QPushButton* m_signIn;
    QString m_deviceId;
    QJsonObject m_session;
};
} // namespace Fooyin::Jellyfin
