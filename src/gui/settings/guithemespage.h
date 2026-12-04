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

#pragma once

#include <gui/theme/fytheme.h>
#include <utils/settings/settingspage.h>

#include <QPointer>

namespace Fooyin {
class ActionManager;
class ThemeAppearanceDialog;
class ThemeRegistry;
class SettingsManager;
class WidgetProvider;

class GuiThemesPage : public SettingsPage
{
    Q_OBJECT

public:
    GuiThemesPage(ThemeRegistry* colourRegistry, SettingsManager* settings, WidgetProvider* provider,
                  ActionManager* actionManager, QWidget* editorParent, QObject* parent = nullptr);

    void editAppearance(const FyTheme& theme);
    void closeAppearanceEditor();

Q_SIGNALS:
    void appearanceApplying(const QJsonObject& appearance);

private:
    void applyAppearance(const QJsonObject& appearance);

    ThemeRegistry* m_themeRegistry;
    SettingsManager* m_settings;
    WidgetProvider* m_provider;
    QWidget* m_editorParent;
    QPointer<ThemeAppearanceDialog> m_appearanceEditor;
    FyTheme m_editorBaseline;
    bool m_applyingAppearance;
};
} // namespace Fooyin
