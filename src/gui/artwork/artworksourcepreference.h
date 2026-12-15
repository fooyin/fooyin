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

#include <gui/coverartworktypes.h>

#include <QComboBox>
#include <QCoreApplication>

#include <optional>

namespace Fooyin {
constexpr int artworkSourceValue(std::optional<ArtworkSourcePreference> source)
{
    return source ? static_cast<int>(*source) : -1;
}

constexpr std::optional<ArtworkSourcePreference> artworkSourceFromInt(int value)
{
    if(value == static_cast<int>(ArtworkSourcePreference::PreferEmbedded)
       || value == static_cast<int>(ArtworkSourcePreference::PreferDirectory)) {
        return static_cast<ArtworkSourcePreference>(value);
    }
    return {};
}

inline QComboBox* createArtworkSourceCombo(QWidget* parent)
{
    auto* combo = new QComboBox(parent);

    combo->setToolTip(
        QCoreApplication::translate("ArtworkSourcePreference", "Choose where to look for local artwork first"));

    const auto addSource
        = [combo](const QString& label, std::optional<ArtworkSourcePreference> source, const QString& tooltip) {
              combo->addItem(label, artworkSourceValue(source));
              combo->setItemData(combo->count() - 1, tooltip, Qt::ToolTipRole);
          };

    addSource(
        QCoreApplication::translate("ArtworkSourcePreference", "Default"), std::nullopt,
        QCoreApplication::translate("ArtworkSourcePreference", "Use the global preference set in Interface → Artwork"));
    addSource(
        QCoreApplication::translate("ArtworkSourcePreference", "Prefer embedded artwork"),
        ArtworkSourcePreference::PreferEmbedded,
        QCoreApplication::translate("ArtworkSourcePreference",
                                    "Use artwork embedded in the track. If none is available, look in the directory."));
    addSource(QCoreApplication::translate("ArtworkSourcePreference", "Prefer directory artwork"),
              ArtworkSourcePreference::PreferDirectory,
              QCoreApplication::translate(
                  "ArtworkSourcePreference",
                  "Look for artwork in the directory. If none is available, use artwork embedded in the track."));

    return combo;
}
} // namespace Fooyin
