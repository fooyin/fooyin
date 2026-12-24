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

#include "subsonicconnectiondialog.h"

#include <utils/sharedqobject.h>

#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>

using namespace Qt::StringLiterals;

namespace Fooyin::Subsonic {
SubsonicConnectionDialog::SubsonicConnectionDialog(const LibraryConnectionChoice& choice, QString libraryId,
                                                   std::shared_ptr<QNetworkAccessManager> network, QWidget* parent)
    : LibraryConnectionDialog{
          choice, std::move(libraryId),
          choice.connection.providerId == QLatin1StringView{NavidromeId} ? tr("Navidrome") : tr("Subsonic"), parent}
    , m_network{std::move(network)}
    , m_navidrome{choice.connection.providerId == QLatin1StringView{NavidromeId}}
    , m_legacy{new QCheckBox(tr("Use legacy authentication"), this)}
    , m_apiKey{new QLineEdit(this)}
{
    authenticationBox()->addItems({tr("Username and password"), tr("API key")});

    m_legacy->setToolTip(tr("Send a hex-encoded password for servers that don’t support salted tokens.\n"
                            "Use HTTPS to protect your password."));

    setupSecret(m_apiKey, tr("Show API key"), tr("Hide API key"));
    addAuthenticationField(m_legacy);
    addAuthenticationField(m_apiKey, tr("API key"));

    m_legacy->setChecked(!m_navidrome && choice.connection.configuration.value("authMethod"_L1) == "hex"_L1);

    const auto& values = choice.credentials;
    passwordEdit()->setText(values.contains(u"password"_s) ? values.at(u"password"_s) : QString{});
    m_apiKey->setText(values.contains(u"apiKey"_s) ? values.at(u"apiKey"_s) : QString{});
    authenticationBox()->setCurrentIndex(!m_apiKey->text().isEmpty() && !m_legacy->isChecked() ? 1 : 0);

    QObject::connect(m_apiKey, &QLineEdit::textChanged, this, &SubsonicConnectionDialog::connectionChanged);
    QObject::connect(m_legacy, &QCheckBox::toggled, this, &SubsonicConnectionDialog::connectionChanged);
    QObject::connect(authenticationBox(), &QComboBox::currentIndexChanged, this,
                     &SubsonicConnectionDialog::updateAuthentication);

    updateAuthentication();
    finishSetup();
}

SubsonicConnectionDialog::~SubsonicConnectionDialog()
{
    if(m_testClient) {
        m_testClient->shutdown();
    }
}

LibraryConnectionChoice SubsonicConnectionDialog::connection() const
{
    auto result = LibraryConnectionDialog::connection();
    result.credentials.clear();

    auto& config = result.connection.configuration;
    if(authenticationBox()->currentIndex() == 0) {
        config.insert(u"username"_s, usernameEdit()->text().trimmed());
        config.insert(u"authMethod"_s, m_legacy->isChecked() ? u"hex"_s : u"auto"_s);
        result.credentials.emplace(u"password"_s, passwordEdit()->text());
    }
    else {
        config.remove(u"username"_s);
        config.remove(u"authMethod"_s);
        result.credentials.emplace(u"apiKey"_s, m_apiKey->text().trimmed());
    }
    return result;
}

QUrl SubsonicConnectionDialog::serverUrl(const QString& address) const
{
    return SubsonicClient::serverUrl(address);
}

bool SubsonicConnectionDialog::credentialsValid() const
{
    return authenticationBox()->currentIndex() == 0
             ? !usernameEdit()->text().trimmed().isEmpty() && !passwordEdit()->text().isEmpty()
             : !m_apiKey->text().trimmed().isEmpty();
}

bool SubsonicConnectionDialog::usingAlternative() const
{
    return m_testClient->usingAlternative();
}

QFuture<MusicFolderResult> SubsonicConnectionDialog::fetchFolders()
{
    prepareClient();
    return m_testClient->musicFolders(m_navidrome);
}

QFuture<LibraryPlaylistResult> SubsonicConnectionDialog::fetchPlaylists()
{
    prepareClient();
    return m_testClient->playlists({});
}

void SubsonicConnectionDialog::updateAuthentication()
{
    if(authenticationBox()->currentIndex() == 0) {
        setFieldVisible(m_apiKey, false);
        setFieldVisible(usernameEdit(), true);
        setFieldVisible(passwordEdit(), true);
        setFieldVisible(m_legacy, !m_navidrome);
    }
    else {
        setFieldVisible(usernameEdit(), false);
        setFieldVisible(passwordEdit(), false);
        setFieldVisible(m_legacy, false);
        setFieldVisible(m_apiKey, true);
    }
    connectionChanged();
}

void SubsonicConnectionDialog::prepareClient()
{
    auto settings{connection()};
    m_testClient = Utils::makeSharedQObject<SubsonicClient>(std::move(settings.connection.configuration),
                                                            std::move(settings.credentials), m_network);
}
} // namespace Fooyin::Subsonic
