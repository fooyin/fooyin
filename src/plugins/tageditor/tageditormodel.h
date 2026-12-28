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

#include "tageditorfield.h"
#include "tageditorpopulator.h"

#include <core/track.h>
#include <gui/widgets/extendabletableview.h>
#include <utils/tablemodel.h>

namespace Fooyin {
class SettingsManager;

namespace TagEditor {
class TagEditorModelPrivate;

class TagEditorModel : public ExtendableTableModel
{
    Q_OBJECT

public:
    explicit TagEditorModel(SettingsManager* settings, QObject* parent = nullptr);
    ~TagEditorModel() override;

    [[nodiscard]] TrackList tracks() const;
    [[nodiscard]] Track::Stats changedStats() const;
    void updateTracks(const TrackList& tracks);

    void populate(TagEditorDataPtr data);

    // Mainly used for CUE sheets, where reordering tracks isn't supported.
    [[nodiscard]] bool trackNumberWritable() const;
    void setTrackNumberWritable(bool writable);

    void setRatingRow(int row);
    void setStatCapabilities(int ratingSteps, bool loveWritable);
    void setLoveRow(int row);

    [[nodiscard]] bool hasOverrides() const;
    void restoreOriginalValues(const QModelIndexList& rows);

    void capitaliseRows(const QModelIndexList& rows);
    void autoNumberTracks();
    void updateValues(const std::map<QString, QString>& fieldValues, bool match);

    bool haveChanges();
    bool haveOnlyStatChanges();
    [[nodiscard]] bool hasMetadataChanges(const Track& track) const;
    void applyChanges();

    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex& index) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    [[nodiscard]] QModelIndex index(int row, int column, const QModelIndex& parent) const override;
    [[nodiscard]] int rowCount(const QModelIndex& parent) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent) const override;

    [[nodiscard]] bool removeRows(int row, int count, const QModelIndex& parent) override;

    void addPendingRow() override;
    void removePendingRow() override;

private:
    std::unique_ptr<TagEditorModelPrivate> p;
};
} // namespace TagEditor
} // namespace Fooyin
