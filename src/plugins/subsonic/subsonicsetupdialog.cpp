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

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <map>

using namespace Qt::StringLiterals;

namespace Fooyin::Subsonic {
SubsonicSetupDialog::SubsonicSetupDialog(const LibrarySourceSetupContext& context,
                                         std::shared_ptr<QNetworkAccessManager> network, QWidget* parent)
    : QDialog{parent}
    , m_network{std::move(network)}
    , m_context{context}
    , m_navidrome{context.providerId == QLatin1StringView{NavidromeId}}
    , m_adding{context.initial.libraries.empty()}
    , m_index{-1}
    , m_connection{m_adding ? new QComboBox(this) : nullptr}
    , m_connectionName{m_adding ? nullptr : new QLabel(this)}
    , m_edit{new QPushButton(tr("Edit…"), this)}
    , m_libraryName{m_adding ? nullptr : new QLineEdit(context.initial.libraries.front().name, this)}
    , m_folders{m_adding ? new QListWidget(this) : nullptr}
    , m_selectAll{m_adding ? new QCheckBox(tr("Select all"), this) : nullptr}
    , m_refresh{m_adding ? new QPushButton(tr("Refresh"), this) : nullptr}
    , m_status{m_adding ? new QLabel(this) : nullptr}
    , m_syncLoved{new QCheckBox(tr("Synchronise loved tracks"), this)}
    , m_syncRatings{new QCheckBox(tr("Synchronise ratings"), this)}
    , m_importPlaybackStats{new QCheckBox(tr("Import playback statistics"), this)}
    , m_nowPlaying{new QCheckBox(tr("Report now playing"), this)}
    , m_scrobble{new QCheckBox(tr("Scrobble played tracks"), this)}
    , m_save{new QPushButton(m_adding ? tr("Add Libraries") : tr("OK"), this)}
{
    const QString provider = m_navidrome ? tr("Navidrome") : tr("Subsonic");
    setWindowTitle(m_adding ? tr("Add %1 Library").arg(provider) : tr("Configure %1 Library").arg(provider));

    setupLayout();
    setupSyncOptions();

    QObject::connect(m_edit, &QPushButton::clicked, this, [this] { editConnection(m_index < 0); });

    if(!m_adding) {
        const auto& initial = context.initial;
        const auto it       = std::ranges::find_if(
            context.connections, [&](const auto& choice) { return choice.connection.uuid == initial.connection.uuid; });
        m_index = static_cast<int>(std::distance(context.connections.begin(), it));
        if(it == context.connections.end()) {
            m_context.connections.push_back(
                {.connection = initial.connection, .credentials = initial.credentials, .added = {}});
        }
        updateConnection();
        QObject::connect(m_libraryName, &QLineEdit::textChanged, this, &SubsonicSetupDialog::validate);
        return;
    }

    for(const auto& choice : context.connections) {
        m_connection->addItem(choice.connection.name, choice.connection.uuid);
        m_connection->setItemData(m_connection->count() - 1,
                                  choice.connection.configuration.value("server"_L1).toString(), Qt::ToolTipRole);
    }
    m_connection->addItem(tr("New connection…"));
    m_connection->setPlaceholderText(tr("Select a connection"));
    m_connection->setCurrentIndex(-1);

    QObject::connect(m_connection, &QComboBox::activated, this, &SubsonicSetupDialog::selectConnection);
    QObject::connect(m_refresh, &QPushButton::clicked, this, &SubsonicSetupDialog::loadFolders);
    QObject::connect(m_folders, &QListWidget::itemChanged, this, &SubsonicSetupDialog::validate);
    QObject::connect(m_selectAll, &QCheckBox::clicked, this, [this](bool checked) {
        const QSignalBlocker blocker{m_folders};
        for(int i{0}; i < m_folders->count(); ++i) {
            auto* item = m_folders->item(i);
            if(item->flags().testFlag(Qt::ItemIsEnabled)) {
                item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
            }
        }
        validate();
    });

    updateConnection();
    if(context.connections.empty()) {
        QMetaObject::invokeMethod(
            this,
            [this] {
                if(isVisible() && m_index < 0) {
                    editConnection(true);
                }
            },
            Qt::QueuedConnection);
    }
}

SubsonicSetupDialog::~SubsonicSetupDialog()
{
    if(m_client) {
        m_client->shutdown();
    }
}

LibrarySourceSetupResult SubsonicSetupDialog::setupResult() const
{
    if(m_index < 0) {
        return {};
    }

    const auto& choice = m_context.connections.at(m_index);
    LibrarySourceSetupResult result{
        .connection = choice.connection, .credentials = choice.credentials, .libraries = {}};
    const QJsonObject options{{u"syncLoved"_s, m_syncLoved->isChecked()},
                              {u"syncRatings"_s, m_syncRatings->isChecked()},
                              {u"importPlaybackStats"_s, m_importPlaybackStats->isChecked()},
                              {u"nowPlaying"_s, m_nowPlaying->isChecked()},
                              {u"scrobble"_s, m_scrobble->isChecked()}};

    if(m_adding) {
        for(int i{0}; i < m_folders->count(); ++i) {
            const auto* item = m_folders->item(i);
            if(!item->flags().testFlag(Qt::ItemIsEnabled) || item->checkState() != Qt::Checked) {
                continue;
            }

            auto settings{options};
            settings.insert(u"musicFolderName"_s, item->data(Qt::UserRole + 1).toString());
            result.libraries.push_back({.name          = item->text().trimmed(),
                                        .remoteId      = item->data(Qt::UserRole).toString(),
                                        .configuration = settings});
        }
    }
    else {
        auto selection = m_context.initial.libraries.front();
        selection.name = m_libraryName->text().trimmed();

        for(auto it = options.begin(); it != options.end(); ++it) {
            selection.configuration.insert(it.key(), it.value());
        }
        result.libraries.push_back(std::move(selection));
    }

    return result;
}

void SubsonicSetupDialog::setupLayout()
{
    auto* layout = new QVBoxLayout(this);

    auto* connection = new QLabel(tr("Connection") + u":"_s, this);

    auto* grid = new QGridLayout();
    grid->setColumnStretch(1, 1);
    grid->addWidget(connection, 0, 0);
    grid->addWidget(m_edit, 0, 2);

    if(m_adding) {
        connection->setBuddy(m_connection);
        m_connection->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);

        auto* label = new QLabel((m_navidrome ? tr("Libraries") : tr("Music folders")) + u":"_s, this);
        label->setBuddy(m_folders);

        m_folders->setMinimumHeight(fontMetrics().height() * 6);

        grid->addWidget(m_connection, 0, 1);
        grid->addWidget(label, 1, 0);
        grid->addWidget(m_selectAll, 1, 1);
        grid->addWidget(m_refresh, 1, 2);
        grid->addWidget(m_folders, 2, 0, 1, 3);
    }
    else {
        m_connectionName->setTextFormat(Qt::PlainText);
        m_connectionName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

        auto* name = new QLabel(tr("Library name") + u":"_s, this);
        name->setBuddy(m_libraryName);

        const auto& selected = m_context.initial.libraries.front();
        auto* folder
            = new QLabel(selected.configuration.value("musicFolderName"_L1)
                             .toString(selected.remoteId.isEmpty() ? tr("All music folders") : selected.remoteId),
                         this);
        folder->setTextFormat(Qt::PlainText);

        grid->addWidget(m_connectionName, 0, 1);
        grid->addWidget(name, 1, 0);
        grid->addWidget(m_libraryName, 1, 1, 1, 2);
        grid->addWidget(new QLabel((m_navidrome ? tr("Library") : tr("Music folder")) + u":"_s, this), 2, 0);
        grid->addWidget(folder, 2, 1, 1, 2);
    }

