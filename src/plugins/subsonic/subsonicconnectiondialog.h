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

#include <gui/plugins/librarysourceguiplugin.h>

#include <QDialog>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;

namespace Fooyin {
class Spinner;
}

namespace Fooyin::Subsonic {
class SubsonicConnectionDialog : public QDialog
{
    Q_OBJECT

public:
    SubsonicConnectionDialog(const LibraryConnectionChoice& choice, QString libraryId,
                             std::shared_ptr<QNetworkAccessManager> network, QWidget* parent);
    ~SubsonicConnectionDialog() override;

    [[nodiscard]] LibraryConnectionChoice connection() const;
    [[nodiscard]] const MusicFolders& folders() const;

private:
    void setupFields();
    void setupLayout();
    void connectSignals();
    void updateAuthentication();
    void connectionChanged();
    void validate();
    void clearStatus();
    void showError(const QString& summary, const QString& details);
    void beginRequest(const QString& status);
    void endRequest();
    void choosePlaylists();
    void testConnection();

    LibraryConnectionChoice m_choice;
    QString m_libraryId;
    std::shared_ptr<QNetworkAccessManager> m_network;
    std::shared_ptr<SubsonicClient> m_testClient;
    const bool m_navidrome;
    MusicFolders m_folders;
    QWidget* m_fields;
    QFormLayout* m_form;
    QLineEdit* m_name;
    QLineEdit* m_server;
    QLineEdit* m_alternative;
    QComboBox* m_authentication;
    QLineEdit* m_username;
    QLineEdit* m_password;
    QCheckBox* m_legacy;
    QLineEdit* m_apiKey;
    QComboBox* m_playlists;
    QPushButton* m_choosePlaylists;
    LibraryPlaylistSelection m_playlistSelection;
    Spinner* m_indicator;
    QLabel* m_status;
    QString m_details;
    QPushButton* m_test;
    QPushButton* m_save;
};
} // namespace Fooyin::Subsonic
