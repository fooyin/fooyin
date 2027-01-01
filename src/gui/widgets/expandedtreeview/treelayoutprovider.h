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

#include <QModelIndex>

#include <vector>

namespace Fooyin {
class TreeLayoutProvider
{
public:
    virtual ~TreeLayoutProvider() = default;

    struct RowRange
    {
        QModelIndex index;
        int first{0};
        int parent{-1};
        int level{0};
        int descendants{0};
        int heightKey{0};
        int count{0};
    };

    struct RangeStart
    {
        QModelIndex parent;
        int row{0};
        int position{0};
        int parentPosition{-1};
    };

    // Fully expanded, depth-first rows. Each range is one branch or consecutive
    // sibling leaves sharing a height key. An empty result requests normal layout.
    [[nodiscard]] virtual std::vector<RowRange> treeRowRanges(int heightRole, const RangeStart& start) const = 0;
};
} // namespace Fooyin
