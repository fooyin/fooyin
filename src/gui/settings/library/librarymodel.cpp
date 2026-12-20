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
#include <core/library/librarysourceregistry.h>
#include <core/library/musiclibrary.h>
#include <utils/enum.h>
#include <utils/id.h>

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
    QObject::connect(m_libraryManager->sourceRegistry().get(), &LibrarySourceRegistry::sourceErrorChanged, this,
                     [this](const QString& uuid) {
                         for(const auto& info : m_libraryManager->allLibraries() | std::views::values) {
                             if(QUrl{info.path}.host() == uuid) {
                                 updateLibraryRow(info.path, {Qt::DisplayRole});
                             }
                         }
                     });
    QObject::connect(m_libraryManager, &LibraryManager::libraryStatusChanged, this, [this](const LibraryInfo& info) {
        if(m_nodes.contains(info.path)) {
            auto& item = m_nodes.at(info.path);
            auto updated{info};
            if(item.status() == LibraryItem::Changed) {
                updated.name = item.info().name;
            }
            item.changeInfo(updated);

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
    m_pendingSources.clear();
    m_removeConnections.clear();
    m_saveFailures.clear();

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
        auto library{info};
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

LibrarySourceSetupContext LibraryModel::setupContext(const QString& providerId, const LibraryInfo& library) const
{
    const auto registry = m_libraryManager->sourceRegistry();

    LibrarySourceSetupContext result;
    result.providerId = providerId;

    std::map<QString, LibraryConnectionChoice> choices;

    const auto connections = registry->connections(providerId);
    for(const auto& connection : connections) {
        choices[connection.uuid]
            = {.connection = connection, .credentials = registry->credentials(connection.uuid), .added = {}};
    }

    for(const auto& [path, node] : m_nodes) {
        if(const auto source = m_libraryManager->sourceInfo(node.info().id);
           source && source->connection.providerId == providerId) {
            choices.at(source->connection.uuid).added.insert(source->remoteId);
            if(path == library.path) {
                result.initial = {.connection  = source->connection,
                                  .credentials = {},
                                  .libraries   = {{.name          = library.name,
                                                   .remoteId      = source->remoteId,
                                                   .configuration = source->configuration,
                                                   .libraryId     = library.id}}};
            }
        }
    }

    for(const auto& [path, pending] : m_pendingSources) {
        if(pending.connection.providerId != providerId) {
            continue;
        }

        auto& choice       = choices[pending.connection.uuid];
        choice.connection  = pending.connection;
        choice.credentials = pending.credentials;
        choice.added.insert(pending.libraries.front().remoteId);

        if(path == library.path) {
            result.initial                        = pending;
            result.initial.libraries.front().name = library.name;
        }
    }

    for(auto& [uuid, choice] : choices) {
        if(uuid == result.initial.connection.uuid) {
            result.initial.connection  = choice.connection;
            result.initial.credentials = choice.credentials;
        }
        result.connections.push_back(std::move(choice));
    }

    std::ranges::sort(result.connections, {}, [](const auto& choice) { return choice.connection.name; });
    return result;
}

void LibraryModel::stageSources(LibrarySourceSetupResult result, const LibraryInfo& library)
{
    if(m_processing || result.libraries.empty() || (!library.path.isEmpty() && result.libraries.size() != 1)) {
        return;
    }

    auto& connection = result.connection;
    if(connection.uuid.isEmpty()) {
        connection.uuid = UId::create().toString(QUuid::WithoutBraces);
    }
    m_removeConnections.erase(connection.uuid);

    for(auto& [path, pending] : m_pendingSources) {
        if(pending.connection.uuid == connection.uuid) {
            pending.connection  = connection;
            pending.credentials = result.credentials;
            updateLibraryRow(path);
        }
    }

    for(auto& selection : result.libraries) {
        auto info{library};
        info.name = selection.name.trimmed();
        if(info.name.isEmpty()) {
            continue;
        }

        selection.libraryId = info.id;

        if(info.path.isEmpty()) {
            info.path
                = librarySourceUrl(connection.providerId, UId::create().toString(QUuid::WithoutBraces)).toString();
            markForAddition(info);
        }
        else {
            const auto it = m_nodes.find(info.path);
            if(it == m_nodes.end() || it->second.status() == LibraryItem::Removed) {
                return;
            }

            it->second.changeInfo(info);
            if(it->second.status() != LibraryItem::Added) {
                it->second.setStatus(LibraryItem::Changed);
            }
        }
        m_saveFailures.erase(info.path);
        m_pendingSources[info.path]
            = {.connection = connection, .credentials = result.credentials, .libraries = {selection}};
        updateLibraryRow(info.path);
    }
}

void LibraryModel::removeUnusedConnection(const QString& uuid)
{
    m_removeConnections.insert(uuid);
}

void LibraryModel::processQueue()
{
    if(m_processing) {
        return;
    }

    std::map<QString, LibrarySourceSetupResult> groups;
    std::map<QString, std::vector<QString>> paths;
    std::vector<LibraryInfo> local;

    m_pendingOperations = 0;

    for(const auto& [path, item] : m_nodes) {
        if(item.status() == LibraryItem::None) {
            continue;
        }

        ++m_pendingOperations;

        const auto info = item.info();
        if(item.status() == LibraryItem::Removed) {
            m_removals.push_back(info);
        }
        else if(const auto it = m_pendingSources.find(path); it != m_pendingSources.end()) {
            const auto& source = it->second;
            auto& group        = groups[source.connection.uuid];
            group.connection   = source.connection;
            group.credentials  = source.credentials;

            auto& selection = group.libraries.emplace_back(source.libraries.front());
            selection.name  = info.name;
            paths[source.connection.uuid].push_back(path);
        }
        else {
            local.push_back(info);
        }
    }

    if(!m_pendingOperations) {
        return;
    }

    m_processing = true;
    Q_EMIT processingChanged(true);

    if(m_pendingOperations == m_removals.size()) {
        processRemovals();
        return;
    }

    for(const auto& info : local) {
        if(info.id < 0) {
            m_libraryManager->addLibrary(info.path, info.name).then(this, [this, info](int id) {
                finishOperation(info.path, id > 0 ? id : std::optional<int>{});
            });
        }
        else {
            m_libraryManager->renameLibrary(info.id, info.name).then(this, [this, info](bool saved) {
                finishOperation(info.path, saved ? std::optional<int>{info.id} : std::nullopt);
            });
        }
    }

    for(auto& [uuid, group] : groups) {
        m_libraryManager->sourceRegistry()
            ->saveSources(group.connection, std::move(group.libraries), group.credentials)
            .then(this, [this, rows = std::move(paths.at(uuid))](const std::vector<int>& ids) {
                for(size_t i{0}; i < rows.size(); ++i) {
                    finishOperation(rows[i], ids.size() == rows.size() ? std::optional<int>{ids[i]} : std::nullopt);
                }
            });
    }
}

void LibraryModel::processRemovals()
{
    for(const auto& info : std::exchange(m_removals, {})) {
        const auto source = m_libraryManager->sourceInfo(info.id);
        const bool forget = source && m_removeConnections.contains(source->connection.uuid);
        m_libraryManager->removeLibrary(info.id, forget).then(this, [this, info](bool removed) {
            finishOperation(info.path, removed ? std::optional<int>{-1} : std::nullopt);
        });
    }
}

void LibraryModel::finishOperation(const QString& path, std::optional<int> id)
{
    if(!id) {
        m_saveFailures.insert(path);
        qCWarning(LIB_MODEL) << "Library change could not be saved:" << path;
    }
    else if(const auto it = m_nodes.find(path); it != m_nodes.cend()) {
        m_pendingSources.erase(path);
        m_saveFailures.erase(path);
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
            if(path != info->path) {
                auto node  = m_nodes.extract(it);
                node.key() = info->path;
                m_nodes.insert(std::move(node));
            }
        }
    }

    invalidateData();
    if(--m_pendingOperations == 0) {
        m_processing = false;
        Q_EMIT processingChanged(false);
    }
    else if(m_pendingOperations == m_removals.size()) {
        processRemovals();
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
            return tr("Source");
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

    const auto* item = static_cast<LibraryItem*>(index.internalPointer());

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
            case 2: {
                LibraryConnectionInfo connection;
                if(const auto pending = m_pendingSources.find(item->info().path); pending != m_pendingSources.end()) {
                    connection = pending->second.connection;
                }
                else if(const auto source = m_libraryManager->sourceInfo(item->info().id)) {
                    connection = source->connection;
                }
                else {
                    return item->info().path;
                }
                const auto descriptor = m_libraryManager->sourceRegistry()->provider(connection.providerId);
                return u"%1 · %2"_s.arg(connection.name, descriptor ? descriptor->name : connection.providerId);
            }
            case 3:
                if(m_saveFailures.contains(item->info().path)) {
                    return tr("The library change could not be saved.");
                }
                if(const auto source = m_libraryManager->sourceInfo(item->info().id)) {
                    if(auto error = m_libraryManager->sourceRegistry()->sourceError(source->uuid); !error.isEmpty()) {
                        return error;
                    }
                    if(!m_libraryManager->sourceRegistry()->source(source->uuid).source) {
                        return tr("Provider unavailable");
                    }
                }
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

    const LibraryItem* item = m_root.child(row);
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

        if(auto* item = static_cast<LibraryItem*>(index.internalPointer())) {
            if(item->status() == LibraryItem::Added) {
                beginRemoveRows({}, i, i);
                m_root.removeChild(i);
                endRemoveRows();
                m_pendingSources.erase(item->info().path);
                m_saveFailures.erase(item->info().path);
                m_nodes.erase(item->info().path);
            }
            else if(item->status() != LibraryItem::Removed) {
                item->setStatus(LibraryItem::Removed);
                if(const auto source = m_libraryManager->sourceInfo(item->info().id)) {
                    const auto& connection = source->connection;
                    const auto remaining   = std::ranges::any_of(m_nodes, [&](const auto& entry) {
                        if(entry.second.status() == LibraryItem::Removed) {
                            return false;
                        }
                        if(const auto it = m_pendingSources.find(entry.first); it != m_pendingSources.end()) {
                            return it->second.connection.uuid == connection.uuid;
                        }
                        const auto other = m_libraryManager->sourceInfo(entry.second.info().id);
                        return other && other->connection.uuid == connection.uuid;
                    });
                    if(!remaining) {
                        Q_EMIT lastLibraryRemoved(connection.uuid, connection.name);
                    }
                }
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
