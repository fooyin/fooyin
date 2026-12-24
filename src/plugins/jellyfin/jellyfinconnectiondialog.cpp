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

#include "jellyfinconnectiondialog.h"

#include "jellyfinquickconnectdialog.h"

#include <utils/async.h>
#include <utils/sharedqobject.h>

#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QUuid>

using namespace Qt::StringLiterals;

namespace Fooyin::Jellyfin {
namespace {
QJsonObject newSessionConfig(QJsonObject config)
{
    // Jellyfin revokes the previous token for the same user and device on sign in
    config.insert(u"deviceId"_s, QUuid::createUuid().toString(QUuid::WithoutBraces));
    return config;
}
} // namespace

JellyfinConnectionDialog::JellyfinConnectionDialog(const LibraryConnectionChoice& choice, QString libraryId,
                                                   std::shared_ptr<NetworkAccessManager> network, QWidget* parent)
    : LibraryConnectionDialog{choice, std::move(libraryId), tr("Jellyfin"), parent}
    , m_network{std::move(network)}
    , m_account{new QLabel(this)}
    , m_signIn{new QPushButton(this)}
{
    authenticationBox()->addItems({tr("Username and password"), tr("Quick Connect")});
    if(choice.connection.configuration.value("authMethod"_L1).toString() == "quickConnect"_L1) {
        authenticationBox()->setCurrentIndex(1);
    }

    m_account->setTextFormat(Qt::PlainText);
    m_account->setWordWrap(true);

    addAuthenticationField(m_account);
    addAuthenticationField(m_signIn);

    QObject::connect(m_signIn, &QPushButton::clicked, this, &JellyfinConnectionDialog::quickConnect);
    QObject::connect(authenticationBox(), &QComboBox::currentIndexChanged, this,
                     &JellyfinConnectionDialog::updateAuthentication);

    updateAuthentication();
    finishSetup();
}

JellyfinConnectionDialog::~JellyfinConnectionDialog()
{
    if(m_testClient) {
        m_testClient->shutdown();
    }
}

LibraryConnectionChoice JellyfinConnectionDialog::connection() const
{
    auto choice = LibraryConnectionDialog::connection();

    auto& config = choice.connection.configuration;
    config.insert(u"authMethod"_s, authenticationBox()->currentIndex() == 1 ? u"quickConnect"_s : u"password"_s);

    if(!m_session.isEmpty()) {
        const auto user = m_session.value("User"_L1).toObject();
        config.insert(u"deviceId"_s, m_deviceId);
        config.insert(u"serverId"_s, m_session.value("ServerId"_L1));
        config.insert(u"userId"_s, user.value("Id"_L1));
        config.insert(u"username"_s, user.value("Name"_L1));
        choice.credentials = {{u"accessToken"_s, m_session.value("AccessToken"_L1).toString()}};
    }

    return choice;
}

void JellyfinConnectionDialog::accept()
{
    if(folders().empty()) {
        testConnection(true);
    }
    else {
        QDialog::accept();
    }
}

void JellyfinConnectionDialog::connectionChanged()
{
    m_session = {};
    updateAccount();
    passwordEdit()->setPlaceholderText(savedToken().isEmpty() ? QString{}
                                                              : tr("Leave blank to keep the current session"));
    LibraryConnectionDialog::connectionChanged();
}

QUrl JellyfinConnectionDialog::serverUrl(const QString& address) const
{
    const QUrl url{address.trimmed(), QUrl::StrictMode};
    return JellyfinClient::validServer(url) ? url.adjusted(QUrl::StripTrailingSlash) : QUrl{};
}

bool JellyfinConnectionDialog::credentialsValid() const
{
    return authenticationBox()->currentIndex() == 0 ? !usernameEdit()->text().trimmed().isEmpty()
                                                    : !m_session.isEmpty() || !savedToken().isEmpty();
}

bool JellyfinConnectionDialog::usingAlternative() const
{
    return m_testClient->usingAlternative();
}

QFuture<MusicFolderResult> JellyfinConnectionDialog::fetchFolders()
{
    return signIn()
        .then(this,
              [this](const Response& response) {
                  if(!response) {
                      return Utils::makeReadyFuture(MusicFolderResult{std::unexpected{response.error()}});
                  }
                  return m_testClient->musicFolders();
              })
        .unwrap();
}

QFuture<LibraryPlaylistResult> JellyfinConnectionDialog::fetchPlaylists()
{
    return signIn()
        .then(this,
              [this](const Response& response) {
                  if(!response) {
                      return Utils::makeReadyFuture(LibraryPlaylistResult{std::unexpected{response.error()}});
                  }
                  return m_testClient->playlists({});
              })
        .unwrap();
}

void JellyfinConnectionDialog::updateAuthentication()
{
    if(authenticationBox()->currentIndex() == 0) {
        setFieldVisible(m_account, false);
        setFieldVisible(m_signIn, false);
        setFieldVisible(usernameEdit(), true);
        setFieldVisible(passwordEdit(), true);
    }
    else {
        setFieldVisible(usernameEdit(), false);
        setFieldVisible(passwordEdit(), false);
        setFieldVisible(m_signIn, true);
    }
    connectionChanged();
}

void JellyfinConnectionDialog::quickConnect()
{
    const auto config = connection().connection.configuration;
    const auto login  = newSessionConfig(config);

    auto* dialog = new JellyfinQuickConnectDialog(m_network, login, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    QObject::connect(dialog, &QDialog::accepted, this, [this, dialog, config, login] {
        if(config != connection().connection.configuration) {
            return;
        }

        if(const auto result = useSession(dialog->session(), login); !result) {
            m_account->setText(result.error());
            setFieldVisible(m_account, true);
            return;
        }

        updateAccount();
        LibraryConnectionDialog::connectionChanged();
    });
    dialog->open();
}

void JellyfinConnectionDialog::updateAccount()
{
    if(authenticationBox()->currentIndex() != 1) {
        return;
    }

    const bool signedIn = !m_session.isEmpty() || !savedToken().isEmpty();
    setFieldVisible(m_account, signedIn);

    const auto config      = connection().connection.configuration;
    const auto server      = serverUrl(config.value("server"_L1).toString());
    const auto alternative = config.value("alternativeServer"_L1).toString();
    const auto other       = serverUrl(alternative);

    m_signIn->setEnabled(server.isValid() && (alternative.isEmpty() || (other.isValid() && server != other)));
    m_signIn->setText(signedIn ? tr("Sign In Again…") : tr("Sign In…"));
    m_account->setText(tr("Signed in as %1").arg(config.value("username"_L1).toString()));
}

QString JellyfinConnectionDialog::savedToken() const
{
    const auto& choice  = initialChoice();
    const auto username = usernameEdit()->text().trimmed();
    if(authenticationBox()->currentIndex() == 0
       && (username.isEmpty() || username != choice.connection.configuration.value("username"_L1).toString())) {
        return {};
    }
    return JellyfinClient::accessToken(choice.credentials);
}

QFuture<Response> JellyfinConnectionDialog::signIn()
{
    if(!m_session.isEmpty()) {
        return Utils::makeReadyFuture(Response{m_session});
    }

    const bool quick = authenticationBox()->currentIndex() == 1;
    const auto token = quick || passwordEdit()->text().isEmpty() ? savedToken() : QString{};
    if(quick && token.isEmpty()) {
        return Utils::makeReadyFuture(Response{std::unexpected{tr("Sign in with Quick Connect first.")}});
    }

    auto config = connection().connection.configuration;
    if(token.isEmpty()) {
        config = newSessionConfig(config);
    }

    m_testClient = Utils::makeSharedQObject<JellyfinClient>(m_network, config, token);
    return m_testClient->authenticate(usernameEdit()->text().trimmed(), passwordEdit()->text())
        .then(this, [this, config](const Response& response) { return useSession(response, config); });
}

Response JellyfinConnectionDialog::useSession(const Response& response, const QJsonObject& login)
{
    if(!response) {
        return response;
    }

    const auto accessToken = response->value("AccessToken"_L1).toString();
    const auto userId      = response->value("User"_L1).toObject().value("Id"_L1).toString();
    const auto serverId    = response->value("ServerId"_L1).toString();
    if(accessToken.isEmpty() || userId.isEmpty() || serverId.isEmpty()) {
        return std::unexpected{tr("Invalid Jellyfin sign-in response.")};
    }

    if(accessToken != JellyfinClient::accessToken(initialChoice().credentials)) {
        QObject::connect(this, &QDialog::finished, this, [this, login, accessToken](int result) {
            const bool keep = result == Accepted && m_session.value("AccessToken"_L1).toString() == accessToken;
            Q_EMIT sessionFinished(login, accessToken, keep);
        });
    }

    const auto& config = initialChoice().connection.configuration;
    if(config.value("userId"_L1).toString(userId) != userId
       || config.value("serverId"_L1).toString(serverId) != serverId) {
        return std::unexpected{tr("Create a new connection for a different Jellyfin server or user.")};
    }

    m_deviceId = login.value("deviceId"_L1).toString();
    m_session  = *response;
    m_testClient
        = Utils::makeSharedQObject<JellyfinClient>(m_network, connection().connection.configuration, accessToken);
    return response;
}
} // namespace Fooyin::Jellyfin