    layout->addLayout(grid, 1);

    auto* sync       = new QGroupBox(tr("Synchronisation"), this);
    auto* syncLayout = new QVBoxLayout(sync);
    syncLayout->addWidget(m_syncLoved);
    syncLayout->addWidget(m_syncRatings);
    syncLayout->addWidget(m_importPlaybackStats);

    auto* playback       = new QGroupBox(tr("Playback"), this);
    auto* playbackLayout = new QVBoxLayout(playback);
    playbackLayout->addWidget(m_nowPlaying);
    playbackLayout->addWidget(m_scrobble);
    playbackLayout->addStretch();

    auto* options = new QHBoxLayout();
    options->addWidget(sync);
    options->addWidget(playback);
    layout->addLayout(options);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    buttons->addButton(m_save, QDialogButtonBox::AcceptRole);
    m_save->setDefault(true);
    QObject::connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* actions = new QHBoxLayout();
    if(m_adding) {
        m_status->setTextFormat(Qt::RichText);
        QObject::connect(m_status, &QLabel::linkActivated, this, [this] {
            auto* message = new QMessageBox(QMessageBox::Warning, windowTitle(), {}, QMessageBox::Ok, this);
            message->setAttribute(Qt::WA_DeleteOnClose);
            message->setTextFormat(Qt::PlainText);
            message->setText(m_error);
            message->open();
        });
        actions->addWidget(m_status, 1);
    }
    actions->addWidget(buttons);
    layout->addLayout(actions);
}

