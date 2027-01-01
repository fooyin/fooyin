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

#include "playlistmimedata.h"

#include "playlistitem.h"

#include <core/constants.h>
#include <core/playlist/playlist.h>
#include <gui/guiconstants.h>
#include <gui/guiutils.h>
#include <gui/trackmimedata.h>
#include <utils/datastream.h>
#include <utils/modelutils.h>

#include <QIODevice>

#include <algorithm>
#include <stack>

constexpr auto MimeModelId       = "application/x-playlistmodel-id";
constexpr auto MaxPlaylistTracks = 250;

namespace Fooyin::PlaylistMimeData {
namespace {
QByteArray saveIndexes(const QModelIndexList& indexes, const UId& playlistId)
{
    QByteArray result;
    QDataStream stream{&result, QIODevice::WriteOnly};

    stream << playlistId;

    for(const QModelIndex& index : indexes) {
        QModelIndex localIndex{index};
        std::stack<int> indexParentStack;

        while(localIndex.isValid()) {
            indexParentStack.push(localIndex.row());
            localIndex = localIndex.parent();
        }

        stream << static_cast<qint32>(indexParentStack.size());

        while(!indexParentStack.empty()) {
            stream << indexParentStack.top();
            indexParentStack.pop();
        }
    }

    return result;
}
} // namespace

QMimeData* create(QModelIndexList indexes, const UId& modelId, const Playlist* playlist)
{
    std::ranges::sort(indexes, Utils::sortModelIndexes);

    TrackList tracks;
    tracks.reserve(indexes.size());
    TrackIds trackIds;
    trackIds.reserve(indexes.size());

    QueueTracks queueTracks;
    for(const auto& index : std::as_const(indexes)) {
        auto entry = index.data(PlaylistItem::PersistentItemData).value<PlaylistTrack>();
        tracks.push_back(entry.track);
        trackIds.push_back(entry.track.id());

        if(playlist && std::cmp_less(queueTracks.size(), MaxPlaylistTracks)) {
            entry.playlistId      = playlist->id();
            entry.indexInPlaylist = index.data(PlaylistItem::Index).toInt();
            queueTracks.emplace_back(entry);
        }
    }

    auto* data = new TrackMimeData(std::move(tracks));

    QByteArray id;
    QDataStream idStream{&id, QIODevice::WriteOnly};
    idStream << modelId;
    data->setData(QString::fromLatin1(MimeModelId), id);
    Gui::populateExternalTrackMimeData(data->tracks(), data);

    QByteArray ids;
    QDataStream idsStream{&ids, QIODevice::WriteOnly};

    idsStream << trackIds;

    data->setData(QString::fromLatin1(Constants::Mime::TrackIds), ids);
    if(playlist) {
        data->setData(QString::fromLatin1(Constants::Mime::PlaylistItems), saveIndexes(indexes, playlist->id()));
        data->setData(QString::fromLatin1(Constants::Mime::QueueTracks), Gui::queueTracksToMimeData(queueTracks));
    }

    return data;
}

std::optional<QModelIndexList> restoreIndexes(const QMimeData* data, const QAbstractItemModel* model,
                                              const UId& modelId, const Playlist* playlist)
{
    if(!playlist || !data->hasFormat(QString::fromLatin1(MimeModelId))) {
        return {};
    }

    QDataStream source{data->data(QString::fromLatin1(MimeModelId))};

    UId sourceId;
    source >> sourceId;
    if(sourceId != modelId) {
        return {};
    }

    QModelIndexList result;
    QDataStream stream{data->data(QString::fromLatin1(Constants::Mime::PlaylistItems))};

    UId playlistId;
    stream >> playlistId;

    if(playlistId != playlist->id()) {
        return {};
    }

    while(!stream.atEnd()) {
        qint32 childDepth{0};
        stream >> childDepth;

        QModelIndex currentIndex;
        for(int i{0}; i < childDepth; ++i) {
            int row{0};
            stream >> row;
            currentIndex = model->index(row, 0, currentIndex);
        }
        if(currentIndex.isValid()) {
            result << currentIndex;
        }
    }

    return result;
}
} // namespace Fooyin::PlaylistMimeData
