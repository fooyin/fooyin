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

#include "recordingsmodel.h"

#include <gui/guiconstants.h>
#include <gui/iconloader.h>
#include <utils/stringutils.h>

#include <QIcon>

namespace Fooyin {
RecordingsModel::RecordingsModel(StreamRecorder* recorder, QObject* parent)
    : QAbstractListModel{parent}
    , m_recordings{recorder->recordings()}
{
    QObject::connect(recorder, &StreamRecorder::recordingAdded, this, &RecordingsModel::addRecording);
    QObject::connect(recorder, &StreamRecorder::recordingUpdated, this, &RecordingsModel::updateRecording);
    QObject::connect(recorder, &StreamRecorder::recordingRemoved, this, &RecordingsModel::removeRecording);
}

const StreamRecording& RecordingsModel::recordingAt(int row) const
{
    return m_recordings.at(row);
}

int RecordingsModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_recordings.size());
}

QVariant RecordingsModel::data(const QModelIndex& index, int role) const
{
    if(!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return {};
    }

    const StreamRecording& recording = recordingAt(index.row());

    switch(role) {
        case Qt::ToolTipRole: {
            const QString tooltip = recording.saved ? recording.path : data(index, Qt::DisplayRole).toString();
            return (recording.error.isEmpty() ? tooltip : recording.error).toHtmlEscaped();
        }
        case Qt::DecorationRole:
            if(!recording.error.isEmpty()) {
                return Gui::iconFromTheme(Constants::Icons::Warning);
            }
            return {};
        case Qt::DisplayRole: {
            const QString artist = recording.track.artist();
            return artist.isEmpty() ? recording.track.title() : artist + u'\n' + recording.track.title();
        }
        case Duration: {
            QString time = Utils::msToString(recording.seconds * 1000);
            if(!recording.active && recording.partial) {
                time += u'\n' + tr("Partial");
            }
            return time;
        }
        case Saved:
            return recording.saved;
        case Pending:
            return recording.active && recording.saveRequested;
        case Active:
            return recording.active;
        case RecordingId:
            return QVariant::fromValue<qulonglong>(recording.id);
        default:
            break;
    }

    return {};
}

void RecordingsModel::addRecording(const StreamRecording& recording)
{
    beginInsertRows({}, 0, 0);
    m_recordings.insert(m_recordings.begin(), recording);
    endInsertRows();
}

void RecordingsModel::updateRecording(int row, const StreamRecording& recording)
{
    m_recordings.at(row) = recording;
    Q_EMIT dataChanged(index(row), index(row));
}

void RecordingsModel::removeRecording(int row)
{
    beginRemoveRows({}, row, row);
    m_recordings.erase(m_recordings.begin() + row);
    endRemoveRows();
}
} // namespace Fooyin