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

#include "sourcepathmodel.h"

#include "core/library/libraryexclusions.h"
#include "utils/stringcollator.h"

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Fooyin {
SourcePathModel::SourcePathModel(const TrackList& tracks, int libraryId, const LibraryExclusions& excluded,
                                 bool folders, QObject* parent)
    : TreeModel{parent}
    , m_folders{folders}
{
    for(const auto& track : tracks) {
        if(track.libraryId() != libraryId || (!folders && excluded.containsSourceTrack(track))) {
            continue;
        }

        const auto path = LibraryExclusions::sourceTrackPath(track, folders);
        if(path.isEmpty() || m_items.contains(path)) {
            continue;
        }

        if(!folders && path == track.filepath()) {
            auto& item = m_items[path];
            item.path  = path;
            item.name  = track.title().isEmpty() ? path : track.title();
            rootItem()->appendChild(&item);
        }
        else {
            addPath(path, excluded);
        }
    }

    StringCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    rootItem()->sortChildren([&collator](const auto* a, const auto* b) {
        return a->folder != b->folder ? a->folder : collator.compare(a->name, b->name) < 0;
    });
}

const std::set<QString>& SourcePathModel::checkedPaths() const
{
    return m_checked;
}

Qt::ItemFlags SourcePathModel::flags(const QModelIndex& index) const
{
    auto flags = TreeModel::flags(index);
    if(!index.isValid()) {
        return flags;
    }

    const auto* item = itemForIndex(index);
    if(item->parent()->checked) {
        return flags;
    }

    if(item->folder == m_folders) {
        flags |= Qt::ItemIsUserCheckable;
    }
    return flags;
}

QVariant SourcePathModel::data(const QModelIndex& index, int role) const
{
    if(!index.isValid()) {
        return {};
    }

    const auto* item = itemForIndex(index);

    switch(role) {
        case Qt::DisplayRole:
            return item->name;
        case Qt::UserRole:
            return item->path.contains("://"_L1) ? item->name + u'\n' + item->path : item->path;
        case Qt::ToolTipRole:
            return item->path;
        case Qt::CheckStateRole:
            if(item->folder == m_folders) {
                return item->checked ? Qt::Checked : Qt::Unchecked;
            }
            break;
        default:
            break;
    }

    return {};
}

bool SourcePathModel::setData(const QModelIndex& index, const QVariant& value, int role)
{
    if(role != Qt::CheckStateRole || !flags(index).testFlag(Qt::ItemIsUserCheckable)) {
        return false;
    }

    auto* item    = itemForIndex(index);
    item->checked = value.toInt() == Qt::Checked;
    if(item->checked) {
        m_checked.insert(item->path);
    }
    else {
        m_checked.erase(item->path);
    }

    updateChildren(item);
    Q_EMIT dataChanged(index, index, {Qt::CheckStateRole});
    return true;
}

void SourcePathModel::addPath(const QString& path, const LibraryExclusions& excluded)
{
    auto* branch{rootItem()};
    qsizetype start{0};
    while(start < path.size()) {
        const auto slash  = path.indexOf(u'/', std::max(start, qsizetype{1}));
        const auto prefix = slash < 0 ? path : path.left(slash);
        if(m_folders && excluded.folders.contains(prefix)) {
            return;
        }

        auto [it, inserted] = m_items.try_emplace(prefix);
        auto& item          = it->second;
        if(inserted) {
            item.folder = m_folders || slash >= 0;
            item.path   = prefix;
            item.name   = prefix.mid(start);
            branch->appendChild(&item);
        }
        if(slash < 0) {
            return;
        }
        branch = &item;
        start  = slash + 1;
    }
}

void SourcePathModel::updateChildren(SourcePathItem* parent)
{
    const int count = parent->childCount();
    if(count == 0) {
        return;
    }

    // Include filtered-out children, but store only the selected ancestor
    for(int row{0}; row < count; ++row) {
        auto* child    = parent->child(row);
        child->checked = parent->checked;
        m_checked.erase(child->path);
        updateChildren(child);
    }
    Q_EMIT dataChanged(indexOfItem(parent->child(0)), indexOfItem(parent->child(count - 1)), {Qt::CheckStateRole});
}
} // namespace Fooyin
