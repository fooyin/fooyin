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

#include "fygui_export.h"

#include "libraryfolders.h"

#include <gui/plugins/librarysourceguiplugin.h>

#include <QDialog>

class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;

namespace Fooyin {
class Spinner;

class FYGUI_EXPORT LibraryConnectionDialog : public QDialog
{
    Q_OBJECT

public:
    LibraryConnectionDialog(const LibraryConnectionChoice& choice, QString libraryId, const QString& provider,
                            QWidget* parent);

    [[nodiscard]] virtual LibraryConnectionChoice connection() const;
    [[nodiscard]] const MusicFolders& folders() const;

protected:
    void finishSetup();
    static void setupSecret(QLineEdit* edit, const QString& show, const QString& hide);
    virtual void connectionChanged();
    void testConnection(bool save);

    [[nodiscard]] const LibraryConnectionChoice& initialChoice() const;
    [[nodiscard]] QComboBox* authenticationBox() const;
    [[nodiscard]] QLineEdit* usernameEdit() const;
    [[nodiscard]] QLineEdit* passwordEdit() const;

    void addAuthenticationField(QWidget* field, const QString& label = {});
    void setFieldVisible(QWidget* field, bool visible);

private:
    [[nodiscard]] virtual QUrl serverUrl(const QString& address) const = 0;
    [[nodiscard]] virtual bool credentialsValid() const                = 0;
    [[nodiscard]] virtual bool usingAlternative() const                = 0;
    virtual QFuture<MusicFolderResult> fetchFolders()                  = 0;
    virtual QFuture<LibraryPlaylistResult> fetchPlaylists()            = 0;

    void setupFields();
    void setupLayout();
    void connectSignals();
    void validate();
    void clearStatus();
    void showError(const QString& summary, const QString& details);
    void beginRequest(const QString& status);
    void endRequest();
    void choosePlaylists();

    LibraryConnectionChoice m_choice;
    QWidget* m_fields;
    QFormLayout* m_form;
    QComboBox* m_authentication;
    QLineEdit* m_username;
    QLineEdit* m_password;
    QString m_libraryId;
    MusicFolders m_folders;
    QLineEdit* m_name;
    QLineEdit* m_server;
    QLineEdit* m_alternative;
    QComboBox* m_playlists;
    QPushButton* m_choosePlaylists;
    LibraryPlaylistSelection m_playlistSelection;
    Spinner* m_indicator;
    QLabel* m_status;
    QString m_details;
    QPushButton* m_test;
    QPushButton* m_save;
};
} // namespace Fooyin
