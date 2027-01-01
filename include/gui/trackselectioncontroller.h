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

#include <core/playlist/playlist.h>
#include <utils/id.h>

#include <QObject>

#include <functional>
#include <optional>
#include <vector>

class QAction;
class QComboBox;
class QMenu;
class QWidget;

namespace Fooyin {
class ActionManager;
class AudioLoader;
class SettingsManager;
class PlaylistController;
class TrackSelectionControllerPrivate;
class WidgetContext;

struct FYGUI_EXPORT TrackSelection
{
    TrackList tracks;
    PlaylistTrackList playbackGroupTracks;
    std::optional<int> playbackGroupCurrentIndex;
    PlaylistTrackList playbackViewTracks;
    std::optional<int> playbackViewCurrentIndex;
    std::optional<UId> playlistId;
    std::vector<int> playlistIndexes;
    std::vector<UId> playlistEntryIds;
    std::optional<int> primaryPlaylistIndex;
    bool playbackOnSend{false};
    bool playlistBacked{false};

    bool operator==(const TrackSelection& other) const = default;
};

struct FYGUI_EXPORT TrackSelectionTarget
{
    TrackSelection selection;
    WidgetContext* context{nullptr};
};

enum class TrackAction
{
    None = 0,
    AddCurrentPlaylist,
    AddActivePlaylist,
    SendCurrentPlaylist,
    SendNewPlaylist,
    Play,
    AddToQueue,
    SendToQueue,
    QueueNext,
    AddCurrentPlaylistAndPlayIfStopped,
    PlayResultsPlaylist,
    ReplaceResultsPlaylist
};

enum class TrackContextMenuArea : uint8_t
{
    Track = 0,
    Queue,
    Playlist
};

struct FYGUI_EXPORT TrackContextMenuNodeInfo
{
    Id id;
    std::optional<Id> parentId;
    QString title;
    TrackContextMenuArea area{TrackContextMenuArea::Track};
    bool isSeparator{false};
    bool isSubmenu{false};
};

enum class ActionGroup : uint8_t
{
    Playlist = 1 << 0,
    Queue    = 1 << 1,
    All      = Playlist | Queue
};
Q_DECLARE_FLAGS(ActionGroups, ActionGroup)

namespace PlaylistAction {
enum ActionOption : uint8_t
{
    None                     = 0,
    Switch                   = 1 << 0,
    PreservePlaybackPlaylist = 1 << 1,
    StartPlayback            = 1 << 2,
    TempPlaylist             = 1 << 3
};
Q_DECLARE_FLAGS(ActionOptions, ActionOption)
} // namespace PlaylistAction

struct ResultsPlaylistOptions
{
    QString name;
    bool show{true};
    bool preservePlayback{true};
};

// Capture before async loading so later UI changes can't redirect the action
struct BrowsingAction
{
    TrackAction action{TrackAction::None};
    PlaylistAction::ActionOptions options;
    std::optional<UId> playlistId;
    ResultsPlaylistOptions results;
    QString playlistName;
    bool appendToNamedPlaylist{false};
};

class FYGUI_EXPORT TrackSelectionController : public QObject
{
    Q_OBJECT

public:
    using TrackContextMenuRenderer = std::function<void(QMenu* menu, const TrackSelection& selection)>;

    TrackSelectionController(ActionManager* actionManager, AudioLoader* audioLoader, SettingsManager* settings,
                             PlaylistController* playlistController, QObject* parent = nullptr);
    ~TrackSelectionController() override;

    //! Focus-sensitive selection used by track actions.
    [[nodiscard]] bool hasTracks() const;
    [[nodiscard]] const TrackSelection* selectedSelection() const;
    [[nodiscard]] Track selectedTrack() const;
    [[nodiscard]] TrackList selectedTracks() const;
    [[nodiscard]] int selectedTrackCount() const;

    //! Last selection provided by a track-selection context, retained when focus moves to a non-selection widget.
    [[nodiscard]] const TrackSelection* displaySelection() const;
    [[nodiscard]] Track displayTrack() const;
    [[nodiscard]] TrackList displayTracks() const;
    [[nodiscard]] bool hasDisplayTracks() const;

    [[nodiscard]] std::optional<TrackSelectionTarget> activeSelectionTarget() const;
    [[nodiscard]] std::optional<TrackSelectionTarget> playlistSelectionTarget(const UId& playlistId) const;
    [[nodiscard]] std::optional<bool> selectionActionEnabled(const QAction* action) const;
    [[nodiscard]] std::optional<bool> selectionActionEnabled(const QAction* action,
                                                             const TrackSelection& selection) const;

