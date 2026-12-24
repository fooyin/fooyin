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

#include "librarysetupdialog.h"

#include "libraryconnectiondialog.h"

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

namespace Fooyin {
LibrarySetupDialog::LibrarySetupDialog(const LibrarySourceSetupContext& context, const QString& provider,
                                       bool libraries, QWidget* parent)
    : QDialog{parent}
    , m_sync{new QVBoxLayout()}
    , m_playback{new QVBoxLayout()}
    , m_context{context}
    , m_libraries{libraries}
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
    , m_lastOption{m_adding ? static_cast<QWidget*>(m_folders) : static_cast<QWidget*>(m_libraryName)}
    , m_save{new QPushButton(m_adding ? tr("Add Libraries") : tr("OK"), this)}
{
    //: %1 is the name of a libarary provider e.g. Jellyfin
    setWindowTitle(m_adding ? tr("Add %1 Library").arg(provider) : tr("Configure %1 Library").arg(provider));

    setupLayout();

    addOption(OptionGroup::Synchronisation, u"syncLoved"_s, tr("Synchronise loved tracks"),
              tr("Import loved tracks during scans and send changes to the server."), true);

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
        QObject::connect(m_libraryName, &QLineEdit::textChanged, this, &LibrarySetupDialog::validate);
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

    QObject::connect(m_connection, &QComboBox::activated, this, &LibrarySetupDialog::selectConnection);
    QObject::connect(m_refresh, &QPushButton::clicked, this, &LibrarySetupDialog::loadFolders);
    QObject::connect(m_folders, &QListWidget::itemChanged, this, &LibrarySetupDialog::validate);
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

LibrarySourceSetupResult LibrarySetupDialog::setupResult() const
{
    if(m_index < 0) {
        return {};
    }

    const auto& choice = m_context.connections.at(m_index);
    LibrarySourceSetupResult result{
        .connection = choice.connection, .credentials = choice.credentials, .libraries = {}};
    QJsonObject options;
    for(const auto& [key, check] : m_options) {
        options.insert(key, check->isChecked());
    }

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

void LibrarySetupDialog::addOption(OptionGroup group, const QString& key, const QString& label, const QString& tooltip,
                                   bool enabled)
{
    auto* check = new QCheckBox(label, this);
    check->setToolTip(tooltip);
    check->setChecked(m_adding ? enabled : m_context.initial.libraries.front().configuration.value(key).toBool());

    auto* layout = group == OptionGroup::Synchronisation ? m_sync : m_playback;
    layout->insertWidget(layout->count() - 1, check);

    setTabOrder(m_lastOption, check);
    setTabOrder(check, m_save);

    m_lastOption = check;
    m_options.emplace(key, check);
}

void LibrarySetupDialog::addPlaybackStatsOption()
{
    addOption(OptionGroup::Synchronisation, u"importPlaybackStats"_s, tr("Import playback statistics"),
              tr("Scans keep the higher play count and the latest playback time.\nOnly local plays set the first "
                 "played date."),
              false);
}

void LibrarySetupDialog::setupLayout()
{
    auto* grid = new QGridLayout();
    grid->setColumnStretch(1, 1);
    grid->addWidget(new QLabel(tr("Connection") + u":"_s, this), 0, 0);
    grid->addWidget(m_edit, 0, 2);

    if(m_adding) {
        m_connection->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        m_folders->setMinimumHeight(fontMetrics().height() * 6);

        grid->addWidget(m_connection, 0, 1);
        grid->addWidget(new QLabel((m_libraries ? tr("Libraries") : tr("Music folders")) + u":"_s, this), 1, 0);
        grid->addWidget(m_selectAll, 1, 1);
        grid->addWidget(m_refresh, 1, 2);
        grid->addWidget(m_folders, 2, 0, 1, 3);

        setTabOrder(m_edit, m_selectAll);
        setTabOrder(m_selectAll, m_refresh);
        setTabOrder(m_refresh, m_folders);
    }
    else {
        m_connectionName->setTextFormat(Qt::PlainText);
        m_connectionName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

        const auto& selected = m_context.initial.libraries.front();
        auto* folder = new QLabel(selected.configuration.value("musicFolderName"_L1)
                                      .toString(selected.remoteId.isEmpty() ? tr("All music folders") : selected.name),
                                  this);
        folder->setTextFormat(Qt::PlainText);

        grid->addWidget(m_connectionName, 0, 1);
        grid->addWidget(new QLabel(tr("Library name") + u":"_s, this), 1, 0);
        grid->addWidget(m_libraryName, 1, 1, 1, 2);
        grid->addWidget(new QLabel((m_libraries ? tr("Library") : tr("Music folder")) + u":"_s, this), 2, 0);
        grid->addWidget(folder, 2, 1, 1, 2);
    }

    auto* sync = new QGroupBox(tr("Synchronisation"), this);
    sync->setLayout(m_sync);
    m_sync->addStretch();

    auto* playback = new QGroupBox(tr("Playback"), this);
    playback->setLayout(m_playback);
    m_playback->addStretch();

    auto* options = new QHBoxLayout();
    options->addWidget(sync);
    options->addWidget(playback);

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

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(grid, 1);
    layout->addLayout(options);
    layout->addLayout(actions);
}

void LibrarySetupDialog::selectConnection(int index)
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

void LibrarySetupDialog::editConnection(bool create)
{
    LibraryConnectionChoice choice;
    if(create) {
        choice.connection.providerId = m_context.providerId;
    }
    else {
        choice = m_context.connections.at(m_index);
    }

    const auto libraryId = m_adding ? QString{} : m_context.initial.libraries.front().remoteId;

    auto* dialog = createConnectionDialog(choice, libraryId);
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

void LibrarySetupDialog::updateConnection()
{
    if(m_index < 0) {
        m_edit->setText(tr("New…"));

        auto* hint = new QListWidgetItem(m_libraries ? tr("Select a connection to load libraries")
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

void LibrarySetupDialog::loadFolders()
{
    m_connection->setEnabled(false);
    m_edit->setEnabled(false);
    m_refresh->setEnabled(false);
    m_folders->setEnabled(false);
    m_selectAll->setEnabled(false);
    m_save->setEnabled(false);
    m_status->setTextInteractionFlags(Qt::NoTextInteraction);
    m_error.clear();
    m_status->setText(m_libraries ? tr("Loading libraries…") : tr("Loading music folders…"));

    const auto& choice = m_context.connections.at(m_index);
    fetchFolders(choice).then(this, [this](const MusicFolderResult& folders) {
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

void LibrarySetupDialog::showFolders(const MusicFolders& folders)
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

    m_status->setText(folders.empty() ? tr("No libraries available") : QString{});
    m_status->setTextInteractionFlags(Qt::NoTextInteraction);
    m_error.clear();
    m_refresh->setEnabled(true);
    m_folders->setEnabled(true);

    validate();
}

void LibrarySetupDialog::validate()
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
} // namespace Fooyin
