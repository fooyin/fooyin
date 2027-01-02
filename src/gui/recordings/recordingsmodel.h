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

#include "core/playback/streamrecorder.h"

#include <QAbstractListModel>

namespace Fooyin {
class RecordingsModel : public QAbstractListModel
{
    Q_OBJECT

public:
    enum RecordingRole
    {
        RecordingId = Qt::UserRole,
        Duration,
        Saved,
        Pending,
        Active,
    };

    explicit RecordingsModel(StreamRecorder* recorder, QObject* parent);

    [[nodiscard]] const StreamRecording& recordingAt(int row) const;

    [[nodiscard]] int rowCount(const QModelIndex& parent) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;

private:
    void addRecording(const StreamRecording& recording);
    void updateRecording(int row, const StreamRecording& recording);
    void removeRecording(int row);

    StreamRecordings m_recordings;
};
} // namespace Fooyin