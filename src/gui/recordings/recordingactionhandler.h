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

#include <QObject>

#include <cstdint>

class QAction;
class QWidget;

namespace Fooyin {
class ActionContainer;
class ActionManager;
class Application;
class GuiApplication;
class Id;
class PlaylistInteractor;
enum class RecordingMode : uint8_t;
class StreamRecorder;

class RecordingActionHandler : public QObject
{
    Q_OBJECT

public:
    RecordingActionHandler(Application* core, GuiApplication* gui, PlaylistInteractor* playlists, QWidget* window);

private:
    QAction* addAction(const QString& text, const Id& id);
    void registerContinuousAction();
    void registerModeActions();
    void registerToggleAction();
    void setMode(RecordingMode mode);

    StreamRecorder* m_recorder;
    ActionManager* m_manager;
    ActionContainer* m_options;
};
} // namespace Fooyin
