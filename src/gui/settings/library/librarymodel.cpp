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

#include "librarymodel.h"

#include "scanprogresstext.h"

#include <core/library/librarymanager.h>
#include <core/library/musiclibrary.h>
#include <utils/enum.h>

#include <QFont>
#include <QLoggingCategory>

#include <ranges>

using namespace Qt::StringLiterals;

Q_LOGGING_CATEGORY(LIB_MODEL, "fy.librarymodel")

namespace Fooyin {
LibraryItem::LibraryItem()
    : LibraryItem{{}, nullptr}
{ }

LibraryItem::LibraryItem(LibraryInfo info, LibraryItem* parent)
    : TreeStatusItem{parent}
    , m_info{std::move(info)}
{ }

LibraryInfo LibraryItem::info() const
{
    return m_info;
}

void LibraryItem::changeInfo(const LibraryInfo& info)
{
    m_info = info;
}

LibraryModel::LibraryModel(LibraryManager* libraryManager, QObject* parent)
    : ExtendableTableModel{parent}
    , m_libraryManager{libraryManager}
    , m_processing{false}
    , m_pendingOperations{0}
{
    QObject::connect(m_libraryManager, &LibraryManager::librariesChanged, this, [this] {
        const bool hasEdits = std::ranges::any_of(
            m_nodes, [](const auto& entry) { return entry.second.status() != LibraryItem::None; });
        if(!m_processing && !hasEdits) {
            populate();
        }
    });
    QObject::connect(m_libraryManager, &LibraryManager::libraryStatusChanged, this, [this](const LibraryInfo& info) {
        if(m_nodes.contains(info.path)) {
            m_nodes.at(info.path).changeInfo(info);

            if(info.status != LibraryInfo::Status::Scanning) {
                m_scanStatusText.erase(info.id);
                m_scanRequestIds.erase(info.id);
            }

            updateLibraryRow(info.path, {Qt::DisplayRole, Qt::FontRole, Info, ScanRequestId});
        }
    });
}

void LibraryModel::populate()
{
    if(m_processing) {
        return;
    }

    beginResetModel();
    m_root = {};
    m_nodes.clear();
    m_librariesToAdd.clear();

    const LibraryInfoMap& libraries = m_libraryManager->allLibraries();

    for(const auto& [id, library] : libraries) {
        if(id < 0) {
            continue;
        }
        const QString key = library.path;

        if(!m_nodes.contains(key)) {
            m_nodes.emplace(key, LibraryItem{library, &m_root});
        }
        LibraryItem* child = &m_nodes.at(key);
        m_root.appendChild(child);
    }

    endResetModel();
}

void LibraryModel::markForAddition(const LibraryInfo& info)
{
    if(m_processing) {
        return;
    }

    if(info.name.isEmpty() || info.path.isEmpty()) {
        Q_EMIT pendingRowCancelled();
        return;
    }

    const bool exists   = m_nodes.contains(info.path);
    const bool isQueued = exists && m_nodes.at(info.path).status() == LibraryItem::Removed;

    LibraryItem* item{nullptr};

    if(!isQueued) {
        if(exists) {
            qCInfo(LIB_MODEL) << "Library already exists:" << info.path;
            return;
        }
        // New library
        auto library   = m_librariesToAdd.emplace_back(info);
        library.status = LibraryInfo::Status::Pending;
        m_nodes.emplace(library.path, LibraryItem{library, &m_root});
        item = &m_nodes.at(library.path);
        item->setStatus(LibraryItem::Added);
    }
    else {
        // Library marked for delete
        if(exists) {
            item = &m_nodes.at(info.path);
            item->setStatus(LibraryItem::None);
            return;
        }
    }

    if(!item) {
        return;
    }

    const int row = m_root.childCount();
    beginInsertRows({}, row, row);
    m_root.appendChild(item);
    endInsertRows();
}

void LibraryModel::processQueue()
{
    if(m_processing) {
        return;
    }

    std::vector<std::pair<LibraryItem::ItemStatus, LibraryInfo>> operations;
    for(const auto& item : m_nodes | std::views::values) {
        if(item.status() != LibraryItem::None) {
            operations.emplace_back(item.status(), item.info());
        }
    }
    if(operations.empty()) {
        return;
    }

    m_processing        = true;
    m_pendingOperations = operations.size();
    Q_EMIT processingChanged(true);
    m_librariesToAdd.clear();

    for(const auto& [status, info] : operations) {
        switch(status) {
            case LibraryItem::Added:
                m_libraryManager->addLibrary(info.path, info.name).then(this, [this, info](int id) {
                    finishOperation(info.path, id > 0 ? id : std::optional<int>{});
                });
                break;
            case LibraryItem::Removed:
                m_libraryManager->removeLibrary(info.id).then(this, [this, info](bool removed) {
                    finishOperation(info.path, removed ? std::optional<int>{-1} : std::nullopt);
                });
                break;
            case LibraryItem::Changed:
                m_libraryManager->renameLibrary(info.id, info.name).then(this, [this, info](bool renamed) {
                    finishOperation(info.path, renamed ? std::optional<int>{info.id} : std::nullopt);
                });
                break;
            case LibraryItem::None:
                break;
        }
    }
}

void LibraryModel::finishOperation(const QString& path, std::optional<int> id)
{
    if(!id) {
        qCWarning(LIB_MODEL) << "Library change could not be saved:" << path;
    }
    else if(const auto it = m_nodes.find(path); it != m_nodes.cend()) {
        if(*id < 0) {
            const int row = it->second.row();
            beginRemoveRows({}, row, row);
            m_root.removeChild(row);
            endRemoveRows();
            m_nodes.erase(it);
        }
        else if(const auto info = m_libraryManager->libraryInfo(*id)) {
            it->second.changeInfo(*info);
            it->second.setStatus(LibraryItem::None);
        }
    }

    invalidateData();
    if(--m_pendingOperations == 0) {
        m_processing = false;
        Q_EMIT processingChanged(false);
    }
}

void LibraryModel::setScanProgress(const ScanProgress& progress)
{
    if(progress.type != ScanRequest::Library || progress.info.id < 0) {
        return;
    }

    if(progress.phase == ScanProgress::Phase::Finished) {
        m_scanStatusText.erase(progress.info.id);
        m_scanRequestIds.erase(progress.info.id);
        updateLibraryRow(progress.info.path, {Qt::DisplayRole, ScanRequestId});
        return;
    }

    QString statusText = ScanProgressText::libraryStatusPrefix(progress, "LibraryModel");

    if(const QString phaseText = ScanProgressText::phaseText(progress, "LibraryModel"); !phaseText.isEmpty()) {
        statusText += u" - "_s + phaseText;
    }

    if(progress.discovered > 0) {
        statusText += u" - "_s + ScanProgressText::discoveredText(progress.discovered, "LibraryModel");
    }

    m_scanStatusText[progress.info.id] = statusText;
    m_scanRequestIds[progress.info.id] = progress.id;
    updateLibraryRow(progress.info.path, {Qt::DisplayRole, ScanRequestId});
}

int LibraryModel::scanRequestId(const LibraryInfo& library) const
{
    if(const auto it = m_scanRequestIds.find(library.id); it != m_scanRequestIds.cend()) {
        return it->second;
    }
    return -1;
}

Qt::ItemFlags LibraryModel::flags(const QModelIndex& index) const
{
    if(m_processing || !index.isValid()) {
        return Qt::NoItemFlags;
    }

    auto flags = ExtendableTableModel::flags(index);
    if(index.column() == 1) {
        flags |= Qt::ItemIsEditable;
    }

    return flags;
}

QVariant LibraryModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if(role == Qt::TextAlignmentRole) {
        return Qt::AlignCenter;
    }

