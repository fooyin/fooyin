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

#include "fygui_export.h"

#include <core/library/libraryinfo.h>
#include <gui/plugins/librarysourceguiplugin.h>
#include <gui/widgets/extendabletableview.h>
#include <utils/treestatusitem.h>

#include <QJsonObject>

#include <optional>
#include <set>

namespace Fooyin {
class LibraryManager;
struct ScanProgress;

class LibraryItem : public TreeStatusItem<LibraryItem>
{
public:
    LibraryItem();
    explicit LibraryItem(LibraryInfo info, LibraryItem* parent);

    [[nodiscard]] LibraryInfo info() const;
    void changeInfo(const LibraryInfo& info);

private:
    LibraryInfo m_info;
};

class FYGUI_EXPORT LibraryModel : public ExtendableTableModel
{
    Q_OBJECT

public:
    enum LibraryRole
    {
        Info = Qt::UserRole,
        ScanRequestId,
    };

    explicit LibraryModel(LibraryManager* libraryManager, QObject* parent = nullptr);

    void populate();
    void markForAddition(const LibraryInfo& info);
    [[nodiscard]] LibrarySourceSetupContext setupContext(const QString& providerId,
                                                         const LibraryInfo& library = {}) const;
    void stageSources(LibrarySourceSetupResult result, const LibraryInfo& library = {});
    void removeUnusedConnection(const QString& uuid);
    void processQueue();

    void setScanProgress(const ScanProgress& progress);
    [[nodiscard]] int scanRequestId(const LibraryInfo& library) const;

    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex& index) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    [[nodiscard]] QModelIndex index(int row, int column, const QModelIndex& parent) const override;
    [[nodiscard]] int rowCount(const QModelIndex& parent) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent) const override;

    [[nodiscard]] bool removeRows(int row, int count, const QModelIndex& parent) override;

    void addPendingRow() override;
    void removePendingRow() override;

Q_SIGNALS:
    void requestAddLibrary();
    void lastLibraryRemoved(const QString& uuid, const QString& name);
    void processingChanged(bool processing);

private:
    void processRemovals();
    void finishOperation(const QString& path, std::optional<int> id);
    void updateLibraryRow(const QString& path, const QList<int>& roles = {});

    LibraryManager* m_libraryManager;

    bool m_processing;
    size_t m_pendingOperations;
    LibraryItem m_root;
    std::unordered_map<QString, LibraryItem> m_nodes;
    std::map<QString, LibrarySourceSetupResult> m_pendingSources;
    std::set<QString> m_removeConnections;
    std::vector<LibraryInfo> m_removals;
    std::set<QString> m_saveFailures;
    std::unordered_map<int, QString> m_scanStatusText;
    std::unordered_map<int, int> m_scanRequestIds;
};
} // namespace Fooyin
