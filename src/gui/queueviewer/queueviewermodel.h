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

#include "queuevieweritem.h"

#include <core/player/playbackqueue.h>
#include <core/scripting/scriptcontextservice.h>
#include <core/scripting/scriptparser.h>
#include <gui/coverprovider.h>
#include <gui/scripting/scriptformatter.h>
#include <utils/treemodel.h>

#include <QIcon>

#include <optional>

class QMimeData;

namespace Fooyin {
class CoverRepository;
class PlayerController;
class SettingsManager;

class QueueViewerModel : public TreeModel<QueueViewerItem>
{
    Q_OBJECT

public:
    explicit QueueViewerModel(CoverRepository* coverRepository, PlayerController* playerController,
                              SettingsManager* settings, ScriptContextService* scriptContext,
                              QObject* parent = nullptr);

    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex& index) const override;
    [[nodiscard]] bool hasChildren(const QModelIndex& parent) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;

    [[nodiscard]] QStringList mimeTypes() const override;
    [[nodiscard]] bool canDropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column,
                                       const QModelIndex& parent) const override;
    [[nodiscard]] Qt::DropActions supportedDropActions() const override;
    [[nodiscard]] Qt::DropActions supportedDragActions() const override;
    [[nodiscard]] QMimeData* mimeData(const QModelIndexList& indexes) const override;
    bool dropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column,
                      const QModelIndex& parent) override;

    void reset(const PlaybackQueue& queue);
    bool updateTracks(const PlaybackQueue& queue);

    bool updatePlaybackPosition(const PlaybackQueue& queue);
    void playbackStateChanged();
    [[nodiscard]] QModelIndex indexForQueueItem(PlaybackQueueItemId queueItemId) const;
    [[nodiscard]] int queueIndex(const QModelIndex& index) const;

    void setDisplayScript(const QString& displayScript);
    void setShowCurrent(bool showCurrent);
    void setShowUpcomingTracks(bool showUpcomingTracks);
    void setCoverSource(std::optional<ArtworkSourcePreference> source);
    void setShowIcon(bool showIcon);
    void setIconSize(const QSize& iconSize);

Q_SIGNALS:
    void queueTracksMoved(int row, const QList<int>& indexes);
    void tracksDropped(int row, const QMimeData* data);
    void playlistTracksDropped(int row, const QByteArray& data);

private:
    std::unique_ptr<QueueViewerItem> makeCurrentTrackItem();
    void regenerateTitles(const ScriptChanges& changes = {});
    void removeLeadingItems(int count, std::vector<int> visibleIndexes);
    [[nodiscard]] bool shouldShowCurrentRow() const;
    void updateShowCurrent();
    [[nodiscard]] int insertionQueueIndex(int row) const;
    [[nodiscard]] bool showsUpcomingTracks() const;
    [[nodiscard]] bool isExcluded(const PlaybackQueueItem& item) const;
    [[nodiscard]] std::vector<int> visibleQueueIndexes(const PlaybackQueue& queue) const;

    PlayerController* m_playerController;
    ScriptContextService* m_scriptContext;
    SettingsManager* m_settings;

    CoverProvider m_coverProvider;
    ScriptParser m_scriptParser;
    ScriptSubscription* m_scriptSubscription;
    ScriptFormatter m_scriptFormatter;

    std::vector<std::unique_ptr<QueueViewerItem>> m_trackItems;
    std::vector<int> m_visibleQueueIndexes;
    std::unordered_map<QString, std::vector<QueueViewerItem*>> m_trackParents;
    std::unordered_map<PlaybackQueueItemId, QueueViewerItem*> m_itemsById;
    std::unordered_map<PlaylistTrack, std::vector<int>, PlaylistTrack::PlaylistTrackHash> m_queueIndexes;

    QString m_displayScript;

    bool m_showCurrent;
    bool m_showUpcomingTracks;
    bool m_showIcon;
    PlaybackQueueItemId m_currentQueueItemId;
    ThumbnailSize m_iconSize;

    std::unique_ptr<QueueViewerItem> m_currentTrackItem;
};
} // namespace Fooyin
