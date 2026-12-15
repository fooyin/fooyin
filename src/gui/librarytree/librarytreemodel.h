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

#include "librarytreegroup.h"
#include "librarytreeitem.h"

#include <core/engine/audioloader.h>
#include <core/player/playerdefs.h>
#include <gui/brushsource.h>
#include <gui/coverartworktypes.h>
#include <utils/stringcollator.h>
#include <utils/treemodel.h>

#include <QSortFilterProxyModel>

#include <optional>

namespace Fooyin {
class CoverRepository;
class GuiStyleProvider;
class LibraryManager;
class LibraryTreeModelPrivate;
class SettingsManager;

class LibraryTreeSortModel : public QSortFilterProxyModel
{
    Q_OBJECT

public:
    explicit LibraryTreeSortModel(QObject* parent = nullptr);

    void appendTracksForIndexes(const QModelIndexList& indexes, TrackList& tracks) const;
    void setDragTracks(TrackList tracks);
    [[nodiscard]] QMimeData* mimeData(const QModelIndexList& indexes) const override;

protected:
    [[nodiscard]] bool lessThan(const QModelIndex& left, const QModelIndex& right) const override;

private:
    StringCollator m_collator;
    mutable TrackList m_dragTracks;
};

class LibraryTreeModel : public TreeModel<LibraryTreeItem>
{
    Q_OBJECT

public:
    explicit LibraryTreeModel(LibraryManager* libraryManager, const std::shared_ptr<AudioLoader>& audioLoader,
                              CoverRepository* coverRepository, SettingsManager* settings,
                              GuiStyleProvider* styleProvider, QObject* parent = nullptr);
    ~LibraryTreeModel() override;

    void resetPalette();
    void refreshText();
    void setRowHeight(int height);
    void setCoverSource(std::optional<ArtworkSourcePreference> source);
    void setPlayingRowStyle(const QString& font, const std::optional<BrushSource>& brush);
    void setSummaryNodeConfig(bool show, const QString& title);
    void setPlayState(Player::PlayState state);
    void setPlayingTrack(const QString& parentNode, const Track& track);

    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex& index) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] bool hasChildren(const QModelIndex& parent) const override;
    void fetchMore(const QModelIndex& parent) override;
    [[nodiscard]] bool canFetchMore(const QModelIndex& parent) const override;

    void ensureChildrenAvailable(const QModelIndex& parent);
    [[nodiscard]] std::vector<LibraryTreeItem*> childItemsForTraversal(const Md5Hash& key) const;
    void appendTracksForIndexes(const QModelIndexList& indexes, TrackList& tracks) const;
    [[nodiscard]] QMimeData* mimeDataForTracks(const TrackList& tracks) const;

    [[nodiscard]] QStringList mimeTypes() const override;
    [[nodiscard]] Qt::DropActions supportedDragActions() const override;
    [[nodiscard]] QMimeData* mimeData(const QModelIndexList& indexes) const override;

    [[nodiscard]] QModelIndexList findIndexes(const QStringList& values) const;
    [[nodiscard]] QModelIndexList indexesForKeys(const std::vector<Md5Hash>& keys);
    [[nodiscard]] QModelIndexList indexesForTracks(const TrackList& tracks) const;

    void addTracks(const TrackList& tracks);
    void updateTracks(const TrackList& tracks);
    void refreshTracks(const TrackList& tracks);
    void removeTracks(const TrackList& tracks);

    void changeGrouping(const LibraryTreeGrouping& grouping);
    void reset(const TrackList& tracks);

    [[nodiscard]] QModelIndex indexForKey(const Md5Hash& key);

Q_SIGNALS:
    void modelLoaded();
    void modelResetFinished();
    void modelUpdated();
    // QSortFilterProxyModel won't forward dataChanged if indexes are invalid, so use a custom signal
    void dataUpdated(const QModelIndex& topLeft, const QModelIndex& bottomRight, const QList<int>& roles = {});

protected:
    friend class LibraryTreeModelPrivate;

private:
    std::unique_ptr<LibraryTreeModelPrivate> p;
};
} // namespace Fooyin
