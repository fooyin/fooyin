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

#include <core/player/playbackqueue.h>
#include <core/playlist/playlist.h>
#include <gui/coverartworktypes.h>
#include <gui/fywidget.h>
#include <gui/widgets/backgroundconfig.h>

#include "sortactionhandler.h"

#include <memory>
#include <optional>
#include <vector>

class QCloseEvent;
class QJsonObject;
class QMenu;
class QModelIndex;
class QMimeData;
class QShowEvent;

namespace Fooyin {
class ActionManager;
class Application;
class BackgroundImageSource;
class Command;
class AudioLoader;
class PlayerController;
class PlaylistInteractor;
class CoverRepository;
class QueueViewerModel;
class QueueViewerDelegate;
class QueueViewerView;
class SettingsManager;
class SortingRegistry;
class TrackSelectionController;
class WidgetContext;

class QueueViewer : public FyWidget,
                    public BackgroundConfigurableWidget<QueueViewer>
{
    Q_OBJECT
    Q_INTERFACES(Fooyin::BackgroundConfigurable)

    friend class BackgroundConfigurableWidget;

public:
    enum class DisplayMode : uint8_t
    {
        PlayingTracks = 0,
        UpcomingTracks,
    };

    explicit QueueViewer(Application* core, ActionManager* actionManager, PlaylistInteractor* playlistInteractor,
                         TrackSelectionController* selectionController, CoverRepository* coverRepository,
                         QWidget* parent = nullptr);

    [[nodiscard]] QString name() const override;
    [[nodiscard]] QString layoutName() const override;
    void saveLayoutData(QJsonObject& layout) override;
    void loadLayoutData(const QJsonObject& layout) override;

    [[nodiscard]] QSize sizeHint() const override;

    [[nodiscard]] bool isWindowWidget() const;

    struct ConfigData
    {
        QString displayScript;
        bool showCurrent{true};
        bool showIcon{true};
        std::optional<ArtworkSourcePreference> coverSource;
        QSize iconSize{36, 36};
        int artworkCornerRadius{0};
        bool showHeader{true};
        bool showScrollBar{true};
        bool alternatingRows{false};
        DisplayMode displayMode{DisplayMode::PlayingTracks};
        BackgroundConfig background{};
    };

    [[nodiscard]] ConfigData factoryConfig() const;
    [[nodiscard]] ConfigData defaultConfig() const;
    [[nodiscard]] const ConfigData& currentConfig() const;
    void saveDefaults(const ConfigData& config) const;
    void clearSavedDefaults() const;

    void applyConfig(const ConfigData& config);
    [[nodiscard]] ConfigData configFromLayout(const QJsonObject& layout) const;
    void saveConfigToLayout(const ConfigData& config, QJsonObject& layout) const;

Q_SIGNALS:
    void configChanged();
    void displayModeAvailabilityChanged(bool available);

protected:
    void contextMenuEvent(QContextMenuEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

    void openConfigDialog() override;

private:
    void applyBackground();

    struct ViewRowState
    {
        PlaylistTrack track;
        PlaybackQueueItemId queueItemId{0};
        int occurrence{0};
        bool currentRow{false};

        [[nodiscard]] bool isValid() const
        {
            return track.isValid();
        }
    };

    struct ViewState
    {
        ViewRowState current;
        ViewRowState top;
        std::vector<ViewRowState> selection;
        int scrollValue{0};
    };

    enum class QueueReorder : uint8_t
    {
        Randomise = 0,
        Reverse,
    };

    void setupActions();
    void setupConnections();

    void resetModel() const;
    void resetModelAndFollowCurrent() const;
    void scrollToCurrentTrack() const;
    void resumeUpdatesAfterTrackChange();
    void addSortMenu(QMenu* menu) const;
    void refreshSortActions();
    void updateSortActionState() const;
    [[nodiscard]] bool showsUpcomingTracks() const;

    [[nodiscard]] ViewState captureViewState() const;
    void restoreViewState(const ViewState& state) const;
    [[nodiscard]] ViewRowState viewRowState(const QModelIndex& index) const;
    [[nodiscard]] QModelIndex indexForViewRowState(const ViewRowState& state) const;

    [[nodiscard]] bool canRemoveSelected() const;
    [[nodiscard]] bool canQueueSelectedNext() const;
    [[nodiscard]] bool canClearQueue() const;
    void updateSelectedTracks() const;

    void handleRowsChanged() const;
    void playSelectedTrack() const;
    void queueSelectedTracksNext() const;
    void removeSelectedTracks() const;
    void stopAfterSelectedTrack() const;
    void handleQueueTracksMoved(int row, const QList<int>& indexes) const;
    void handleTracksDropped(int row, const QMimeData* mimeData) const;
    void handlePlaylistTracksDropped(int row, const QByteArray& mimeData) const;
    void handleQueueDoubleClicked(const QModelIndex& index) const;
    void randomiseTracks(SortScope scope);
    void reverseTracks(SortScope scope);
    void sortTracks(const QString& script, SortScope scope);
    void reorderTracks(QueueReorder reorder, SortScope scope);
    void reorderTracks(std::vector<PlaybackQueueItemId> reorderedIds);
    [[nodiscard]] std::vector<int> queueIndexesToSort(SortScope scope) const;
    [[nodiscard]] std::vector<int> selectedQueueIndexes() const;
    void insertQueueTracks(int row, const QueueTracks& tracks) const;

    void saveTopLevelState();
    void loadTopLevelState();

    ActionManager* m_actionManager;
    PlaylistInteractor* m_playlistInteractor;
    PlayerController* m_playerController;
    TrackSelectionController* m_selectionController;
    SortingRegistry* m_sortingRegistry;
    SettingsManager* m_settings;

    BackgroundImageSource* m_backgroundSource;
    QueueViewerView* m_view;
    QueueViewerDelegate* m_delegate;
    QueueViewerModel* m_model;
    WidgetContext* m_context;
    ConfigData m_config;

    QAction* m_remove;
    Command* m_removeCmd;

    QAction* m_playNow;
    QAction* m_queueNext;

    QAction* m_clear;
    Command* m_clearCmd;

    QAction* m_stopAfter;

    QAction* m_randomise;
    QAction* m_reverse;

    std::unique_ptr<SortActionHandler> m_sortActions;

    bool m_updatesPausedForTrackChange;
    int m_updatePauseToken;
    uint64_t m_sortRequestToken;
    bool m_topLevelStateLoaded;
};
} // namespace Fooyin
