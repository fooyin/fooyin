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

#include <core/playback/streamrecorder.h>
#include <gui/fywidget.h>

class QAction;
class QLabel;

namespace Fooyin {
class ElidedLabel;
class GuiApplication;
class PlaylistInteractor;
class RecordingsModel;
class RecordingsView;

class RecordingsWidget : public FyWidget
{
    Q_OBJECT

public:
    enum class Presentation : uint8_t
    {
        Embedded = 0,
        Dialog,
    };

    RecordingsWidget(StreamRecorder* recorder, GuiApplication* gui, PlaylistInteractor* playlists, QWidget* parent,
                     Presentation presentation = Presentation::Embedded);

    [[nodiscard]] QString name() const override;
    [[nodiscard]] QString layoutName() const override;

    void saveLayoutData(QJsonObject& layout) override;
    void loadLayoutData(const QJsonObject& layout) override;

private:
    void updateStatus();
    void showMenu(const QPoint& pos);
    void deleteRecordings(const StreamRecordings& recordings, bool permanent);

    StreamRecorder* m_recorder;
    GuiApplication* m_gui;
    PlaylistInteractor* m_playlists;

    QAction* m_showMode;
    QLabel* m_indicator;
    ElidedLabel* m_header;
    RecordingsView* m_list;
    RecordingsModel* m_model;
};
} // namespace Fooyin