    //! Supplies target-specific availability for actions. An empty validator removes the registration.
    void setSelectionActionValidator(QAction* action, const std::function<bool(const TrackSelection&)>& validator);

    void changeSelectedTracks(WidgetContext* context, const TrackSelection& selection);
    void changePlaybackOnSend(WidgetContext* context, bool enabled);

    void addTrackContextMenu(QMenu* menu) const;
    void addTrackContextMenu(QMenu* menu, WidgetContext* context) const;
    void addTrackContextMenu(QMenu* menu, const TrackSelection& selection) const;

    //! Builds a registered submenu for the supplied tracks each time it opens. Returns null if unavailable.
    QMenu* createTrackContextSubmenu(const Id& id, QWidget* parent, const std::function<TrackList()>& tracks) const;

    void addTrackQueueContextMenu(QMenu* menu) const;
    void addTrackPlaylistContextMenu(QMenu* menu) const;
    void addTrackAddToPlaylistContextMenu(QMenu* menu) const;
    void addTrackAddToPlaylistContextMenu(QMenu* menu, WidgetContext* context) const;
    void addTrackAddToOtherPlaylistContextMenu(QMenu* menu) const;
    void addTrackAddToOtherPlaylistContextMenu(QMenu* menu, WidgetContext* context) const;

    bool registerTrackContextSubmenu(QObject* owner, TrackContextMenuArea area, const Id& parentId, const Id& id,
                                     const QString& title, const Id& beforeId = {});
    bool registerTrackContextAction(QObject* owner, TrackContextMenuArea area, const Id& parentId, const Id& id,
                                    const QString& title, const TrackContextMenuRenderer& renderer,
                                    const Id& beforeId = {});
    bool registerTrackContextSeparator(QObject* owner, TrackContextMenuArea area, const Id& parentId, const Id& id,
                                       const Id& beforeId = {});
    bool registerTrackContextDynamicSubmenu(QObject* owner, TrackContextMenuArea area, const Id& parentId, const Id& id,
                                            const QString& title, const TrackContextMenuRenderer& renderer,
                                            const Id& beforeId = {});
    [[nodiscard]] std::vector<TrackContextMenuNodeInfo> trackContextMenuNodes() const;

    static void addAction(QComboBox* box, const QString& text, TrackAction action);
    static void addStandardActions(QComboBox* box, ActionGroups groups = ActionGroup::All);
    static bool setCurrentAction(QComboBox* box, int actionValue);

    void executeAction(TrackAction action, PlaylistAction::ActionOptions options = {},
                       const QString& playlistName = {});

    //! Capture the current or playing playlist before loading tracks.
    [[nodiscard]] BrowsingAction prepareBrowsingAction(TrackAction action, bool startPlayback,
                                                       const ResultsPlaylistOptions& results = {}) const;
    void executeAction(const BrowsingAction& action, const TrackSelection& selection);
    void executeAction(const BrowsingAction& action, WidgetContext* context);
    //! Update the named browsing results playlist and optionally show it.
    bool updateResultsPlaylist(const TrackList& tracks, const ResultsPlaylistOptions& options);

    //! Starts a temporary playback sequence at @p trackIndex without changing the current selection.
    void startPlayback(const TrackList& tracks, int trackIndex = 0);

Q_SIGNALS:
    void actionDestinationsChanged();
    void actionExecuted(Fooyin::TrackAction action);
    void selectionChanged();
    void displaySelectionChanged();
    void requestPropertiesDialog(const Fooyin::TrackList& tracks);
    void requestArtworkSearch(const Fooyin::TrackList& tracks, bool quick);
    void requestArtworkAttach(const Fooyin::TrackList& tracks, Fooyin::Track::Cover type, const QString& filepath);
    void requestArtworkRemoval(const Fooyin::TrackList& tracks);

public Q_SLOTS:
    void tracksUpdated(const Fooyin::TrackList& tracks);
    void tracksRemoved(const Fooyin::TrackList& tracks);

private:
    std::unique_ptr<TrackSelectionControllerPrivate> p;
};
} // namespace Fooyin

Q_DECLARE_OPERATORS_FOR_FLAGS(Fooyin::ActionGroups)
Q_DECLARE_OPERATORS_FOR_FLAGS(Fooyin::PlaylistAction::ActionOptions)
