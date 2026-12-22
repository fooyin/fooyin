/*
 * Fooyin
 * Copyright © 2022, Luke Taylor <luket@pm.me>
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

#include <QMainWindow>
#include <QPointer>

class QAction;
class QKeyEvent;
class QMenu;

namespace Fooyin {
class ActionManager;
class MainMenuBar;
class MusicLibrary;
class SettingsManager;
struct ScanProgress;
class StatusWidget;
class ToolbarManager;
class Track;
class WidgetProvider;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    enum StartupBehaviour : uint8_t
    {
        StartNormal = 0,
        StartMaximised,
        StartHidden,
        StartPrev
    };
    Q_ENUM(StartupBehaviour)

    enum WindowState : uint8_t
    {
        Normal = 0,
        Maximised,
        Hidden
    };
    Q_ENUM(WindowState)

    MainWindow(ActionManager* actionManager, MainMenuBar* menubar, MusicLibrary* library,
               WidgetProvider* widgetProvider, SettingsManager* settings, QWidget* parent = nullptr);
    ~MainWindow() override;

    void open();
    void raiseWindow();
    void toggleVisibility();
    void exit();
    bool openFooyinFile(const QUrl& url);

    void setTitle(const QString& title);
    void resetTitle();
    void showHiddenMenu(QAction* activeAction = nullptr, QWidget* anchor = nullptr);

    void installStatusWidget(StatusWidget* statusWidget);
    [[nodiscard]] ToolbarManager* toolbarManager() const;

    [[nodiscard]] QSize sizeHint() const override;

    bool eventFilter(QObject* watched, QEvent* event) override;

Q_SIGNALS:
    void layoutImportRequested(const QString& filepath);
    void pluginInstallRequested(const QString& filepath);

protected:
    bool event(QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;

private:
    bool handleHiddenMenuKeyEvent(QKeyEvent* event);

    void showScanProgress(const ScanProgress& progress);

    WindowState currentState();
    void saveWindowGeometry();
    void restoreWindowGeometry();
    void restoreState(WindowState state);
    void hideToTray(bool hide);

    ActionManager* m_actionManager;
    MainMenuBar* m_mainMenu;
    MusicLibrary* m_library;
    SettingsManager* m_settings;
    QPointer<StatusWidget> m_statusWidget;
    QPointer<QMenu> m_altMenuBar;
    std::unique_ptr<ToolbarManager> m_toolbarManager;

    WindowState m_prevState;
    WindowState m_state;
    bool m_isHiding;
    bool m_hasQuit;
    bool m_showStatusTips;
    bool m_altPressed;
};
} // namespace Fooyin
