/*
 * Fooyin
 * Copyright © 2022, Luke Taylor <luket@pm.me>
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

#include "playlistwidget.h"

#include "contextmenuids.h"
#include "guistyleutils.h"
#include "internalguisettings.h"
#include "playlist/presetregistry.h"
#include "playlistcolumnregistry.h"
#include "playlistconfigdialog.h"
#include "playlistcontroller.h"
#include "playlistdelegate.h"
#include "playlistsearchcontroller.h"
#include "playlistview.h"
#include "playlistwidgetsession.h"
#include "sortactionhandler.h"

#include <core/application.h>
#include <core/constants.h>
#include <core/coresettings.h>
#include <core/engine/enginehelpers.h>
#include <core/engine/input/ratingtagpolicy.h>
#include <core/library/musiclibrary.h>
#include <core/library/tracksort.h>
#include <core/player/playercontroller.h>
#include <core/playlist/playlisthandler.h>
#include <core/track.h>
#include <gui/contextmenuutils.h>
#include <gui/coverprovider.h>
#include <gui/guiconstants.h>
#include <gui/guisettings.h>
#include <gui/guistyleprovider.h>
#include <gui/guiutils.h>
#include <gui/iconloader.h>
#include <gui/playlist/playlistinteractor.h>
#include <gui/trackselectioncontroller.h>
#include <gui/widgets/autoheaderview.h>
#include <gui/widgets/backgroundimagesource.h>
#include <gui/widgets/elapsedprogressdialog.h>
#include <utils/actions/actioncontainer.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/async.h>
#include <utils/modelutils.h>
#include <utils/settings/settingsdialogcontroller.h>
#include <utils/signalthrottler.h>
#include <utils/tooltipfilter.h>
#include <utils/utils.h>

#include <QAbstractItemModel>
#include <QActionGroup>
#include <QByteArray>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QItemSelection>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QPixmap>
#include <QPushButton>
#include <QScrollBar>
#include <QSortFilterProxyModel>
#include <QStringList>
#include <QVBoxLayout>

#include <map>
#include <set>
#include <utility>

using namespace std::chrono_literals;
using namespace Qt::StringLiterals;

constexpr auto PlaylistLayoutVersion         = 1;
constexpr auto PlayingColumnId               = 8;
constexpr auto HeaderKey                     = "PlaylistWidget/Header"_L1;
constexpr auto ScrollBarKey                  = "PlaylistWidget/Scrollbar"_L1;
constexpr auto AlternatingColoursKey         = "PlaylistWidget/AlternatingColours"_L1;
constexpr auto ImagePaddingKey               = "PlaylistWidget/ImagePadding"_L1;
constexpr auto ImagePaddingTopKey            = "PlaylistWidget/ImagePaddingTop"_L1;
constexpr auto ArtworkCornerRadiusKey        = "PlaylistWidget/ArtworkCornerRadius"_L1;
constexpr auto BackgroundImageKey            = "PlaylistWidget/BackgroundImage"_L1;
constexpr auto BackgroundCustomImageKey      = "PlaylistWidget/BackgroundCustomImage"_L1;
constexpr auto BackgroundCoverTypeKey        = "PlaylistWidget/BackgroundCoverType"_L1;
constexpr auto BackgroundScalingKey          = "PlaylistWidget/BackgroundScaling"_L1;
constexpr auto BackgroundPositionKey         = "PlaylistWidget/BackgroundPosition"_L1;
constexpr auto BackgroundMaxSizeKey          = "PlaylistWidget/BackgroundMaxSize"_L1;
constexpr auto BackgroundBlurKey             = "PlaylistWidget/BackgroundBlur"_L1;
constexpr auto BackgroundOpacityKey          = "PlaylistWidget/BackgroundOpacity"_L1;
constexpr auto BackgroundFadeDurationKey     = "PlaylistWidget/BackgroundFadeDuration"_L1;
constexpr auto BackgroundTrackPreferenceKey  = "PlaylistWidget/BackgroundTrackPreference"_L1;
constexpr auto BackgroundShowStoppedTrackKey = "PlaylistWidget/BackgroundShowStoppedTrack"_L1;
constexpr auto DoubleClickKey                = "PlaylistWidget/DoubleClickBehaviour"_L1;
constexpr auto MiddleClickKey                = "PlaylistWidget/MiddleClickBehaviour"_L1;
constexpr auto StartPlaybackOnSendKey        = "PlaylistWidget/StartPlaybackOnSend"_L1;

namespace Fooyin {
using namespace Settings::Gui::Internal;

namespace {
qsizetype selectedRowCount(const QAbstractItemView* view)
{
    if(!view || !view->selectionModel()) {
        return 0;
    }

    qsizetype count{0};
    const QItemSelection selection = view->selectionModel()->selection();

    for(const QItemSelectionRange& range : selection) {
        if(range.isValid() && range.left() <= 0 && range.right() >= 0) {
            count += range.bottom() - range.top() + 1;
        }
    }

    return count;
}
} // namespace

PlaylistWidget* PlaylistWidget::createMainPlaylist(ActionManager* actionManager, PlaylistInteractor* playlistInteractor,
                                                   TrackSelectionController* selectionController,
                                                   CoverProvider* coverProvider, Application* core,
                                                   GuiStyleProvider* styleProvider, QWidget* parent)
{
    return new PlaylistWidget(actionManager, playlistInteractor, coverProvider, core, styleProvider,
                              selectionController, PlaylistWidgetSession::createEditable(), parent);
}

PlaylistWidget* PlaylistWidget::createDetachedPlaylistSearch(ActionManager* actionManager,
                                                             PlaylistInteractor* playlistInteractor,
                                                             TrackSelectionController* selectionController,
                                                             CoverProvider* coverProvider, Application* core,
                                                             GuiStyleProvider* styleProvider, QWidget* parent)
{
    return new PlaylistWidget(actionManager, playlistInteractor, coverProvider, core, styleProvider,
                              selectionController, PlaylistWidgetSession::createDetachedPlaylist(), parent);
}

PlaylistWidget* PlaylistWidget::createDetachedLibrarySearch(ActionManager* actionManager,
                                                            PlaylistInteractor* playlistInteractor,
                                                            TrackSelectionController* selectionController,
                                                            CoverProvider* coverProvider, Application* core,
                                                            GuiStyleProvider* styleProvider, QWidget* parent)
{
    return new PlaylistWidget(actionManager, playlistInteractor, coverProvider, core, styleProvider,
                              selectionController, PlaylistWidgetSession::createDetachedLibrary(), parent);
}

PlaylistWidget* PlaylistWidget::createDetachedTracks(ActionManager* actionManager,
                                                     PlaylistInteractor* playlistInteractor,
                                                     TrackSelectionController* selectionController,
                                                     CoverProvider* coverProvider, Application* core,
                                                     GuiStyleProvider* styleProvider, const TrackList& tracks,
                                                     QWidget* parent)
{
    auto* widget = new PlaylistWidget(actionManager, playlistInteractor, coverProvider, core, styleProvider,
                                      selectionController, PlaylistWidgetSession::createDetachedTracks(tracks), parent);
    if(const auto presets = widget->m_presetRegistry->items(); !presets.empty()) {
        widget->m_layoutState.currentPreset = presets.front();
    }
    return widget;
}

PlaylistWidget* PlaylistWidget::createPreview(ActionManager* actionManager, PlaylistInteractor* playlistInteractor,
                                              TrackSelectionController* selectionController,
                                              CoverProvider* coverProvider, Application* core,
                                              GuiStyleProvider* styleProvider, QWidget* parent)
{
    auto* widget = new PlaylistWidget(actionManager, playlistInteractor, coverProvider, core, styleProvider,
                                      selectionController, PlaylistWidgetSession::createPreview({}), parent);
    if(const auto presets = widget->m_presetRegistry->items(); !presets.empty()) {
        widget->m_layoutState.currentPreset = presets.front();
    }
    widget->m_playlistView->setDragDropMode(QAbstractItemView::NoDragDrop);
    widget->m_playlistView->setDragEnabled(false);
    widget->m_playlistView->setSelectionMode(QAbstractItemView::NoSelection);
    widget->m_playlistView->setFocusPolicy(Qt::NoFocus);
    widget->m_playlistView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    widget->m_playlistView->setTrackStatsEditable(false);
    return widget;
}

PlaylistWidget* PlaylistWidget::createConfigurablePreview(ActionManager* actionManager,
                                                          PlaylistInteractor* playlistInteractor,
                                                          TrackSelectionController* selectionController,
                                                          CoverProvider* coverProvider, Application* core,
                                                          GuiStyleProvider* styleProvider, QWidget* parent)
{
    auto* widget = createPreview(actionManager, playlistInteractor, selectionController, coverProvider, core,
                                 styleProvider, parent);
    widget->m_configurablePreview = true;
    widget->m_playlistView->setFocusPolicy(Qt::StrongFocus);
    return widget;
}

PlaylistWidget::~PlaylistWidget()
{
    QObject::disconnect(m_selectionController, &TrackSelectionController::displaySelectionChanged, this, nullptr);

    PlaylistWidget::resetSort();
    if(auto* playlist = m_playlistController->currentPlaylist(); remembersLayout(playlist)) {
        saveRememberedLayout(playlist);
    }
    m_session->destroy(sessionHost());
}

PlaylistView* PlaylistWidget::view() const
{
    return m_playlistView;
}

PlaylistModel* PlaylistWidget::model() const
{
    return m_model;
}

int PlaylistWidget::trackCount() const
{
    return m_session->renderedTrackCount(m_playlistController);
}

void PlaylistWidget::setHeaderText(QString text)
{
    m_model->setHeaderText(std::move(text));
}

void PlaylistWidget::setTracks(const TrackList& tracks)
{
    if(m_session->replaceTracks(sessionHost(), tracks)) {
        m_playlistView->scrollToTop();
    }
}

void PlaylistWidget::startPlayback()
{
    if(m_selectionController->hasTracks()) {
        m_session->startPlayback(sessionHost());
    }
}

QString PlaylistWidget::name() const
{
    return tr("Playlist");
}

QString PlaylistWidget::layoutName() const
{
    return u"Playlist"_s;
}

void PlaylistWidget::saveLayoutData(QJsonObject& layout)
{
    resetSort();

    if(auto* playlist = m_playlistController->currentPlaylist(); remembersLayout(playlist)) {
        saveRememberedLayout(playlist);
    }
    else {
        m_defaultLayoutState = captureLayoutState();
    }

    const auto& state       = m_defaultLayoutState.currentPreset.isValid() ? m_defaultLayoutState : m_layoutState;
    layout["Preset"_L1]     = state.currentPreset.id;
    layout["SingleMode"_L1] = state.singleMode;
    layout["CustomColumns"_L1]
        = state.currentPreset.columnLayout && columnLayoutForState(state) != state.currentPreset.columnLayout.value();

    if(!state.columns.empty()) {
        QStringList columns;

        for(int i{0}; const auto& column : state.columns) {
            const auto alignment = std::cmp_less(i, state.columnAlignments.size())
                                     ? state.columnAlignments.at(static_cast<size_t>(i))
                                     : Qt::AlignLeft;
            ++i;
            QString colStr = QString::number(column.id);

            if(alignment != Qt::AlignLeft) {
                colStr += ":"_L1 + QString::number(alignment.toInt());
            }

            columns.push_back(colStr);
        }

        layout["Columns"_L1] = columns.join(u"|"_s);
    }

    if(!state.headerState.isEmpty()) {
        const QByteArray headerState = qCompress(state.headerState, 9);
        layout["HeaderState"_L1]     = QString::fromUtf8(headerState.toBase64());
    }

    saveConfigToLayout(m_config, layout);
}

void PlaylistWidget::loadLayoutData(const QJsonObject& layout)
{
    applyConfig(configFromLayout(layout));

    bool removedUnavailableColumn{false};

    if(layout.contains("Preset"_L1)) {
        const int presetId = layout.value("Preset"_L1).toInt();
        if(const auto preset = m_presetRegistry->itemById(presetId)) {
            m_layoutState.currentPreset = preset.value();
            if(m_session->capabilities().editablePlaylist) {
                m_settings->fileSet(PlaylistCurrentPreset, presetId);
            }
        }
    }

    m_layoutState.singleMode = layout.value("SingleMode"_L1).toBool(m_layoutState.singleMode);

    if(layout.contains("Columns"_L1)) {
        m_layoutState.columns.clear();
        m_layoutState.columnAlignments.clear();

        const QString columnData    = layout.value("Columns"_L1).toString();
        const QStringList columnIds = columnData.split(u'|');
        for(const auto& columnId : columnIds) {
            const auto column = columnId.split(u':');

            const auto columnItem = m_columnRegistry->itemById(column.at(0).toInt());
            if(columnItem && columnAvailable(columnItem.value())) {
                const int index = static_cast<int>(m_layoutState.columns.size());
                m_layoutState.columns.push_back(columnItem.value());

                if(column.size() > 1) {
                    const auto alignment = static_cast<Qt::Alignment>(column.at(1).toInt());
                    m_layoutState.columnAlignments.push_back(alignment);
                    m_model->changeColumnAlignment(index, alignment);
                }
                else {
                    m_layoutState.columnAlignments.emplace_back(Qt::AlignLeft);
                    m_model->changeColumnAlignment(index, Qt::AlignLeft);
                }
            }
            else if(columnItem) {
                removedUnavailableColumn = true;
            }
        }
    }

    if(!removedUnavailableColumn && layout.contains("HeaderState"_L1)) {
        const auto headerState = layout.value("HeaderState"_L1).toString().toUtf8();

        if(!headerState.isEmpty() && headerState.isValidUtf8()) {
            const auto state          = QByteArray::fromBase64(headerState);
            m_layoutState.headerState = qUncompress(state);
        }
    }

    if(removedUnavailableColumn) {
        m_layoutState.headerState.clear();
    }
    if(m_layoutState.currentPreset.columnLayout && !layout.value("CustomColumns"_L1).toBool(true)) {
        applyColumnLayout(m_layoutState, m_layoutState.currentPreset.columnLayout.value());
    }
    updateSpans();
}

void PlaylistWidget::finalise()
{
    setupConnections();
    if(!m_session->capabilities().preview) {
        setupActions();
    }

    if(!layoutState().currentPreset.isValid()) {
        if(const auto preset = m_presetRegistry->itemById(m_settings->fileValue(PlaylistCurrentPreset).toInt())) {
            changePreset(preset.value());
        }
    }

    m_defaultLayoutState = m_layoutState;
    changePlaylistLayout(nullptr, m_playlistController->currentPlaylist());

    m_header->setSectionsClickable(!m_session->capabilities().preview && !layoutState().singleMode);
    m_header->setSortIndicatorShown(!m_session->capabilities().preview && !layoutState().singleMode);

    if(!layoutState().singleMode) {
        setSingleMode(false);
    }
    else if(m_session->restoreCurrentPlaylistOnFinalise() && m_playlistController->currentPlaylist()) {
        m_session->changePlaylist(sessionHost(), nullptr, m_playlistController->currentPlaylist());
    }

    m_session->finalise(sessionHost());
}

void PlaylistWidget::setConfigDialogTitle(QString title)
{
    m_configDialogTitle = std::move(title);
}

void PlaylistWidget::openConfigDialog(const QString& title)
{
    showConfigDialog(new PlaylistConfigDialog(this, title, m_session->capabilities().preview, this), Qt::NonModal);
}

PlaylistWidget::ConfigData PlaylistWidget::factoryConfig() const
{
    return {};
}

PlaylistWidget::ConfigData PlaylistWidget::defaultConfig() const
{
    auto config{factoryConfig()};
    config.showHeader           = m_settings->fileValue(HeaderKey, config.showHeader).toBool();
    config.showScrollBar        = m_settings->fileValue(ScrollBarKey, config.showScrollBar).toBool();
    config.alternatingRows      = m_settings->fileValue(AlternatingColoursKey, config.alternatingRows).toBool();
    config.imagePadding         = m_settings->fileValue(ImagePaddingKey, config.imagePadding).toInt();
    config.imagePaddingTop      = m_settings->fileValue(ImagePaddingTopKey, config.imagePaddingTop).toInt();
    config.artworkCornerRadius  = m_settings->fileValue(ArtworkCornerRadiusKey, config.artworkCornerRadius).toInt();
    config.background.imageMode = m_settings->fileValue(BackgroundImageKey, config.background.imageMode).toInt();
    config.background.customImage
        = m_settings->fileValue(BackgroundCustomImageKey, config.background.customImage).toString();
    config.background.coverType = m_settings->fileValue(BackgroundCoverTypeKey, config.background.coverType).toInt();
    config.background.scaling   = m_settings->fileValue(BackgroundScalingKey, config.background.scaling).toInt();
    config.background.position  = m_settings->fileValue(BackgroundPositionKey, config.background.position).toInt();
    config.background.maxSize   = m_settings->fileValue(BackgroundMaxSizeKey, config.background.maxSize).toInt();
    config.background.blur      = m_settings->fileValue(BackgroundBlurKey, config.background.blur).toInt();
    config.background.opacity   = m_settings->fileValue(BackgroundOpacityKey, config.background.opacity).toInt();
    config.background.fadeDuration
        = m_settings->fileValue(BackgroundFadeDurationKey, config.background.fadeDuration).toInt();

    if(m_settings->fileContains(BackgroundTrackPreferenceKey)) {
        config.background.trackPreference = static_cast<TrackDisplayPreference>(
            m_settings->fileValue(BackgroundTrackPreferenceKey, static_cast<int>(config.background.trackPreference))
                .toInt());
    }
    else {
        const bool showStoppedTrack       = m_settings->fileValue(BackgroundShowStoppedTrackKey, true).toBool();
        config.background.trackPreference = showStoppedTrack ? TrackDisplayPreference::PlayingTrack
                                                             : TrackDisplayPreference::PlayingTrackBlankWhenStopped;
    }

    config.doubleClickAction = static_cast<TrackAction>(
        m_settings->fileValue(DoubleClickKey, static_cast<int>(config.doubleClickAction)).toInt());
    config.middleClickAction = static_cast<TrackAction>(
        m_settings->fileValue(MiddleClickKey, static_cast<int>(config.middleClickAction)).toInt());
    config.startPlaybackOnSend = m_settings->fileValue(StartPlaybackOnSendKey, config.startPlaybackOnSend).toBool();

    return config;
}

const PlaylistWidget::ConfigData& PlaylistWidget::currentConfig() const
{
    return m_config;
}

void PlaylistWidget::saveDefaults(const ConfigData& config) const
{
    m_settings->fileSet(HeaderKey, config.showHeader);
    m_settings->fileSet(ScrollBarKey, config.showScrollBar);
    m_settings->fileSet(AlternatingColoursKey, config.alternatingRows);
    m_settings->fileSet(ImagePaddingKey, config.imagePadding);
    m_settings->fileSet(ImagePaddingTopKey, config.imagePaddingTop);
    m_settings->fileSet(ArtworkCornerRadiusKey, config.artworkCornerRadius);
    m_settings->fileSet(BackgroundImageKey, config.background.imageMode);
    m_settings->fileSet(BackgroundCustomImageKey, config.background.customImage);
    m_settings->fileSet(BackgroundCoverTypeKey, config.background.coverType);
    m_settings->fileSet(BackgroundScalingKey, config.background.scaling);
    m_settings->fileSet(BackgroundPositionKey, config.background.position);
    m_settings->fileSet(BackgroundMaxSizeKey, config.background.maxSize);
    m_settings->fileSet(BackgroundBlurKey, config.background.blur);
    m_settings->fileSet(BackgroundOpacityKey, config.background.opacity);
    m_settings->fileSet(BackgroundFadeDurationKey, config.background.fadeDuration);
    m_settings->fileSet(BackgroundTrackPreferenceKey, static_cast<int>(config.background.trackPreference));
    m_settings->fileRemove(BackgroundShowStoppedTrackKey);
    m_settings->fileSet(DoubleClickKey, static_cast<int>(config.doubleClickAction));
    m_settings->fileSet(MiddleClickKey, static_cast<int>(config.middleClickAction));
    m_settings->fileSet(StartPlaybackOnSendKey, config.startPlaybackOnSend);
}

void PlaylistWidget::clearSavedDefaults() const
{
    m_settings->fileRemove(HeaderKey);
    m_settings->fileRemove(ScrollBarKey);
    m_settings->fileRemove(AlternatingColoursKey);
    m_settings->fileRemove(ImagePaddingKey);
    m_settings->fileRemove(ImagePaddingTopKey);
    m_settings->fileRemove(ArtworkCornerRadiusKey);
    m_settings->fileRemove(BackgroundImageKey);
    m_settings->fileRemove(BackgroundCustomImageKey);
    m_settings->fileRemove(BackgroundCoverTypeKey);
    m_settings->fileRemove(BackgroundScalingKey);
    m_settings->fileRemove(BackgroundPositionKey);
    m_settings->fileRemove(BackgroundMaxSizeKey);
    m_settings->fileRemove(BackgroundBlurKey);
    m_settings->fileRemove(BackgroundOpacityKey);
    m_settings->fileRemove(BackgroundFadeDurationKey);
    m_settings->fileRemove(BackgroundTrackPreferenceKey);
    m_settings->fileRemove(BackgroundShowStoppedTrackKey);
    m_settings->fileRemove(DoubleClickKey);
    m_settings->fileRemove(MiddleClickKey);
    m_settings->fileRemove(StartPlaybackOnSendKey);
}

void PlaylistWidget::applyConfig(const ConfigData& config)
{
    const bool reflectionChanged = m_config.artworkReflection != config.artworkReflection
                                || m_config.artworkReflectionHeight != config.artworkReflectionHeight
                                || m_config.artworkReflectionGap != config.artworkReflectionGap;

    m_config = config;
    const ConfigData factory{factoryConfig()};

    m_config.imagePadding             = std::clamp(m_config.imagePadding, 0, 100);
    m_config.imagePaddingTop          = std::clamp(m_config.imagePaddingTop, 0, 100);
    m_config.artworkCornerRadius      = std::clamp(m_config.artworkCornerRadius, 0, 100);
    m_config.artworkReflectionHeight  = std::clamp(m_config.artworkReflectionHeight, 1, 100);
    m_config.artworkReflectionOpacity = std::clamp(m_config.artworkReflectionOpacity, 0, 100);
    m_config.artworkReflectionGap     = std::clamp(m_config.artworkReflectionGap, 0, 100);
    m_config.background.normalise();

    const auto validTrackAction = [](TrackAction action) {
        return action >= TrackAction::None && action <= TrackAction::AddCurrentPlaylistAndPlayIfStopped;
    };

    if(!validTrackAction(m_config.doubleClickAction)) {
        m_config.doubleClickAction = factory.doubleClickAction;
    }
    if(!validTrackAction(m_config.middleClickAction)) {
        m_config.middleClickAction = factory.middleClickAction;
    }

    setHeaderVisible(m_config.showHeader);
    m_playlistView->setStickyHeaders(m_config.stickyHeaders);
    m_playlistView->setStickySubheaders(m_config.stickySubheaders);
    m_playlistView->setStickyArtwork(m_config.stickyArtwork);
    setScrollbarVisible(m_config.showScrollBar);
    setAlternatingRowColors(m_config.alternatingRows);
    m_model->setPixmapPadding(m_config.imagePadding, m_config.imagePaddingTop);
    m_delgate->setArtworkCornerRadius(m_config.artworkCornerRadius);
    m_delgate->setArtworkReflection({.enabled = m_config.artworkReflection,
                                     .height  = m_config.artworkReflectionHeight,
                                     .opacity = m_config.artworkReflectionOpacity,
                                     .gap     = m_config.artworkReflectionGap});
    m_doubleClickAction   = m_config.doubleClickAction;
    m_middleClickAction   = m_config.middleClickAction;
    m_startPlaybackOnSend = m_config.startPlaybackOnSend;
    applyBackground();
    m_playlistView->viewport()->update();

    if(reflectionChanged) {
        m_playlistView->doItemsLayout();
    }

    Q_EMIT configChanged();
}

PlaylistWidget::ConfigData PlaylistWidget::configFromLayout(const QJsonObject& layout) const
{
    ConfigData config{defaultConfig()};

    config.showHeader              = layout.value("ShowHeader"_L1).toBool(config.showHeader);
    config.stickyHeaders           = layout.value("StickyHeaders"_L1).toBool(config.stickyHeaders);
    config.stickySubheaders        = layout.value("StickySubheaders"_L1).toBool(config.stickySubheaders);
    config.stickyArtwork           = layout.value("StickyArtwork"_L1).toBool(config.stickyArtwork);
    config.showScrollBar           = layout.value("ShowScrollbar"_L1).toBool(config.showScrollBar);
    config.alternatingRows         = layout.value("AlternatingRows"_L1).toBool(config.alternatingRows);
    config.imagePadding            = layout.value("ImagePadding"_L1).toInt(config.imagePadding);
    config.imagePaddingTop         = layout.value("ImagePaddingTop"_L1).toInt(config.imagePaddingTop);
    config.artworkCornerRadius     = layout.value("ArtworkCornerRadius"_L1).toInt(config.artworkCornerRadius);
    config.artworkReflection       = layout.value("ArtworkReflection"_L1).toBool(config.artworkReflection);
    config.artworkReflectionHeight = layout.value("ArtworkReflectionHeight"_L1).toInt(config.artworkReflectionHeight);
    config.artworkReflectionOpacity
        = layout.value("ArtworkReflectionOpacity"_L1).toInt(config.artworkReflectionOpacity);
    config.artworkReflectionGap = layout.value("ArtworkReflectionGap"_L1).toInt(config.artworkReflectionGap);
    config.background.loadLayout(layout);
    config.doubleClickAction = static_cast<TrackAction>(
        layout.value("DoubleClickAction"_L1).toInt(static_cast<int>(config.doubleClickAction)));
    config.middleClickAction = static_cast<TrackAction>(
        layout.value("MiddleClickAction"_L1).toInt(static_cast<int>(config.middleClickAction)));
    config.startPlaybackOnSend = layout.value("StartPlaybackOnSend"_L1).toBool(config.startPlaybackOnSend);

    return config;
}

void PlaylistWidget::saveConfigToLayout(const ConfigData& config, QJsonObject& layout) const
{
    layout["ShowHeader"_L1]               = config.showHeader;
    layout["StickyHeaders"_L1]            = config.stickyHeaders;
    layout["StickySubheaders"_L1]         = config.stickySubheaders;
    layout["StickyArtwork"_L1]            = config.stickyArtwork;
    layout["ShowScrollbar"_L1]            = config.showScrollBar;
    layout["AlternatingRows"_L1]          = config.alternatingRows;
    layout["ImagePadding"_L1]             = config.imagePadding;
    layout["ImagePaddingTop"_L1]          = config.imagePaddingTop;
    layout["ArtworkCornerRadius"_L1]      = config.artworkCornerRadius;
    layout["ArtworkReflection"_L1]        = config.artworkReflection;
    layout["ArtworkReflectionHeight"_L1]  = config.artworkReflectionHeight;
    layout["ArtworkReflectionOpacity"_L1] = config.artworkReflectionOpacity;
    layout["ArtworkReflectionGap"_L1]     = config.artworkReflectionGap;
    config.background.saveLayout(layout);
    layout["DoubleClickAction"_L1]   = static_cast<int>(config.doubleClickAction);
    layout["MiddleClickAction"_L1]   = static_cast<int>(config.middleClickAction);
    layout["StartPlaybackOnSend"_L1] = config.startPlaybackOnSend;
}

void PlaylistWidget::searchEvent(const SearchRequest& request)
{
    m_session->searchEvent(sessionHost(), request);
}

bool PlaylistWidget::openIntegratedSearch()
{
    if(!isVisible()) {
        return false;
    }

    return m_searchController->open();
}

void PlaylistWidget::resetModel()
{
    m_searchController->markResultsOutOfDate();
    m_playlistView->playlistAboutToBeReset();

    Playlist* currentPlaylist = m_playlistController->currentPlaylist();

    const bool forceSortedAutoPlaylist
        = currentPlaylist && currentPlaylist->isAutoPlaylist() && currentPlaylist->forceSorted();
    const bool locked = currentPlaylist && currentPlaylist->isLocked();
    const bool readOnly
        = m_session->capabilities().preview || m_session->hasSearch() || forceSortedAutoPlaylist || locked;

    setReadOnly(readOnly,
                currentPlaylist && !locked && (!currentPlaylist->isAutoPlaylist() || !currentPlaylist->forceSorted()));

    if(m_session->canResetWithoutPlaylist() || currentPlaylist) {
        if(layoutState().singleMode && m_session->capabilities().preview) {
            m_model->setHeaderText(tr("%Ln track(s)", nullptr, trackCount()));
        }
        m_model->reset(layoutState().currentPreset,
                       layoutState().singleMode ? PlaylistColumnList{} : layoutState().columns,
                       m_session->modelPlaylist(currentPlaylist), m_session->modelTracks(currentPlaylist));
    }
    else if(m_playlistController->playlistsHaveLoaded()) {
        m_playlistView->playlistReset();
    }
}

void PlaylistWidget::resetModelThrottled() const
{
    if(!m_styleProvider->isResolved() || !layoutState().currentPreset.isValid()) {
        return;
    }

    m_resetThrottler->throttleLeading();
}

void PlaylistWidget::changePreset(const PlaylistPreset& preset)
{
    auto state{captureLayoutState()};
    state.currentPreset = preset;

    if(preset.columnLayout) {
        applyColumnLayout(state, preset.columnLayout.value());
    }
    applyLayoutState(state);

    if(m_session->capabilities().editablePlaylist
       && (!m_defaultLayoutState.currentPreset.isValid() || !m_playlistController->currentPlaylist())) {
        m_settings->fileSet(PlaylistCurrentPreset, preset.id);
        if(m_defaultLayoutState.currentPreset.isValid()) {
            m_defaultLayoutState = m_layoutState;
        }
    }

    m_playlistView->setExtendSpansIntoParents(m_layoutState.currentPreset.insetSubheadersToImageColumns);
    saveRememberedLayout(m_playlistController->currentPlaylist());
    resetModelThrottled();
}

void PlaylistWidget::setReadOnly(bool readOnly, bool allowSorting)
{
    m_header->setSectionsClickable(!m_session->capabilities().preview && (!readOnly || allowSorting));
    updateMetadataEditTriggers(readOnly);
    m_session->applyReadOnlyState(sessionHost(), readOnly);
    updateSortActionState();
}

void PlaylistWidget::doubleClicked(const QModelIndex& index)
{
    if(index.isValid()) {
        executeClickAction(m_doubleClickAction);
        if(m_doubleClickAction != TrackAction::None) {
            m_playlistView->clearSelection();
        }
    }
}

void PlaylistWidget::middleClicked(const QModelIndex& index)
{
    if(index.isValid()) {
        executeClickAction(m_middleClickAction);
    }
}

void PlaylistWidget::resetSort(bool force)
{
    m_session->resetSortState(force);

    if(!m_session->isSorting()) {
        m_header->setSortIndicator(-1, Qt::AscendingOrder);
    }
}

void PlaylistWidget::setHeaderVisible(bool visible)
{
    m_header->setCollapsed(!visible);
}

void PlaylistWidget::setScrollbarVisible(bool visible)
{
    m_playlistView->setVerticalScrollBarPolicy(visible ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
}

void PlaylistWidget::setAlternatingRowColors(bool enabled)
{
    m_playlistView->setAlternatingRowColors(enabled);
    if(m_styleProvider->isResolved()) {
        Gui::refreshItemViewPalette(m_playlistView, m_styleProvider->style().palette);
    }
}

void PlaylistWidget::selectAll()
{
    QMetaObject::invokeMethod(m_playlistView, [view = m_playlistView] { view->selectAll(); }, Qt::QueuedConnection);
}

void PlaylistWidget::handlePresetChanged(const PlaylistPreset& preset)
{
    if(m_defaultLayoutState.currentPreset.id == preset.id) {
        const auto& oldLayout = m_defaultLayoutState.currentPreset.columnLayout;
        if(preset.columnLayout && (!oldLayout || columnLayoutForState(m_defaultLayoutState) == oldLayout.value())) {
            applyColumnLayout(m_defaultLayoutState, preset.columnLayout.value());
        }
        m_defaultLayoutState.currentPreset = preset;
    }
    if(m_layoutState.currentPreset.id == preset.id) {
        auto state{captureLayoutState()};
        const auto& oldLayout = state.currentPreset.columnLayout;
        if(preset.columnLayout && (!oldLayout || columnLayoutForState(state) == oldLayout.value())) {
            applyColumnLayout(state, preset.columnLayout.value());
        }
        state.currentPreset = preset;
        applyLayoutState(state);
        resetModelThrottled();
    }
}

void PlaylistWidget::changePlaylistLayout(Playlist* previousPlaylist, Playlist* playlist)
{
    if(!m_session->capabilities().editablePlaylist) {
        return;
    }

    if(previousPlaylist) {
        if(remembersLayout(previousPlaylist)) {
            saveRememberedLayout(previousPlaylist);
        }
        else {
            m_defaultLayoutState = captureLayoutState();
        }
    }

    if(playlist && remembersLayout(playlist)) {
        const QString encoded = playlist->extraProperties().value(PlaylistLayoutProperty);
        if(const auto state = deserialiseLayoutState(encoded)) {
            m_loadedPlaylistLayout = encoded;
            applyLayoutState(state.value());
            return;
        }
    }

    m_loadedPlaylistLayout.clear();
    applyLayoutState(m_defaultLayoutState);
}

bool PlaylistWidget::followCurrentTrack()
{
    if(m_playlistView->hasActiveInlineEditor()) {
        return false;
    }

    const PlaylistTrack playingTrack = m_model->playingTrack();

    if(!playingTrack.track.isValid() || playingTrack.playlistId != m_playlistController->currentPlaylistId()) {
        return false;
    }

    QModelIndex modelIndex = playingTrack.entryId.isValid()
                               ? m_model->indexAtTrackEntry(playingTrack.entryId)
                               : m_model->indexAtPlaylistIndex(playingTrack.indexInPlaylist);
    while(modelIndex.isValid() && m_header->isSectionHidden(modelIndex.column())) {
        modelIndex = modelIndex.siblingAtColumn(modelIndex.column() + 1);
    }

    if(!modelIndex.isValid()) {
        return false;
    }

    if(modelIndex.data(PlaylistItem::ItemData).value<PlaylistTrack>().track.id()
       != m_playerController->currentTrackId()) {
        return false;
    }

    const QRect indexRect    = m_playlistView->visualRect(modelIndex);
    const QRect viewportRect = m_playlistView->viewport()->rect();

    if(indexRect.top() < 0 || viewportRect.bottom() - indexRect.bottom() < 0) {
        m_playlistView->scrollTo(modelIndex, QAbstractItemView::PositionAtCenter);
    }

    m_playlistView->setCurrentIndex(modelIndex);
    return true;
}

void PlaylistWidget::sessionHandleRestoredState()
{
    m_session->handleRestoredState(sessionHost());
}

bool PlaylistWidget::hasDelayedStateLoad() const
{
    return m_delayedStateLoad;
}

void PlaylistWidget::clearDelayedStateLoad()
{
    QObject::disconnect(m_delayedStateLoad);
    m_delayedStateLoad = {};
}

void PlaylistWidget::setDelayedStateLoad(QMetaObject::Connection connection)
{
    if(m_delayedStateLoad) {
        QObject::disconnect(m_delayedStateLoad);
    }
    m_delayedStateLoad = std::move(connection);
}

void PlaylistWidget::setColumnLayout(const PlaylistColumnLayout& layout)
{
    auto state{captureLayoutState()};
    applyColumnLayout(state, layout);
    applyLayoutState(state);
    resetModelThrottled();
}

void PlaylistWidget::setSingleMode(bool enabled)
{
    if(!m_layoutState.singleMode && enabled) {
        m_layoutState = captureLayoutState();
    }

    m_pendingHeaderRestore = false;

    const bool wasSingleMode = std::exchange(m_layoutState.singleMode, enabled);
    if(!wasSingleMode && m_layoutState.singleMode) {
        m_header->showSection(m_header->logicalIndex(0));
    }

    m_header->setSectionsClickable(!m_session->capabilities().preview && !m_layoutState.singleMode);
    m_header->setSortIndicatorShown(!m_session->capabilities().preview && !m_layoutState.singleMode);

    if(!m_layoutState.singleMode) {
        ensureDefaultColumns(m_layoutState);

        if(std::cmp_equal(m_header->count(), m_layoutState.columns.size())) {
            restoreLayoutHeader();
        }
        else {
            m_pendingHeaderRestore = true;
        }
    }

    resetModelThrottled();
    if(wasSingleMode != enabled) {
        Q_EMIT singleModeChanged(enabled);
    }
}

void PlaylistWidget::populateColumnsMenu(QMenu* columnsMenu)
{
    const auto hasColumn = [this](int id) {
        return std::ranges::any_of(layoutState().columns,
                                   [id](const PlaylistColumn& column) { return column.id == id; });
    };

    for(const auto& column : m_columnRegistry->items()) {
        if(!columnAvailable(column)) {
            continue;
        }

        const bool columnVisible = hasColumn(column.id);
        if(!column.isEnabled && !columnVisible) {
            continue;
        }

        auto* columnAction = new QAction(column.name, columnsMenu);
        columnAction->setData(column.id);
        columnAction->setCheckable(true);
        columnAction->setChecked(columnVisible);
        columnAction->setEnabled(!layoutState().singleMode && (!columnVisible || layoutState().columns.size() > 1));
        columnsMenu->addAction(columnAction);
        QObject::connect(columnAction, &QAction::triggered, this,
                         [this, id = column.id](bool visible) { setColumnVisible(id, visible); });
    }

    if(m_session->capabilities().preview) {
        return;
    }

    auto* moreSettings = new QAction(tr("More…"), columnsMenu);
    QObject::connect(moreSettings, &QAction::triggered, this,
                     [this] { m_settingsDialog->openAtPage(Constants::Page::PlaylistColumns); });
    columnsMenu->addSeparator();
    columnsMenu->addAction(moreSettings);
}

void PlaylistWidget::resetColumnsToDefault()
{
    m_layoutState.columns.clear();
    m_layoutState.columnAlignments.clear();
    m_layoutState.headerState.clear();
    setSingleMode(false);
    saveRememberedLayout(m_playlistController->currentPlaylist());
}

const PlaylistWidgetLayoutState& PlaylistWidget::layoutState() const
{
    return m_layoutState;
}

PlaylistColumnLayout PlaylistWidget::captureColumnLayout() const
{
    return columnLayoutForState(captureLayoutState());
}

ActionManager* PlaylistWidget::actionManager() const
{
    return m_actionManager;
}

PresetRegistry* PlaylistWidget::presetRegistry() const
{
    return m_presetRegistry;
}

PlaylistController* PlaylistWidget::playlistController() const
{
    return m_playlistController;
}

PlayerController* PlaylistWidget::playerController() const
{
    return m_playerController;
}

MusicLibrary* PlaylistWidget::musicLibrary() const
{
    return m_library;
}

PlaylistInteractor* PlaylistWidget::playlistInteractor() const
{
    return m_playlistInteractor;
}

SettingsManager* PlaylistWidget::settingsManager() const
{
    return m_settings;
}

SignalThrottler* PlaylistWidget::resetThrottler() const
{
    return m_resetThrottler;
}

LibraryManager* PlaylistWidget::libraryManager() const
{
    return m_libraryManager;
}

TrackSelectionController* PlaylistWidget::selectionController() const
{
    return m_selectionController;
}

WidgetContext* PlaylistWidget::playlistContext() const
{
    return m_playlistContext;
}

PlaylistModel* PlaylistWidget::playlistModel() const
{
    return m_model;
}

PlaylistView* PlaylistWidget::playlistView() const
{
    return m_playlistView;
}

PlaylistWidget* PlaylistWidget::sessionWidget()
{
    return this;
}

bool PlaylistWidget::sessionVisible() const
{
    return isVisible();
}

PlaylistWidgetSessionHost& PlaylistWidget::sessionHost()
{
    return *this;
}

EditablePlaylistSessionHost& PlaylistWidget::editableSessionHost()
{
    return *this;
}

void PlaylistWidget::openConfigDialog()
{
    openConfigDialog(m_configDialogTitle.isEmpty() ? tr("Playlist Settings") : m_configDialogTitle);
}

void PlaylistWidget::contextMenuEvent(QContextMenuEvent* event)
{
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    if(m_session->capabilities().preview && !m_configurablePreview) {
        addSingleModeAction(menu);
        menu->popup(event->globalPos());
        return;
    }

    if(m_configurablePreview) {
        addSingleModeAction(menu);
        menu->addSeparator();
        addPresetMenu(menu);
        addSettingsAction(menu);
        menu->popup(event->globalPos());
        return;
    }

    const QPoint viewportPos = m_playlistView->viewport()->mapFromGlobal(event->globalPos());
    const bool invalidIndex  = !m_playlistView->indexAt(viewportPos).isValid();

    if(invalidIndex) {
        addSingleModeAction(menu);
        menu->addSeparator();
    }

    populateTrackContextMenu(menu,
                             {.selectedCount = selectedRowCount(m_playlistView), .showWidgetActions = !invalidIndex});

    if(invalidIndex) {
        menu->addSeparator();
        addPresetMenu(menu);
        addSettingsAction(menu);
    }

    menu->popup(event->globalPos());
}

void PlaylistWidget::keyPressEvent(QKeyEvent* event)
{
    const auto key = event->key();

    if(event == QKeySequence::SelectAll) {
        selectAll();
    }
    else if(key == Qt::Key_Enter || key == Qt::Key_Return) {
        startPlayback();
    }
    else if(key == Qt::Key_F3 && m_searchController->isOpen()) {
        m_searchController->navigate(event->modifiers() & Qt::ShiftModifier ? -1 : 1);
        event->accept();
        return;
    }

    QWidget::keyPressEvent(event);
}

void PlaylistWidget::applyBackground()
{
    m_playlistView->setBackgroundConfig(m_config.background);
    m_backgroundSource->setConfig(m_config.background);
}

PlaylistWidget::PlaylistWidget(ActionManager* actionManager, PlaylistInteractor* playlistInteractor,
                               CoverProvider* coverProvider, Application* core, GuiStyleProvider* styleProvider,
                               TrackSelectionController* selectionController,
                               std::unique_ptr<PlaylistWidgetSession> session, QWidget* parent)
    : FyWidget{parent}
    , m_actionManager{actionManager}
    , m_playlistInteractor{playlistInteractor}
    , m_playlistController{m_playlistInteractor->playlistController()}
    , m_coverProvider{coverProvider}
    , m_playerController{playlistInteractor->playerController()}
    , m_libraryManager{core->libraryManager()}
    , m_selectionController{selectionController}
    , m_library{playlistInteractor->library()}
    , m_settings{core->settingsManager()}
    , m_styleProvider{styleProvider}
    , m_settingsDialog{m_settings->settingsDialog()}
    , m_session{std::move(session)}
    , m_resetThrottler{new SignalThrottler(this)}
    , m_columnRegistry{m_playlistController->columnRegistry()}
    , m_presetRegistry{m_playlistController->presetRegistry()}
    , m_sortRegistry{core->sortingRegistry()}
    , m_layout{new QVBoxLayout(this)}
    , m_model{new PlaylistModel(m_playlistInteractor, core->audioLoader().get(), coverProvider, m_settings,
                                styleProvider, core->scriptContextService(), this)}
    , m_delgate{new PlaylistDelegate(this)}
    , m_playlistView{new PlaylistView(this)}
    , m_header{new AutoHeaderView(Qt::Horizontal, this)}
    , m_pendingHeaderRestore{false}
    , m_configurablePreview{false}
    , m_playlistContext{new WidgetContext(
          this, Context{IdList{Constants::Context::TrackSelection, Id{Constants::Context::Playlist}.append(id())}},
          this)}
    , m_doubleClickAction{TrackAction::Play}
    , m_middleClickAction{TrackAction::None}
    , m_startPlaybackOnSend{false}
    , m_playAction{new QAction(tr("&Play"), this)}
    , m_sortActions{std::make_unique<SortActionHandler>(m_actionManager, m_sortRegistry, m_playlistContext->context(),
                                                        this)}
    , m_backgroundSource{new BackgroundImageSource(m_coverProvider, m_playerController, m_selectionController, this)}
    , m_searchController{new PlaylistSearchController(m_playlistController, m_model, m_playlistView, m_header,
                                                      m_settings, m_libraryManager, this)}
{
    Gui::setThemeIcon(m_playAction, Constants::Icons::Play);

    const auto modeCaps = m_session->capabilities();

    m_layout->setContentsMargins({});
    m_layout->setSpacing(0);

    m_header->setStretchEnabled(true);
    m_header->setSectionsClickable(true);
    m_header->setSectionsMovable(true);
    m_header->setFirstSectionMovable(true);
    m_header->setContextMenuPolicy(Qt::CustomContextMenu);
    m_header->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    m_playlistView->setModel(m_model);
    m_model->setInlineEditorSelection(m_playlistView->selectionModel(), {});
    m_playlistView->setHeader(m_header);
    m_playlistView->setItemDelegate(m_delgate);

    m_playlistView->viewport()->setAcceptDrops(modeCaps.editablePlaylist);
    m_playlistView->viewport()->installEventFilter(new ToolTipFilter(this));

    m_playlistView->setSelectBeforeDrag(m_settings->value<Settings::Gui::DragOnlyAfterSelect>());
    m_settings->subscribe<Settings::Gui::DragOnlyAfterSelect>(m_playlistView, &PlaylistView::setSelectBeforeDrag);

    m_playlistView->setInlineEditDelay(m_settings->value<PlaylistInlineEditDelayMs>());
    m_settings->subscribe<PlaylistInlineEditDelayMs>(m_playlistView, &PlaylistView::setInlineEditDelay);

    const auto updateEditorVisibility = [view = m_playlistView](const QVariant& value) {
        const auto appearance = value.value<TrackEditorAppearance>();
        view->setRatingEditorOnlyOnHover(appearance.ratingEditorOnlyOnHover);
        view->setLoveEditorOnlyOnHover(appearance.loveEditorOnlyOnHover);
    };
    updateEditorVisibility(m_settings->value<Settings::Gui::TrackEditorAppearance>());
    m_settings->subscribe<Settings::Gui::TrackEditorAppearance>(m_playlistView, updateEditorVisibility);

    QObject::connect(m_backgroundSource, &BackgroundImageSource::pixmapChanged, m_playlistView,
                     &PlaylistView::setBackgroundPixmap);

    QObject::connect(m_searchController, &PlaylistSearchController::playCurrentRequested, this,
                     &PlaylistWidget::startPlayback);
    QObject::connect(m_searchController, &PlaylistSearchController::queueCurrentRequested, this,
                     [this] { m_session->queueSelectedTracks(sessionHost(), TrackAction::AddToQueue); });

    if(!modeCaps.preview) {
        QObject::connect(m_playlistController->playlistHandler(), &PlaylistHandler::playlistItemEnsureVisible, this,
                         [this](Playlist* playlist, int playlistIndex) {
                             if(playlist == m_playlistController->currentPlaylist()) {
                                 const QModelIndex index = m_model->indexAtPlaylistIndex(playlistIndex, true);
                                 if(index.isValid()) {
                                     m_playlistView->scrollTo(index, QAbstractItemView::EnsureVisible);
                                 }
                             }
                         });
    }

    m_layout->addWidget(m_playlistView);
    m_layout->addWidget(m_searchController->widget());

    applyConfig(defaultConfig());

    if(modeCaps.editablePlaylist) {
        m_model->playingTrackChanged(m_playerController->currentPlaylistTrack());
        m_model->playStateChanged(m_playlistController->playState());
    }
    applySessionTexts();
    setObjectName(PlaylistWidget::name());
    setFeature(ExclusiveSearch);
}

void PlaylistWidget::populateTrackContextMenu(QMenu* menu, const ContextMenuRequest& request)
{
    ContextMenuState state;
    state.hasSelection = request.selectedCount > 0;
    m_session->updateContextMenuState(sessionHost(), request, state);

    ContextMenuUtils::renderStaticContextMenu(
        menu, ContextMenuIds::Playlist::DefaultItems, m_settings->value<ContextMenuPlaylistLayout>(),
        m_settings->value<ContextMenuPlaylistDisabledSections>(),
        [&](const auto& id, QMenu* targetMenu, const auto& sectionEnabled) {
            if(id == QLatin1StringView{ContextMenuIds::Playlist::Play}) {
                if(state.hasSelection && sectionEnabled(ContextMenuIds::Playlist::Play)) {
                    targetMenu->addAction(m_playAction);
                }
                return;
            }
            if(id == QLatin1StringView{ContextMenuIds::Playlist::StopAfterThis}) {
                if(state.hasSelection && sectionEnabled(ContextMenuIds::Playlist::StopAfterThis) && state.showStopAfter
                   && m_session->stopAfterAction()) {
                    targetMenu->addAction(m_session->stopAfterAction());
                }
                return;
            }
            if(id == QLatin1StringView{ContextMenuIds::Playlist::Remove}) {
                if(state.hasSelection && state.showEditablePlaylistActions
                   && sectionEnabled(ContextMenuIds::Playlist::Remove)) {
                    if(const auto* removeCmd = m_actionManager->command(Constants::Actions::Remove)) {
                        targetMenu->addAction(removeCmd->action());
                    }
                }
                return;
            }
            if(id == QLatin1StringView{ContextMenuIds::Playlist::Crop}) {
                if(state.hasSelection && state.showEditablePlaylistActions
                   && sectionEnabled(ContextMenuIds::Playlist::Crop)) {
                    if(auto* cropAction = m_session->cropAction()) {
                        targetMenu->addAction(cropAction);
                    }
                }
                return;
            }
            if(id == QLatin1StringView{ContextMenuIds::Playlist::Sort}) {
                if(state.hasSelection && sectionEnabled(ContextMenuIds::Playlist::Sort) && state.showSortMenu) {
                    addSortMenu(targetMenu, state.disableSortMenu);
                }
                return;
            }
            if(id == QLatin1StringView{ContextMenuIds::Playlist::Clipboard}) {
                if(sectionEnabled(ContextMenuIds::Playlist::Clipboard) && state.showClipboard) {
                    addClipboardMenu(targetMenu, state.hasSelection);
                }
                return;
            }
            if(id == QLatin1StringView{ContextMenuIds::Playlist::Presets}) {
                if(request.showWidgetActions && sectionEnabled(ContextMenuIds::Playlist::Presets)) {
                    addPresetMenu(targetMenu);
                }
                return;
            }
            if(id == QLatin1StringView{ContextMenuIds::Playlist::Configure}) {
                if(request.showWidgetActions && sectionEnabled(ContextMenuIds::Playlist::Configure)) {
                    addSettingsAction(targetMenu);
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::AddToPlaylist}) {
                if(state.hasSelection && sectionEnabled(Constants::Actions::AddToPlaylist)) {
                    auto* playlistMenu = new QMenu(tr("Add to another playlist"), targetMenu);
                    m_selectionController->addTrackAddToOtherPlaylistContextMenu(playlistMenu, m_playlistContext);
                    if(!playlistMenu->actions().empty()) {
                        targetMenu->addMenu(playlistMenu);
                    }
                    else {
                        playlistMenu->deleteLater();
                    }
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::AddToQueue}) {
                if(!state.hasSelection || !sectionEnabled(Constants::Actions::AddToQueue)) {
                    return;
                }

                if(state.usePlaylistQueueCommands && m_session->addToQueueAction()) {
                    targetMenu->addAction(m_session->addToQueueAction());
                }
                else if(const auto* addQueueCmd = m_actionManager->command(Constants::Actions::AddToQueue)) {
                    targetMenu->addAction(addQueueCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::QueueNext}) {
                if(!state.hasSelection || !sectionEnabled(Constants::Actions::QueueNext)) {
                    return;
                }

                if(state.usePlaylistQueueCommands && m_session->queueNextAction()) {
                    targetMenu->addAction(m_session->queueNextAction());
                }
                else if(const auto* queueNextCmd = m_actionManager->command(Constants::Actions::QueueNext)) {
                    targetMenu->addAction(queueNextCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::SendToQueue}) {
                if(!state.hasSelection || !sectionEnabled(Constants::Actions::SendToQueue)) {
                    return;
                }

                if(state.usePlaylistQueueCommands && m_session->sendToQueueAction()) {
                    targetMenu->addAction(m_session->sendToQueueAction());
                }
                else if(const auto* sendToQueueCmd = m_actionManager->command(Constants::Actions::SendToQueue)) {
                    targetMenu->addAction(sendToQueueCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{Constants::Actions::RemoveFromQueue}) {
                if(!state.hasSelection || !sectionEnabled(Constants::Actions::RemoveFromQueue)) {
                    return;
                }

                if(state.usePlaylistQueueCommands) {
                    if(auto* action = m_session->removeFromQueueAction(); action && action->isVisible()) {
                        targetMenu->addAction(action);
                    }
                }
                else if(const auto* removeQueueCmd = m_actionManager->command(Constants::Actions::RemoveFromQueue)) {
                    targetMenu->addAction(removeQueueCmd->action());
                }
                return;
            }
            if(id == QLatin1StringView{ContextMenuIds::Playlist::TrackActions}) {
                if(state.hasSelection && sectionEnabled(ContextMenuIds::Playlist::TrackActions)) {
                    m_selectionController->addTrackContextMenu(targetMenu, m_playlistContext);
                }
                return;
            }
        });
}

void PlaylistWidget::showHeaderMenu(const QPoint& pos)
{
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    const auto globalPos = m_header->mapToGlobal(pos);

    if(!layoutState().singleMode) {
        addColumnsMenu(menu);

        menu->addSeparator();
        m_header->addHeaderContextMenu(menu, globalPos);
        menu->addSeparator();
        m_header->addHeaderAlignmentMenu(menu, globalPos);

        auto* resetAction = new QAction(tr("Reset columns to default"), menu);
        QObject::connect(resetAction, &QAction::triggered, this, [this] { resetColumnsToDefault(); });
        menu->addAction(resetAction);
    }

    addSingleModeAction(menu);

    if(m_session->capabilities().preview && !m_configurablePreview) {
        if(layoutState().singleMode) {
            menu->addAction(tr("Reset columns to default"), this, &PlaylistWidget::resetColumnsToDefault);
        }
        menu->popup(globalPos);
        return;
    }

    menu->addSeparator();
    addPresetMenu(menu);
    Q_EMIT headerMenuAboutToShow(menu);
    addSettingsAction(menu);

    menu->popup(globalPos);
}

void PlaylistWidget::addSortMenu(QMenu* parent, bool disabled)
{
    m_sortActions->addSortMenu(parent, disabled, SortScope::SelectedOrAll);
}

void PlaylistWidget::refreshSortActions()
{
    m_sortActions->refreshPresetActions(tr("Sort the current playlist using this preset"));
    updateSortActionState();
}

void PlaylistWidget::updateSortActionState()
{
    const auto* playlist = m_playlistController->currentPlaylist();
    const bool canReorderPlaylist
        = playlist && !playlist->isLocked() && (!playlist->isAutoPlaylist() || !playlist->forceSorted());
    const bool canSortTracks = canReorderPlaylist && playlist->trackCount() > 1;

    if(auto* randomiseAction = m_session->randomiseAction()) {
        randomiseAction->setEnabled(canSortTracks);
    }
    if(auto* reverseAction = m_session->reverseAction()) {
        reverseAction->setEnabled(canSortTracks);
    }
    if(m_sortActions) {
        m_sortActions->setEnabled(canSortTracks);
    }
}

void PlaylistWidget::addClipboardMenu(QMenu* parent, bool hasSelection) const
{
    if(hasSelection) {
        if(auto* cutAction = m_session->cutAction()) {
            parent->addAction(cutAction);
        }
        if(auto* copyAction = m_session->copyAction()) {
            parent->addAction(copyAction);
        }
    }

    if(auto* pasteAction = m_session->pasteAction(); pasteAction && !m_playlistController->clipboardEmpty()) {
        parent->addAction(pasteAction);
    }
}

void PlaylistWidget::addSingleModeAction(QMenu* parent)
{
    auto* columnModeAction = new QAction(tr("Single-column mode"), parent);
    columnModeAction->setCheckable(true);
    columnModeAction->setChecked(layoutState().singleMode);
    QObject::connect(columnModeAction, &QAction::triggered, this, [this] {
        setSingleMode(!layoutState().singleMode);
        saveRememberedLayout(m_playlistController->currentPlaylist());
    });
    parent->addAction(columnModeAction);
}

void PlaylistWidget::addPresetMenu(QMenu* parent)
{
    auto* presetsMenu   = new QMenu(tr("Presets"), parent);
    auto* presetGroup   = new QActionGroup(presetsMenu);
    const auto current  = m_presetRegistry->itemById(layoutState().currentPreset.id);
    const bool modified = current && current->columnLayout && captureColumnLayout() != current->columnLayout.value();

    Utils::forwardMenuStatusTips(presetsMenu);

    const auto presets = m_presetRegistry->items();
    for(const auto& preset : presets) {
        const bool selected = preset.id == layoutState().currentPreset.id;
        //: %1 is the name of a playlist preset
        auto* switchPreset
            = new QAction(selected && modified ? tr("%1 (modified)").arg(preset.name) : preset.name, presetsMenu);
        switchPreset->setCheckable(true);
        switchPreset->setChecked(selected);
        switchPreset->setStatusTip(preset.columnLayout ? tr("Apply this preset and its saved column layout")
                                                       : tr("Apply this preset and keep the current columns"));
        presetGroup->addAction(switchPreset);

        QObject::connect(switchPreset, &QAction::triggered, this, [this, presetId = preset.id] {
            if(const auto item = m_presetRegistry->itemById(presetId)) {
                changePreset(item.value());
            }
        });

        presetsMenu->addAction(switchPreset);
    }

    presetsMenu->addSeparator();
    if(m_session->capabilities().editablePlaylist) {
        auto* save = presetsMenu->addAction(tr("Save as new preset…"), this, &PlaylistWidget::savePreset);
        save->setStatusTip(tr("Create a new preset from the current view, with an optional column layout"));

        auto* update = presetsMenu->addAction(current ? tr("Update ‘%1’").arg(current->name) : tr("Update preset"));
        update->setEnabled(modified);
        update->setStatusTip(
            tr("Save the current columns in this preset and update playlists following its column layout"));

        if(current) {
            const int count = m_playlistController->presetPlaylistCount(current->id);
            update->setText(tr("Update ‘%1’ (%Ln playlist(s))", nullptr, count).arg(current->name));
            QObject::connect(update, &QAction::triggered, this, [this] {
                if(auto preset = m_presetRegistry->itemById(layoutState().currentPreset.id)) {
                    preset->columnLayout = captureColumnLayout();
                    m_presetRegistry->changeItem(preset.value());
                }
            });
        }
    }

    auto* revert = presetsMenu->addAction(tr("Revert to saved preset"));
    revert->setEnabled(modified);
    revert->setStatusTip(tr("Discard local column changes and restore the assigned preset’s saved layout"));
    QObject::connect(revert, &QAction::triggered, this, [this] {
        if(const auto preset = m_presetRegistry->itemById(layoutState().currentPreset.id)) {
            changePreset(preset.value());
        }
    });

    if(m_session->capabilities().editablePlaylist) {
        auto* makeDefault = presetsMenu->addAction(tr("Use current layout as default"));
        makeDefault->setEnabled(current.has_value());
        makeDefault->setStatusTip(tr("Use the current preset and columns for playlists without their own layout"));
        QObject::connect(makeDefault, &QAction::triggered, this, [this] {
            m_defaultLayoutState = captureLayoutState();
            m_settings->fileSet(PlaylistCurrentPreset, m_defaultLayoutState.currentPreset.id);
        });
    }

    if(auto* playlist = m_playlistController->currentPlaylist(); remembersLayout(playlist)) {
        auto* useDefault = presetsMenu->addAction(tr("Use default playlist layout"));
        useDefault->setStatusTip(
            tr("Clear this playlist’s preset assignment and local columns, then use the shared default"));
        QObject::connect(useDefault, &QAction::triggered, this, [this, playlist] {
            if(playlist != m_playlistController->currentPlaylist()) {
                return;
            }

            resetSort();
            playlist->removeExtraProperty(PlaylistLayoutProperty);
            m_loadedPlaylistLayout.clear();
            applyLayoutState(m_defaultLayoutState);
            resetModelThrottled();
        });
    }

    if(!m_configurablePreview) {
        auto* moreSettings = new QAction(tr("Manage presets…"), presetsMenu);
        moreSettings->setStatusTip(tr("Open playlist preset settings to create, edit or remove presets"));
        QObject::connect(moreSettings, &QAction::triggered, this,
                         [this] { m_settingsDialog->openAtPage(Constants::Page::PlaylistPresets); });

        presetsMenu->addSeparator();
        presetsMenu->addAction(moreSettings);
    }

    parent->addMenu(presetsMenu);
}

void PlaylistWidget::addColumnsMenu(QMenu* parent)
{
    auto* menu = new QMenu(tr("Columns"), parent);
    populateColumnsMenu(menu);
    parent->addMenu(menu);
}

void PlaylistWidget::addSettingsAction(QMenu* menu)
{
    addConfigureAction(menu, false);
}

void PlaylistWidget::savePreset()
{
    QDialog dialog{this};
    dialog.setWindowTitle(tr("Save Playlist Preset"));

    auto* name = new QLineEdit(layoutState().currentPreset.name, &dialog);

    auto* includeColumns = new QCheckBox(tr("Include column layout"), &dialog);
    includeColumns->setChecked(true);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);

    auto* form = new QFormLayout(&dialog);
    form->addRow(tr("Name") + u":"_s, name);
    form->addRow(includeColumns);
    form->addRow(buttons);

    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(name, &QLineEdit::textChanged, &dialog, [buttons](const QString& text) {
        buttons->button(QDialogButtonBox::Save)->setEnabled(!text.trimmed().isEmpty());
    });

    name->selectAll();

    if(dialog.exec() != QDialog::Accepted || name->text().trimmed().isEmpty()) {
        return;
    }

    auto preset         = layoutState().currentPreset;
    preset.name         = name->text().trimmed();
    preset.columnLayout = includeColumns->isChecked() ? std::optional{captureColumnLayout()} : std::nullopt;

    const auto added = m_presetRegistry->addItem(preset);
    if(added.isValid()) {
        changePreset(added);
    }
}

PlaylistColumnLayout PlaylistWidget::columnLayoutForState(const PlaylistWidgetLayoutState& state) const
{
    PlaylistColumnLayout layout;
    layout.singleMode  = state.singleMode;
    layout.headerState = state.headerState;

    for(size_t i{0}; i < state.columns.size(); ++i) {
        layout.columns.push_back(
            {.id        = state.columns.at(i).id,
             .alignment = i < state.columnAlignments.size() ? state.columnAlignments.at(i) : Qt::AlignLeft});
    }

    return layout;
}

void PlaylistWidget::applyColumnLayout(PlaylistWidgetLayoutState& state, const PlaylistColumnLayout& layout) const
{
    state.singleMode = layout.singleMode;
    state.columns.clear();
    state.columnAlignments.clear();
    state.headerState = layout.headerState;

    for(const auto& item : layout.columns) {
        const auto column = m_columnRegistry->itemById(item.id);
        if(column && columnAvailable(column.value())
           && std::ranges::none_of(state.columns, [&item](const auto& existing) { return existing.id == item.id; })) {
            state.columns.push_back(column.value());
            state.columnAlignments.push_back(item.alignment);
        }
        else {
            state.headerState.clear();
        }
    }

    if(state.columns.empty()) {
        ensureDefaultColumns(state);
    }
}

void PlaylistWidget::applySessionTexts()
{
    m_playlistView->setEmptyText(m_session->emptyText());
    m_playlistView->setLoadingText(m_session->loadingText());
}

void PlaylistWidget::refreshViewStyle()
{
    const auto& resolvedStyle = m_styleProvider->style();

    const QFont playlistFont = resolvedStyle.font(u"Fooyin::PlaylistView"_s);

    m_playlistView->setFont(playlistFont);
    m_header->setFont(resolvedStyle.font(u"Fooyin::PlaylistHeaderView"_s));

    Gui::updateItemViewStyle(m_playlistView, resolvedStyle.palette);
    updateVisibleCoverPins();
}

void PlaylistWidget::updateMetadataEditTriggers(bool readOnly)
{
    const bool canEditMetadata = !m_session->capabilities().preview && m_session->capabilities().editablePlaylist
                              && !readOnly && m_settings->value<PlaylistInlineTagEditing>();
    m_playlistView->setEditTriggers(canEditMetadata ? QAbstractItemView::EditKeyPressed
                                                    : QAbstractItemView::NoEditTriggers);
}

void PlaylistWidget::handleColumnChanged(const PlaylistColumn& changedColumn)
{
    const auto updateColumn = [&changedColumn](PlaylistColumnList& columns) {
        auto existingIt = std::ranges::find_if(columns, [&changedColumn](const auto& column) {
            return (column.isDefault && changedColumn.isDefault && column.name == changedColumn.name)
                || column.id == changedColumn.id;
        });
        if(existingIt == columns.end()) {
            return false;
        }
        *existingIt = changedColumn;
        return true;
    };

    updateColumn(m_defaultLayoutState.columns);
    if(updateColumn(m_layoutState.columns)) {
        resetModelThrottled();
    }
}

void PlaylistWidget::handleColumnRemoved(int id)
{
    const auto removeColumn = [id](PlaylistWidgetLayoutState& state) {
        const auto it = std::ranges::find(state.columns, id, &PlaylistColumn::id);
        if(it == state.columns.end()) {
            return false;
        }
        const auto index = static_cast<int>(std::distance(state.columns.begin(), it));
        state.columns.erase(it);
        if(std::cmp_less(index, state.columnAlignments.size())) {
            state.columnAlignments.erase(state.columnAlignments.begin() + index);
        }
        return true;
    };

    removeColumn(m_defaultLayoutState);
    if(removeColumn(m_layoutState)) {
        resetModelThrottled();
    }
}

void PlaylistWidget::setColumnVisible(int columnId, bool visible)
{
    if(visible) {
        const bool alreadyVisible = std::ranges::any_of(
            m_layoutState.columns, [columnId](const PlaylistColumn& column) { return column.id == columnId; });
        if(alreadyVisible) {
            return;
        }

        if(const auto column = m_columnRegistry->itemById(columnId); column && columnAvailable(column.value())) {
            m_layoutState.columns.push_back(column.value());
            updateSpans();
            resetModelThrottled();
            saveRememberedLayout(m_playlistController->currentPlaylist());
        }

        return;
    }

    auto colIt = std::ranges::find_if(m_layoutState.columns,
                                      [columnId](const PlaylistColumn& col) { return col.id == columnId; });
    if(colIt == m_layoutState.columns.end()) {
        return;
    }

    const int removedIndex = static_cast<int>(std::distance(m_layoutState.columns.begin(), colIt));
    m_layoutState.columns.erase(colIt);
    updateSpans();
    m_model->removeColumn(removedIndex);
    saveRememberedLayout(m_playlistController->currentPlaylist());
}

void PlaylistWidget::ensureDefaultColumns(PlaylistWidgetLayoutState& state) const
{
    if(!state.columns.empty()) {
        return;
    }

    state.columnAlignments.clear();
    for(const auto& defaultColumn : DefaultPlaylistColumns) {
        if(const auto column = m_columnRegistry->itemById(defaultColumn.id);
           column && columnAvailable(column.value())) {
            state.columns.push_back(column.value());
            state.columnAlignments.push_back(defaultColumn.alignment);
        }
    }
}

void PlaylistWidget::applyDefaultHeaderConfiguration()
{
    m_model->resetColumnAlignments();
    m_header->resetSectionPositions();

    std::map<int, double> widths;
    const auto capabilities      = m_session->capabilities();
    const bool showPlayingColumn = !m_configurablePreview && (capabilities.editablePlaylist || capabilities.preview);
    const double totalWidth      = showPlayingColumn ? 1.0 : 1.0 - DefaultPlaylistColumns.front().width;

    int columnIndex{0};
    for(const auto& defaultColumn : DefaultPlaylistColumns) {
        if(defaultColumn.id == PlayingColumnId && !showPlayingColumn) {
            continue;
        }
        widths.emplace(columnIndex, defaultColumn.width / totalWidth);
        m_model->changeColumnAlignment(columnIndex++, defaultColumn.alignment);
    }

    m_header->setHeaderSectionWidths(widths);
}

PlaylistWidgetLayoutState PlaylistWidget::captureLayoutState() const
{
    PlaylistWidgetLayoutState state{m_layoutState};

    // The model and header may still describe the prev layout until the reset completes
    if(state.singleMode || m_pendingHeaderRestore || std::cmp_not_equal(m_header->count(), state.columns.size())) {
        return state;
    }

    state.columnAlignments.clear();
    state.columnAlignments.reserve(state.columns.size());

    for(int i{0}; std::cmp_less(i, state.columns.size()); ++i) {
        state.columnAlignments.push_back(m_model->columnAlignment(i));
    }

    if(m_header->count() > 0) {
        state.headerState = m_header->saveHeaderState(false);
    }

    return state;
}

QString PlaylistWidget::serialiseLayoutState(const PlaylistWidgetLayoutState& state) const
{
    QJsonObject layout   = columnLayoutForState(state).toJson();
    layout["Version"_L1] = PlaylistLayoutVersion;
    layout["Preset"_L1]  = state.currentPreset.id;
    layout["CustomColumns"_L1]
        = state.currentPreset.columnLayout && columnLayoutForState(state) != state.currentPreset.columnLayout.value();

    return QString::fromUtf8(QJsonDocument{layout}.toJson(QJsonDocument::Compact));
}

std::optional<PlaylistWidgetLayoutState> PlaylistWidget::deserialiseLayoutState(const QString& encoded) const
{
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(encoded.toUtf8(), &error);
    if(error.error != QJsonParseError::NoError || !document.isObject()) {
        return {};
    }

    const QJsonObject layout = document.object();
    if(layout.value("Version"_L1).toInt() != PlaylistLayoutVersion) {
        return {};
    }

    PlaylistWidgetLayoutState state;
    if(const auto preset = m_presetRegistry->itemById(layout.value("Preset"_L1).toInt())) {
        state.currentPreset = preset.value();
    }
    else {
        state.currentPreset = m_defaultLayoutState.currentPreset;
    }
    if(state.currentPreset.columnLayout && !layout.value("CustomColumns"_L1).toBool(true)) {
        applyColumnLayout(state, state.currentPreset.columnLayout.value());
    }
    else if(layout.contains("Columns"_L1)) {
        applyColumnLayout(state, PlaylistColumnLayout::fromJson(layout));
    }
    else {
        const auto preset{state.currentPreset};
        state               = m_defaultLayoutState;
        state.currentPreset = preset;
    }

    if(!state.currentPreset.isValid()) {
        return {};
    }

    return state;
}

void PlaylistWidget::applyLayoutState(const PlaylistWidgetLayoutState& state)
{
    const bool modeChanged = m_layoutState.singleMode != state.singleMode;
    m_pendingHeaderRestore = false;

    m_layoutState = state;
    if(!m_layoutState.singleMode) {
        ensureDefaultColumns(m_layoutState);
    }

    m_model->resetColumnAlignments();
    for(int i{0}; const Qt::Alignment alignment : m_layoutState.columnAlignments) {
        m_model->changeColumnAlignment(i++, alignment);
    }

    m_header->setSectionsClickable(!m_session->capabilities().preview && !m_layoutState.singleMode);
    m_header->setSortIndicatorShown(!m_session->capabilities().preview && !m_layoutState.singleMode);
    m_playlistView->setExtendSpansIntoParents(m_layoutState.currentPreset.insetSubheadersToImageColumns);

    if(!m_layoutState.singleMode) {
        m_pendingHeaderRestore = true;
    }

    updateSpans();
    if(modeChanged) {
        Q_EMIT singleModeChanged(m_layoutState.singleMode);
    }
}

void PlaylistWidget::restoreLayoutHeader()
{
    if(!m_layoutState.headerState.isEmpty()) {
        m_header->restoreHeaderState(m_layoutState.headerState);
    }
    else {
        applyDefaultHeaderConfiguration();
    }

    for(int i{0}; const auto alignment : m_layoutState.columnAlignments) {
        m_model->changeColumnAlignment(i++, alignment);
    }

    updateSpans();
    m_pendingHeaderRestore = false;
}

bool PlaylistWidget::columnAvailable(const PlaylistColumn& column) const
{
    const auto capabilities = m_session->capabilities();
    return column.id != PlayingColumnId
        || (!m_configurablePreview && (capabilities.editablePlaylist || capabilities.preview));
}

void PlaylistWidget::saveRememberedLayout(Playlist* playlist)
{
    if(playlist && m_session->capabilities().editablePlaylist && m_defaultLayoutState.currentPreset.isValid()) {
        const QString encoded = serialiseLayoutState(captureLayoutState());
        const QString stored  = playlist->extraProperties().value(PlaylistLayoutProperty);

        if(stored != m_loadedPlaylistLayout && encoded == m_loadedPlaylistLayout) {
            return;
        }

        playlist->setExtraProperty(PlaylistLayoutProperty, encoded);
        m_loadedPlaylistLayout = encoded;
    }
}

bool PlaylistWidget::remembersLayout(const Playlist* playlist) const
{
    return m_session->capabilities().editablePlaylist && playlist && playlist->hasExtraProperty(PlaylistLayoutProperty);
}

void PlaylistWidget::updateSpans()
{
    const auto isPixmap = [](const QString& field) {
        return field == QLatin1String(Constants::FrontCover) || field == QLatin1String(Constants::BackCover)
            || field == QLatin1String(Constants::ArtistPicture);
    };

    m_playlistView->setExtendSpansIntoParents(m_layoutState.currentPreset.insetSubheadersToImageColumns);

    const auto layoutColumnCount = static_cast<int>(m_layoutState.columns.size());
    const int spanColumnCount    = std::max(m_header->count(), layoutColumnCount);
    for(int column{0}; column < spanColumnCount; ++column) {
        m_playlistView->setSpan(column, false);
    }

    int ratingColumn{-1};
    int loveColumn{-1};
    for(int i{0}; const auto& column : m_layoutState.columns) {
        m_playlistView->setSpan(i, isPixmap(column.field));

        if(managedRatingsEnabled() && column.field == QLatin1StringView{Constants::RatingEditor}) {
            ratingColumn = i;
        }
        else if(column.field == QLatin1StringView{Constants::LoveEditor}) {
            loveColumn = i;
        }
        ++i;
    }

    m_playlistView->setRatingColumn(ratingColumn);
    m_playlistView->setLovedColumn(loveColumn);
}

void PlaylistWidget::updateVisibleCoverPins()
{
    if(!m_playlistView->playlistLoaded()) {
        m_coverProvider->clearVisibleThumbnailKeys(this);
        return;
    }

    std::set<QString> keys;
    const int columnCount     = m_model->columnCount({});
    const auto visibleIndexes = m_playlistView->visibleIndexes();

    for(const QModelIndex& rowIndex : visibleIndexes) {
        if(!rowIndex.isValid()) {
            continue;
        }

        for(int column{0}; column < columnCount; ++column) {
            const QModelIndex index = rowIndex.siblingAtColumn(column);
            if(!index.isValid()) {
                continue;
            }

            const QString key = index.data(PlaylistItem::Role::CoverKey).toString();
            if(!key.isEmpty()) {
                keys.emplace(key);
            }
        }
    }

    m_coverProvider->setVisibleThumbnailKeys(this, keys);
}

void PlaylistWidget::executeClickAction(TrackAction action)
{
    if(m_session->capabilities().preview) {
        return;
    }
    if(action == TrackAction::Play) {
        startPlayback();
        return;
    }

    PlaylistAction::ActionOptions options;
    if((action == TrackAction::QueueNext || action == TrackAction::SendToQueue) && m_startPlaybackOnSend) {
        options |= PlaylistAction::StartPlayback;
    }
    m_selectionController->executeAction(action, options);
}

void PlaylistWidget::handleMetadataWriteRequested(const TrackList& tracks)
{
    if(tracks.empty()) {
        return;
    }

    m_playlistView->setSingleWriteInProgress(true);

    WriteRequest request = m_library->writeTrackMetadata(tracks);
    if(!request.finished.isValid()) {
        m_playlistView->handleSingleWriteFinished();
        return;
    }

    request.finished.then(this, [this](const WriteResult& /*result*/) { m_playlistView->handleSingleWriteFinished(); });
}

