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

#include <map>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QVBoxLayout;

namespace Fooyin {
class LibraryConnectionDialog;

class FYGUI_EXPORT LibrarySetupDialog : public QDialog
{
    Q_OBJECT

public:
    LibrarySetupDialog(const LibrarySourceSetupContext& context, const QString& provider, bool libraries,
                       QWidget* parent);

    [[nodiscard]] LibrarySourceSetupResult setupResult() const;

protected:
    enum class OptionGroup : uint8_t
    {
        Synchronisation = 0,
        Playback,
    };

    void addOption(OptionGroup group, const QString& key, const QString& label, const QString& tooltip, bool enabled);
    void addPlaybackStatsOption();

private:
    virtual LibraryConnectionDialog* createConnectionDialog(const LibraryConnectionChoice& choice,
                                                            const QString& libraryId)      = 0;
    virtual QFuture<MusicFolderResult> fetchFolders(const LibraryConnectionChoice& choice) = 0;

    void setupLayout();
    void selectConnection(int index);
    void editConnection(bool create);
    void updateConnection();
    void loadFolders();
    void showFolders(const MusicFolders& folders);
    void validate();

    QVBoxLayout* m_sync;
    QVBoxLayout* m_playback;
    LibrarySourceSetupContext m_context;
    const bool m_libraries;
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
    std::map<QString, QCheckBox*> m_options;
    QWidget* m_lastOption;
    QPushButton* m_save;
};
} // namespace Fooyin
