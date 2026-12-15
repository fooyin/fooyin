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

#include "filterfwd.h"

#include <utils/itemregistry.h>

namespace Fooyin {
class SettingsManager;

namespace Filters {
class FYGUI_EXPORT FilterColumnRegistry : public ItemRegistry<FilterColumn>
{
    Q_OBJECT

public:
    static constexpr int AlbumArtist = 1;
    static constexpr int Album       = 3;

    explicit FilterColumnRegistry(SettingsManager* settings, QObject* parent = nullptr);

Q_SIGNALS:
    void columnChanged(const Fooyin::Filters::FilterColumn& field);

protected:
    void loadDefaults() override;
};
} // namespace Filters
} // namespace Fooyin