void PlaylistWidget::handleBulkWriteRequested(const TrackList& tracks)
{
    if(tracks.empty()) {
        return;
    }

    m_playlistView->setBulkWriteInProgress(true);

    WriteRequest request = m_library->writeTrackMetadata(tracks);
    if(!request.finished.isValid()) {
        m_playlistView->handleBulkWriteFinished();
        return;
    }

    auto* dialog = new ElapsedProgressDialog(tr("Writing metadata…"), tr("Stop"), 0, 1, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setModal(true);
    dialog->setMinimumDuration(2000ms);
    dialog->setBusy(true);
    dialog->setShowRemaining(false);
    dialog->setWindowTitle(tr("Writing Metadata"));
    dialog->setText(tr("Writing metadata to %Ln track(s)…", nullptr, static_cast<int>(tracks.size())));
    dialog->startTimer();

    request.finished.then(this, [this, dialog](const WriteResult& /*result*/) {
        if(dialog) {
            dialog->close();
        }

        m_playlistView->handleBulkWriteFinished();
    });

    QObject::connect(dialog, &ElapsedProgressDialog::cancelled, dialog, [cancel = request.cancel] {
        if(cancel) {
            cancel();
        }
    });
}

void PlaylistWidget::setupConnections()
{
    // clang-format off
    QObject::connect(m_header, &QHeaderView::sectionResized, this, [this](int column, int /*oldSize*/, int newSize) { m_model->setPixmapColumnSize(column, newSize); });
    QObject::connect(m_header, &QHeaderView::sortIndicatorChanged, this, [this](int column, Qt::SortOrder order) { m_session->sortColumn(sessionHost(), column, order); });
    QObject::connect(m_header, &QHeaderView::customContextMenuRequested, this, &PlaylistWidget::showHeaderMenu);
    QObject::connect(m_header, &AutoHeaderView::layoutEdited, this, [this] { saveRememberedLayout(m_playlistController->currentPlaylist()); });
    QObject::connect(m_playlistView->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
        m_session->selectionChanged(sessionHost());
        updateSortActionState();
    });
    QObject::connect(m_playlistView, &PlaylistView::displayChanged, this, &PlaylistWidget::updateVisibleCoverPins);
    QObject::connect(m_playlistView->verticalScrollBar(), &QScrollBar::valueChanged, this, &PlaylistWidget::updateVisibleCoverPins);
    QObject::connect(m_playlistView->horizontalScrollBar(), &QScrollBar::valueChanged, this, &PlaylistWidget::updateVisibleCoverPins);
    QObject::connect(m_playlistView, &QAbstractItemView::doubleClicked, this, &PlaylistWidget::doubleClicked);
    QObject::connect(m_playlistView, &ExpandedTreeView::middleClicked, this, &PlaylistWidget::middleClicked);
    QObject::connect(m_model, &QAbstractItemModel::modelAboutToBeReset, m_playlistView, &PlaylistView::playlistAboutToBeReset);
    QObject::connect(m_model, &QAbstractItemModel::modelAboutToBeReset, this, [this] { m_coverProvider->clearVisibleThumbnailKeys(this); });
    QObject::connect(m_model, &QAbstractItemModel::modelAboutToBeReset, this, [this] { m_session->handleAboutToBeReset(sessionHost()); });
    QObject::connect(m_model, &QAbstractItemModel::modelReset, this, [this] {
        // Artwork column widths determine group padding, so restore them before the scroll position
        if(m_pendingHeaderRestore) {
            restoreLayoutHeader();
        }
        updateVisibleCoverPins();
    });
    QObject::connect(m_model, &PlaylistModel::loadingStateChanged, m_playlistView->viewport(), qOverload<>(&QWidget::update));
    QObject::connect(m_model, &PlaylistModel::loadingStateChanged, m_header->viewport(), qOverload<>(&QWidget::update));
    QObject::connect(m_model, &PlaylistModel::playlistLoaded, m_playlistView, &PlaylistView::playlistReset);
    QObject::connect(m_model, &PlaylistModel::playlistLoaded, this, [this] {
        m_session->selectionChanged(sessionHost());
        updateSortActionState();
    });
    QObject::connect(m_model, &PlaylistModel::playlistLoaded, m_playlistView->viewport(), [this] {
        m_playlistView->viewport()->update();
        updateVisibleCoverPins();
        m_session->handleDeferredFollowTrack(sessionHost());
    }, Qt::QueuedConnection);
    QObject::connect(m_coverProvider, &CoverProvider::coverAdded, this, &PlaylistWidget::updateVisibleCoverPins);
    QObject::connect(m_resetThrottler, &SignalThrottler::triggered, this, &PlaylistWidget::resetModel);
    // clang-format on

    m_styleProvider->subscribe(
        this, [this, tracker = Gui::StyleChangeTracker{}](const ResolvedAppStyle& style) mutable {
            const auto changes = tracker.update(style, {u"Fooyin::PlaylistView"_s, u"Fooyin::PlaylistHeaderView"_s});
            if(changes.fonts) {
                refreshViewStyle();
                resetModelThrottled();
            }
            else if(changes.palette) {
                Gui::refreshItemViewPalette(m_playlistView, style.palette);
                m_playlistView->viewport()->update();
                m_header->viewport()->update();
            }
        });

    QObject::connect(m_columnRegistry, &PlaylistColumnRegistry::itemRemoved, this,
                     &PlaylistWidget::handleColumnRemoved);
    QObject::connect(m_columnRegistry, &PlaylistColumnRegistry::columnChanged, this,
                     &PlaylistWidget::handleColumnChanged);

    if(m_session->capabilities().preview) {
        return;
    }

    // clang-format off
    QObject::connect(m_playlistView, &PlaylistView::tracksRated, m_library,
                     [this](const TrackList& tracks) { m_library->updateTrackStats(tracks, Track::Stat::Rating); });
    QObject::connect(m_playlistView, &PlaylistView::tracksLoved, this,
                     [this](const TrackList& tracks) { m_library->updateTrackStats(tracks, Track::Stat::Loved); });
    QObject::connect(m_model, &PlaylistModel::metadataWriteRequested, this, &PlaylistWidget::handleMetadataWriteRequested);
    QObject::connect(m_model, &PlaylistModel::tracksRated, m_library,
                     [this](const TrackList& tracks) { m_library->updateTrackStats(tracks, Track::Stat::Rating); });
    QObject::connect(m_model, &PlaylistModel::tracksLoved, m_library,
                     [this](const TrackList& tracks) { m_library->updateTrackStats(tracks, Track::Stat::Loved); });
    QObject::connect(m_playlistView, &PlaylistView::bulkWriteRequested, this, &PlaylistWidget::handleBulkWriteRequested);
    QObject::connect(m_playlistController, &PlaylistController::currentPlaylistTracksUpdated, m_model, [this](const std::vector<int>& indexes) { m_model->refreshTracks(indexes); });
    QObject::connect(m_playlistController, &PlaylistController::currentPlaylistUpdated, this, &PlaylistWidget::resetModelThrottled);
    QObject::connect(m_playlistController, &PlaylistController::playlistLayoutChanged, this, [this](Playlist* playlist) {
        if(!m_session->capabilities().editablePlaylist || playlist != m_playlistController->currentPlaylist()) {
            return;
        }
        const auto currentColumns = captureColumnLayout();
        if(m_loadedPlaylistLayout.isEmpty()) {
            m_defaultLayoutState = captureLayoutState();
        }
        changePlaylistLayout(nullptr, playlist);
        if(!m_layoutState.currentPreset.columnLayout) {
            auto state {m_layoutState};
            applyColumnLayout(state, currentColumns);
            applyLayoutState(state);
        }
        saveRememberedLayout(playlist);
        resetModelThrottled();
    });
    QObject::connect(m_playlistController->playerController(), &PlayerController::playbackQueueModeChanged, this, &PlaylistWidget::resetModelThrottled);

    QObject::connect(m_presetRegistry, &PresetRegistry::presetChanged, this, &PlaylistWidget::handlePresetChanged);
    QObject::connect(m_presetRegistry, &RegistryBase::itemRemoved, this, [this](int id) {
        if(m_defaultLayoutState.currentPreset.id == id) {
            m_defaultLayoutState.currentPreset = m_presetRegistry->items().front();
        }
        if(m_layoutState.currentPreset.id == id) {
            changePreset(m_presetRegistry->items().front());
        }
    });

    // clang-format on

    m_session->setupConnections(sessionHost());

    m_settings->subscribe<Settings::Core::UseVariousForCompilations>(
        this, [this] { m_session->changePlaylist(sessionHost(), m_playlistController->currentPlaylist(), nullptr); });
    m_settings->subscribe<PlaylistInlineTagEditing>(this, [this] {
        const Playlist* currentPlaylist = m_playlistController->currentPlaylist();

        const bool forceSortedAutoPlaylist
            = currentPlaylist && currentPlaylist->isAutoPlaylist() && currentPlaylist->forceSorted();

        updateMetadataEditTriggers(m_session->hasSearch() || forceSortedAutoPlaylist);
    });
}

