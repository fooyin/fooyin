/*
 * Fooyin
 * Copyright © 2024, Luke Taylor <luket@pm.me>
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

#include "networkpage.h"

#include <core/accountstorage.h>
#include <core/coresettings.h>
#include <core/internalcoresettings.h>
#include <core/network/networkaccessmanager.h>
#include <gui/guiconstants.h>
#include <gui/guiutils.h>
#include <gui/widgets/hintlabel.h>
#include <utils/settings/settingsmanager.h>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QRadioButton>
#include <QSpinBox>

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
class NetworkPageWidget : public SettingsPageWidget
{
    Q_OBJECT

public:
    explicit NetworkPageWidget(SettingsManager* settings);

    void load() override;
    void apply() override;
    void reset() override;

private:
    void updateWidgetState();

    SettingsManager* m_settings;

    QComboBox* m_storage;
    QButtonGroup* m_proxyActionGroup;
    QRadioButton* m_noProxy;
    QRadioButton* m_useSystemProxy;
    QRadioButton* m_manualProxy;
    QLabel* m_typeLabel;
    QComboBox* m_proxyType;
    QLabel* m_hostLabel;
    QLineEdit* m_host;
    QLabel* m_portLabel;
    QSpinBox* m_port;
    QCheckBox* m_auth;
    QLabel* m_usernameLabel;
    QLineEdit* m_username;
    QLabel* m_passwordLabel;
    QLineEdit* m_password;
};
} // namespace

NetworkPageWidget::NetworkPageWidget(SettingsManager* settings)
    : m_settings{settings}
    , m_storage{new QComboBox(this)}
    , m_proxyActionGroup{new QButtonGroup(this)}
    , m_noProxy{new QRadioButton(tr("No proxy"), this)}
    , m_useSystemProxy{new QRadioButton(tr("Use system proxy"), this)}
    , m_manualProxy{new QRadioButton(tr("Manual proxy"), this)}
    , m_typeLabel{new QLabel(tr("Type") + ":"_L1, this)}
    , m_proxyType{new QComboBox(this)}
    , m_hostLabel{new QLabel(tr("Host") + ":"_L1, this)}
    , m_host{new QLineEdit(this)}
    , m_portLabel{new QLabel(tr("Port") + ":"_L1, this)}
    , m_port{new QSpinBox(this)}
    , m_auth{new QCheckBox(tr("Authentication"), this)}
    , m_usernameLabel{new QLabel(tr("Username") + ":"_L1, this)}
    , m_username{new QLineEdit(this)}
    , m_passwordLabel{new QLabel(tr("Password") + ":"_L1, this)}
    , m_password{new QLineEdit(this)}
{
    auto* proxyGroup  = new QGroupBox(tr("Proxy"), this);
    auto* proxyLayout = new QGridLayout(proxyGroup);

    m_proxyActionGroup->addButton(m_noProxy, 0);
    m_proxyActionGroup->addButton(m_useSystemProxy, 1);
    m_proxyActionGroup->addButton(m_manualProxy, 2);

    m_proxyType->addItem(u"HTTP"_s);
    m_proxyType->addItem(u"SOCKS5"_s);

    m_port->setRange(0, 65535);
    m_port->setMaximumWidth(120);

    auto* manualLayout = new QGridLayout();
    manualLayout->setContentsMargins(22, 6, 0, 0);
    manualLayout->setHorizontalSpacing(proxyLayout->horizontalSpacing());
    manualLayout->setVerticalSpacing(proxyLayout->verticalSpacing());

    auto* authSettingsLayout = new QGridLayout();
    authSettingsLayout->setContentsMargins(22, 0, 0, 0);
    authSettingsLayout->setHorizontalSpacing(proxyLayout->horizontalSpacing());
    authSettingsLayout->setVerticalSpacing(proxyLayout->verticalSpacing());

    int row{0};
    proxyLayout->addWidget(m_noProxy, row++, 0, 1, 3);
    proxyLayout->addWidget(m_useSystemProxy, row++, 0, 1, 3);
    proxyLayout->addWidget(m_manualProxy, row++, 0, 1, 3);
    proxyLayout->addLayout(manualLayout, row++, 0, 1, 3);
    proxyLayout->setColumnStretch(2, 1);

    row = 0;
    manualLayout->addWidget(m_typeLabel, row, 0);
    manualLayout->addWidget(m_proxyType, row++, 1);
    manualLayout->addWidget(m_hostLabel, row, 0);
    manualLayout->addWidget(m_host, row++, 1);
    manualLayout->addWidget(m_portLabel, row, 0);
    manualLayout->addWidget(m_port, row++, 1, Qt::AlignLeft);
    manualLayout->addWidget(m_auth, row++, 0, 1, 2);
    manualLayout->addLayout(authSettingsLayout, row++, 0, 1, 2);
    manualLayout->setColumnStretch(1, 1);

    Gui::setupSecretEdit(m_password, tr("Show password"), tr("Hide password"));

    row = 0;
    authSettingsLayout->addWidget(m_usernameLabel, row, 0);
    authSettingsLayout->addWidget(m_username, row++, 1);
    authSettingsLayout->addWidget(m_passwordLabel, row, 0);
    authSettingsLayout->addWidget(m_password, row++, 1);
    authSettingsLayout->setColumnStretch(1, 1);

    m_storage->addItem(tr("System keychain"), static_cast<int>(CredentialStorage::Keychain));
    m_storage->addItem(tr("Memory only"), static_cast<int>(CredentialStorage::Memory));
    m_storage->addItem(tr("Database (unencrypted)"), static_cast<int>(CredentialStorage::Database));

    auto* note            = new HintLabel(this);
    const auto updateNote = [this, note] {
        const auto storage = static_cast<CredentialStorage>(m_storage->currentData().toInt());
        if(storage == AccountStorage::activeMode()) {
            note->hide();
            return;
        }

        if(storage == CredentialStorage::Database) {
            note->setText(
                tr("After fooyin restarts, passwords and tokens will be stored in plain text in the database."));
        }
        else if(storage == CredentialStorage::Memory) {
            note->setText(tr("After fooyin restarts, saved passwords and tokens will be removed from storage on first "
                             "use. All passwords and tokens will be forgotten on exit."));
        }
        else {
            note->setText(tr("After fooyin restarts, passwords and tokens will be stored in the system keychain."));
        }
        note->show();
    };
    QObject::connect(m_storage, &QComboBox::currentIndexChanged, this, updateNote);
    updateNote();

    auto* credentials   = new QGroupBox(tr("Account credentials"), this);
    auto* storageLayout = new QGridLayout(credentials);
    storageLayout->addWidget(new QLabel(tr("Storage") + ":"_L1, credentials), 0, 0);
    storageLayout->addWidget(m_storage, 0, 1);
    storageLayout->addWidget(note, 1, 0, 1, 2);
    storageLayout->setColumnStretch(1, 1);

    auto* layout = new QGridLayout(this);
    layout->addWidget(credentials);
    layout->addWidget(proxyGroup);
    layout->setRowStretch(layout->rowCount(), 1);

    QObject::connect(m_proxyActionGroup, &QButtonGroup::buttonToggled, this, &NetworkPageWidget::updateWidgetState);
    QObject::connect(m_auth, &QCheckBox::toggled, this, &NetworkPageWidget::updateWidgetState);
}

void NetworkPageWidget::load()
{
    m_storage->setCurrentIndex(
        std::max(0, m_storage->findData(m_settings->value<Settings::Core::Internal::AccountStorage>())));
    const auto mode = static_cast<NetworkAccessManager::Mode>(m_settings->value<Settings::Core::Internal::ProxyMode>());
    m_noProxy->setChecked(mode == NetworkAccessManager::Mode::None);
    m_useSystemProxy->setChecked(mode == NetworkAccessManager::Mode::System);
    m_manualProxy->setChecked(mode == NetworkAccessManager::Mode::Manual);

    const auto type = static_cast<QNetworkProxy::ProxyType>(m_settings->value<Settings::Core::Internal::ProxyType>());
    m_proxyType->setCurrentIndex(type == QNetworkProxy::Socks5Proxy ? 1 : 0);

    m_host->setText(m_settings->value<Settings::Core::Internal::ProxyHost>());
    m_port->setValue(m_settings->value<Settings::Core::Internal::ProxyPort>());
    m_auth->setChecked(m_settings->value<Settings::Core::Internal::ProxyAuth>());
    m_username->setText(m_settings->value<Settings::Core::Internal::ProxyUsername>());
    m_password->setText(m_settings->value<Settings::Core::Internal::ProxyPassword>());

    updateWidgetState();
}

void NetworkPageWidget::apply()
{
    m_settings->set<Settings::Core::Internal::AccountStorage>(m_storage->currentData().toInt());
    const auto mode = m_proxyActionGroup->checkedId();
    m_settings->set<Settings::Core::Internal::ProxyMode>(mode);
    const auto type = m_proxyType->currentIndex() == 0 ? QNetworkProxy::HttpProxy : QNetworkProxy::Socks5Proxy;
    m_settings->set<Settings::Core::Internal::ProxyType>(static_cast<int>(type));
    m_settings->set<Settings::Core::Internal::ProxyHost>(m_host->text());
    m_settings->set<Settings::Core::Internal::ProxyPort>(m_port->value());
    m_settings->set<Settings::Core::Internal::ProxyAuth>(m_auth->isChecked());
    m_settings->set<Settings::Core::Internal::ProxyUsername>(m_username->text());
    m_settings->set<Settings::Core::Internal::ProxyPassword>(m_password->text());
}

void NetworkPageWidget::reset()
{
    m_settings->reset<Settings::Core::Internal::AccountStorage>();
    m_settings->reset<Settings::Core::Internal::ProxyMode>();
    m_settings->reset<Settings::Core::Internal::ProxyType>();
    m_settings->reset<Settings::Core::Internal::ProxyHost>();
    m_settings->reset<Settings::Core::Internal::ProxyPort>();
    m_settings->reset<Settings::Core::Internal::ProxyAuth>();
    m_settings->reset<Settings::Core::Internal::ProxyUsername>();
    m_settings->reset<Settings::Core::Internal::ProxyPassword>();
}

void NetworkPageWidget::updateWidgetState()
{
    const bool manualProxy = m_manualProxy->isChecked();

    m_typeLabel->setEnabled(manualProxy);
    m_proxyType->setEnabled(manualProxy);
    m_hostLabel->setEnabled(manualProxy);
    m_host->setEnabled(manualProxy);
    m_portLabel->setEnabled(manualProxy);
    m_port->setEnabled(manualProxy);
    m_auth->setEnabled(manualProxy);

    const bool useAuth = manualProxy && m_auth->isChecked();

    m_usernameLabel->setEnabled(useAuth);
    m_username->setEnabled(useAuth);
    m_passwordLabel->setEnabled(useAuth);
    m_password->setEnabled(useAuth);
}

NetworkPage::NetworkPage(SettingsManager* settings, QObject* parent)
    : SettingsPage{settings->settingsDialog(), parent}
{
    setId(Constants::Page::Network);
    setName(tr("General"));
    setCategory({tr("Networking")});
    setRelativePosition(SettingsPageRelativePosition::Before, Constants::Page::Plugins);
    setWidgetCreator([settings] { return new NetworkPageWidget(settings); });
}
} // namespace Fooyin

#include "moc_networkpage.cpp"
#include "networkpage.moc"
