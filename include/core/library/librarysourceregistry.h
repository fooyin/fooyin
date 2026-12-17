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

#include "fycore_export.h"

#include <core/accountstore.h>
#include <core/library/librarysource.h>

#include <QObject>

#include <functional>
#include <optional>

namespace Fooyin {
class LibraryManager;
class LibrarySourceRegistryPrivate;

class FYCORE_EXPORT LibrarySourceRegistry : public QObject
{
    Q_OBJECT

public:
    using Factory
        = std::function<std::shared_ptr<LibrarySource>(const LibrarySourceInfo&, const AccountStore::Values&)>;

    explicit LibrarySourceRegistry(LibraryManager* manager);
    ~LibrarySourceRegistry() override;

    //! Registration and configuration methods belong to the owning thread.
    //! The GUI uses the plugin object to discover the provider’s setup interface.
    bool registerProvider(QObject* plugin, LibrarySourceDescriptor descriptor, Factory factory);

    [[nodiscard]] QObject* providerPlugin(const QString& id) const;
    [[nodiscard]] std::vector<LibrarySourceDescriptor> providers() const;
    [[nodiscard]] std::optional<LibrarySourceDescriptor> provider(const QString& id) const;
    [[nodiscard]] std::vector<LibraryConnectionInfo> connections(const QString& providerId) const;
    [[nodiscard]] AccountStore::Values credentials(const QString& connectionUuid) const;

    //! Atomically add or edit libraries belonging to one connection. IDs follow the input order.
    QFuture<std::vector<int>> saveSources(LibraryConnectionInfo connection,
                                          std::vector<LibrarySourceSelection> libraries,
                                          const AccountStore::Values& credentials);
    QFuture<int> addSource(const QString& name, const QString& providerId, const QJsonObject& configuration,
                           const AccountStore::Values& credentials);
    QFuture<bool> updateSource(int libraryId, const QString& name, const QJsonObject& configuration,
                               const AccountStore::Values& credentials);

    //! Thread-safe lookup. An unavailable provider returns an empty source in its lease.
    [[nodiscard]] LibrarySourceHandle source(const QString& uuid) const;
    [[nodiscard]] LibrarySourceHandle sourceForUrl(const QUrl& url) const;
    //! Thread-safe item lookup. Library roots and unavailable or cancelled sources return no item.
    [[nodiscard]] std::optional<LibrarySourceItem> item(const QUrl& url) const;
    [[nodiscard]] std::optional<LibrarySourceItem> item(const Track& track) const;

    [[nodiscard]] QString sourceError(const QString& uuid) const;
    void setSourceError(const QString& uuid, const QString& error);

    void reload();
    //! Invalidate leases before joining workers, retaining source ownership on this thread.
    void cancelOperations();
    //! Release instances and factories before unloading plugin modules.
    void shutdown();

Q_SIGNALS:
    void providersChanged();
    void sourceErrorChanged(const QString& uuid);

private:
    std::unique_ptr<LibrarySourceRegistryPrivate> p;
};
} // namespace Fooyin
