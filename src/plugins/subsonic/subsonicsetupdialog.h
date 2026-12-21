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
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

namespace Fooyin::Subsonic {
class SubsonicSetupDialog : public QDialog
{
    Q_OBJECT

public:
    SubsonicSetupDialog(const LibrarySourceSetupContext& context, std::shared_ptr<QNetworkAccessManager> network,
                        QWidget* parent);
    ~SubsonicSetupDialog() override;

    [[nodiscard]] LibrarySourceSetupResult setupResult() const;

private:
    void setupLayout();
    void setupSyncOptions();
    void selectConnection(int index);
    void editConnection(bool create);
    void updateConnection();
    void loadFolders();
    void showFolders(const MusicFolders& folders);
    void validate();

    std::shared_ptr<QNetworkAccessManager> m_network;
    std::shared_ptr<SubsonicClient> m_client;
    LibrarySourceSetupContext m_context;
    const bool m_navidrome;
    const bool m_adding;
    int m_index;
    QComboBox* m_connection;
    QLabel* m_connectionName;
    QPushButton* m_edit;
    QLineEdit* m_libraryName;
    QListWidget* m_folders;
    QCheckBox* m_selectAll;
    QPushButton* m_refresh;
    QLabel* m_status;
    QString m_error;
    QCheckBox* m_syncLoved;
    QCheckBox* m_syncRatings;
    QCheckBox* m_importPlaybackStats;
    QCheckBox* m_nowPlaying;
    QCheckBox* m_scrobble;
    QPushButton* m_save;
};
} // namespace Fooyin::Subsonic
