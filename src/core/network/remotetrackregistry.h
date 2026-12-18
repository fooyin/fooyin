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

#include <core/network/remotestreamdevice.h>
#include <core/plugins/remotetrackprovider.h>

#include <map>
#include <memory>
#include <shared_mutex>

namespace Fooyin {
class LibrarySourceRegistry;

// Track classification is shared by the loader, library workers and standalone tracks.
class FYCORE_EXPORT RemoteTrackRegistry
{
public:
    static RemoteTrackRegistry& instance();

    bool registerLibraryScheme(const QString& scheme);
    bool registerProvider(RemoteTrackProvider* provider);

    [[nodiscard]] bool isLibraryUrl(const QUrl& url) const;
    [[nodiscard]] bool isRemoteFile(const QUrl& url) const;

    struct MediaResolver
    {
        RemoteMediaControl::Resolver resolve;
        std::stop_token cancellation;
    };
    [[nodiscard]] MediaResolver mediaResolver(const QUrl& url, LibrarySourceRegistry* registry) const;

    void cancelOperations();
    void shutdown();

private:
    RemoteTrackRegistry() = default;

    enum class Kind : uint8_t
    {
        Unknown = 0,
        Library,
        Provider
    };

    struct Registration;

    struct Scheme
    {
        Kind kind{Kind::Unknown};
        std::shared_ptr<Registration> registration{};
    };

    [[nodiscard]] Scheme lookup(const QUrl& url) const;

    mutable std::shared_mutex m_mutex;
    using SchemeMap = std::map<QString, Scheme>;
    SchemeMap m_schemes;
};
} // namespace Fooyin
