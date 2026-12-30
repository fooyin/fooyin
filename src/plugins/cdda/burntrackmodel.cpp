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

#include "burntrackmodel.h"

#include <gui/guiconstants.h>
#include <utils/stringutils.h>

#include <QMimeData>

#include <algorithm>

using namespace Qt::StringLiterals;

const auto BurnRows = u"application/x-fooyin-burn-rows"_s;

namespace Fooyin::Cdda {
BurnTrackModel::BurnTrackModel(QObject* parent)
    : QAbstractTableModel{parent}
{ }

int BurnTrackModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_entries.size());
}

int BurnTrackModel::columnCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : 3;
}

QVariant BurnTrackModel::data(const QModelIndex& index, int role) const
{
    if(!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return {};
    }

    if(role == Qt::TextAlignmentRole && index.column() == 2) {
        return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
    }

    if(role == Qt::DisplayRole) {
        const auto& item = track(index.row());
        switch(index.column()) {
            case 0:
                return item.effectiveTitle();
            case 1:
                return item.artistsJoined(u", "_s);
            case 2:
                return item.duration() ? Utils::msToString(item.duration()) : tr("Unknown");
            default:
                break;
        }
    }
    return {};
}

QVariant BurnTrackModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if(role == Qt::TextAlignmentRole) {
        return Qt::AlignCenter;
    }

    if(role != Qt::DisplayRole) {
        return {};
    }

    if(orientation == Qt::Vertical) {
        return section + 1;
    }

    switch(section) {
        case 0:
            return tr("Title");
        case 1:
            return tr("Artist");
        case 2:
            return tr("Duration");
        default:
            break;
    }
    return {};
}

Qt::ItemFlags BurnTrackModel::flags(const QModelIndex& index) const
{
    auto flags = QAbstractTableModel::flags(index);
    if(index.isValid()) {
        flags |= Qt::ItemIsDragEnabled;
    }
    else {
        flags |= Qt::ItemIsDropEnabled;
    }
    return flags;
}

QStringList BurnTrackModel::mimeTypes() const
{
    return {BurnRows, QString::fromLatin1(Constants::Mime::Tracks), QString::fromLatin1(Constants::Mime::TrackIds),
            u"text/uri-list"_s};
}

Qt::DropActions BurnTrackModel::supportedDragActions() const
{
    return Qt::MoveAction;
}

Qt::DropActions BurnTrackModel::supportedDropActions() const
{
    return Qt::MoveAction | Qt::CopyAction;
}

bool BurnTrackModel::dropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column,
                                  const QModelIndex& parent)
{
    if(data->hasFormat(BurnRows) || !canDropMimeData(data, action, row, column, parent)) {
        return false;
    }

    Q_EMIT externalDrop(row < 0 ? rowCount({}) : row, data);
    return true;
}

bool BurnTrackModel::moveRows(const QModelIndex& sourceParent, int sourceRow, int count,
                              const QModelIndex& destinationParent, int destinationChild)
{
    const int size = rowCount({});
    if(sourceParent.isValid() || destinationParent.isValid() || count <= 0 || sourceRow < 0 || sourceRow > size - count
       || destinationChild < 0 || destinationChild > size) {
        return false;
    }

    if(!beginMoveRows({}, sourceRow, sourceRow + count - 1, {}, destinationChild)) {
        return false;
    }

    const auto first       = m_entries.begin() + sourceRow;
    const auto destination = m_entries.begin() + destinationChild;
    if(destinationChild < sourceRow) {
        std::rotate(destination, first, first + count);
    }
    else {
        std::rotate(first, first + count, destination);
    }

    endMoveRows();
    return true;
}

const Track& BurnTrackModel::track(int row) const
{
    return m_entries.at(row).track;
}

TrackList BurnTrackModel::tracks() const
{
    TrackList result;
    result.reserve(m_entries.size());
    for(const auto& entry : m_entries) {
        result.push_back(entry.track);
    }
    return result;
}

CdText BurnTrackModel::cdText() const
{
    CdText text;
    int number{0};
    for(const auto& entry : m_entries) {
        const auto& item = entry.track;
        text.tracks.emplace(++number, entry.text);
        const auto album = item.album().simplified();
        const auto artist
            = (item.hasAlbumArtists() ? item.albumArtistsJoined(u", "_s) : item.artistsJoined(u", "_s)).simplified();
        if(number == 1) {
            text.disc.title     = album;
            text.disc.performer = artist;
        }
        else {
            if(text.disc.title != album) {
                text.disc.title.clear();
            }
            if(text.disc.performer != artist) {
                text.disc.performer.clear();
            }
        }
    }
    if(!m_discTitle.isNull()) {
        text.disc.title = m_discTitle;
    }
    if(!m_discArtist.isNull()) {
        text.disc.performer = m_discArtist;
    }
    return text;
}

void BurnTrackModel::setCdText(const CdText& text)
{
    const auto previous = cdText().disc;

    if(text.disc.title != previous.title) {
        m_discTitle = text.disc.title;
    }
    if(text.disc.performer != previous.performer) {
        m_discArtist = text.disc.performer;
    }
    for(int row{0}; row < rowCount({}); ++row) {
        m_entries.at(row).text = text.tracks.at(row + 1);
    }
}

void BurnTrackModel::insertTracks(int row, const TrackList& tracks)
{
    beginInsertRows({}, row, row + static_cast<int>(tracks.size()) - 1);

    for(const auto& track : tracks) {
        CdTextFields text;
        text.title     = track.effectiveTitle().simplified();
        text.performer = track.artistsJoined(u", "_s).simplified();
        m_entries.insert(m_entries.begin() + row++, Entry{.track = track, .text = std::move(text)});
    }

    endInsertRows();
}

void BurnTrackModel::removeTracks(const QModelIndexList& rows)
{
    beginResetModel();

    auto sorted{rows};
    std::ranges::sort(sorted, std::greater{}, &QModelIndex::row);
    for(const auto& index : std::as_const(sorted)) {
        m_entries.erase(m_entries.begin() + index.row());
    }
    if(m_entries.empty()) {
        m_discTitle.clear();
        m_discArtist.clear();
    }

    endResetModel();
}
} // namespace Fooyin::Cdda
