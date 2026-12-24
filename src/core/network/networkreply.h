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

#include <core/network/networkrequest.h>

#include <functional>

namespace Fooyin {
// Called on the reply’s thread. Takes care of cancellation and reply disposal.
void readNetworkReply(QNetworkReply* reply, qsizetype maxBytes, std::stop_token cancellation, std::stop_token lifetime,
                      std::function<void(Network::Response)> complete);
} // namespace Fooyin
