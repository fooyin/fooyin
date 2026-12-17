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

#include <core/library/librarysourceregistry.h>

#include "librarymanager.h"
#include <core/network/remotetrackregistry.h>
#include <utils/async.h>

#include <QPointer>
#include <QThread>
#include <QUuid>

#include <algorithm>
#include <map>
#include <mutex>
#include <ranges>

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
QJsonObject publicConfiguration(const LibrarySourceDescriptor& descriptor, QJsonObject configuration)
{
    for(const auto& key : descriptor.credentialKeys) {
        configuration.remove(key);
    }
    return configuration;
}
} // namespace

class LibrarySourceRegistryPrivate
{
public:
    struct Provider
    {
        LibrarySourceDescriptor descriptor;
        LibrarySourceRegistry::Factory factory;
        QPointer<QObject> plugin;
    };

    struct Instance
    {
        LibrarySourceInfo info;
        std::shared_ptr<LibrarySource> source;
        std::stop_source cancellation;
        AccountStore::Values credentials;

        void shutdown()
        {
            cancellation.request_stop();
            if(source) {
                source->shutdown();
            }
        }
    };

    explicit LibrarySourceRegistryPrivate(LibraryManager* manager_)
        : manager{manager_}
    { }

    [[nodiscard]] LibrarySourceHandle lookup(const QString& uuid, const QString& providerId = {}) const
    {
        const std::scoped_lock lock{mutex};

        const auto it = instances.find(uuid);
        if(it == instances.end() || (!providerId.isEmpty() && it->second.info.connection.providerId != providerId)) {
            return {};
        }
        return {
            .info = it->second.info, .source = it->second.source, .cancellation = it->second.cancellation.get_token()};
    }

    void renewLease(const QString& uuid)
    {
        const std::scoped_lock lock{mutex};
        if(const auto it = instances.find(uuid);
           !stopping && it != instances.end() && it->second.cancellation.stop_requested()) {
            it->second.cancellation = std::stop_source{};
        }
    }

    LibraryManager* manager;
    bool stopping{false};
    std::map<QString, Provider> providers;
    std::map<QString, Instance> instances;
    std::map<QString, QString> errors;
    mutable std::mutex mutex;
};

LibrarySourceRegistry::LibrarySourceRegistry(LibraryManager* manager)
    : p{std::make_unique<LibrarySourceRegistryPrivate>(manager)}
{
    QObject::connect(manager, &LibraryManager::sourceChangeStarted, this, [this](const QString& uuid) {
        if(const auto it = p->instances.find(uuid); it != p->instances.end()) {
            it->second.cancellation.request_stop();
        }
    });
    QObject::connect(manager, &LibraryManager::sourceChangeFinished, this,
                     [this](const QString& uuid) { p->renewLease(uuid); });
    QObject::connect(manager, &LibraryManager::libraryAdded, this, &LibrarySourceRegistry::reload);
    QObject::connect(manager, &LibraryManager::librariesChanged, this, &LibrarySourceRegistry::reload);
    QObject::connect(manager, &LibraryManager::librarySourceChanged, this, [this](const LibraryInfo& library) {
        reload();
        if(const auto info = p->manager->sourceInfo(library.id)) {
            // Renaming a source can reuse the existing instance with a new lease
            p->renewLease(info->uuid);
        }
    });
}

LibrarySourceRegistry::~LibrarySourceRegistry()
{
    shutdown();
}

bool LibrarySourceRegistry::registerProvider(QObject* plugin, LibrarySourceDescriptor descriptor, Factory factory)
{
    Q_ASSERT(QThread::currentThread() == thread());

    if(p->stopping || !plugin || descriptor.id.isEmpty() || descriptor.name.isEmpty() || !factory
       || p->providers.contains(descriptor.id)
       || !RemoteTrackRegistry::instance().registerLibraryScheme(descriptor.id)) {
        return false;
    }

    const auto id = descriptor.id;
    p->providers.emplace(id, LibrarySourceRegistryPrivate::Provider{
                                 .descriptor = std::move(descriptor), .factory = std::move(factory), .plugin = plugin});
    reload();
    Q_EMIT providersChanged();
    return true;
}

QObject* LibrarySourceRegistry::providerPlugin(const QString& id) const
{
    const auto it = p->providers.find(id);
    return it == p->providers.end() ? nullptr : it->second.plugin.data();
}

std::vector<LibrarySourceDescriptor> LibrarySourceRegistry::providers() const
{
    std::vector<LibrarySourceDescriptor> descriptors;
    for(const auto& provider : p->providers | std::views::values) {
        descriptors.push_back(provider.descriptor);
    }
    return descriptors;
}

std::optional<LibrarySourceDescriptor> LibrarySourceRegistry::provider(const QString& id) const
{
    if(const auto it = p->providers.find(id); it != p->providers.end()) {
        return it->second.descriptor;
    }
    return {};
}

std::vector<LibraryConnectionInfo> LibrarySourceRegistry::connections(const QString& providerId) const
{
    return p->manager->connections(providerId);
}

AccountStore::Values LibrarySourceRegistry::credentials(const QString& connectionUuid) const
{
    return p->manager->connectionCredentials(connectionUuid);
}

QFuture<std::vector<int>> LibrarySourceRegistry::saveSources(LibraryConnectionInfo connection,
                                                             std::vector<LibrarySourceSelection> libraries,
                                                             const AccountStore::Values& credentials)
{
    Q_ASSERT(QThread::currentThread() == thread());

    const auto descriptor = provider(connection.providerId);

    if(p->stopping || !descriptor || libraries.empty()) {
        return Utils::makeReadyFuture(std::vector<int>{});
    }

    if(connection.uuid.isEmpty()) {
        connection.uuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
    }
    if(QUuid{connection.uuid}.isNull()) {
        return Utils::makeReadyFuture(std::vector<int>{});
    }

    connection.configuration = publicConfiguration(*descriptor, connection.configuration);

    for(auto& library : libraries) {
        library.configuration = publicConfiguration(*descriptor, library.configuration);
    }

    return p->manager->saveSources(connection, libraries, credentials);
}

