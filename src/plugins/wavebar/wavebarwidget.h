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

#include "settings/wavebarsettings.h"

#include <core/track.h>
#include <gui/fywidget.h>
#include <gui/trackdisplay.h>
#include <gui/widgets/backgroundconfig.h>

#include <QVariant>

class QJsonObject;

namespace Fooyin {
class ActionManager;
class AudioLoader;
class BackgroundImageSource;
class CoverRepository;
class PlayerController;
class SeekContainer;
class SettingsManager;
class TrackSelectionController;

namespace WaveBar {
class WaveBarCache;
class WaveformBuilder;
class WaveSeekBar;

class WaveBarWidget : public FyWidget,
                      public BackgroundConfigurableWidget<WaveBarWidget>
{
    Q_OBJECT
    Q_INTERFACES(Fooyin::BackgroundConfigurable)

    friend class BackgroundConfigurableWidget;

public:
    WaveBarWidget(std::shared_ptr<AudioLoader> audioLoader, std::shared_ptr<WaveBarCache> cache,
                  ActionManager* actionManager, PlayerController* playerController,
                  TrackSelectionController* trackSelection, CoverRepository* coverRepository, SettingsManager* settings,
                  QWidget* parent = nullptr);

    [[nodiscard]] QString name() const override;
    [[nodiscard]] QString layoutName() const override;
    void saveLayoutData(QJsonObject& layout) override;
    void loadLayoutData(const QJsonObject& layout) override;

    bool changeTrack(const Track& track, bool update = false);
    void reloadTrack(bool update = false);

    struct ConfigData
    {
        bool showLabels{false};
        bool showRemainingTime{false};
        bool showPlayedThreshold{false};
        int trackPreference{static_cast<int>(TrackDisplayPreference::PlayingTrack)};
        bool analyseRemoteFiles{false};
        bool showCursor{true};
        int cursorWidth{3};
        int mode{Default};
        int downmix{0};
        int barWidth{1};
        int barGap{0};
        int supersampleFactor{1};
        int peakDisplayMode{static_cast<int>(PeakDisplayMode::Maximum)};
        bool normaliseToPeak{false};
        bool decibelScale{false};
        double maxScale{1.0};
        int centreGap{0};
        double channelScale{0.9};
        QVariant colourOptions;
        BackgroundConfig background;
    };

    [[nodiscard]] ConfigData factoryConfig() const;
    [[nodiscard]] ConfigData defaultConfig() const;
    [[nodiscard]] const ConfigData& currentConfig() const;
    void saveDefaults(const ConfigData& config) const;
    void clearSavedDefaults() const;

    void applyConfig(const ConfigData& config);
    [[nodiscard]] ConfigData configFromLayout(const QJsonObject& layout) const;
    void saveConfigToLayout(const ConfigData& config, QJsonObject& layout) const;

    [[nodiscard]] int globalNumSamples() const;
    bool setGlobalNumSamples(int samples) const;
    static QString cacheSizeText();
    void requestClearCache();

Q_SIGNALS:
    void configChanged();
    void clearCacheRequested();
    void cacheClearFinished();

protected:
    void openConfigDialog() override;

    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    void applyBackground();

    void rescaleWaveform();
    void refreshTrack(bool update = false, bool force = false);
    [[nodiscard]] Track preferredTrack() const;
    [[nodiscard]] bool displayingCurrentTrack() const;
    void syncPlaybackState();
    void updatePlayedThresholdMarker();

    ActionManager* m_actionManager;
    PlayerController* m_playerController;
    TrackSelectionController* m_trackSelection;
    SettingsManager* m_settings;
    BackgroundImageSource* m_backgroundSource;

    SeekContainer* m_container;
    WaveSeekBar* m_seekbar;
    std::unique_ptr<WaveformBuilder> m_builder;
    ConfigData m_config;
    Track m_displayedTrack;
};
} // namespace WaveBar
} // namespace Fooyin