    if(role != Qt::DisplayRole || orientation == Qt::Orientation::Vertical) {
        return {};
    }

    switch(section) {
        case 0:
            return tr("ID");
        case 1:
            return tr("Name");
        case 2:
            return tr("Path");
        case 3:
            return tr("Status");
        default:
            break;
    }

    return {};
}

QVariant LibraryModel::data(const QModelIndex& index, int role) const
{
    if(!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return {};
    }

    auto* item = static_cast<LibraryItem*>(index.internalPointer());

    if(role == Qt::FontRole) {
        return item->font();
    }

    if(role == Info) {
        return QVariant::fromValue(item->info());
    }
    if(role == ScanRequestId) {
        return scanRequestId(item->info());
    }

    if(role == Qt::DisplayRole || role == Qt::EditRole) {
        switch(index.column()) {
            case 0:
                return item->info().id;
            case 1:
                return item->info().name;
            case 2:
                return item->info().path;
            case 3:
                if(const auto it = m_scanStatusText.find(item->info().id); it != m_scanStatusText.cend()) {
                    return it->second;
                }
                return Utils::Enum::toString(item->info().status);
            default:
                break;
        }
    }

    return {};
}

bool LibraryModel::setData(const QModelIndex& index, const QVariant& value, int role)
{
    if(m_processing || role != Qt::EditRole || index.column() != 1) {
        return false;
    }

    auto* item       = static_cast<LibraryItem*>(index.internalPointer());
    LibraryInfo info = item->info();

    if(info.name == value.toString()) {
        return false;
    }
    info.name = value.toString();

    item->changeInfo(info);

    if(item->status() == LibraryItem::None) {
        item->setStatus(LibraryItem::Changed);
    }

    Q_EMIT dataChanged(index, index.siblingAtColumn(columnCount({}) - 1), {Qt::DisplayRole, Qt::FontRole});

    return true;
}

