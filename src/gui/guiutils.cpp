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

#include <gui/guiutils.h>

#include <core/coresettings.h>
#include <core/library/musiclibrary.h>
#include <core/library/tracksort.h>
#include <gui/guiconstants.h>
#include <gui/guisettings.h>
#include <gui/iconloader.h>
#include <utils/datastream.h>
#include <utils/settings/settingsmanager.h>
#include <utils/utils.h>

#include <gui/widgets/expandedtreeview.h>

#include <QAbstractItemView>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QHeaderView>
#include <QIODevice>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QProxyStyle>
#include <QPushButton>
#include <QSet>
#include <QStyle>
#include <QTableView>
#include <QTreeView>
#include <QUrl>

#include <cmath>

using namespace Qt::StringLiterals;

namespace Fooyin::Gui {
QPixmap scaleArtworkPixmap(const QPixmap& pixmap, const QSize& size, double dpr, ArtworkScaling scaling,
                           Qt::Alignment alignment)
{
    if(pixmap.isNull() || size.isEmpty()) {
        return {};
    }

    const QSize targetSize{std::max(1, static_cast<int>(std::llround(size.width() * dpr))),
                           std::max(1, static_cast<int>(std::llround(size.height() * dpr)))};
    QPixmap scaled = pixmap.scaled(targetSize, artworkAspectRatioMode(scaling), Qt::SmoothTransformation);
    if(scaling == ArtworkScaling::Fill) {
        const QRect crop = QStyle::alignedRect(Qt::LeftToRight, alignment, targetSize, scaled.rect());
        scaled           = scaled.copy(crop);
    }
    scaled.setDevicePixelRatio(dpr);
    return scaled;
}

namespace {
void drawRoundedStyleElement(QPainter* painter, const QStyleOption& option, int radiusPercent, Qt::Edges squareEdges,
                             auto&& draw)
{
    radiusPercent = std::clamp(radiusPercent, 0, 100);
    if(radiusPercent == 0 || option.rect.isEmpty()) {
        draw(painter);
        return;
    }

    const qreal dpr = painter->device()->devicePixelRatioF();
    QPixmap layer{QSize{static_cast<int>(std::ceil(option.rect.width() * dpr)),
                        static_cast<int>(std::ceil(option.rect.height() * dpr))}};
    layer.setDevicePixelRatio(dpr);
    layer.fill(Qt::transparent);
    {
        QPainter layerPainter{&layer};
        layerPainter.setRenderHints(painter->renderHints());
        layerPainter.translate(-option.rect.topLeft());
        draw(&layerPainter);
    }

    painter->save();
    clipRoundedRect(*painter, option.rect, radiusPercent, squareEdges);
    painter->drawPixmap(option.rect.topLeft(), layer);
    painter->restore();
}

void updateContentsMargins(auto* target, Qt::Edges edges, int margin)
{
    auto margins = target->contentsMargins();
    if(edges.testFlag(Qt::LeftEdge)) {
        margins.setLeft(margin);
    }
    if(edges.testFlag(Qt::TopEdge)) {
        margins.setTop(margin);
    }
    if(edges.testFlag(Qt::RightEdge)) {
        margins.setRight(margin);
    }
    if(edges.testFlag(Qt::BottomEdge)) {
        margins.setBottom(margin);
    }
    target->setContentsMargins(margins);
}

QHeaderView* itemViewHeader(QAbstractItemView* view)
{
    if(const auto* expandedView = qobject_cast<ExpandedTreeView*>(view)) {
        return expandedView->header();
    }
    if(const auto* treeView = qobject_cast<QTreeView*>(view)) {
        return treeView->header();
    }
    return nullptr;
}
} // namespace

void setupSecretEdit(QLineEdit* edit, const QString& show, const QString& hide)
{
    edit->setEchoMode(QLineEdit::Password);
    auto* reveal
        = edit->addAction(iconFromTheme(Constants::Icons::Reveal, edit->palette()), QLineEdit::TrailingPosition);
    reveal->setCheckable(true);
    reveal->setText(show);
    QObject::connect(reveal, &QAction::toggled, edit, [edit, reveal, show, hide](bool visible) {
        edit->setEchoMode(visible ? QLineEdit::Normal : QLineEdit::Password);
        reveal->setIcon(iconFromTheme(visible ? Constants::Icons::Conceal : Constants::Icons::Reveal, edit->palette()));
        reveal->setText(visible ? hide : show);
    });
}

void confirmFileDeletion(QWidget* parent, QObject* context, const QStringList& paths, FileDeletionPrompt prompt,
                         const std::function<void()>& confirmed)
{
    if(paths.isEmpty()) {
        return;
    }

    auto* dialog = new QMessageBox(parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setTextFormat(Qt::PlainText);

    const int count      = static_cast<int>(paths.size());
    const bool permanent = prompt == FileDeletionPrompt::TrashFailed;

    if(permanent) {
        dialog->setIcon(QMessageBox::Warning);
        dialog->setWindowTitle(QCoreApplication::translate("FileDeletion", "Move to Trash Failed"));
        dialog->setText(count == 1
                            ? QCoreApplication::translate("FileDeletion",
                                                          "Could not move ‘%1’ to the trash. Delete it permanently?")
                                  .arg(paths.front())
                            : QCoreApplication::translate(
                                  "FileDeletion", "Could not move %Ln file(s) to the trash. Delete them permanently?",
                                  nullptr, count));
        dialog->setInformativeText(QCoreApplication::translate("FileDeletion", "Permanent deletion cannot be undone."));
    }
    else {
        dialog->setIcon(QMessageBox::Question);
        dialog->setWindowTitle(QCoreApplication::translate("FileDeletion", "Delete Files"));
        dialog->setText(
            count == 1 ? QCoreApplication::translate("FileDeletion", "Move ‘%1’ to the trash?").arg(paths.front())
                       : QCoreApplication::translate("FileDeletion", "Move %Ln file(s) to the trash?", nullptr, count));
    }
    if(count > 1) {
        dialog->setDetailedText(paths.join(u'\n'));
    }

    const auto* deleteButton
        = dialog->addButton(permanent ? QCoreApplication::translate("FileDeletion", "Delete Permanently")
                                      : QCoreApplication::translate("FileDeletion", "Delete"),
                            QMessageBox::DestructiveRole);
    auto* cancelButton = dialog->addButton(QMessageBox::Cancel);
    dialog->setDefaultButton(cancelButton);
    dialog->setEscapeButton(cancelButton);
    QObject::connect(deleteButton, &QPushButton::clicked, context, confirmed);
    dialog->open();
}

void setContentsMargins(QLayout* layout, Qt::Edges edges, int margin)
{
    updateContentsMargins(layout, edges, margin);
}

void setContentsMargins(QWidget* widget, Qt::Edges edges, int margin)
{
    updateContentsMargins(widget, edges, margin);
}

QMargins marginsFromJson(const QJsonObject& object, const QMargins& fallback)
{
    return {std::clamp(object.value("Left"_L1).toInt(fallback.left()), 0, 999),
            std::clamp(object.value("Top"_L1).toInt(fallback.top()), 0, 999),
            std::clamp(object.value("Right"_L1).toInt(fallback.right()), 0, 999),
            std::clamp(object.value("Bottom"_L1).toInt(fallback.bottom()), 0, 999)};
}

QJsonObject marginsToJson(const QMargins& margins)
{
    return {{"Left"_L1, margins.left()},
            {"Top"_L1, margins.top()},
            {"Right"_L1, margins.right()},
            {"Bottom"_L1, margins.bottom()}};
}

void addOrientationMenu(QMenu* menu, QObject* context, const OrientationMenuLabels& labels, bool automatic,
                        Qt::Orientation orientation,
                        const std::function<void(std::optional<Qt::Orientation>)>& orientationChanged)
{
    auto* orientationMenu = menu->addMenu(labels.title);
    auto* group           = new QActionGroup(orientationMenu);

    auto* autoAction = orientationMenu->addAction(labels.automatic);
    auto* horizontal = orientationMenu->addAction(labels.horizontal);
    auto* vertical   = orientationMenu->addAction(labels.vertical);

    for(auto* action : {autoAction, horizontal, vertical}) {
        action->setCheckable(true);
        group->addAction(action);
    }

    autoAction->setChecked(automatic);
    horizontal->setChecked(!automatic && orientation == Qt::Horizontal);
    vertical->setChecked(!automatic && orientation == Qt::Vertical);

    QObject::connect(group, &QActionGroup::triggered, context,
                     [autoAction, horizontal, orientationChanged](QAction* action) {
                         if(action == autoAction) {
                             orientationChanged({});
                         }
                         else {
                             orientationChanged(action == horizontal ? Qt::Horizontal : Qt::Vertical);
                         }
                     });
}

TrackList tracksFromMimeData(MusicLibrary* library, QByteArray data)
{
    QDataStream stream(&data, QIODevice::ReadOnly);

    TrackIds ids;
    stream >> ids;
    TrackList tracks = library->tracksForIds(ids);

    return tracks;
}

void populateExternalTrackMimeData(const TrackList& tracks, QMimeData* mimeData)
{
    if(!mimeData) {
        return;
    }

    QList<QUrl> urls;
    QStringList paths;
    QSet<QString> seenPaths;

    for(const Track& track : tracks) {
        if(!track.isValid() || track.isInArchive()) {
            continue;
        }

        const QFileInfo fileInfo{track.filepath()};
        if(!fileInfo.exists() || !fileInfo.isFile()) {
            continue;
        }

        const QString path = QDir::cleanPath(fileInfo.absoluteFilePath());
        if(path.isEmpty() || seenPaths.contains(path)) {
            continue;
        }

        seenPaths.insert(path);
        urls.push_back(QUrl::fromLocalFile(path));
        paths.push_back(path);
    }

    if(urls.empty()) {
        return;
    }

    mimeData->setUrls(urls);
    mimeData->setText(paths.join(QStringLiteral("\n")));
}

TrackList sortTracksForLibraryViewerPlaylist(SettingsManager* settings, const TrackList& tracks)
{
    if(!settings || tracks.size() < 2) {
        return tracks;
    }

    const QString sortScript = settings->value<Settings::Core::LibraryViewPlaylistSortScript>();
    if(sortScript.isEmpty()) {
        return tracks;
    }

    TrackSorter sorter;
    return sorter.calcSortTracks(sortScript, tracks);
}

TrackIds sortTrackIdsForLibraryViewerPlaylist(MusicLibrary* library, SettingsManager* settings, const TrackIds& ids)
{
    if(!library || ids.size() < 2) {
        return ids;
    }

    const TrackList sortedTracks = sortTracksForLibraryViewerPlaylist(settings, library->tracksForIds(ids));
    if(sortedTracks.size() != ids.size()) {
        return ids;
    }

    TrackIds sortedIds;
    sortedIds.reserve(sortedTracks.size());

    for(const Track& track : sortedTracks) {
        sortedIds.push_back(track.id());
    }

    return sortedIds;
}

QByteArray queueTracksToMimeData(const QueueTracks& tracks)
{
    QByteArray data;
    QDataStream stream(&data, QIODevice::WriteOnly);

    for(const auto& track : tracks) {
        stream << track.track.id();
        stream << track.playlistId;
        stream << track.entryId;
        stream << track.indexInPlaylist;
    }

    return data;
}

QueueTracks queueTracksFromMimeData(MusicLibrary* library, QByteArray data)
{
    QDataStream stream(&data, QIODevice::ReadOnly);

    QueueTracks tracks;

    while(!stream.atEnd()) {
        PlaylistTrack track;

        int id{-1};
        stream >> id;
        stream >> track.playlistId;
        stream >> track.entryId;
        stream >> track.indexInPlaylist;

        track.track = library->trackForId(id);
        tracks.push_back(track);
    }

    return tracks;
}

RatingStarSymbols ratingStarSymbols(const SettingsManager& settings)
{
    return {
        .fullStarSymbol  = settings.value<Settings::Gui::RatingFullStarSymbol>(),
        .halfStarSymbol  = settings.value<Settings::Gui::RatingHalfStarSymbol>(),
        .emptyStarSymbol = settings.value<Settings::Gui::RatingEmptyStarSymbol>(),
    };
}

std::optional<RatingStarSymbols> ratingEditorSymbols(const SettingsManager& settings)
{
    if(settings.value<Settings::Gui::UseCustomRatingSymbols>()) {
        return ratingStarSymbols(settings);
    }
    return {};
}

QColor loveHeartColour(const SettingsManager& settings)
{
    return settings.value<Settings::Gui::LoveHeartColour>().value<QColor>();
}

QColor unlovedHeartColour(const SettingsManager& settings)
{
    return settings.value<Settings::Gui::UnlovedHeartColour>().value<QColor>();
}

QColor unratedStarColour(const SettingsManager& settings)
{
    return settings.value<Settings::Gui::UnratedStarColour>().value<QColor>();
}

RatingStarColours ratingStarColours(const SettingsManager& settings)
{
    return {
        settings.value<Settings::Gui::RatingOneStarColour>().value<QColor>(),
        settings.value<Settings::Gui::RatingTwoStarColour>().value<QColor>(),
        settings.value<Settings::Gui::RatingThreeStarColour>().value<QColor>(),
        settings.value<Settings::Gui::RatingFourStarColour>().value<QColor>(),
        settings.value<Settings::Gui::RatingFiveStarColour>().value<QColor>(),
    };
}

QColor defaultPlayingRowColour()
{
    QColor colour = QApplication::palette().color(QPalette::Inactive, QPalette::Highlight);
    colour        = Utils::isDarkMode() ? colour.lighter(150) : colour.darker(150);
    colour.setAlpha(110);
    return colour;
}

QMap<PaletteKey, QColor> coloursFromPalette()
{
    return coloursFromPalette(QApplication::palette());
}

QMap<PaletteKey, QColor> coloursFromStylePalette()
{
    return coloursFromPalette(QApplication::style()->standardPalette());
}

QMap<PaletteKey, QColor> coloursFromPalette(const QPalette& palette)
{
    QMap<PaletteKey, QColor> colours;

    using P = QPalette;

    colours[PaletteKey{P::WindowText}]                   = palette.color(P::Active, P::WindowText);
    colours[PaletteKey{P::WindowText, P::Disabled}]      = palette.color(P::Disabled, P::WindowText);
    colours[PaletteKey{P::Button}]                       = palette.color(P::Active, P::Button);
    colours[PaletteKey{P::Light}]                        = palette.color(P::Active, P::Light);
    colours[PaletteKey{P::Midlight}]                     = palette.color(P::Active, P::Midlight);
    colours[PaletteKey{P::Dark}]                         = palette.color(P::Active, P::Dark);
    colours[PaletteKey{P::Mid}]                          = palette.color(P::Active, P::Mid);
    colours[PaletteKey{P::Text}]                         = palette.color(P::Active, P::Text);
    colours[PaletteKey{P::Text, P::Disabled}]            = palette.color(P::Disabled, P::Text);
    colours[PaletteKey{P::BrightText}]                   = palette.color(P::Active, P::BrightText);
    colours[PaletteKey{P::ButtonText}]                   = palette.color(P::Active, P::ButtonText);
    colours[PaletteKey{P::ButtonText, P::Disabled}]      = palette.color(P::Disabled, P::ButtonText);
    colours[PaletteKey{P::Base}]                         = palette.color(P::Active, P::Base);
    colours[PaletteKey{P::Window}]                       = palette.color(P::Active, P::Window);
    colours[PaletteKey{P::Shadow}]                       = palette.color(P::Active, P::Shadow);
    colours[PaletteKey{P::Highlight}]                    = palette.color(P::Active, P::Highlight);
    colours[PaletteKey{P::Highlight, P::Disabled}]       = palette.color(P::Disabled, P::Highlight);
    colours[PaletteKey{P::HighlightedText}]              = palette.color(P::Active, P::HighlightedText);
    colours[PaletteKey{P::HighlightedText, P::Disabled}] = palette.color(P::Disabled, P::HighlightedText);
    colours[PaletteKey{P::Link}]                         = palette.color(P::Active, P::Link);
    colours[PaletteKey{P::LinkVisited}]                  = palette.color(P::Active, P::LinkVisited);
    colours[PaletteKey{P::AlternateBase}]                = palette.color(P::Active, P::AlternateBase);
    colours[PaletteKey{P::ToolTipBase}]                  = palette.color(P::Active, P::ToolTipBase);
    colours[PaletteKey{P::ToolTipText}]                  = palette.color(P::Active, P::ToolTipText);
    colours[PaletteKey{P::PlaceholderText}]              = palette.color(P::Active, P::PlaceholderText);

    return colours;
}

QString styleName(const QStyle* style)
{
    while(const auto* proxy = qobject_cast<const QProxyStyle*>(style)) {
        style = proxy->baseStyle();
    }
    return style ? style->name() : QString{};
}

bool styleSupportsCustomPalette(const QString& styleName)
{
#ifdef Q_OS_WIN
    return styleName.compare("windows11"_L1, Qt::CaseInsensitive) != 0
        && styleName.compare("windowsvista"_L1, Qt::CaseInsensitive) != 0
        && styleName.compare("windows"_L1, Qt::CaseInsensitive) != 0;
#else
    Q_UNUSED(styleName)
    return true;
#endif
}

bool styleSupportsDarkMode(const QString& styleName)
{
#ifdef Q_OS_WIN
    return styleName.compare("windows11"_L1, Qt::CaseInsensitive) == 0
        || styleName.compare("windows"_L1, Qt::CaseInsensitive) == 0;
#else
    Q_UNUSED(styleName)
    return false;
#endif
}

bool styleUsesNormalItemViewSelectionText(const QString& styleName, bool alternatingRows)
{
    return styleName.compare("windows11"_L1, Qt::CaseInsensitive) == 0 && !alternatingRows;
}

bool itemViewUsesSelectionText(const QStyleOptionViewItem& option)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    // Windows 11 uses a subtle hover background even with alternating row colours
    return option.state.testFlag(QStyle::State_Selected);
#else
    if(option.state & QStyle::State_Selected) {
        return true;
    }

    const auto* view    = qobject_cast<const QAbstractItemView*>(option.widget);
    const QStyle* style = option.widget ? option.widget->style() : QApplication::style();
    return (option.state & QStyle::State_MouseOver) && view && view->alternatingRowColors() && style
        && styleName(style).compare("windows11"_L1, Qt::CaseInsensitive) == 0;
#endif
}

QPalette::ColorRole itemViewSelectionTextRole(const QStyleOptionViewItem& option)
{
    const QStyle* style = option.widget ? option.widget->style() : QApplication::style();
    const auto* view    = qobject_cast<const QAbstractItemView*>(option.widget);

    const auto name = styleName(style);
    // Vista uses normal text in its selection, except in tables
    if(name.compare("windowsvista"_L1, Qt::CaseInsensitive) == 0 && view && !qobject_cast<const QTableView*>(view)) {
        return QPalette::Text;
    }

    if(styleUsesNormalItemViewSelectionText(name, view && view->alternatingRowColors())
       && !(view && view->property("accent_item_selection").toBool())) {
        return QPalette::Text;
    }
    return QPalette::HighlightedText;
}

QStyleOptionViewItem itemViewPanelTextOption(const QStyleOptionViewItem& option)
{
    QStyleOptionViewItem textOption{option};
    const QStyle* style = option.widget ? option.widget->style() : QApplication::style();
    if(style && styleName(style).compare("windows11"_L1, Qt::CaseInsensitive) == 0) {
        // Windows 11 paints accent backgrounds in CE_ItemViewItem, but not in its panel primitives.
        // Keep selection and hover text on the normal palette for those panel backgrounds.
        const auto group = option.palette.currentColorGroup();
        textOption.palette.setBrush(group, QPalette::HighlightedText, option.palette.brush(group, QPalette::Text));
        textOption.state.setFlag(QStyle::State_MouseOver, false);
    }
    return textOption;
}

QIcon::Mode itemViewIconMode(const QStyleOptionViewItem& option)
{
    if(!(option.state & QStyle::State_Enabled)) {
        return QIcon::Disabled;
    }
    if(option.state & QStyle::State_Selected) {
        return QIcon::Selected;
    }
    return QIcon::Normal;
}

QSize itemViewTextSizeHint(const QStyleOptionViewItem& option, const QSize& textSize)
{
    QStyleOptionViewItem textOption{option};
    textOption.features |= QStyleOptionViewItem::HasDisplay;

    const QStyle* style = option.widget ? option.widget->style() : QApplication::style();
    QSize size          = style->sizeFromContents(QStyle::CT_ItemViewItem, &textOption, textSize, option.widget);

    const int verticalPadding
        = std::max(2, style->pixelMetric(QStyle::PM_FocusFrameHMargin, &textOption, option.widget));
    size.setHeight(std::max(size.height(), textSize.height() + (2 * verticalPadding)));
    return size;
}

QRect itemViewTextRect(const QStyleOptionViewItem& option)
{
    const QStyle* style  = option.widget ? option.widget->style() : QApplication::style();
    QRect textRect       = style->subElementRect(QStyle::SE_ItemViewItemText, &option, option.widget);
    const int textMargin = itemViewTextMargin(option.widget, &option);
    textRect.adjust(textMargin, 0, -textMargin, 0);

    return textRect;
}

int itemViewTextMargin(const QWidget* widget, const QStyleOption* option)
{
    const QStyle* style = widget ? widget->style() : QApplication::style();
    return style->pixelMetric(QStyle::PM_FocusFrameHMargin, option, widget) + 1;
}

void clipRoundedRect(QPainter& painter, const QRectF& rect, int radiusPercent)
{
    clipRoundedRect(painter, rect, radiusPercent, Qt::Edges{});
}

void clipRoundedRect(QPainter& painter, const QRectF& rect, int radiusPercent, Qt::Edges squareEdges)
{
    QPainterPath clipPath;

    const qreal radius = std::min(rect.width(), rect.height()) * std::clamp(radiusPercent, 0, 100) / 200.0;
    clipPath.addRoundedRect(rect, radius, radius);
    clipPath.setFillRule(Qt::WindingFill);

    if(squareEdges.testFlag(Qt::BottomEdge)) {
        clipPath.addRect(QRectF{rect.left(), rect.center().y(), rect.width(), rect.height() / 2});
    }
    if(squareEdges.testFlag(Qt::TopEdge)) {
        clipPath.addRect(QRectF{rect.topLeft(), QSizeF{rect.width(), rect.height() / 2}});
    }
    if(squareEdges.testFlag(Qt::RightEdge)) {
        clipPath.addRect(QRectF{rect.center().x(), rect.top(), rect.width() / 2, rect.height()});
    }
    if(squareEdges.testFlag(Qt::LeftEdge)) {
        clipPath.addRect(QRectF{rect.topLeft(), QSizeF{rect.width() / 2, rect.height()}});
    }

    painter.setRenderHint(QPainter::Antialiasing);
    painter.setClipPath(clipPath, Qt::IntersectClip);
}

void drawRoundedPixmap(QPainter& painter, const QRectF& maskRect, const QPointF& position, const QPixmap& pixmap,
                       int radiusPercent)
{
    if(pixmap.isNull() || maskRect.isEmpty()) {
        return;
    }

    painter.save();
    clipRoundedRect(painter, maskRect, radiusPercent);
    painter.drawPixmap(position, pixmap);
    painter.restore();
}

void drawRoundedPixmap(QPainter& painter, const QRect& rect, Qt::Alignment alignment, const QPixmap& pixmap,
                       int radiusPercent)
{
    if(pixmap.isNull() || rect.isEmpty()) {
        return;
    }

    const QSize pixmapSize = pixmap.deviceIndependentSize().toSize();
    const QRect pixmapRect = QStyle::alignedRect(Qt::LeftToRight, alignment, pixmapSize, rect);
    drawRoundedPixmap(painter, pixmapRect, pixmapRect.topLeft(), pixmap, radiusPercent);
}

void drawRoundedStylePrimitive(QPainter* painter, QStyle::PrimitiveElement element, const QStyleOption& option,
                               const QWidget* widget, int radiusPercent)
{
    drawRoundedStylePrimitive(painter, element, option, widget, radiusPercent, Qt::Edges{});
}

void drawRoundedStylePrimitive(QPainter* painter, QStyle::PrimitiveElement element, const QStyleOption& option,
                               const QWidget* widget, int radiusPercent, Qt::Edges squareEdges)
{
    const auto* style = widget ? widget->style() : QApplication::style();
    drawRoundedStyleElement(painter, option, radiusPercent, squareEdges,
                            [&](QPainter* target) { style->drawPrimitive(element, &option, target, widget); });
}

void drawRoundedStyleControl(QPainter* painter, QStyle::ControlElement element, const QStyleOption& option,
                             const QWidget* widget, int radiusPercent)
{
    drawRoundedStyleControl(painter, element, option, widget, radiusPercent, Qt::Edges{});
}

void drawRoundedStyleControl(QPainter* painter, QStyle::ControlElement element, const QStyleOption& option,
                             const QWidget* widget, int radiusPercent, Qt::Edges squareEdges)
{
    const auto* style = widget ? widget->style() : QApplication::style();
    drawRoundedStyleElement(painter, option, radiusPercent, squareEdges,
                            [&](QPainter* target) { style->drawControl(element, &option, target, widget); });
}

void refreshItemViewPalette(QAbstractItemView* view)
{
    refreshItemViewPalette(view, QApplication::palette());
}

void refreshItemViewPalette(QAbstractItemView* view, const QPalette& palette)
{
    if(!view) {
        return;
    }

    QPalette itemViewPalette{palette};
    if(const auto* style = view->style();
       style && styleUsesNormalItemViewSelectionText(styleName(style), view->alternatingRowColors())
       && !view->property("accent_item_selection").toBool()) {
        for(const auto group : {QPalette::Active, QPalette::Disabled, QPalette::Inactive}) {
            itemViewPalette.setBrush(group, QPalette::HighlightedText, itemViewPalette.brush(group, QPalette::Text));
        }
    }

    view->setPalette(itemViewPalette);
    if(view->viewport()) {
        view->viewport()->setPalette(itemViewPalette);
    }
    if(auto* header = itemViewHeader(view)) {
        header->setPalette(itemViewPalette);
    }
}

void updateItemViewStyle(QAbstractItemView* view)
{
    updateItemViewStyle(view, QApplication::palette());
}

void updateItemViewStyle(QAbstractItemView* view, const QPalette& palette)
{
    refreshItemViewPalette(view, palette);

    if(!view) {
        return;
    }

    view->doItemsLayout();
    if(view->viewport()) {
        view->viewport()->update();
    }
    if(auto* header = itemViewHeader(view); header && header->viewport()) {
        header->viewport()->update();
    }
}

QLabel* createSectionHeader(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);

    QFont font{label->font()};
    font.setBold(true);
    label->setFont(font);

    return label;
}

} // namespace Fooyin::Gui
