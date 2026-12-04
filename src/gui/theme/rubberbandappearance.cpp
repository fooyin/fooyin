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

#include "rubberbandappearance.h"

#include "appearanceutils.h"

#include <array>
#include <tuple>

using namespace Qt::StringLiterals;

namespace Fooyin {
using namespace Appearance;
std::expected<RubberBandAppearance, QString> resolveRubberBandAppearance(const QJsonObject& appearance)
{
    RubberBandAppearance resolved;
    const QString path = u"appearance.rubberBand"_s;
    const auto object  = readObject(appearance.value("rubberBand"_L1), path,
                                    {"radius"_L1, "borderWidth"_L1, "backgroundColour"_L1, "backgroundOpacity"_L1,
                                     "borderColour"_L1, "borderOpacity"_L1});
    if(!object) {
        return std::unexpected{object.error()};
    }

    for(const auto& [name, target, maximum] : std::array{std::tuple{"radius"_L1, &resolved.radius, 128},
                                                         std::tuple{"borderWidth"_L1, &resolved.borderWidth, 32}}) {
        const auto number = readNumber(*object, name, path, *target, 0, maximum);
        if(!number) {
            return std::unexpected{number.error()};
        }
        *target = *number;
    }

    const auto backgroundColour = readBrushSource(object->value("backgroundColour"_L1), path + u".backgroundColour"_s,
                                                  resolved.backgroundColour);
    if(!backgroundColour) {
        return std::unexpected{backgroundColour.error()};
    }
    resolved.backgroundColour = *backgroundColour;

    const auto borderColour
        = readColourSource(object->value("borderColour"_L1), path + u".borderColour"_s, resolved.borderColour);
    if(!borderColour) {
        return std::unexpected{borderColour.error()};
    }
    resolved.borderColour = *borderColour;

    for(const auto& [name, target] : std::array{std::pair{"backgroundOpacity"_L1, &resolved.backgroundOpacity},
                                                std::pair{"borderOpacity"_L1, &resolved.borderOpacity}}) {
        const auto opacity = readNumber(*object, name, path, *target, 0, 100);
        if(!opacity) {
            return std::unexpected{opacity.error()};
        }
        *target = *opacity;
    }

    return resolved;
}
} // namespace Fooyin