QFuture<int> LibrarySourceRegistry::addSource(const QString& name, const QString& providerId,
                                              const QJsonObject& configuration, const AccountStore::Values& credentials)
{
    return saveSources({.uuid = {}, .providerId = providerId, .name = name, .configuration = {}},
                       {{.name = name, .remoteId = {}, .configuration = configuration}}, credentials)
        .then([](const std::vector<int>& ids) { return ids.empty() ? -1 : ids.front(); });
}

QFuture<bool> LibrarySourceRegistry::updateSource(int libraryId, const QString& name, const QJsonObject& configuration,
                                                  const AccountStore::Values& credentials)
{
    const auto info = p->manager->sourceInfo(libraryId);
    if(!info) {
        return Utils::makeReadyFuture(false);
    }
    return saveSources(
               info->connection,
               {{.name = name, .remoteId = info->remoteId, .configuration = configuration, .libraryId = libraryId}},
               credentials)
        .then([](const std::vector<int>& ids) { return !ids.empty(); });
}

LibrarySourceHandle LibrarySourceRegistry::source(const QString& uuid) const
{
    return p->lookup(uuid);
}

LibrarySourceHandle LibrarySourceRegistry::sourceForUrl(const QUrl& url) const
{
    return isLibrarySourceUrl(url) ? p->lookup(url.host(), url.scheme()) : LibrarySourceHandle{};
}

std::optional<LibrarySourceItem> LibrarySourceRegistry::item(const QUrl& url) const
{
    auto id = librarySourceItemId(url);
    if(id.isEmpty()) {
        return {};
    }

    auto handle = p->lookup(url.host(), url.scheme());
    if(!handle.source || handle.cancellation.stop_requested()) {
        return {};
    }
    return LibrarySourceItem{
        .source = std::move(handle.source), .id = std::move(id), .cancellation = std::move(handle.cancellation)};
}

std::optional<LibrarySourceItem> LibrarySourceRegistry::item(const Track& track) const
{
    const auto& path = track.filepath();
    return path.contains("://"_L1) ? item(QUrl{path}) : std::nullopt;
}

QString LibrarySourceRegistry::sourceError(const QString& uuid) const
{
    const std::scoped_lock lock{p->mutex};
    const auto it = p->errors.find(uuid);
    return it != p->errors.end() ? it->second : QString{};
}

void LibrarySourceRegistry::setSourceError(const QString& uuid, const QString& error)
{
    Q_ASSERT(QThread::currentThread() == thread());

    {
        const std::scoped_lock lock{p->mutex};
        if(error.isEmpty()) {
            p->errors.erase(uuid);
        }
        else {
            p->errors[uuid] = error;
        }
    }
    Q_EMIT sourceErrorChanged(uuid);
}

void LibrarySourceRegistry::reload()
{
    Q_ASSERT(QThread::currentThread() == thread());

    if(p->stopping) {
        return;
    }

    std::map<QString, LibrarySourceInfo> sources;
    for(const auto& id : p->manager->allLibraries() | std::views::keys) {
        if(const auto info = p->manager->sourceInfo(id)) {
            // Stored libraries remain remote even when their plugin is disabled
            RemoteTrackRegistry::instance().registerLibraryScheme(info->connection.providerId);
            sources.emplace(info->uuid, *info);
        }
    }

    std::vector<LibrarySourceRegistryPrivate::Instance> retired;
    {
        const std::scoped_lock lock{p->mutex};
        std::erase_if(p->instances, [this, &sources, &retired](auto& entry) {
            const auto found = sources.find(entry.first);
            if(found != sources.end() && found->second.configuration == entry.second.info.configuration
               && found->second.connection == entry.second.info.connection
               && found->second.remoteId == entry.second.info.remoteId
               && entry.second.credentials == p->manager->connectionCredentials(found->second.connection.uuid)
               && entry.second.source) {
                return false;
            }
            if(found == sources.end()) {
                p->errors.erase(entry.first);
            }
            retired.push_back(std::move(entry.second));
            return true;
        });
    }

    for(auto& instance : retired) {
        instance.shutdown();
    }

    for(const auto& [uuid, info] : sources) {
        if(source(uuid).source) {
            continue;
        }

        const auto provider = p->providers.find(info.connection.providerId);
        auto credentials    = p->manager->connectionCredentials(info.connection.uuid);
        std::shared_ptr<LibrarySource> instance;
        if(provider != p->providers.end() && info.connection.configurationVersion == 1) {
            instance = provider->second.factory(info, credentials);
        }

        const std::scoped_lock lock{p->mutex};
        p->instances.emplace(uuid, LibrarySourceRegistryPrivate::Instance{.info         = info,
                                                                          .source       = std::move(instance),
                                                                          .cancellation = {},
                                                                          .credentials  = std::move(credentials)});
    }
}

void LibrarySourceRegistry::cancelOperations()
{
    if(std::exchange(p->stopping, true)) {
        return;
    }
    for(auto& instance : p->instances | std::views::values) {
        instance.shutdown();
    }
}

void LibrarySourceRegistry::shutdown()
{
    cancelOperations();

    std::map<QString, LibrarySourceRegistryPrivate::Instance> instances;
    {
        const std::scoped_lock lock{p->mutex};
        instances.swap(p->instances);
    }
    instances.clear();

    p->providers.clear();
}
} // namespace Fooyin
