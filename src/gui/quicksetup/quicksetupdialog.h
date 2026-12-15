/*
 * Fooyin
 * Copyright © 2023, Luke Taylor <luket@pm.me>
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

#include <QDialog>

class QLabel;
class QListWidget;
class QPushButton;

namespace Fooyin {
class EditableLayout;
class LayoutProvider;
class PresetRegistry;
class SettingsManager;
class ThemeRegistry;

class QuickSetupDialog : public QDialog
{
    Q_OBJECT

public:
    explicit QuickSetupDialog(LayoutProvider* layoutProvider, ThemeRegistry* themeRegistry,
                              PresetRegistry* presetRegistry, EditableLayout* editableLayout, SettingsManager* settings,
                              QWidget* parent = nullptr);

    [[nodiscard]] QSize sizeHint() const override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    enum ItemRole
    {
        Id = Qt::UserRole
    };

    void populateLayouts() const;
    void populateThemes() const;
    void populateStyles() const;
    void populatePlaylistPresets() const;

    void selectCurrentPlaylistPreset() const;
    void changeStyle();
    void changeLayout();
    void changeTheme();
    void changePlaylistPreset();

    LayoutProvider* m_layoutProvider;
    ThemeRegistry* m_themeRegistry;
    PresetRegistry* m_presetRegistry;
    EditableLayout* m_editableLayout;
    SettingsManager* m_settings;
    bool m_useNativeDarkMode;
    bool m_selectingStyle;

    QListWidget* m_layoutList;
    QListWidget* m_themeList;
    QListWidget* m_styleList;
    QListWidget* m_playlistPresetList;
    QLabel* m_themeLabel;
    QLabel* m_playlistPresetLabel;
    QPushButton* m_accept;
};
} // namespace Fooyin
