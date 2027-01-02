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

#include "internalguisettings.h"

#include "contextmenuids.h"
#include "nowplayingoutput/nowplayingoutputservice.h"
#include "playlist/playlistsearchcontroller.h"
#include "search/searchwidget.h"
#include "trackdisplayactions.h"
#include "widgets/statuswidget.h"

#include <gui/coverprovider.h>
#include <gui/guiconstants.h>
#include <gui/guisettings.h>
#include <gui/guiutils.h>
#include <gui/iconloader.h>
#include <utils/ratingsymbols.h>
#include <utils/settings/settingsdialogcontroller.h>
#include <utils/settings/settingsmanager.h>

#include <QApplication>
#include <QIcon>
#include <QImageReader>
#include <QPalette>
#include <QStyle>
#include <QTimerEvent>

using namespace Qt::StringLiterals;

constexpr int ArtworkCacheSize      = 128;
constexpr int GlobalPixmapCacheSize = 32;

namespace Fooyin {
namespace {
CoverPaths defaultCoverPaths()
{
    CoverPaths paths;

    paths.frontCoverPaths.append(u"%path%/folder.*"_s);
    paths.frontCoverPaths.append(u"%path%/cover.*"_s);
    paths.frontCoverPaths.append(u"%path%/front.*"_s);
    paths.frontCoverPaths.append(u"%path%/../Artwork/folder.*"_s);

    paths.backCoverPaths.append(u"%path%/back.*"_s);

    paths.artistPaths.append(u"%path%/artist.*"_s);
    paths.artistPaths.append(u"%path%/%albumartist%.*"_s);

    return paths;
}

ArtworkSaveMethods defaultArtworkSaveMethods()
{
    ArtworkSaveMethods methods;

    methods[Track::Cover::Front] = {.method   = ArtworkSaveMethod::Directory,
                                    .dir      = u"%path%"_s,
                                    .filename = u"cover"_s,
                                    .format   = {},
                                    .quality  = 90};
    methods[Track::Cover::Back]  = {
        .method = ArtworkSaveMethod::Directory, .dir = u"%path%"_s, .filename = u"back"_s, .format = {}, .quality = 90};
    methods[Track::Cover::Artist] = {.method   = ArtworkSaveMethod::Directory,
                                     .dir      = u"%path%"_s,
                                     .filename = u"artist"_s,
                                     .format   = {},
                                     .quality  = 90};

    return methods;
}

ResolvedAppStyle appStyle()
{
    ResolvedAppStyle resolvedStyle;
    resolvedStyle.palette     = QApplication::palette();
    resolvedStyle.defaultFont = QApplication::font();
    return resolvedStyle;
}
} // namespace

GuiSettings::GuiSettings(SettingsManager* settingsManager)
    : m_settings{settingsManager}
{
    using namespace Settings::Gui;

    qRegisterMetaType<CoverPaths>("CoverPaths");
    qRegisterMetaType<FyTheme>("FyTheme");
    qRegisterMetaType<ArtworkSaveMethods>("ArtworkSaveMethods");
    qRegisterMetaType<Fooyin::ResolvedAppStyle>("ResolvedAppStyle");
    qRegisterMetaType<Fooyin::TrackEditorAppearance>("TrackEditorAppearance");

    m_settings->createTempSetting<LayoutEditing>(false);
    m_settings->createSetting<DockWidgetPalette>(false, u"Interface/DockWidgetPalette"_s);
    m_settings->createSetting<SettingsSearchBarPosition>(
        static_cast<int>(SettingsDialogController::SearchBarPosition::Top), u"Interface/SettingsSearchBarPosition"_s);
    m_settings->createSetting<StartupBehaviour>(3, u"Interface/StartupBehaviour"_s);
    m_settings->createSetting<WaitForTracks>(true, u"Interface/WaitForTracks"_s);
    m_settings->createSetting<IconTheme>(0, u"Theme/IconTheme"_s);
    m_settings->createSetting<ApplicationIcon>(static_cast<int>(Gui::ApplicationIconOption::Dragon),
                                               u"Interface/ApplicationIcon"_s);
    m_settings->createSetting<CustomApplicationIcon>(QString{}, u"Interface/CustomApplicationIcon"_s);
    m_settings->createSetting<CursorFollowsPlayback>(false, u"Playlist/CursorFollowsPlayback"_s);
    m_settings->createSetting<PlaybackFollowsCursor>(false, u"Playlist/PlaybackFollowsCursor"_s);
    m_settings->createSetting<ToolButtonStyle>(static_cast<int>(Stretch), u"Interface/ToolButtonStyle"_s);
    m_settings->createSetting<StarRatingSize>(17, u"Interface/StarRatingSize"_s);
    m_settings->createSetting<UseCustomRatingSymbols>(false, u"Interface/UseCustomRatingSymbols"_s);
    m_settings->createSetting<RatingSymbolFont>(QVariant{}, u"Interface/RatingSymbolFont"_s);
    m_settings->createSetting<Style>(QString{}, u"Interface/Style"_s);
    m_settings->createTempSetting<MainWindowPixelRatio>(1.0);
    m_settings->createSetting<SeekStepSmall>(4000, u"Interface/SeekIncrement"_s);
    m_settings->createSetting<SeekStepLarge>(30000, u"Interface/SeekIncrementLarge"_s);
    m_settings->createSetting<ShowStatusTips>(true, u"Interface/ShowStatusTips"_s);
    m_settings->createSetting<CustomTheme>(QVariant{}, u"Theme/CustomTheme"_s);
    m_settings->createSetting<Internal::ArtworkColours>(0, u"Theme/ArtworkColours"_s);
    m_settings->createSetting<ShowSplitterHandles>(false, u"Interface/SplitterHandles"_s);
    m_settings->createSetting<LockSplitterHandles>(false, u"Interface/LockSplitterHandles"_s);
    m_settings->createSetting<SplitterHandleSize>(-1, u"Interface/SplitterHandleSize"_s);
    m_settings->createSetting<ResizeLockedAdjacentOnly>(true, u"Interface/ResizeLockedAdjacentOnly"_s);
    m_settings->createSetting<VolumeStep>(1.0, u"Controls/VolumeStep"_s);
    m_settings->createSetting<VolumeControlStepSmall>(1.0, u"Controls/VolumeControlStepSmall"_s);
    m_settings->createSetting<VolumeControlStepLarge>(5.0, u"Controls/VolumeControlStepLarge"_s);
    m_settings->createSetting<SearchSuccessClear>(true, u"Searching/ClearOnSuccess"_s);
    m_settings->createSetting<SearchAutoDelay>(1, u"Searching/AutoDelay"_s);
    m_settings->createSetting<SearchPlaylistName>(SearchWidget::defaultPlaylistName(), u"Searching/PlaylistName"_s);
    m_settings->createSetting<SearchPlaylistAppendSearch>(false, u"Searching/AppendSearchToPlaylist"_s);
    m_settings->createSetting<SearchSuccessFocus>(true, u"Searching/FocusOnSuccess"_s);
    m_settings->createSetting<SearchErrorBg>(QVariant{}, u"Searching/ErrorBgColour"_s);
    m_settings->createSetting<SearchErrorFg>(QVariant{}, u"Searching/ErrorFgColour"_s);
    m_settings->createSetting<SearchSuccessClose>(true, u"Searching/CloseOnSuccess"_s);
    m_settings->createSetting<Internal::RememberSearchHistory>(true, u"Searching/RememberHistory"_s);
    m_settings->createSetting<Internal::SearchHistoryLimit>(10, u"Searching/HistoryLimit"_s);
    m_settings->createSetting<Internal::SearchActionPlaylistNaming>(
        static_cast<int>(SearchActionPlaylistNameMode::ActionName), u"Searching/ActionPlaylistNameMode"_s);
    m_settings->createSetting<Internal::SearchActionCustomPlaylistName>(QString{},
                                                                        u"Searching/ActionCustomPlaylistName"_s);
    m_settings->createSetting<Internal::SearchResultsInNewPlaylist>(false, u"Searching/ResultsInNewPlaylist"_s);
    m_settings->createSetting<Internal::SearchActionCaseSensitive>(false, u"Searching/ActionCaseSensitive"_s);
    m_settings->createSetting<PlaylistIntegratedSearch>(false, u"Playlist/IntegratedSearch"_s);
    m_settings->createSetting<PlaylistSearchMode>(static_cast<int>(PlaylistSearchController::Mode::MatchWordBeginnings),
                                                  u"Playlist/SearchMode"_s);
    m_settings->createSetting<PlaylistSearchScript>(u"[%artist%] [%title%] [%album%]"_s, u"Playlist/SearchScript"_s);
    m_settings->createSetting<ShowMenuBar>(true, u"Interface/ShowMenuBar"_s);
    m_settings->createSetting<MenuBarMovable>(false, u"Interface/MenuBarMovable"_s);
    m_settings->createSetting<ToolbarsLocked>(true, u"Interface/ToolbarsLocked"_s);
    m_settings->createSetting<DarkMode>(false, u"Interface/DarkMode"_s);
    m_settings->createSetting<RatingFullStarSymbol>(defaultRatingFullStarSymbol(), u"Interface/RatingFullStarSymbol"_s);
    m_settings->createSetting<RatingHalfStarSymbol>(defaultRatingHalfStarSymbol(), u"Interface/RatingHalfStarSymbol"_s);
    m_settings->createSetting<RatingEmptyStarSymbol>(defaultRatingEmptyStarSymbol(),
                                                     u"Interface/RatingEmptyStarSymbol"_s);
    m_settings->createSetting<SeekBarMouseFocus>(false, u"Interface/SeekBarMouseFocus"_s);
    m_settings->createSetting<ABRepeatMarkerWidth>(1.5, u"Interface/ABRepeatMarkerWidth"_s);
    m_settings->createSetting<ABRepeatMarkerColourA>(QVariant{}, u"Interface/ABRepeatMarkerColourA"_s);
    m_settings->createSetting<ABRepeatMarkerColourB>(QVariant{}, u"Interface/ABRepeatMarkerColourB"_s);
    m_settings->createSetting<ABRepeatSeekOnAChange>(true, u"Playback/ABRepeatSeekOnAChange"_s);
    m_settings->createSetting<LoveHeartSize>(15, u"Interface/LoveHeartSize"_s);
    m_settings->createSetting<UseCustomLoveSymbols>(false, u"Interface/UseCustomLoveSymbols"_s);
    m_settings->createSetting<LovedSymbol>(defaultLoveSymbols().lovedSymbol, u"Interface/LovedSymbol"_s);
    m_settings->createSetting<UnlovedSymbol>(defaultLoveSymbols().unlovedSymbol, u"Interface/UnlovedSymbol"_s);
    m_settings->createSetting<LoveSymbolFont>(QVariant{}, u"Interface/LoveSymbolFont"_s);
    m_settings->createSetting<LoveHeartColour>(QVariant{}, u"Interface/LoveHeartColour"_s);
    m_settings->createSetting<RatingOneStarColour>(QVariant{}, u"Interface/RatingOneStarColour"_s);
    m_settings->createSetting<RatingTwoStarColour>(QVariant{}, u"Interface/RatingTwoStarColour"_s);
    m_settings->createSetting<RatingThreeStarColour>(QVariant{}, u"Interface/RatingThreeStarColour"_s);
    m_settings->createSetting<RatingFourStarColour>(QVariant{}, u"Interface/RatingFourStarColour"_s);
    m_settings->createSetting<RatingFiveStarColour>(QVariant{}, u"Interface/RatingFiveStarColour"_s);
    m_settings->createSetting<UnlovedHeartColour>(QVariant{}, u"Interface/UnlovedHeartColour"_s);
    m_settings->createSetting<UnratedStarColour>(QVariant{}, u"Interface/UnratedStarColour"_s);
    m_settings->createSetting<PlaybackQueueFollowCurrent>(true, u"PlaybackQueue/FollowCurrent"_s);
    m_settings->createSetting<PlaylistShowQueueIndexes>(true, u"Playlist/ShowQueueIndexes"_s);
    m_settings->createSetting<RatingEditorOnlyOnHover>(false, u"Playlist/RatingEditorOnlyOnHover"_s);
    m_settings->createSetting<LoveEditorOnlyOnHover>(false, u"Playlist/LoveEditorOnlyOnHover"_s);
    m_settings->createSetting<ConfirmPlaylistRemoval>(true, u"Playlist/ConfirmRemoval"_s);

    m_settings->createSetting<Internal::GlobalBackground>(QVariantMap{}, u"Interface/Background"_s);
    m_settings->createSetting<Internal::EditingMenuLevels>(2, u"Interface/EditingMenuLevels"_s);
    m_settings->createSetting<Internal::StatusShowIcon>(false, u"StatusWidget/ShowIcon"_s);
    m_settings->createSetting<Internal::StatusShowSelection>(false, u"StatusWidget/ShowSelection"_s);
    m_settings->createSetting<Internal::StatusShowPlaylist>(false, u"StatusWidget/ShowPlaylist"_s);
    m_settings->createSetting<Internal::StatusPlayingScript>(StatusWidget::defaultPlayingScript(),
                                                             u"StatusWidget/PlayingScript"_s);
    m_settings->createSetting<Internal::StatusSelectionScript>(StatusWidget::defaultSelectionScript(),
                                                               u"StatusWidget/SelectionScript"_s);
    m_settings->createSetting<Internal::StatusPlaylistScript>(StatusWidget::defaultPlaylistScript(),
                                                              u"StatusWidget/PlaylistScript"_s);
    m_settings->createSetting<Internal::StatusDoubleClick>(static_cast<int>(TrackDisplayAction::ShowTrack),
                                                           u"StatusWidget/DoubleClickBehaviour"_s);
    m_settings->createSetting<Internal::StatusMiddleClick>(static_cast<int>(TrackDisplayAction::None),
                                                           u"StatusWidget/MiddleClickBehaviour"_s);

    m_settings->createTempSetting<Internal::SystemIconTheme>(QIcon::themeName());
    m_settings->createTempSetting<Internal::SystemStyle>(Gui::styleName(QApplication::style()));
    m_settings->createTempSetting<Internal::SystemFont>(QApplication::font());
    m_settings->createTempSetting<Internal::SystemPalette>(QApplication::palette());
    m_settings->createTempSetting<Settings::Gui::ResolvedAppStyle>(QVariant::fromValue(appStyle()));

    m_settings->createSetting<Internal::WindowTitleTrackScript>(
        u"$if(%isrecording%,\"● REC | \",)[%albumartist% - ]%title% \"[fooyin]\""_s,
        u"Interface/WindowTitleTrackScript"_s);
    m_settings->createSetting<Internal::TrackCoverPaths>(QVariant::fromValue(defaultCoverPaths()), u"Artwork/Paths"_s);
    m_settings->createSetting<Internal::TrackCoverSourcePreference>(
        static_cast<int>(ArtworkSourcePreference::PreferDirectory), u"Artwork/LocalSourcePreference"_s);
    m_settings->createSetting<Internal::ArtistCoverFallbackToFront>(false, u"Artwork/ArtistFallbackToFront"_s);
    m_settings->createSetting<Internal::TrackCoverThumbnailGroupScript>(
        u"[%date%|][%albumartist%|][%artist%|]$if2(%album%,%path%)"_s, u"Artwork/ThumbnailGroupScript"_s);
    m_settings->createSetting<Internal::PlaylistPlayingRowColour>(QVariant{}, u"PlaylistWidget/PlayingRowColour"_s);
    m_settings->createSetting<Internal::PlaylistPlayingRowFont>(QVariant{}, u"PlaylistWidget/PlayingRowFont"_s);

    if(!m_settings->fileContains(u"Interface/ArtworkCacheSize"_s)
       && m_settings->fileContains(u"Interface/PixmapCacheSize"_s)) {
        m_settings->fileSet(u"Interface/ArtworkCacheSize"_s, m_settings->fileValue(u"Interface/PixmapCacheSize"_s));
    }
    m_settings->fileRemove(u"Interface/PixmapCacheSize"_s);
    m_settings->createSetting<Internal::ArtworkCacheSize>(ArtworkCacheSize, u"Interface/ArtworkCacheSize"_s);
    m_settings->createSetting<Internal::GlobalPixmapCacheSize>(GlobalPixmapCacheSize,
                                                               u"Interface/GlobalPixmapCacheSize"_s);
    m_settings->createSetting<Internal::CoverFlowCacheSize>(Internal::DefaultCoverFlowCacheSize,
                                                            u"Interface/CoverFlowCacheSize"_s);

    m_settings->createSetting<Internal::EditableLayoutMargin>(-1, u"Interface/EditableLayoutMargin"_s);
    m_settings->createSetting<Internal::ShowTrayIcon>(false, u"Interface/ShowTrayIcon"_s);
    m_settings->createSetting<Internal::TrayOnClose>(false, u"Interface/TrayOnClose"_s);
    m_settings->createSetting<Internal::LibTreeIconSize>(QSize{36, 36}, u"LibraryTree/IconSize"_s);
    m_settings->createSetting<Internal::ArtworkSaveMethods>(QVariant::fromValue(defaultArtworkSaveMethods()),
                                                            u"Artwork/SaveMethods"_s);
    m_settings->createSetting<Internal::ArtworkAutoSearch>(false, u"Artwork/AutoSearch"_s);
    m_settings->createSetting<Internal::ArtworkTitleField>(u"%title%"_s, u"Artwork/TitleField"_s);
    m_settings->createSetting<Internal::ArtworkAlbumField>(u"%album%"_s, u"Artwork/AlbumField"_s);
    m_settings->createSetting<Internal::ArtworkArtistField>(u"%albumartist%"_s, u"Artwork/ArtistField"_s);
    m_settings->createSetting<Internal::ArtworkMatchThreshold>(40, u"Artwork/MatchThreshold"_s);
    m_settings->createSetting<Internal::ArtworkDownloadThumbSize>(150, u"Artwork/DownloadThumbSize"_s);
    m_settings->createSetting<Internal::ImageAllocationLimit>(QImageReader::allocationLimit(),
                                                              u"Interface/ImageAllocationLimit"_s);
    m_settings->createSetting<DragOnlyAfterSelect>(true, u"Interface/DragOnlyAfterSelect"_s);
    m_settings->createSetting<Internal::OpenFilesDestination>(static_cast<int>(FileOpenDestination::Named),
                                                              u"Playlist/OpenFilesDestination"_s);
    m_settings->createSetting<Internal::OpenFilesReplaceQueue>(false, u"Playlist/OpenFilesReplaceQueue"_s);
    m_settings->createSetting<Internal::OpenFilesPlayQueue>(false, u"Playlist/OpenFilesPlayQueue"_s);
    m_settings->createSetting<Internal::RecordingPlaylistDestination>(static_cast<int>(RecordingDestination::None),
                                                                      u"Recording/PlaylistDestination"_s);
    m_settings->createSetting<Internal::RecordingPlaylistName>(tr("Recordings"), u"Recording/PlaylistName"_s);
    m_settings->createSetting<Internal::PlaylistTrackPreloadCount>(2000, u"Playlist/TrackPreloadCount"_s);
    m_settings->createSetting<Internal::PlaylistInlineTagEditing>(false, u"PlaylistWidget/InlineTagEditing"_s);
    m_settings->createSetting<Internal::PlaylistInlineEditDelayMs>(600, u"PlaylistWidget/InlineEditDelayMs"_s);
    m_settings->createSetting<Internal::ContextMenuTrackDisabledSections>(
        QStringList{
            QString::fromLatin1(Constants::Actions::SendToQueue), QString::fromLatin1(Constants::Actions::ToggleLove),
            QString::fromLatin1(Constants::Actions::LoveTracks), QString::fromLatin1(Constants::Actions::UnloveTracks),
            QString::fromLatin1(ContextMenuIds::TrackSelection::Library)},
        u"Interface/ContextMenuTrackDisabledSections"_s);
    m_settings->createSetting<Internal::ContextMenuPlaylistDisabledSections>(
        QStringList{QString::fromLatin1(Constants::Actions::AddToPlaylist),
                    QString::fromLatin1(Constants::Actions::SendToQueue)},
        u"Interface/ContextMenuPlaylistDisabledSections"_s);
    m_settings->createSetting<Internal::ContextMenuTrackLayout>(QStringList{}, u"Interface/ContextMenuTrackLayout"_s);
    m_settings->createSetting<Internal::ContextMenuPlaylistLayout>(QStringList{},
                                                                   u"Interface/ContextMenuPlaylistLayout"_s);
    m_settings->createSetting<Internal::ContextMenuLibraryTreeDisabledSections>(
        QStringList{QString::fromLatin1(Constants::Actions::AddToPlaylist),
                    QString::fromLatin1(Constants::Actions::SendToQueue)},
        u"Interface/ContextMenuLibraryTreeDisabledSections"_s);
    m_settings->createSetting<Internal::ContextMenuLibraryTreeLayout>(QStringList{},
                                                                      u"Interface/ContextMenuLibraryTreeLayout"_s);
    m_settings->createSetting<Internal::ContextMenuDirBrowserDisabledSections>(
        QStringList{QString::fromLatin1(Constants::Actions::AddToPlaylist),
                    QString::fromLatin1(ContextMenuIds::DirBrowser::SendQueue)},
        u"Interface/ContextMenuDirBrowserDisabledSections"_s);
    m_settings->createSetting<Internal::ContextMenuDirBrowserLayout>(QStringList{},
                                                                     u"Interface/ContextMenuDirBrowserLayout"_s);
    m_settings->createSetting<Internal::ContextMenuLayoutEditingDisabledSections>(
        QStringList{}, u"Interface/ContextMenuLayoutEditingDisabledSections"_s);
    m_settings->createSetting<Internal::ContextMenuLayoutEditingLayout>(QStringList{},
                                                                        u"Interface/ContextMenuLayoutEditingLayout"_s);
    m_settings->createSetting<Internal::ContextMenuQueueViewerDisabledSections>(
        QStringList{QString::fromLatin1(Constants::Actions::AddToPlaylist)},
        u"Interface/ContextMenuQueueViewerDisabledSections"_s);
    m_settings->createSetting<Internal::ContextMenuQueueViewerLayout>(QStringList{},
                                                                      u"Interface/ContextMenuQueueViewerLayout"_s);
    m_settings->createSetting<Internal::PropertiesSidebarTrackScript>(u"[%track%. ]%title%"_s,
                                                                      u"Interface/PropertiesSidebarTrackScript "_s);
    m_settings->createSetting<Internal::NowPlayingOutputEnabled>(false, u"NowPlayingOutput/Enabled"_s);
    m_settings->createSetting<Internal::NowPlayingOutputScript>(u"[%artist% - ]%title%"_s,
                                                                u"NowPlayingOutput/Script"_s);
    m_settings->createSetting<Internal::NowPlayingOutputUpdateEvents>(
        static_cast<int>(NowPlayingOutputService::DefaultEvents), u"NowPlayingOutput/UpdateEvents"_s);
    m_settings->createSetting<Internal::NowPlayingOutputTargets>(static_cast<int>(NowPlayingOutputService::NoOutput),
                                                                 u"NowPlayingOutput/Targets"_s);
    m_settings->createSetting<Internal::NowPlayingOutputFilePath>(u""_s, u"NowPlayingOutput/OutputFilePath"_s);
    m_settings->createSetting<Internal::NowPlayingOutputOptions>(
        static_cast<int>(NowPlayingOutputService::OutputDefaultOptions), u"NowPlayingOutput/Options"_s);
    m_settings->createSetting<Internal::NowPlayingOutputAppendLineLimit>(0, u"NowPlayingOutput/AppendLineLimit"_s);
    m_settings->createSetting<Internal::OutputDeviceRefreshMs>(0, u"Engine/OutputDeviceRefreshMs"_s);

    const auto scriptEditorFont = m_settings->fileValue(u"Interface/ScriptEditor/Font"_s);
    if(scriptEditorFont.canConvert<QFont>()) {
        auto theme           = m_settings->value<CustomTheme>().value<FyTheme>();
        const auto className = u"Fooyin::ScriptEditorTextEdit"_s;
        if(!theme.fonts.contains(className)) {
            theme.fonts.insert(className, scriptEditorFont.value<QFont>());
            m_settings->set<CustomTheme>(QVariant::fromValue(theme));
        }
    }
    m_settings->fileRemove(u"Interface/ScriptEditor/Font"_s);
    m_settings->fileRemove(u"Interface/ScriptEditor/FontFamily"_s);
    m_settings->fileRemove(u"Interface/ScriptEditor/FontSize"_s);

    m_settings->createTempSetting<Settings::Gui::TrackEditorAppearance>(QVariant::fromValue(trackEditorAppearance()));

    m_settings->subscribe<LoveHeartSize>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<StarRatingSize>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<UseCustomRatingSymbols>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<RatingSymbolFont>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<LoveHeartColour>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<UnlovedHeartColour>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<RatingOneStarColour>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<RatingTwoStarColour>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<RatingThreeStarColour>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<RatingFourStarColour>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<RatingFiveStarColour>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<UnratedStarColour>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<LoveEditorOnlyOnHover>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<RatingEditorOnlyOnHover>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<RatingFullStarSymbol>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<RatingHalfStarSymbol>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<RatingEmptyStarSymbol>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<UseCustomLoveSymbols>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<LovedSymbol>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<UnlovedSymbol>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
    m_settings->subscribe<LoveSymbolFont>(this, &GuiSettings::scheduleTrackEditorAppearanceUpdate);
}

void GuiSettings::timerEvent(QTimerEvent* event)
{
    if(event->timerId() == m_editorAppearanceTimer.timerId()) {
        m_editorAppearanceTimer.stop();
        m_settings->set<Settings::Gui::TrackEditorAppearance>(QVariant::fromValue(trackEditorAppearance()));
        return;
    }
    QObject::timerEvent(event);
}

void GuiSettings::scheduleTrackEditorAppearanceUpdate()
{
    if(!m_editorAppearanceTimer.isActive()) {
        m_editorAppearanceTimer.start(10, this);
    }
}

TrackEditorAppearance GuiSettings::trackEditorAppearance() const
{
    auto symbols    = Gui::ratingEditorSymbols(*m_settings);
    auto symbolFont = symbols ? m_settings->value<Settings::Gui::RatingSymbolFont>().value<QFont>() : QFont{};
    std::optional<LoveSymbols> loveSymbols;
    if(m_settings->value<Settings::Gui::UseCustomLoveSymbols>()) {
        loveSymbols = LoveSymbols{.lovedSymbol   = m_settings->value<Settings::Gui::LovedSymbol>(),
                                  .unlovedSymbol = m_settings->value<Settings::Gui::UnlovedSymbol>()};
    }
    auto loveFont = loveSymbols ? m_settings->value<Settings::Gui::LoveSymbolFont>().value<QFont>() : QFont{};
    return {.loveHeartSize           = m_settings->value<Settings::Gui::LoveHeartSize>(),
            .starRatingSize          = m_settings->value<Settings::Gui::StarRatingSize>(),
            .loveHeartColour         = Gui::loveHeartColour(*m_settings),
            .unlovedHeartColour      = Gui::unlovedHeartColour(*m_settings),
            .ratingStarColours       = Gui::ratingStarColours(*m_settings),
            .unratedStarColour       = Gui::unratedStarColour(*m_settings),
            .ratingSymbols           = std::move(symbols),
            .ratingSymbolFont        = std::move(symbolFont),
            .loveEditorOnlyOnHover   = m_settings->value<Settings::Gui::LoveEditorOnlyOnHover>(),
            .ratingEditorOnlyOnHover = m_settings->value<Settings::Gui::RatingEditorOnlyOnHover>(),
            .loveSymbols             = std::move(loveSymbols),
            .loveSymbolFont          = std::move(loveFont)};
}
} // namespace Fooyin