QModelIndex LibraryModel::index(int row, int column, const QModelIndex& parent) const
{
    if(!hasIndex(row, column, parent)) {
        return {};
    }

    LibraryItem* item = m_root.child(row);

    return createIndex(row, column, item);
}

int LibraryModel::rowCount(const QModelIndex& /*parent*/) const
{
    return m_root.childCount();
}

int LibraryModel::columnCount(const QModelIndex& /*parent*/) const
{
    return 4;
}

bool LibraryModel::removeRows(int row, int count, const QModelIndex& /*parent*/)
{
    if(m_processing) {
        return false;
    }

    for(int i{row}; i < row + count; ++i) {
        const QModelIndex& index = this->index(i, 0, {});

        if(!index.isValid()) {
            return false;
        }

        auto* item = static_cast<LibraryItem*>(index.internalPointer());
        if(item) {
            if(item->status() == LibraryItem::Added) {
                beginRemoveRows({}, i, i);
                m_root.removeChild(i);
                endRemoveRows();
                m_nodes.erase(item->info().path);
            }
            else {
                item->setStatus(LibraryItem::Removed);
                Q_EMIT dataChanged(index, index.siblingAtColumn(columnCount({}) - 1), {Qt::FontRole});
            }
        }
    }
    return true;
}

void LibraryModel::updateLibraryRow(const QString& path, const QList<int>& roles)
{
    if(const auto it = m_nodes.find(path); it != m_nodes.cend()) {
        const int row = it->second.row();

        const QModelIndex lhs = index(row, 0, {});
        const QModelIndex rhs = index(row, columnCount({}) - 1, {});

        if(lhs.isValid() && rhs.isValid()) {
            Q_EMIT dataChanged(lhs, rhs, roles);
        }
    }
}

void LibraryModel::addPendingRow()
{
    if(!m_processing) {
        Q_EMIT requestAddLibrary();
    }
}

void LibraryModel::removePendingRow() { }
} // namespace Fooyin