void SubsonicSetupDialog::setupSyncOptions()
{
    const auto options = m_adding ? QJsonObject{} : m_context.initial.libraries.front().configuration;
    m_syncLoved->setChecked(options.value(u"syncLoved"_s).toBool(m_adding));
    m_syncRatings->setChecked(options.value(u"syncRatings"_s).toBool(m_adding));
    m_importPlaybackStats->setChecked(options.value(u"importPlaybackStats"_s).toBool());
    m_nowPlaying->setChecked(options.value(u"nowPlaying"_s).toBool(m_adding));
    m_scrobble->setChecked(options.value(u"scrobble"_s).toBool(m_adding));

    m_syncRatings->setToolTip(
        tr("Import ratings during scans and send changes to the server. Ratings use whole stars."));
    m_syncLoved->setToolTip(tr("Import loved tracks during scans and send changes to the server."));
    m_importPlaybackStats->setToolTip(tr(
        "Scans keep the higher play count and the latest playback time.\nOnly local plays set the first played date."));
    m_scrobble->setToolTip(tr("The server may also forward plays to a connected scrobbling service."));
}

void SubsonicSetupDialog::selectConnection(int index)
{
    if(index == std::ssize(m_context.connections)) {
        m_connection->setCurrentIndex(m_index);
        editConnection(true);
        return;
    }

    if(m_index != index) {
        m_index = index;
        m_folders->clear();
        updateConnection();
        loadFolders();
    }
}

