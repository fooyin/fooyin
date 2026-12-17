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

#include <core/track.h>
#include <utils/treeitem.h>
#include <utils/treemodel.h>

#include <set>
#include <unordered_map>

namespace Fooyin {
struct LibraryExclusions;

struct SourcePathItem : TreeItem<SourcePathItem>
{
    QString path;
    QString name;
    bool folder{false};
    bool checked{false};
};

class SourcePathModel : public TreeModel<SourcePathItem>
{
public:
    SourcePathModel(const TrackList& tracks, int libraryId, const LibraryExclusions& excluded, bool folders,
                    QObject* parent = nullptr);

    [[nodiscard]] const std::set<QString>& checkedPaths() const;

    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex& index) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;

private:
    void addPath(const QString& path, const LibraryExclusions& excluded);
    void updateChildren(SourcePathItem* parent);

    bool m_folders;
    std::unordered_map<QString, SourcePathItem> m_items;
    std::set<QString> m_checked;
};
} // namespace Fooyin
