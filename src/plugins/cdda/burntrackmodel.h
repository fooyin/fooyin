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

#include "cddatypes.h"

#include <core/track.h>

#include <QAbstractTableModel>

namespace Fooyin::Cdda {
class BurnTrackModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    explicit BurnTrackModel(QObject* parent);

    [[nodiscard]] int rowCount(const QModelIndex& parent) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex& index) const override;
    [[nodiscard]] QStringList mimeTypes() const override;
    [[nodiscard]] Qt::DropActions supportedDragActions() const override;
    [[nodiscard]] Qt::DropActions supportedDropActions() const override;
    bool dropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column,
                      const QModelIndex& parent) override;
    bool moveRows(const QModelIndex& sourceParent, int sourceRow, int count, const QModelIndex& destinationParent,
                  int destinationChild) override;

    [[nodiscard]] const Track& track(int row) const;
    [[nodiscard]] TrackList tracks() const;
    [[nodiscard]] CdText cdText() const;

    void setCdText(const CdText& text);
    void insertTracks(int row, const TrackList& tracks);
    void removeTracks(const QModelIndexList& rows);

Q_SIGNALS:
    void externalDrop(int row, const QMimeData* data);

private:
    struct Entry
    {
        Track track;
        CdTextFields text;
    };
    std::vector<Entry> m_entries;
    QString m_discTitle;
    QString m_discArtist;
};
} // namespace Fooyin::Cdda