void SubsonicSetupDialog::editConnection(bool create)
{
    LibraryConnectionChoice choice;
    if(create) {
        choice.connection.providerId = m_context.providerId;
    }
    else {
        choice = m_context.connections.at(m_index);
    }

    const auto libraryId = m_adding ? QString{} : m_context.initial.libraries.front().remoteId;

    auto* dialog = new SubsonicConnectionDialog(choice, libraryId, m_network, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    QObject::connect(dialog, &QDialog::accepted, this, [this, dialog, create] {
        if(create) {
            m_index = static_cast<int>(m_context.connections.size());
            m_context.connections.push_back(dialog->connection());
            m_connection->insertItem(m_index, QString{});
            m_folders->clear();
        }
        else {
            m_context.connections.at(m_index) = dialog->connection();
        }

        updateConnection();

        if(m_adding) {
            if(dialog->folders().empty()) {
                loadFolders();
            }
            else {
                showFolders(dialog->folders());
            }
        }
    });

    dialog->open();
}

void SubsonicSetupDialog::updateConnection()
{
    if(m_index < 0) {
        m_edit->setText(tr("New…"));

        auto* hint = new QListWidgetItem(m_navidrome ? tr("Select a connection to load libraries")
                                                     : tr("Select a connection to load music folders"),
                                         m_folders);
        hint->setFlags(Qt::NoItemFlags);

        m_refresh->setEnabled(false);
        m_selectAll->setEnabled(false);
        m_save->setEnabled(false);
        return;
    }

    const auto& connection = m_context.connections.at(m_index).connection;
    const auto server      = connection.configuration.value("server"_L1).toString();
    if(m_adding) {
        m_edit->setText(tr("Edit…"));
        m_connection->setItemText(m_index, connection.name);
        m_connection->setItemData(m_index, server, Qt::ToolTipRole);
        m_connection->setCurrentIndex(m_index);
    }
    else {
        m_connectionName->setText(connection.name);
        m_connectionName->setToolTip(server);
        validate();
    }
}

void SubsonicSetupDialog::loadFolders()
{
    m_connection->setEnabled(false);
    m_edit->setEnabled(false);
    m_refresh->setEnabled(false);
    m_folders->setEnabled(false);
    m_selectAll->setEnabled(false);
    m_save->setEnabled(false);
    m_status->setTextInteractionFlags(Qt::NoTextInteraction);
    m_error.clear();
    m_status->setText(m_navidrome ? tr("Loading libraries…") : tr("Loading music folders…"));

    const auto& choice = m_context.connections.at(m_index);
    m_client = Utils::makeSharedQObject<SubsonicClient>(choice.connection.configuration, choice.credentials, m_network);
    m_client->musicFolders(m_navidrome).then(this, [this](const MusicFolderResult& folders) {
        m_connection->setEnabled(true);
        m_edit->setEnabled(true);
        m_refresh->setEnabled(true);
        if(!folders) {
            m_error = folders.error();
            m_status->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
            m_status->setText(tr("Connection failed").toHtmlEscaped() + u" <a href='details'>"_s
                              + tr("Details…").toHtmlEscaped() + u"</a>"_s);
            return;
        }
        showFolders(*folders);
    });
}

void SubsonicSetupDialog::showFolders(const MusicFolders& folders)
{
    struct FolderState
    {
        Qt::CheckState checked;
        QString customName;
    };
    std::map<QString, FolderState> previous;

    for(int i{0}; i < m_folders->count(); ++i) {
        const auto* item = m_folders->item(i);
        if(item->flags().testFlag(Qt::ItemIsEnabled)) {
            const bool renamed = item->text() != item->data(Qt::UserRole + 1).toString();
            previous.emplace(
                item->data(Qt::UserRole).toString(),
                FolderState{.checked = item->checkState(), .customName = renamed ? item->text() : QString{}});
        }
    }

    const QSignalBlocker blocker{m_folders};
    m_folders->clear();

    const auto& added = m_context.connections.at(m_index).added;
    for(const auto& [id, name] : folders) {
        const bool exists = added.contains(id) || added.contains(QString{}) || (id.isEmpty() && !added.empty());

        auto* item = new QListWidgetItem(exists ? tr("%1 (already added)").arg(name) : name, m_folders);
        item->setData(Qt::UserRole, id);
        item->setData(Qt::UserRole + 1, name);
        item->setFlags(exists
                           ? Qt::NoItemFlags
                           : Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable | Qt::ItemIsUserCheckable);
        item->setCheckState(exists ? Qt::Checked : Qt::Unchecked);

        if(const auto it = previous.find(id); !exists && it != previous.end()) {
            item->setCheckState(it->second.checked);
            if(!it->second.customName.isNull()) {
                item->setText(it->second.customName);
            }
        }
    }
    if(previous.empty() && m_folders->count() == 1) {
        m_folders->item(0)->setCheckState(Qt::Checked);
    }

    m_status->clear();
    m_status->setTextInteractionFlags(Qt::NoTextInteraction);
    m_error.clear();
    m_refresh->setEnabled(true);
    m_folders->setEnabled(true);

    validate();
}

void SubsonicSetupDialog::validate()
{
    if(!m_adding) {
        m_save->setEnabled(!m_libraryName->text().trimmed().isEmpty());
        return;
    }

    int available{0};
    int checked{0};
    bool validNames{true};
    for(int i{0}; i < m_folders->count(); ++i) {
        const auto* item = m_folders->item(i);
        if(item->flags().testFlag(Qt::ItemIsEnabled)) {
            ++available;
            if(item->checkState() == Qt::Checked) {
                ++checked;
                validNames &= !item->text().trimmed().isEmpty();
            }
        }
    }
    m_selectAll->setEnabled(available > 0);
    m_selectAll->setChecked(available && checked == available);
    m_save->setEnabled(checked > 0 && validNames);
}
} // namespace Fooyin::Subsonic