void PlaylistWidget::setupActions()
{
    m_playAction->setStatusTip(tr("Start playback of the selected track"));
    QObject::connect(m_playAction, &QAction::triggered, this, [this] { startPlayback(); });

    m_actionManager->addContextObject(m_playlistContext);
    Context actionContext = m_playlistContext->context();
    actionContext.erase(Constants::Context::TrackSelection);

    auto* editMenu = m_actionManager->actionContainer(Constants::Menus::Edit);

    const QStringList editCategory = {tr("Edit")};
    m_session->setupActions(sessionHost(), editMenu, editCategory);

    if(auto* randomiseAction = m_session->randomiseAction()) {
        m_sortActions->registerRandomiseAction(randomiseAction, tr("Randomise the current playlist"));
    }
    if(auto* reverseAction = m_session->reverseAction()) {
        m_sortActions->registerReverseAction(reverseAction, tr("Reverse the current playlist"));
    }

    QObject::connect(m_sortActions.get(), &SortActionHandler::randomiseRequested, this,
                     [this](SortScope scope) { m_session->randomiseTracks(sessionHost(), scope); });
    QObject::connect(m_sortActions.get(), &SortActionHandler::reverseRequested, this,
                     [this](SortScope scope) { m_session->reverseTracks(sessionHost(), scope); });
    QObject::connect(
        m_sortActions.get(), &SortActionHandler::sortPresetRequested, this,
        [this](const QString& script, SortScope scope) { m_session->sortTracks(sessionHost(), script, scope); });
    QObject::connect(m_sortActions.get(), &SortActionHandler::settingsRequested, this,
                     [this] { m_settingsDialog->openAtPage(Constants::Page::LibrarySorting); });

    QObject::connect(m_sortRegistry, &RegistryBase::itemAdded, this, &PlaylistWidget::refreshSortActions);
    QObject::connect(m_sortRegistry, &RegistryBase::itemChanged, this, &PlaylistWidget::refreshSortActions);
    QObject::connect(m_sortRegistry, &RegistryBase::itemRemoved, this, &PlaylistWidget::refreshSortActions);
    refreshSortActions();

    auto* selectAllAction = new QAction(tr("Select &all"), this);
    selectAllAction->setStatusTip(tr("Select all tracks in the current playlist"));
    auto* selectAllCmd = m_actionManager->registerAction(selectAllAction, Constants::Actions::SelectAll, actionContext);
    selectAllCmd->setCategories(editCategory);
    selectAllCmd->setDefaultShortcut(QKeySequence::SelectAll);
    editMenu->addAction(selectAllCmd);
    QObject::connect(selectAllAction, &QAction::triggered, this, [this] { selectAll(); });
}
} // namespace Fooyin

#include "moc_playlistwidget.cpp"
