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

#include "jellyfinclient.h"

#include <unordered_set>

namespace Fooyin::Jellyfin {
class JellyfinScan : public LibrarySourceScan
{
public:
    JellyfinScan(std::shared_ptr<JellyfinClient> client, QString uuid, QString folder, bool importStats);

    QFuture<LibrarySourcePage> nextPage(std::stop_token token) override;

    static QFuture<LibrarySourcePage> readTracks(const std::shared_ptr<JellyfinClient>& client, const QString& uuid,
                                                 const std::vector<QString>& ids, std::stop_token token,
                                                 bool importStats);

private:
    struct Progress
    {
        qsizetype offset{0};
        int total{-1};
        bool stable{true};
        std::unordered_set<QString> seen;
    };

    std::shared_ptr<JellyfinClient> m_client;
    QString m_uuid;
    QString m_folder;
    bool m_importStats;
    std::shared_ptr<Progress> m_progress;
};
} // namespace Fooyin::Jellyfin
