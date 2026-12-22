/*
 * Fooyin
 * Copyright © 2024, Luke Taylor <luket@pm.me>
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

#include "lastfmservice.h"

namespace Fooyin::Scrobbler {
class LibreFmService : public LastFmService
{
public:
    using LastFmService::LastFmService;

    [[nodiscard]] QUrl url() const override;
    [[nodiscard]] QUrl authUrl() const override;
    [[nodiscard]] bool supportsLoved() const override;
    [[nodiscard]] bool supportsTrackStatsSync() const override;
    [[nodiscard]] bool supportsPlayCountSync() const override;

protected:
    [[nodiscard]] QString apiKey() const override;
    [[nodiscard]] QString apiSecret() const override;
};
} // namespace Fooyin::Scrobbler
