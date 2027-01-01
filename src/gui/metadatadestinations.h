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

#include "fygui_export.h"

#include <core/engine/audioloader.h>

#include <QCoreApplication>
#include <QIcon>

#include <memory>
#include <vector>

class QMenu;

namespace Fooyin::Gui {
class FYGUI_EXPORT MetadataDestinations
{
    Q_DECLARE_TR_FUNCTIONS(Fooyin::Gui::MetadataDestinations)

public:
    MetadataDestinations() = default;
    MetadataDestinations(const AudioLoader& loader, const TrackList& tracks);

    bool operator==(const MetadataDestinations&) const = default;

    void add(MetadataEditDestination destination);

    [[nodiscard]] bool hasUnavailable() const;
    [[nodiscard]] bool hasLocalEdits() const;
    [[nodiscard]] bool mixed() const;

    [[nodiscard]] QString label() const;
    [[nodiscard]] QString toolTip() const;

    static std::shared_ptr<const MetadataDestinations> forTaggingMenu(QMenu* menu, const AudioLoader& loader,
                                                                      const TrackList& tracks);
    static QString restoreToolTip(int count, int total, const QStringList& original);
    static QIcon databaseIcon();

private:
    std::vector<MetadataEditDestination> m_destinations;
};
} // namespace Fooyin::Gui
