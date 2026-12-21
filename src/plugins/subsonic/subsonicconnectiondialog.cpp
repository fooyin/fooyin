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

#include <gui/guiconstants.h>
#include <gui/iconloader.h>
#include <gui/widgets/hintlabel.h>
#include <gui/widgets/spinner.h>
#include <utils/sharedqobject.h>

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Fooyin::Subsonic {
SubsonicConnectionDialog::SubsonicConnectionDialog(const LibraryConnectionChoice& choice, QString libraryId,
                                                   std::shared_ptr<QNetworkAccessManager> network, QWidget* parent)
    : QDialog{parent}
    , m_choice{choice}
    , m_libraryId{std::move(libraryId)}
    , m_network{std::move(network)}
    , m_navidrome{choice.connection.providerId == QLatin1StringView{NavidromeId}}
    , m_fields{new QWidget(this)}
    , m_form{new QFormLayout(m_fields)}
    , m_name{new QLineEdit(m_fields)}
    , m_server{new QLineEdit(m_fields)}
    , m_alternative{new QLineEdit(m_fields)}
    , m_authentication{new QComboBox(m_fields)}
    , m_username{new QLineEdit(m_fields)}
    , m_password{new QLineEdit(m_fields)}
    , m_legacy{new QCheckBox(tr("Use legacy authentication"), m_fields)}
    , m_apiKey{new QLineEdit(m_fields)}
    , m_playlists{new QComboBox(m_fields)}
    , m_choosePlaylists{new QPushButton(tr("Choose…"), m_fields)}
    , m_playlistSelection{LibraryPlaylistSelection::read(choice.connection.configuration)}
    , m_indicator{new Spinner(this)}
    , m_status{new QLabel(this)}
    , m_test{new QPushButton(tr("Test Connection"), this)}
    , m_save{new QPushButton(tr("OK"), this)}
{
    const auto provider = m_navidrome ? tr("Navidrome") : tr("Subsonic");
    setWindowTitle(choice.connection.name.isEmpty() ? tr("New %1 Connection").arg(provider)
                                                    : tr("Edit %1 Connection").arg(provider));

    setupFields();
    setupLayout();
    connectSignals();

    m_form->setRowVisible(m_apiKey, false);
    m_form->setRowVisible(m_legacy, !m_navidrome);

    resize(QDialog::sizeHint());
    updateAuthentication();
    m_name->setFocus();
}

SubsonicConnectionDialog::~SubsonicConnectionDialog()
{
    if(m_testClient) {
        m_testClient->shutdown();
    }
}

LibraryConnectionChoice SubsonicConnectionDialog::connection() const
{
    auto result            = m_choice;
    result.connection.name = m_name->text().trimmed();

    auto& config = result.connection.configuration;
    config.insert(u"server"_s, m_server->text().trimmed());
    config.insert(u"alternativeServer"_s, m_alternative->text().trimmed());

    result.credentials.clear();

    if(m_authentication->currentIndex() == 0) {
        config.insert(u"username"_s, m_username->text().trimmed());
        config.insert(u"authMethod"_s, m_legacy->isChecked() ? u"hex"_s : u"auto"_s);
        result.credentials.emplace(u"password"_s, m_password->text());
    }
    else {
        config.remove(u"username"_s);
        config.remove(u"authMethod"_s);
        result.credentials.emplace(u"apiKey"_s, m_apiKey->text().trimmed());
    }

    LibraryPlaylistSelection selection;
    selection.includeByDefault = m_playlists->currentIndex() == 1;
    if(m_playlists->currentIndex() != 0 && selection.includeByDefault == m_playlistSelection.includeByDefault) {
        selection.ids = m_playlistSelection.ids;
    }
    selection.write(config);

    return result;
}

const MusicFolders& SubsonicConnectionDialog::folders() const
{
    return m_folders;
}

void SubsonicConnectionDialog::setupFields()
{
    m_server->setPlaceholderText(u"https://music.example.com"_s);
    m_server->setMinimumWidth(fontMetrics().horizontalAdvance(u"https://music.example.com/airsonic"_s) + 32);

    m_alternative->setPlaceholderText(tr("Optional"));
    m_alternative->setToolTip(tr("Another address for the same server, for example when away from home"));

    m_authentication->addItems({tr("Username and password"), tr("API key")});
    m_legacy->setToolTip(tr("Send a hex-encoded password for servers that don’t support salted tokens.\n"
                            "Use HTTPS to protect your password."));

    for(auto* edit : {m_password, m_apiKey}) {
        edit->setEchoMode(QLineEdit::Password);

        auto* reveal = edit->addAction(Gui::iconFromTheme(Constants::Icons::Reveal, edit->palette()),
                                       QLineEdit::TrailingPosition);
        reveal->setCheckable(true);
        reveal->setText(edit == m_password ? tr("Show password") : tr("Show API key"));

        QObject::connect(reveal, &QAction::toggled, edit, [edit, reveal, password = edit == m_password](bool visible) {
            edit->setEchoMode(visible ? QLineEdit::Normal : QLineEdit::Password);
            reveal->setIcon(
                Gui::iconFromTheme(visible ? Constants::Icons::Conceal : Constants::Icons::Reveal, edit->palette()));
            reveal->setText(password ? (visible ? tr("Hide password") : tr("Show password"))
                                     : (visible ? tr("Hide API key") : tr("Show API key")));
        });
    }

    m_playlists->addItems(
        {tr("Do not synchronise"), tr("Synchronise all playlists"), tr("Synchronise selected playlists")});
    m_playlists->setToolTip(tr("Playlists are read-only and shared by all libraries on this connection."));

    const auto& config = m_choice.connection.configuration;
    m_name->setText(m_choice.connection.name);
    m_server->setText(config.value("server"_L1).toString());
    m_alternative->setText(config.value("alternativeServer"_L1).toString());
    m_username->setText(config.value("username"_L1).toString());
    m_legacy->setChecked(!m_navidrome && config.value("authMethod"_L1) == "hex"_L1);

    const auto& values = m_choice.credentials;

    m_password->setText(values.contains(u"password"_s) ? values.at(u"password"_s) : QString{});
    m_apiKey->setText(values.contains(u"apiKey"_s) ? values.at(u"apiKey"_s) : QString{});
    m_authentication->setCurrentIndex(!m_apiKey->text().isEmpty() && !m_legacy->isChecked() ? 1 : 0);

    m_playlists->setCurrentIndex(m_playlistSelection.includeByDefault ? 1 : m_playlistSelection.ids.empty() ? 0 : 2);
}

void SubsonicConnectionDialog::setupLayout()
{
    m_form->setContentsMargins({});
    m_form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_form->addRow(tr("Connection name") + u":"_s, m_name);
    m_form->addRow(tr("Server URL") + u":"_s, m_server);
    m_form->addRow(tr("Alternative URL") + u":"_s, m_alternative);
    m_form->addRow(tr("Authentication") + u":"_s, m_authentication);
    m_form->addRow(tr("Username") + u":"_s, m_username);
    m_form->addRow(tr("Password") + u":"_s, m_password);
    m_form->addRow(nullptr, m_legacy);
    m_form->addRow(tr("API key") + u":"_s, m_apiKey);

    auto* playlistRow = new QHBoxLayout();
    playlistRow->addWidget(m_playlists, 1);
    playlistRow->addWidget(m_choosePlaylists);

    m_form->addRow(tr("Playlists") + u":"_s, playlistRow);
    if(m_choice.added.size() > 1 || (m_libraryId.isEmpty() && !m_choice.added.empty())) {
        auto* note = new HintLabel(tr("Changes to this connection affect all its libraries."), m_fields);
        note->setWordWrap(true);
        m_form->addRow(note);
    }

    m_status->setTextFormat(Qt::RichText);
    m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

    const auto metrics    = m_status->fontMetrics();
    const QString details = u" "_s + tr("Details…");
    m_status->setMinimumWidth(
        std::max({metrics.horizontalAdvance(tr("Connecting…")), metrics.horizontalAdvance(tr("Loading playlists…")),
                  metrics.horizontalAdvance(tr("No playlists available")), metrics.horizontalAdvance(tr("Connected")),
                  metrics.horizontalAdvance(tr("Connected via alternative URL")),
                  metrics.horizontalAdvance(tr("Invalid URL") + details),
                  metrics.horizontalAdvance(tr("Connection failed") + details),
                  metrics.horizontalAdvance(tr("Could not load playlists") + details),
                  metrics.horizontalAdvance(tr("Library unavailable") + details)}));

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    buttons->addButton(m_save, QDialogButtonBox::AcceptRole);
    m_save->setDefault(true);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_fields);
    layout->addStretch();

    auto* actions = new QHBoxLayout();
    actions->addWidget(m_test);
    actions->addWidget(m_indicator);
    actions->addWidget(m_status, 1);
    actions->addWidget(buttons);

    layout->addLayout(actions);

    QObject::connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

void SubsonicConnectionDialog::connectSignals()
{
    QObject::connect(m_status, &QLabel::linkActivated, this, [this] {
        auto* message = new QMessageBox(QMessageBox::Warning, windowTitle(), {}, QMessageBox::Ok, this);
        message->setAttribute(Qt::WA_DeleteOnClose);
        message->setTextFormat(Qt::PlainText);
        message->setText(m_details);
        message->open();
    });

    QObject::connect(m_choosePlaylists, &QPushButton::clicked, this, &SubsonicConnectionDialog::choosePlaylists);
    QObject::connect(m_playlists, &QComboBox::currentIndexChanged, this, &SubsonicConnectionDialog::validate);
    QObject::connect(m_test, &QPushButton::clicked, this, &SubsonicConnectionDialog::testConnection);
    QObject::connect(m_name, &QLineEdit::textChanged, this, &SubsonicConnectionDialog::validate);

    for(const auto* edit : {m_server, m_alternative, m_username, m_password, m_apiKey}) {
        QObject::connect(edit, &QLineEdit::textChanged, this, &SubsonicConnectionDialog::connectionChanged);
    }
    QObject::connect(m_legacy, &QCheckBox::toggled, this, &SubsonicConnectionDialog::connectionChanged);
    QObject::connect(m_authentication, &QComboBox::currentIndexChanged, this,
                     &SubsonicConnectionDialog::updateAuthentication);
}

void SubsonicConnectionDialog::updateAuthentication()
{
    const bool password = m_authentication->currentIndex() == 0;
    if(password) {
        m_form->setRowVisible(m_apiKey, false);
    }

    m_form->setRowVisible(m_username, password);
    m_form->setRowVisible(m_password, password);
    m_form->setRowVisible(m_legacy, password && !m_navidrome);

    if(!password) {
        m_form->setRowVisible(m_apiKey, true);
    }

    connectionChanged();
}

void SubsonicConnectionDialog::connectionChanged()
{
    m_folders.clear();
    clearStatus();
    validate();
}

void SubsonicConnectionDialog::validate()
{
    const auto primary     = SubsonicClient::serverUrl(m_server->text());
    const auto alternative = SubsonicClient::serverUrl(m_alternative->text());
    const bool validUrls
        = primary.isValid()
       && (m_alternative->text().trimmed().isEmpty() || (alternative.isValid() && primary != alternative));
    const bool credentials = m_authentication->currentIndex() == 0
                               ? !m_username->text().trimmed().isEmpty() && !m_password->text().isEmpty()
                               : !m_apiKey->text().trimmed().isEmpty();
    if(!validUrls && !m_server->text().trimmed().isEmpty()) {
        showError(tr("Invalid URL"), primary.isValid() && primary == alternative
                                         ? tr("The alternative URL must be different from the server URL.")
                                         : tr("Enter a valid HTTP or HTTPS server address."));
    }

    m_test->setEnabled(validUrls && credentials);

    m_choosePlaylists->setEnabled(m_test->isEnabled() && m_playlists->currentIndex() != 0);

    const bool playlistsValid = m_playlists->currentIndex() != 2
                             || (!m_playlistSelection.includeByDefault && !m_playlistSelection.ids.empty());
    m_save->setEnabled(m_test->isEnabled() && playlistsValid && !m_name->text().trimmed().isEmpty());
}

void SubsonicConnectionDialog::clearStatus()
{
    m_indicator->stop();
    m_indicator->clear();
    m_status->clear();
    m_status->setTextInteractionFlags(Qt::NoTextInteraction);
    m_details.clear();
}

void SubsonicConnectionDialog::showError(const QString& summary, const QString& details)
{
    clearStatus();

    m_details = details;
    m_status->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
    m_indicator->setText(u"<span style='color:#e05555'>⚠</span>"_s);
    m_status->setText(summary.toHtmlEscaped() + u" <a href='details'>"_s + tr("Details…").toHtmlEscaped() + u"</a>"_s);
}

void SubsonicConnectionDialog::beginRequest(const QString& status)
{
    m_fields->setEnabled(false);
    m_save->setEnabled(false);
    m_test->setEnabled(false);

    clearStatus();

    m_indicator->start();
    m_status->setText(status);

    auto settings = connection();

    m_testClient = Utils::makeSharedQObject<SubsonicClient>(std::move(settings.connection.configuration),
                                                            std::move(settings.credentials), m_network);
}

void SubsonicConnectionDialog::endRequest()
{
    m_fields->setEnabled(true);
    validate();
}

void SubsonicConnectionDialog::choosePlaylists()
{
    beginRequest(tr("Loading playlists…"));
    m_testClient->playlists({}).then(this, [this](const LibraryPlaylistResult& playlists) {
        clearStatus();
        endRequest();

        if(!playlists) {
            showError(tr("Could not load playlists"), playlists.error());
            return;
        }
        if(playlists->empty()) {
            m_status->setText(tr("No playlists available"));
            return;
        }

        auto* dialog = new QDialog(this);
        dialog->setWindowTitle(tr("Choose playlists"));
        dialog->setAttribute(Qt::WA_DeleteOnClose);

        auto* layout                = new QVBoxLayout(dialog);
        const bool includeByDefault = m_playlists->currentIndex() == 1;
        if(includeByDefault) {
            layout->addWidget(new QLabel(tr("New playlists will be synchronised automatically."), dialog));
        }

        auto* list = new QListWidget(dialog);

        for(const auto& playlist : *playlists) {
            auto* item = new QListWidgetItem(playlist.name, list);
            item->setData(Qt::UserRole, playlist.id);
            const bool checked = includeByDefault == m_playlistSelection.includeByDefault
                                   ? m_playlistSelection.includes(playlist.id)
                                   : includeByDefault;
            item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
        }

        layout->addWidget(list);

        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
        layout->addWidget(buttons);

        QObject::connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
        QObject::connect(dialog, &QDialog::accepted, this, [this, includeByDefault, list] {
            m_playlistSelection = {.includeByDefault = includeByDefault, .ids = {}};
            for(int i{0}; i < list->count(); ++i) {
                const auto* item = list->item(i);
                if((item->checkState() == Qt::Checked) != includeByDefault) {
                    m_playlistSelection.ids.insert(item->data(Qt::UserRole).toString());
                }
            }
            validate();
        });

        dialog->resize(dialog->sizeHint().expandedTo(QSize{60 * list->fontMetrics().averageCharWidth(), 0}));
        dialog->open();
    });
}

void SubsonicConnectionDialog::testConnection()
{
    m_folders.clear();

    beginRequest(tr("Connecting…"));
    m_testClient->musicFolders(m_navidrome).then(this, [this](const MusicFolderResult& folders) {
        clearStatus();
        endRequest();

        if(!folders) {
            showError(tr("Connection failed"), folders.error());
            return;
        }
        if(!m_libraryId.isEmpty() && std::ranges::find(*folders, m_libraryId, &MusicFolder::id) == folders->end()) {
            showError(tr("Library unavailable"), tr("This connection no longer has access to the selected library."));
            return;
        }

        m_folders = *folders;
        m_indicator->setText(u"<span style='color:#38ad67'>✓</span>"_s);
        m_status->setText(m_testClient->usingAlternative() ? tr("Connected via alternative URL") : tr("Connected"));
    });
}
} // namespace Fooyin::Subsonic
