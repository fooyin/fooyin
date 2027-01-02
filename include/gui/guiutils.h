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

#include "fygui_export.h"

#include <core/player/playbackqueue.h>
#include <core/track.h>
#include <gui/coverartworktypes.h>
#include <gui/theme/fytheme.h>
#include <utils/ratingsymbols.h>
#include <utils/starrating.h>

#include <QByteArray>
#include <QJsonObject>
#include <QMargins>
#include <QModelIndexList>
#include <QStyleOptionViewItem>

#include <functional>
#include <optional>
#include <ranges>

class QMenu;
class QObject;
class QMimeData;
class QLabel;
class QLayout;
class QLineEdit;
class QAbstractItemView;
class QPalette;
class QPainter;
class QPixmap;
class QStyleOption;

namespace Fooyin {
class MusicLibrary;
class SettingsManager;

namespace Gui {
//! Scales artwork to a logical size, cropping Fill according to alignment.
FYGUI_EXPORT QPixmap scaleArtworkPixmap(const QPixmap& pixmap, const QSize& size, double dpr, ArtworkScaling scaling,
                                        Qt::Alignment alignment = Qt::AlignCenter);

//! Masks the input and adds a trailing action to show or hide its contents.
FYGUI_EXPORT void setupSecretEdit(QLineEdit* edit, const QString& show, const QString& hide);

enum class FileDeletionPrompt : uint8_t
{
    MoveToTrash = 0,
    TrashFailed,
};

//! Opens a confirmation dialog and calls confirmed only if the user accepts and context is still alive.
FYGUI_EXPORT void confirmFileDeletion(QWidget* parent, QObject* context, const QStringList& paths,
                                      FileDeletionPrompt prompt, const std::function<void()>& confirmed);

//! Sets the selected content margins, preserving the other edges.
FYGUI_EXPORT void setContentsMargins(QLayout* layout, Qt::Edges edges, int margin);
FYGUI_EXPORT void setContentsMargins(QWidget* widget, Qt::Edges edges, int margin);

//! Reads Left, Top, Right and Bottom, using fallback values and clamping each margin to 0–999.
FYGUI_EXPORT QMargins marginsFromJson(const QJsonObject& object, const QMargins& fallback);
FYGUI_EXPORT QJsonObject marginsToJson(const QMargins& margins);

struct OrientationMenuLabels
{
    QString title;
    QString automatic;
    QString horizontal;
    QString vertical;
};

//! The callback receives no orientation when Automatic is selected.
FYGUI_EXPORT void addOrientationMenu(QMenu* menu, QObject* context, const OrientationMenuLabels& labels, bool automatic,
                                     Qt::Orientation orientation,
                                     const std::function<void(std::optional<Qt::Orientation>)>& orientationChanged);

FYGUI_EXPORT TrackList tracksFromMimeData(MusicLibrary* library, QByteArray data);
FYGUI_EXPORT void populateExternalTrackMimeData(const TrackList& tracks, QMimeData* mimeData);
FYGUI_EXPORT TrackList sortTracksForLibraryViewerPlaylist(SettingsManager* settings, const TrackList& tracks);
FYGUI_EXPORT TrackIds sortTrackIdsForLibraryViewerPlaylist(MusicLibrary* library, SettingsManager* settings,
                                                           const TrackIds& ids);
FYGUI_EXPORT QByteArray queueTracksToMimeData(const QueueTracks& tracks);
FYGUI_EXPORT QueueTracks queueTracksFromMimeData(MusicLibrary* library, QByteArray data);
FYGUI_EXPORT RatingStarSymbols ratingStarSymbols(const SettingsManager& settings);
FYGUI_EXPORT std::optional<RatingStarSymbols> ratingEditorSymbols(const SettingsManager& settings);
FYGUI_EXPORT QColor loveHeartColour(const SettingsManager& settings);
FYGUI_EXPORT QColor unlovedHeartColour(const SettingsManager& settings);
FYGUI_EXPORT QColor unratedStarColour(const SettingsManager& settings);
FYGUI_EXPORT RatingStarColours ratingStarColours(const SettingsManager& settings);
FYGUI_EXPORT QColor defaultPlayingRowColour();

FYGUI_EXPORT QMap<PaletteKey, QColor> coloursFromPalette();
FYGUI_EXPORT QMap<PaletteKey, QColor> coloursFromStylePalette();
FYGUI_EXPORT QMap<PaletteKey, QColor> coloursFromPalette(const QPalette& palette);

//! Returns the underlying style name through any proxy styles.
FYGUI_EXPORT QString styleName(const QStyle* style);
FYGUI_EXPORT bool styleSupportsCustomPalette(const QString& styleName);
FYGUI_EXPORT bool styleSupportsDarkMode(const QString& styleName);
FYGUI_EXPORT bool styleUsesNormalItemViewSelectionText(const QString& styleName, bool alternatingRows = false);
/*! Whether custom-painted text should use the selection colour, including native accent hover. */
FYGUI_EXPORT bool itemViewUsesSelectionText(const QStyleOptionViewItem& option);
FYGUI_EXPORT QPalette::ColorRole itemViewSelectionTextRole(const QStyleOptionViewItem& option);
/*! Text colours for backgrounds painted with native item panels rather than CE_ItemViewItem. */
FYGUI_EXPORT QStyleOptionViewItem itemViewPanelTextOption(const QStyleOptionViewItem& option);
FYGUI_EXPORT QIcon::Mode itemViewIconMode(const QStyleOptionViewItem& option);

/*! Returns the style-provided size hint for custom-painted item text. */
FYGUI_EXPORT QSize itemViewTextSizeHint(const QStyleOptionViewItem& option, const QSize& textSize);
/*! Returns the style-provided item text rectangle with spacing for leading row decorations. */
FYGUI_EXPORT QRect itemViewTextRect(const QStyleOptionViewItem& option);
FYGUI_EXPORT int itemViewTextMargin(const QWidget* widget, const QStyleOption* option = nullptr);

//! Intersects the painter’s clip with a rounded rectangle and enables antialiasing.
FYGUI_EXPORT void clipRoundedRect(QPainter& painter, const QRectF& rect, int radiusPercent);
//! Corners touching squareEdges are left square.
FYGUI_EXPORT void clipRoundedRect(QPainter& painter, const QRectF& rect, int radiusPercent, Qt::Edges squareEdges);
FYGUI_EXPORT void drawRoundedPixmap(QPainter& painter, const QRectF& maskRect, const QPointF& position,
                                    const QPixmap& pixmap, int radiusPercent);
FYGUI_EXPORT void drawRoundedPixmap(QPainter& painter, const QRect& rect, Qt::Alignment alignment,
                                    const QPixmap& pixmap, int radiusPercent);
//! Paints the style element within a rounded painter clip.
FYGUI_EXPORT void drawRoundedStylePrimitive(QPainter* painter, QStyle::PrimitiveElement element,
                                            const QStyleOption& option, const QWidget* widget, int radiusPercent);
FYGUI_EXPORT void drawRoundedStyleControl(QPainter* painter, QStyle::ControlElement element, const QStyleOption& option,
                                          const QWidget* widget, int radiusPercent);
FYGUI_EXPORT void drawRoundedStylePrimitive(QPainter* painter, QStyle::PrimitiveElement element,
                                            const QStyleOption& option, const QWidget* widget, int radiusPercent,
                                            Qt::Edges squareEdges);
FYGUI_EXPORT void drawRoundedStyleControl(QPainter* painter, QStyle::ControlElement element, const QStyleOption& option,
                                          const QWidget* widget, int radiusPercent, Qt::Edges squareEdges);

FYGUI_EXPORT void refreshItemViewPalette(QAbstractItemView* view);
FYGUI_EXPORT void refreshItemViewPalette(QAbstractItemView* view, const QPalette& palette);
FYGUI_EXPORT void updateItemViewStyle(QAbstractItemView* view);
FYGUI_EXPORT void updateItemViewStyle(QAbstractItemView* view, const QPalette& palette);

FYGUI_EXPORT QLabel* createSectionHeader(const QString& text, QWidget* parent = nullptr);

template <std::ranges::forward_range R, typename Hint, typename Setter>
    requires std::invocable<Hint, std::ranges::range_reference_t<R>>
          && std::invocable<Setter, std::ranges::range_reference_t<R>,
                            std::invoke_result_t<Hint, std::ranges::range_reference_t<R>>>
int alignColumn(R&& widgets, Hint hint, Setter setter, int minimumWidth = 0, bool excludeHidden = false)
{
    int width{minimumWidth};
    for(const auto* widget : widgets) {
        if(!excludeHidden || !widget->isHidden()) {
            width = std::max(width, std::invoke(hint, widget));
        }
    }
    for(auto* widget : widgets) {
        if(!excludeHidden || !widget->isHidden()) {
            std::invoke(setter, widget, width);
        }
    }
    return width;
}
} // namespace Gui
} // namespace Fooyin
