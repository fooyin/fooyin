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

#include "remotetrackregistry.h"

#include "core/library/librarysourceutils.h"
#include <core/library/librarysourceregistry.h>

#include <algorithm>
#include <mutex>
#include <ranges>
#include <set>
#include <vector>

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
bool validScheme(const QString& scheme)
{
    QUrl url;
    url.setScheme(scheme);
    return scheme.size() > 1 && url.scheme() == scheme && scheme != "http"_L1 && scheme != "https"_L1
        && scheme != "file"_L1 && scheme != "unpack"_L1;
}
} // namespace

struct RemoteTrackRegistry::Registration
{
    explicit Registration(RemoteTrackProvider* instance)
        : provider{instance}
    { }

    std::shared_mutex dispatch;
    RemoteTrackProvider* provider;
    std::stop_source cancellation;
};

RemoteTrackRegistry& RemoteTrackRegistry::instance()
{
    static RemoteTrackRegistry registry;
    return registry;
}

bool RemoteTrackRegistry::registerLibraryScheme(const QString& scheme)
{
    if(!validScheme(scheme)) {
        return false;
    }
    const std::unique_lock lock{m_mutex};
    return m_schemes.try_emplace(scheme, Scheme{.kind = Kind::Library}).first->second.kind == Kind::Library;
}

bool RemoteTrackRegistry::registerProvider(RemoteTrackProvider* provider)
{
    if(!provider) {
        return false;
    }

    std::set<QString> schemes;
    for(const auto& scheme : provider->schemes()) {
        const auto key = scheme.toLower();
        if(!validScheme(key) || !schemes.insert(key).second) {
            return false;
        }
    }
    if(schemes.empty()) {
        return false;
    }

    const std::unique_lock lock{m_mutex};
    for(const auto& scheme : schemes) {
        if(m_schemes.contains(scheme)) {
            return false;
        }
    }

    const auto registration = std::make_shared<Registration>(provider);
    for(const auto& scheme : schemes) {
        m_schemes.emplace(scheme, Scheme{.kind = Kind::Provider, .registration = registration});
    }
    return true;
}

bool RemoteTrackRegistry::isLibraryUrl(const QUrl& url) const
{
    return lookup(url).kind == Kind::Library;
}

bool RemoteTrackRegistry::isRemoteFile(const QUrl& url) const
{
    return lookup(url).kind != Kind::Unknown;
}

RemoteTrackRegistry::MediaResolver RemoteTrackRegistry::mediaResolver(const QUrl& url,
                                                                      LibrarySourceRegistry* registry) const
{
    const auto scheme = lookup(url);
    if(scheme.kind == Kind::Unknown) {
        return {};
    }

    const auto& remote = scheme.registration;
    LibrarySourceItem item;
    if(scheme.kind == Kind::Library && registry) {
        item = registry->item(url).value_or(LibrarySourceItem{});
    }

    const auto cancellation = remote ? remote->cancellation.get_token() : item.cancellation;
    auto resolve            = [url, remote, source = std::weak_ptr{item.source}, id = std::move(item.id),
                               cancellation](std::stop_token worker, std::chrono::milliseconds timeout) -> RemoteMedia {
        const LibrarySourceCancellation stop{worker, cancellation};
        const auto token = stop.token();
        if(token.stop_requested()) {
            return {};
        }

        QFuture<RemoteMedia> future;
        if(const auto library = source.lock()) {
            future = library->resolveMedia(id, token);
        }
        else if(remote) {
            // Only protect the non-blocking dispatch
            const std::shared_lock lock{remote->dispatch};
            if(!remote->provider || token.stop_requested()) {
                return {};
            }
            future = remote->provider->resolveMedia(url, token);
        }
        else {
            return {};
        }

        auto media = waitForLibrarySource(future, token, timeout);
        if(!media || token.stop_requested() || !media->error.isEmpty() || !media->url.isValid()
           || media->url.host().isEmpty() || (media->url.scheme() != "http"_L1 && media->url.scheme() != "https"_L1)) {
            return {};
        }
        return std::move(*media);
    };
    return {.resolve = std::move(resolve), .cancellation = cancellation};
}

void RemoteTrackRegistry::cancelOperations()
{
    std::vector<std::stop_source> cancellations;
    {
        const std::shared_lock lock{m_mutex};
        for(const auto& scheme : m_schemes | std::views::values) {
            if(scheme.registration) {
                cancellations.push_back(scheme.registration->cancellation);
            }
        }
    }
    for(auto& cancellation : cancellations) {
        cancellation.request_stop();
    }
}

void RemoteTrackRegistry::shutdown()
{
    SchemeMap retired;
    {
        const std::unique_lock lock{m_mutex};
        retired.swap(m_schemes);
    }
    for(const auto& scheme : retired | std::views::values) {
        if(const auto& registration = scheme.registration) {
            registration->cancellation.request_stop();
            const std::unique_lock lock{registration->dispatch};
            registration->provider = nullptr;
        }
    }
}

RemoteTrackRegistry::Scheme RemoteTrackRegistry::lookup(const QUrl& url) const
{
    if(!url.isValid()) {
        return {};
    }

    const std::shared_lock lock{m_mutex};
    const auto it = m_schemes.find(url.scheme());
    if(it == m_schemes.end()) {
        return {};
    }

    if(it->second.kind == Kind::Library
       && (url.host().isEmpty() || !url.userInfo().isEmpty() || url.port() != -1 || url.hasQuery()
           || url.hasFragment())) {
        return {};
    }
    return it->second;
}
} // namespace Fooyin
