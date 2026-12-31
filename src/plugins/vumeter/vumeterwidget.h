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

#include <core/engine/audioformat.h>
#include <core/engine/levelframe.h>
#include <gui/fywidget.h>
#include <gui/widgets/backgroundconfig.h>

#include <QVariant>

class QJsonObject;

namespace Fooyin {
class BackgroundImageSource;
class CoverRepository;
class EngineController;
class PlayerController;
class SettingsManager;
class TrackSelectionController;
class WidgetBackground;

namespace VuMeter {
class VuMeterWidgetPrivate;

class VuMeterWidget : public FyWidget,
                      public BackgroundConfigurableWidget<VuMeterWidget>
{
    Q_OBJECT
    Q_INTERFACES(Fooyin::BackgroundConfigurable)

    friend class BackgroundConfigurableWidget;

public:
    enum class Type : uint8_t
    {
        Peak = 0,
        Rms
    };

    explicit VuMeterWidget(Type type, EngineController* engine, PlayerController* playerController,
                           CoverRepository* coverRepository, TrackSelectionController* selectionController,
                           SettingsManager* settings, QWidget* parent = nullptr);
    ~VuMeterWidget() override;

    [[nodiscard]] QString name() const override;
    [[nodiscard]] QString layoutName() const override;
    void saveLayoutData(QJsonObject& layout) override;
    void loadLayoutData(const QJsonObject& layout) override;
    void populateContextMenu(QMenu* menu) override;

    void renderLevel(const LevelFrame& frame);

    [[nodiscard]] Type type() const;
    [[nodiscard]] Qt::Orientation orientation() const;
    void setOrientation(Qt::Orientation orientation);
    void setChannelSpacing(int size);
    void setBarSize(int size);
    void setBarSpacing(int size);
    void setBarSections(int count);
    void setSectionSpacing(int size);

    [[nodiscard]] QSize minimumSizeHint() const override;
    [[nodiscard]] QSize sizeHint() const override;

    struct ConfigData
    {
        int peakHoldTimeMs{500};
        int falloffTime{13};
        int peakFalloffTime{13};
        bool showPeaks{false};
        bool showTopLabels{false};
        bool showBottomLabels{false};
        bool showLeftLabels{false};
        bool showRightLabels{false};
        bool rightAlignScaleLabels{false};
        int updateFps{40};
        int channelSpacing{1};
        int barSize{0};
        int barSpacing{1};
        int barSections{1};
        int sectionSpacing{1};
        bool clearWhenPaused{false};
        QVariant meterColours;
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

Q_SIGNALS:
    void configChanged();

protected:
    void resizeEvent(QResizeEvent* event) override;
    void timerEvent(QTimerEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

    void openConfigDialog() override;

private:
    void applyBackground();

    [[nodiscard]] QString settingsKey(QStringView key) const;

    SettingsManager* m_settings;
    BackgroundImageSource* m_backgroundSource;
    WidgetBackground* m_background;
    ConfigData m_config;

    std::unique_ptr<VuMeterWidgetPrivate> p;
};
} // namespace VuMeter
} // namespace Fooyin
