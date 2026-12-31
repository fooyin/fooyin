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

#include <gui/coverartworktypes.h>
#include <gui/trackdisplay.h>

#include <QObject>
#include <QString>

#include <optional>

class QJsonObject;

namespace Fooyin {
enum class BackgroundImageMode : uint8_t
{
    None = 0,
    AlbumCover,
    Custom,
    Global,
    // TODO (1.0): Move the artwork source preference into a separate BackgroundConfig member
    AlbumCoverPreferEmbedded,
    AlbumCoverPreferDirectory,
};

enum class BackgroundImagePosition : uint8_t
{
    TopLeft = 0,
    Top,
    TopRight,
    Left,
    Middle,
    Right,
    BottomLeft,
    Bottom,
    BottomRight
};

enum class BackgroundImageScaling : uint8_t
{
    ScaledAndCropped = 0,
    Scaled,
    ScaledKeepProportions,
    OriginalSize
};

struct FYGUI_EXPORT BackgroundConfig
{
    int imageMode{static_cast<int>(BackgroundImageMode::None)};
    QString customImage;
    int coverType{0};
    int scaling{static_cast<int>(BackgroundImageScaling::ScaledAndCropped)};
    int position{static_cast<int>(BackgroundImagePosition::Middle)};
    int maxSize{0};
    int blur{0};
    int opacity{40};
    int fadeDuration{0};
    TrackDisplayPreference trackPreference{TrackDisplayPreference::PlayingTrack};

    bool operator==(const BackgroundConfig& other) const = default;

    [[nodiscard]] bool usesTrackArtwork() const;
    [[nodiscard]] std::optional<ArtworkSourcePreference> coverSource() const;

    void normalise();
    void saveLayout(QJsonObject& layout) const;
    void loadLayout(const QJsonObject& layout);
};

/*!
 * Optional interface for layout widgets that support the global background.
 * Declare Q_INTERFACES(Fooyin::BackgroundConfigurable) on the widget. Changes
 * apply to this instance only and must leave saved widget defaults intact.
 */
class BackgroundConfigurable
{
public:
    virtual ~BackgroundConfigurable() = default;

    [[nodiscard]] virtual BackgroundConfig backgroundConfig() const  = 0;
    virtual void setBackgroundConfig(const BackgroundConfig& config) = 0;
};

/*!
 * Shared implementation for widgets that store their background in m_config.background.
 * Grant this specialisation friend access to the config and applyBackground().
 */
template <typename Widget>
class BackgroundConfigurableWidget : public BackgroundConfigurable
{
public:
    [[nodiscard]] BackgroundConfig backgroundConfig() const override
    {
        return static_cast<const Widget*>(this)->m_config.background;
    }

    void setBackgroundConfig(const BackgroundConfig& config) override
    {
        auto* widget                = static_cast<Widget*>(this);
        widget->m_config.background = config;
        widget->m_config.background.normalise();
        widget->applyBackground();
        Q_EMIT widget->configChanged();
    }
};
} // namespace Fooyin

Q_DECLARE_INTERFACE(Fooyin::BackgroundConfigurable, "org.fooyin.fooyin.widget.background/1.0")
