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

#include <core/library/librarysource.h>

#include <QCoreApplication>

namespace Fooyin::Subsonic {
class SubsonicClient;

struct SubsonicScanContext
{
    std::shared_ptr<SubsonicClient> client;
    QString providerId;
    QString uuid;
    QString remoteId;
    LibrarySourceStatistics statistics;
    std::stop_token cancellation;
};

class SubsonicScan : public LibrarySourceScan
{
    Q_DECLARE_TR_FUNCTIONS(Fooyin::Subsonic::SubsonicScan)

public:
    explicit SubsonicScan(SubsonicScanContext context);
    QFuture<LibrarySourcePage> nextPage(std::stop_token token) override;

    static QFuture<LibrarySourcePage> readTracks(SubsonicScanContext context, const std::vector<QString>& ids,
                                                 std::stop_token token);

private:
    struct State;
    static QFuture<LibrarySourcePage> readPage(const std::shared_ptr<State>& state, std::stop_token token);
    static QFuture<LibrarySourcePage> readAlbumPage(const std::shared_ptr<State>& state, std::stop_token token);
    static QFuture<LibrarySourcePage> readSongPage(const std::shared_ptr<State>& state, std::stop_token token);
    static QFuture<LibrarySourcePage> readDirectoryPage(const std::shared_ptr<State>& state, std::stop_token token);

    std::shared_ptr<State> m_state;
};
} // namespace Fooyin::Subsonic
