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

#include "vumeterwidget.h"

#include "vumetercolours.h"

#include <core/engine/enginecontroller.h>
#include <gui/brushsource.h>
#include <gui/configdialog.h>
#include <gui/coverprovider.h>
#include <gui/frametimer.h>
#include <gui/guisettings.h>
#include <gui/widgets/backgroundimagesource.h>
#include <gui/widgets/widgetbackground.h>
#include <utils/settings/settingsmanager.h>
#include <utils/timeconstants.h>

#include <QActionGroup>
#include <QContextMenuEvent>
#include <QDialog>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QTimerEvent>

#include <cmath>

using namespace Qt::StringLiterals;

constexpr auto MaxChannels   = 20;
constexpr auto MinDb         = -60.0F;
constexpr auto MaxDb         = 3.0F;
constexpr auto DbRange       = MaxDb - MinDb;
constexpr auto TickInterval  = 10;
constexpr auto LegendPadding = 10;
constexpr auto DefaultFps    = Fooyin::Gui::FrameRate::Preset::Fps40;

// Settings
constexpr auto PeakHoldTimeKey          = u"PeakHoldTime";
constexpr auto PeakHoldTimeMsKey        = u"PeakHoldTimeMs";
constexpr auto FalloffTimeKey           = u"FalloffTime";
constexpr auto PeakFalloffTimeKey       = u"PeakFalloffTime";
constexpr auto ShowPeaksKey             = u"ShowPeaks";
constexpr auto ShowLegendKey            = u"ShowLegend"; // Depreciated
constexpr auto ShowTopLabelsKey         = u"ShowTopLabels";
constexpr auto ShowBottomLabelsKey      = u"ShowBottomLabels";
constexpr auto ShowLeftLabelsKey        = u"ShowLeftLabels";
constexpr auto ShowRightLabelsKey       = u"ShowRightLabels";
constexpr auto RightAlignScaleLabelsKey = u"RightAlignScaleLabels";
constexpr auto UpdateFpsKey             = u"UpdateFps";
constexpr auto ChannelSpacingKey        = u"ChannelSpacing";
constexpr auto BarSizeKey               = u"BarSize";
constexpr auto BarSpacingKey            = u"BarSpacing";
constexpr auto BarSectionsKey           = u"BarSections";
constexpr auto SectionSpacingKey        = u"SectionSpacing";
constexpr auto ClearWhenPausedKey       = u"ClearWhenPaused";
constexpr auto MeterColoursKey          = u"Colours";
constexpr auto BackgroundKey            = u"Background";

namespace {
float dbScale(float db)
{
    static constexpr auto scaleMin = 0.0F;
    static constexpr auto scaleMax = 1.0F;

    if(db < MinDb) {
        return scaleMin;
    }
    if(db > MaxDb) {
        return scaleMax;
    }

    const float scale = (db - MinDb) / (MaxDb - MinDb);
    return scale;
}

float dbOnRange(float db)
{
    return std::clamp<float>(db, MinDb, MaxDb);
}

float dbFromScale(float scale)
{
    return MinDb + (std::clamp(scale, 0.0F, 1.0F) * DbRange);
}

QString channelName(int channel)
{
    static const QStringList channelNames
        = {u"FL"_s,  u"FR"_s,  u"FC"_s,  u"LFE"_s, u"SL"_s,  u"SR"_s,   u"BL"_s,   u"BR"_s,  u"BC"_s,
           u"TFL"_s, u"TFR"_s, u"TBC"_s, u"TML"_s, u"TMR"_s, u"TFLR"_s, u"TFRL"_s, u"TBR"_s, u"TBL"_s};

    if(channel >= 0 && channel < channelNames.size()) {
        return channelNames.at(channel);
    }

    return u"Unknown"_s;
}
} // namespace

#include "vumeterconfigwidget.h"

namespace Fooyin::VuMeter {
class VuMeterWidgetPrivate
{
public:
    explicit VuMeterWidgetPrivate(VuMeterWidget* self, VuMeterWidget::Type type, EngineController* engine);

    void reset();
    void updateSize();

    void calculatePeak();
    void updateChannelLevels(int channel, double elapsedTime, qint64 peakTime, float falloff, float peakFalloff,
                             bool& zeroLevel);
    QRect calculateUpdateRect(int channel);
    void createGradient();
    void setUpdateFps(int fps);

    bool setOrientation(Qt::Orientation orientation);

    void invalidateStaticLayer();
    void ensureStaticLayer();
    [[nodiscard]] QRectF staticLayerSourceRect(const QRect& logicalRect) const;

    [[nodiscard]] float channelSize() const;
    [[nodiscard]] float barSize() const;
    [[nodiscard]] float dbToSize(float db) const;
    [[nodiscard]] float dbToPos(float db) const;

    [[nodiscard]] bool isHorizontal() const;

    [[nodiscard]] float channelX(int channel) const;
    [[nodiscard]] float channelY(int channel) const;

    void drawLegend(QPainter& painter);
    void drawChannel(QPainter& painter, float start, int channel, float size);
    void drawHorizontalBars(QPainter& painter, float x, float y, float channelLevel, float channelSize,
                            float start) const;
    void drawVerticalBars(QPainter& painter, float x, float channelLevel, float channelSize, float start) const;

    void engineStateChanged(Engine::PlaybackState state);

    VuMeterWidget* m_self;

    AudioFormat m_format;
    std::array<float, MaxChannels> m_channelDbLevels;
    std::array<float, MaxChannels> m_channelPeaks;
    std::array<double, MaxChannels> m_peakHoldRemainingMs;

    VuMeterWidget::Type m_type{VuMeterWidget::Type::Peak};
    Qt::Orientation m_orientation{Qt::Horizontal};
    bool m_autoOrientation{true};
    bool m_showPeaks{false};
    float m_channelSpacing{1};
    bool m_showTopLabels{false};
    bool m_showBottomLabels{false};
    bool m_showLeftLabels{false};
    bool m_showRightLabels{false};
    bool m_rightAlignScaleLabels{false};
    float m_barSize{0};
    float m_barSpacing{1};
    int m_barSections{1};
    float m_sectionSpacing{1};
    qint64 m_peakHoldTimeMs{500};
    float m_falloffPerMs{13.0F / static_cast<float>(Time::MsPerSecond)};
    float m_peakFalloffPerMs{13.0F / static_cast<float>(Time::MsPerSecond)};

    float m_meterWidth{0};
    float m_meterHeight{0};
    float m_meterX{0};
    float m_meterY{0};
    float m_horizontalLabelSize{0};
    float m_verticalLabelSize{0};
    bool m_drawScaleLabels{false};
    bool m_drawChannelLabels{false};
    bool m_changingTrack{false};
    bool m_stopping{false};
    bool m_paused{false};

    Colours m_colours;
    QBrush m_gradient;
    QPixmap m_staticLayer;
    QSize m_staticLayerSize;
    qreal m_staticLayerDpr{1.0};
    bool m_staticLayerDirty{true};
    Gui::FrameTimer m_updateTimer;
    QElapsedTimer m_elapsedTimer;
    int m_updateFps{Gui::FrameRate::toFps(DefaultFps)};

    std::array<float, MaxChannels> m_previousChannelDbLevels{0.0F};
    std::array<float, MaxChannels> m_previousChannelPeaks{0.0F};
};

VuMeterWidgetPrivate::VuMeterWidgetPrivate(VuMeterWidget* self, VuMeterWidget::Type type, EngineController* engine)
    : m_self{self}
    , m_type{type}
{
    m_format.setSampleFormat(SampleFormat::F32);

    engineStateChanged(engine->engineState());

    QObject::connect(engine, &EngineController::engineStateChanged, m_self,
                     [this](Engine::PlaybackState state) { engineStateChanged(state); });
    QObject::connect(engine, &EngineController::trackChanged, m_self, [this] {
        m_changingTrack = true;
        updateSize();
    });

    reset();
    updateSize();
}

void VuMeterWidgetPrivate::reset()
{
    std::ranges::fill(m_channelDbLevels, MinDb);
    std::ranges::fill(m_channelPeaks, MinDb);
    std::ranges::fill(m_peakHoldRemainingMs, 0);
    std::ranges::fill(m_previousChannelDbLevels, MinDb);
    std::ranges::fill(m_previousChannelPeaks, MinDb);
}

void VuMeterWidgetPrivate::updateSize()
{
    const auto width  = static_cast<float>(m_self->width());
    const auto height = static_cast<float>(m_self->height());

    m_drawScaleLabels     = false;
    m_drawChannelLabels   = false;
    m_meterX              = 0;
    m_meterY              = 0;
    m_meterHeight         = height;
    m_meterWidth          = width;
    m_horizontalLabelSize = 0;
    m_verticalLabelSize   = 0;

    const QFontMetrics fm{m_self->fontMetrics()};
    const auto textRect        = fm.boundingRect(u"-60dB"_s);
    const int channelCount     = std::max(1, m_format.channelCount());
    const int channelSpacing   = static_cast<int>(m_channelSpacing) * (channelCount - 1);
    const int channelTextWidth = std::max(fm.horizontalAdvance(u"TFLR"_s), fm.horizontalAdvance(u"Unknown"_s));

    static constexpr auto TickSpaces = static_cast<int>((0.0F - MinDb) / TickInterval);

    if(isHorizontal()) {
        m_horizontalLabelSize = static_cast<float>(textRect.height() + LegendPadding);
        m_verticalLabelSize   = static_cast<float>(channelTextWidth + 5);

        const bool scaleLabelsRequested   = m_showTopLabels || m_showBottomLabels;
        const bool channelLabelsRequested = m_showLeftLabels || m_showRightLabels;
        const float requestedScaleMargins
            = m_horizontalLabelSize * static_cast<float>(m_showTopLabels + m_showBottomLabels);
        const float requestedChannelMargins
            = m_verticalLabelSize * static_cast<float>(m_showLeftLabels + m_showRightLabels);

        const auto scaleLabelsFit = [&](float availableWidth) {
            return height > requestedScaleMargins
                && availableWidth >= static_cast<float>(TickSpaces * (textRect.width() + LegendPadding));
        };
        const auto channelLabelsFit = [&](float availableHeight) {
            return width > requestedChannelMargins
                && availableHeight >= static_cast<float>((channelCount * fm.height()) + channelSpacing);
        };

        m_drawScaleLabels        = scaleLabelsRequested && scaleLabelsFit(width);
        const float scaleMargins = m_drawScaleLabels ? requestedScaleMargins : 0;
        m_drawChannelLabels      = channelLabelsRequested && channelLabelsFit(height - scaleMargins);

        const float channelMargins    = m_drawChannelLabels ? requestedChannelMargins : 0;
        m_drawScaleLabels             = scaleLabelsRequested && scaleLabelsFit(width - channelMargins);
        const float finalScaleMargins = m_drawScaleLabels ? requestedScaleMargins : 0;
        m_drawChannelLabels           = channelLabelsRequested && channelLabelsFit(height - finalScaleMargins);
    }
    else {
        m_horizontalLabelSize = static_cast<float>(textRect.height() + 5);
        m_verticalLabelSize   = static_cast<float>(textRect.width() + LegendPadding);

        const bool scaleLabelsRequested   = m_showLeftLabels || m_showRightLabels;
        const bool channelLabelsRequested = m_showTopLabels || m_showBottomLabels;
        const float requestedScaleMargins
            = m_verticalLabelSize * static_cast<float>(m_showLeftLabels + m_showRightLabels);
        const float requestedChannelMargins
            = m_horizontalLabelSize * static_cast<float>(m_showTopLabels + m_showBottomLabels);

        const auto scaleLabelsFit = [&](float availableHeight) {
            return width > requestedScaleMargins
                && availableHeight >= static_cast<float>(TickSpaces * (fm.height() + 2));
        };
        const auto channelLabelsFit = [&](float availableWidth) {
            return height > requestedChannelMargins
                && availableWidth >= static_cast<float>((channelCount * channelTextWidth) + channelSpacing);
        };

        m_drawScaleLabels        = scaleLabelsRequested && scaleLabelsFit(height);
        const float scaleMargins = m_drawScaleLabels ? requestedScaleMargins : 0;
        m_drawChannelLabels      = channelLabelsRequested && channelLabelsFit(width - scaleMargins);

        const float channelMargins    = m_drawChannelLabels ? requestedChannelMargins : 0;
        m_drawScaleLabels             = scaleLabelsRequested && scaleLabelsFit(height - channelMargins);
        const float finalScaleMargins = m_drawScaleLabels ? requestedScaleMargins : 0;
        m_drawChannelLabels           = channelLabelsRequested && channelLabelsFit(width - finalScaleMargins);
    }

    const bool drawTopLabels    = m_showTopLabels && (isHorizontal() ? m_drawScaleLabels : m_drawChannelLabels);
    const bool drawBottomLabels = m_showBottomLabels && (isHorizontal() ? m_drawScaleLabels : m_drawChannelLabels);
    const bool drawLeftLabels   = m_showLeftLabels && (isHorizontal() ? m_drawChannelLabels : m_drawScaleLabels);
    const bool drawRightLabels  = m_showRightLabels && (isHorizontal() ? m_drawChannelLabels : m_drawScaleLabels);

    m_meterX      = drawLeftLabels ? m_verticalLabelSize : 0;
    m_meterY      = drawTopLabels ? m_horizontalLabelSize : 0;
    m_meterWidth  = width - m_meterX - (drawRightLabels ? m_verticalLabelSize : 0);
    m_meterHeight = height - m_meterY - (drawBottomLabels ? m_horizontalLabelSize : 0);

    createGradient();
    invalidateStaticLayer();
}

void VuMeterWidgetPrivate::calculatePeak()
{
    const double elapsedTime = static_cast<double>(m_elapsedTimer.nsecsElapsed()) / static_cast<double>(Time::NsPerMs);
    m_elapsedTimer.restart();
    const auto peakTime    = m_peakHoldTimeMs;
    const auto falloff     = m_falloffPerMs;
    const auto peakFalloff = m_peakFalloffPerMs;

    QRect updateRect;

    bool m_zeroLevel{true};

    const int channels = m_format.channelCount();
    for(int channel{0}; channel < channels; ++channel) {
        updateChannelLevels(channel, elapsedTime, peakTime, falloff, peakFalloff, m_zeroLevel);
        updateRect                            = updateRect.united(calculateUpdateRect(channel));
        m_previousChannelDbLevels.at(channel) = m_channelDbLevels.at(channel);
        m_previousChannelPeaks.at(channel)    = m_channelPeaks.at(channel);
    }

    if(m_stopping && m_zeroLevel) {
        m_stopping = false;
        m_updateTimer.stop();
    }

    if(m_changingTrack || !updateRect.isValid()) {
        m_changingTrack = false;
        m_self->update();
    }
    else {
        m_self->update(updateRect);
    }
}

void VuMeterWidgetPrivate::updateChannelLevels(int channel, double elapsedTime, qint64 peakTime, float falloff,
                                               float peakFalloff, bool& zeroLevel)
{
    float& level       = m_channelDbLevels.at(channel);
    float& peak        = m_channelPeaks.at(channel);
    double& peakHoldMs = m_peakHoldRemainingMs.at(channel);

    const auto decay     = static_cast<float>(elapsedTime) * falloff;
    const auto peakDecay = static_cast<float>(elapsedTime) * peakFalloff;

    level = dbFromScale(dbScale(level) - decay);

    if(level > MinDb || peak > MinDb) {
        zeroLevel = false;
    }

    if(level > peak) {
        peak       = level;
        peakHoldMs = static_cast<double>(peakTime);
    }
    else if(peakHoldMs > 0) {
        peakHoldMs = std::max(0.0, peakHoldMs - elapsedTime);
    }
    else {
        peak = std::max(level, dbFromScale(dbScale(peak) - peakDecay));
    }
}

QRect VuMeterWidgetPrivate::calculateUpdateRect(int channel)
{
    const auto barSize = static_cast<int>(m_barSize + m_barSpacing);

    if(isHorizontal()) {
        const int y        = static_cast<int>(channelY(channel));
        const int meterX   = static_cast<int>(m_meterX);
        const int oldX     = meterX + static_cast<int>(dbToSize(m_previousChannelDbLevels.at(channel)));
        const int oldPeakX = meterX + static_cast<int>(dbToSize(m_previousChannelPeaks.at(channel)));
        const int levelX   = meterX + static_cast<int>(dbToSize(m_channelDbLevels.at(channel)));
        const int peakX    = meterX + static_cast<int>(dbToSize(m_channelPeaks.at(channel)));

        const int minX = std::min({oldX, oldPeakX, levelX, peakX});
        const int maxX = std::max({oldX, oldPeakX, levelX, peakX});

        int snappedMinX       = meterX + (((minX - meterX) / barSize) * barSize);
        const int snappedMaxX = meterX + (((maxX - meterX + barSize - 1) / barSize) * barSize);
        int width             = snappedMaxX - snappedMinX;

        if(snappedMinX - (2 * barSize) > meterX) {
            snappedMinX -= (2 * barSize);
            width += (4 * barSize);
        }

        return {snappedMinX, y, width, static_cast<int>(channelSize()) + 1};
    }

    const int x        = static_cast<int>(channelX(channel));
    const int oldY     = static_cast<int>(dbToPos(m_previousChannelDbLevels.at(channel)));
    const int oldPeakY = static_cast<int>(dbToPos(m_previousChannelPeaks.at(channel)));
    const int levelY   = static_cast<int>(dbToPos(m_channelDbLevels.at(channel)));
    const int peakY    = static_cast<int>(dbToPos(m_channelPeaks.at(channel)));

    const int minY = std::min({oldY, oldPeakY, levelY, peakY});
    const int maxY = std::max({oldY, oldPeakY, levelY, peakY});

    const auto meterY     = static_cast<int>(m_meterY);
    int snappedMinY       = meterY + (((minY - meterY) / barSize) * barSize);
    const int snappedMaxY = meterY + (((maxY - meterY + barSize - 1) / barSize) * barSize);
    int height            = snappedMaxY - snappedMinY;

    if(snappedMinY - (2 * barSize) > meterY) {
        snappedMinY -= (2 * barSize);
        height += (4 * barSize);
    }

    return {x, snappedMinY, static_cast<int>(channelSize()) + 1, height};
}

void VuMeterWidgetPrivate::createGradient()
{
    const QRectF bounds{m_meterX, m_meterY, m_meterWidth, m_meterHeight};
    m_gradient = resolveBrush(m_colours.gradient(), m_self->palette(), QPalette::Active, bounds, m_orientation,
                              m_orientation == Qt::Vertical);
}

void VuMeterWidgetPrivate::setUpdateFps(int fps)
{
    m_updateFps = Gui::FrameRate::clampFps(fps);
    if(m_updateTimer.isActive()) {
        m_updateTimer.start(m_updateFps, m_self);
    }
}

bool VuMeterWidgetPrivate::setOrientation(Qt::Orientation orientation)
{
    if(m_orientation == orientation) {
        return false;
    }

    m_orientation = orientation;
    updateSize();
    m_self->updateGeometry();
    m_self->update();
    return true;
}

void VuMeterWidgetPrivate::invalidateStaticLayer()
{
    m_staticLayerDirty = true;
}

void VuMeterWidgetPrivate::ensureStaticLayer()
{
    const QSize targetSize = m_self->size();
    const qreal targetDpr  = m_self->devicePixelRatioF();
    const bool dprChanged  = std::abs(targetDpr - m_staticLayerDpr) > 0.001;

    if(targetSize.isEmpty()) {
        m_staticLayer      = {};
        m_staticLayerSize  = {};
        m_staticLayerDpr   = targetDpr;
        m_staticLayerDirty = true;
        return;
    }

    if(!m_staticLayerDirty && m_staticLayerSize == targetSize && !dprChanged) {
        return;
    }

    m_staticLayerSize = targetSize;
    m_staticLayerDpr  = targetDpr;

    m_staticLayer = QPixmap{static_cast<int>(std::ceil(static_cast<qreal>(targetSize.width()) * targetDpr)),
                            static_cast<int>(std::ceil(static_cast<qreal>(targetSize.height()) * targetDpr))};

    m_staticLayer.setDevicePixelRatio(targetDpr);
    m_staticLayer.fill(Qt::transparent);

    QPainter staticPainter{&m_staticLayer};
    drawLegend(staticPainter);

    m_staticLayerDirty = false;
}

QRectF VuMeterWidgetPrivate::staticLayerSourceRect(const QRect& logicalRect) const
{
    return {static_cast<qreal>(logicalRect.x()) * m_staticLayerDpr,
            static_cast<qreal>(logicalRect.y()) * m_staticLayerDpr,
            static_cast<qreal>(logicalRect.width()) * m_staticLayerDpr,
            static_cast<qreal>(logicalRect.height()) * m_staticLayerDpr};
}

float VuMeterWidgetPrivate::channelSize() const
{
    if(isHorizontal()) {
        return m_meterHeight / static_cast<float>(m_format.channelCount());
    }
    return m_meterWidth / static_cast<float>(m_format.channelCount());
}

float VuMeterWidgetPrivate::barSize() const
{
    const int channels  = m_format.channelCount();
    const float spacing = m_channelSpacing * static_cast<float>(channels - 1);

    if(isHorizontal()) {
        return (m_meterHeight - spacing) / static_cast<float>(channels);
    }
    return (m_meterWidth - spacing) / static_cast<float>(channels);
}

float VuMeterWidgetPrivate::dbToSize(float db) const
{
    return dbScale(db) * (isHorizontal() ? m_meterWidth : m_meterHeight);
}

float VuMeterWidgetPrivate::dbToPos(float db) const
{
    if(isHorizontal()) {
        return m_meterWidth - dbToSize(db);
    }

    return m_meterY + m_meterHeight - dbToSize(db);
}

bool VuMeterWidgetPrivate::isHorizontal() const
{
    return m_orientation == Qt::Horizontal;
}

float VuMeterWidgetPrivate::channelX(int channel) const
{
    if(isHorizontal()) {
        return m_meterX;
    }
    return m_meterX + (static_cast<float>(channel) * (barSize() + m_channelSpacing));
}

float VuMeterWidgetPrivate::channelY(int channel) const
{
    if(!isHorizontal()) {
        return 0;
    }
    return m_meterY + (static_cast<float>(channel) * (barSize() + m_channelSpacing));
}

void VuMeterWidgetPrivate::drawLegend(QPainter& painter)
{
    if(!m_drawScaleLabels && !m_drawChannelLabels) {
        return;
    }

    const QColor legendColour = m_colours.colour(Colours::Type::Legend, m_self->palette());
    painter.setPen(legendColour);

    const auto dbToLegendPos = [this](int db) -> int {
        const auto fltDb = static_cast<float>(db);

        if(isHorizontal()) {
            return static_cast<int>((m_meterWidth * (fltDb - MinDb) / DbRange) + m_meterX);
        }

        return static_cast<int>(m_meterY + m_meterHeight - (m_meterHeight * (fltDb - MinDb) / DbRange));
    };

    QPen linePen{painter.pen()};
    const QColor gridlinesColour = m_colours.colour(Colours::Type::Gridlines, m_self->palette());
    linePen.setColor(gridlinesColour);
    linePen.setCosmetic(true);

    const QFontMetrics fm{painter.fontMetrics()};
    const QString dbText = u"%1 dB"_s;

    for(int db{static_cast<int>(MinDb)}; m_drawScaleLabels && db <= 0; db += TickInterval) {
        const QString text  = dbText.arg(db);
        const int textWidth = fm.horizontalAdvance(text);

        if(isHorizontal()) {
            const int x     = dbToLegendPos(db);
            const int textX = std::clamp(x - (textWidth / 2), 0, std::max(0, m_self->width() - textWidth));

            if(m_showTopLabels) {
                painter.drawText(textX, static_cast<int>(m_meterY) - (LegendPadding / 2), text);
            }
            if(m_showBottomLabels) {
                painter.drawText(textX,
                                 static_cast<int>(m_meterY) + static_cast<int>(m_meterHeight) + (LegendPadding / 2)
                                     + fm.ascent(),
                                 text);
            }

            painter.save();
            painter.setPen(linePen);

            painter.drawLine(x, static_cast<int>(m_meterY), x, static_cast<int>(m_meterY + m_meterHeight - 1));
        }
        else {
            const int y     = dbToLegendPos(db);
            const int textY = std::clamp(y + (fm.height() / 4), fm.ascent(), m_self->height() - fm.descent());

            if(m_showLeftLabels) {
                painter.drawText(static_cast<int>(m_meterX) - textWidth - (LegendPadding / 2), textY, text);
            }
            if(m_showRightLabels) {
                const int textX = m_rightAlignScaleLabels
                                    ? m_self->width() - textWidth - (LegendPadding / 2)
                                    : static_cast<int>(m_meterX + m_meterWidth) + (LegendPadding / 2);
                painter.drawText(textX, textY, text);
            }

            painter.save();
            painter.setPen(linePen);

            painter.drawLine(static_cast<int>(m_meterX), y, static_cast<int>(m_meterX + m_meterWidth - 1), y);
        }

        painter.restore();
    }

    if(m_drawChannelLabels) {
        const int channels = m_format.channelCount();
        for(int i{0}; i < channels; ++i) {
            const QString name = channelName(i);

            if(isHorizontal()) {
                const int textWidth = fm.horizontalAdvance(name);
                const auto textY
                    = static_cast<int>(channelY(i) + (barSize() / 2) + (static_cast<float>(fm.height()) / 4));

                if(m_showLeftLabels) {
                    painter.drawText(static_cast<int>(m_meterX) - textWidth - 5, textY, name);
                }
                if(m_showRightLabels) {
                    painter.drawText(static_cast<int>(m_meterX + m_meterWidth + 5), textY, name);
                }
            }
            else {
                const int textWidth = fm.horizontalAdvance(name);
                const auto textX    = static_cast<int>(channelX(i)) + static_cast<int>(barSize() / 2) - (textWidth / 2);

                if(m_showTopLabels) {
                    painter.drawText(textX, static_cast<int>(m_meterY - 5), name);
                }
                if(m_showBottomLabels) {
                    painter.drawText(textX, static_cast<int>(m_meterY + m_meterHeight + m_horizontalLabelSize - 5),
                                     name);
                }
            }
        }
    }
}

void VuMeterWidgetPrivate::drawChannel(QPainter& painter, float start, int channel, float channelSize)
{
    const float x            = channelX(channel);
    const float y            = channelY(channel);
    const float channelLevel = m_channelDbLevels.at(channel);
    const float channelPeak  = m_channelPeaks.at(channel);

    if(isHorizontal()) {
        drawHorizontalBars(painter, x, y, channelLevel, channelSize, start);
    }
    else {
        drawVerticalBars(painter, x, channelLevel, channelSize, start);
    }

    if(m_showPeaks && channelPeak > MinDb) {
        QPen peakPen{painter.pen()};
        peakPen.setColor(m_colours.colour(Colours::Type::Peak, m_self->palette()));
        peakPen.setCosmetic(true);
        painter.setPen(peakPen);

        if(isHorizontal()) {
            const auto peakX = m_meterX + dbToSize(channelPeak);
            painter.drawLine(QLineF{peakX, y, peakX, y + channelSize - m_channelSpacing});
        }
        else {
            const auto peakY = dbToPos(channelPeak);
            painter.drawLine(QLineF{x, peakY, x + channelSize - m_channelSpacing, peakY});
        }
    }
}

void VuMeterWidgetPrivate::drawHorizontalBars(QPainter& painter, float x, float y, float channelLevel,
                                              float channelSize, float start) const
{
    const auto sections = static_cast<float>(m_barSections);
    const float barSize = m_barSize + m_barSpacing;
    const int barCount  = m_barSize == 0 ? 1 : static_cast<int>(m_meterWidth / barSize);
    const auto bars     = static_cast<float>(barCount);
    const float dbStep  = DbRange / bars;

    const float totalHeight = (channelSize - (m_sectionSpacing * (sections - 1)));
    const float barHeight   = totalHeight / sections;

    if(barCount == 1) {
        for(int row{0}; row < m_barSections; ++row) {
            const float barY = y + (static_cast<float>(row) * (barHeight + m_barSpacing));
            painter.fillRect(QRectF{x, barY, dbToSize(channelLevel), barHeight}, m_gradient);
        }
    }
    else {
        const auto first = static_cast<int>(std::max(0.0F, (((start - m_meterX) / m_meterWidth) * bars)));
        for(int column{first}; column < barCount; ++column) {
            const float barDb = MinDb + (static_cast<float>(column) * dbStep);
            if(channelLevel > barDb) {
                const float barX = x + (static_cast<float>(column) * barSize);

                for(int row{0}; row < m_barSections; ++row) {
                    const float barY = y + (static_cast<float>(row) * (barHeight + m_sectionSpacing));
                    painter.fillRect(QRectF{barX, barY, m_barSize, barHeight}, m_gradient);
                }
            }
        }
    }
}

void VuMeterWidgetPrivate::drawVerticalBars(QPainter& painter, float x, float channelLevel, float channelSize,
                                            float start) const
{
    const auto sections = static_cast<float>(m_barSections);
    const float barSize = m_barSize + m_barSpacing;
    const int barCount  = m_barSize == 0 ? 1 : static_cast<int>(m_meterHeight / barSize);
    const auto bars     = static_cast<float>(barCount);
    const float dbStep  = DbRange / bars;

    const float totalWidth = (channelSize - (m_sectionSpacing * (sections - 1)));
    const float barWidth   = totalWidth / sections;

    if(barCount == 1) {
        for(int column{0}; column < m_barSections; ++column) {
            const float barX = x + (static_cast<float>(column) * (barWidth + m_barSpacing));
            const float barY = dbToPos(channelLevel);
            painter.fillRect(QRectF{barX, barY, barWidth, m_meterY + m_meterHeight - barY}, m_gradient);
        }
    }
    else {
        const auto first = static_cast<int>(std::max(0.0F, bars - (((start - m_meterY) / m_meterHeight) * bars) - 1));
        for(int row{first}; row < barCount; ++row) {
            const float barDb = MinDb + (static_cast<float>(row) * dbStep);

            if(channelLevel > barDb) {
                const float barY = m_meterY + m_meterHeight - m_barSize - (static_cast<float>(row) * barSize);

                for(int column{0}; column < m_barSections; ++column) {
                    const float barX = x + (static_cast<float>(column) * (barWidth + m_sectionSpacing));
                    painter.fillRect(QRectF{barX, barY, barWidth, m_barSize}, m_gradient);
                }
            }
        }
    }
}

void VuMeterWidgetPrivate::engineStateChanged(Engine::PlaybackState state)
{
    m_paused        = state == Engine::PlaybackState::Paused;
    m_changingTrack = true;
    updateSize();

    switch(state) {
        case Engine::PlaybackState::Playing:
            m_stopping = false;
            m_updateTimer.start(m_updateFps, m_self);
            m_elapsedTimer.start();
            break;
        case Engine::PlaybackState::Paused:
            if(!m_self->currentConfig().clearWhenPaused) {
                m_updateTimer.stop();
                break;
            }
            m_stopping = true;
            if(!m_updateTimer.isActive()) {
                m_updateTimer.start(m_updateFps, m_self);
                m_elapsedTimer.start();
            }
            break;
        case Engine::PlaybackState::Error:
        case Engine::PlaybackState::Stopped:
            if(m_updateTimer.isActive() || !m_self->currentConfig().clearWhenPaused) {
                m_stopping = true;
                if(!m_updateTimer.isActive()) {
                    m_updateTimer.start(m_updateFps, m_self);
                    m_elapsedTimer.start();
                }
            }
            break;
    }
}

VuMeterWidget::VuMeterWidget(Type type, EngineController* engine, PlayerController* playerController,
                             CoverRepository* coverRepository, TrackSelectionController* selectionController,
                             SettingsManager* settings, QWidget* parent)
    : FyWidget{parent}
    , m_settings{settings}
    , m_backgroundSource{new BackgroundImageSource(new CoverProvider(coverRepository, this), playerController,
                                                   selectionController, this)}
    , m_background{new WidgetBackground(this)}
    , p{std::make_unique<VuMeterWidgetPrivate>(this, type, engine)}
{
    setObjectName(VuMeterWidget::name());
    m_config = defaultConfig();
    applyConfig(m_config);

    QObject::connect(m_backgroundSource, &BackgroundImageSource::pixmapChanged, m_background,
                     &WidgetBackground::setPixmap);

    auto updateThemeColours = [this] {
        p->m_colours = m_config.meterColours.canConvert<Colours>() ? m_config.meterColours.value<Colours>() : Colours{};
        p->createGradient();
        p->invalidateStaticLayer();
        update();
    };
    m_settings->subscribe<Settings::Gui::ResolvedAppStyle>(this, updateThemeColours);
}

VuMeterWidget::~VuMeterWidget() = default;

QString VuMeterWidget::name() const
{
    return p->m_type == Type::Peak ? tr("Peak Meter") : tr("VU Meter");
}

QString VuMeterWidget::layoutName() const
{
    return p->m_type == Type::Peak ? u"PeakMeter"_s : u"VUMeter"_s;
}

void VuMeterWidget::saveLayoutData(QJsonObject& layout)
{
    saveConfigToLayout(m_config, layout);

    if(!p->m_autoOrientation) {
        layout["Orientation"_L1] = p->m_orientation;
    }
}

void VuMeterWidget::loadLayoutData(const QJsonObject& layout)
{
    applyConfig(configFromLayout(layout));

    if(layout.contains("Orientation"_L1)) {
        const auto orientation = static_cast<Qt::Orientation>(layout.value("Orientation"_L1).toInt());
        if(orientation == Qt::Horizontal || orientation == Qt::Vertical) {
            p->m_autoOrientation = false;
            p->setOrientation(orientation);
        }
    }
}

void VuMeterWidget::populateContextMenu(QMenu* menu)
{
    auto* showPeaks = new QAction(tr("Show peaks"), menu);
    showPeaks->setCheckable(true);
    showPeaks->setChecked(p->m_showPeaks);
    QObject::connect(showPeaks, &QAction::triggered, this, [this](const bool checked) {
        p->m_showPeaks     = checked;
        m_config.showPeaks = checked;
        update();

        Q_EMIT configChanged();
    });

    auto* labelsMenu          = new QMenu(tr("Labels"), menu);
    const auto addLabelAction = [this, labelsMenu](const QString& text, bool ConfigData::* field) {
        auto* action = new QAction(text, labelsMenu);
        action->setCheckable(true);
        action->setChecked(m_config.*field);
        QObject::connect(action, &QAction::triggered, this, [this, field](bool checked) {
            auto config{m_config};
            config.*field = checked;
            applyConfig(config);
        });
        labelsMenu->addAction(action);
    };
    addLabelAction(tr("Top"), &ConfigData::showTopLabels);
    addLabelAction(tr("Bottom"), &ConfigData::showBottomLabels);
    addLabelAction(tr("Left"), &ConfigData::showLeftLabels);
    addLabelAction(tr("Right"), &ConfigData::showRightLabels);
    labelsMenu->addSeparator();
    addLabelAction(tr("Right-align scale labels"), &ConfigData::rightAlignScaleLabels);

    auto* orientationGroup = new QActionGroup(menu);
    auto* automatic        = new QAction(tr("Automatic"), orientationGroup);
    auto* horizontal       = new QAction(tr("Horizontal"), orientationGroup);
    auto* vertical         = new QAction(tr("Vertical"), orientationGroup);

    auto* orientationMenu = new QMenu(tr("Orientation"), menu);
    orientationMenu->addAction(automatic);
    orientationMenu->addAction(horizontal);
    orientationMenu->addAction(vertical);

    automatic->setCheckable(true);
    horizontal->setCheckable(true);
    vertical->setCheckable(true);

    automatic->setChecked(p->m_autoOrientation);
    horizontal->setChecked(!p->m_autoOrientation && p->isHorizontal());
    vertical->setChecked(!p->m_autoOrientation && !p->isHorizontal());

    QObject::connect(automatic, &QAction::triggered, this, [this] {
        p->m_autoOrientation = true;
        p->setOrientation(automaticOrientation());
    });
    QObject::connect(horizontal, &QAction::triggered, this, [this] { setOrientation(Qt::Horizontal); });
    QObject::connect(vertical, &QAction::triggered, this, [this] { setOrientation(Qt::Vertical); });

    menu->addAction(showPeaks);
    menu->addMenu(labelsMenu);
    menu->addMenu(orientationMenu);
    menu->addSeparator();
    addConfigureAction(menu);
}

void VuMeterWidget::renderLevel(const LevelFrame& frame)
{
    if(!m_config.clearWhenPaused && p->m_paused) {
        return;
    }

    if(!p->m_updateTimer.isActive()) {
        // Keep metering responsive even when transport state changed before the
        // final fade-out buffers are consumed
        p->m_stopping = false;
        p->m_updateTimer.start(p->m_updateFps, this);
        p->m_elapsedTimer.start();
    }

    const int channels = std::clamp(frame.channelCount, 0, MaxChannels);
    if(channels <= 0) {
        return;
    }

    if(p->m_format.channelCount() != channels) {
        p->m_format.setChannelCount(channels);
        p->m_changingTrack = true;
        p->updateSize();
        update();
    }

    for(int i{0}; i < channels; ++i) {
        const float linear
            = (p->m_type == Type::Peak) ? frame.peak.at(static_cast<size_t>(i)) : frame.rms.at(static_cast<size_t>(i));

        static constexpr float MinLinearValue = 1.0e-12F;

        const float bufferDb = dbOnRange(20 * std::log10(std::max(linear, MinLinearValue)));

        float& channelLevel = p->m_channelDbLevels.at(static_cast<size_t>(i));
        float& channelPeak  = p->m_channelPeaks.at(static_cast<size_t>(i));

        channelLevel = std::max(channelLevel, bufferDb);

        if(bufferDb > channelPeak) {
            channelPeak                                         = bufferDb;
            p->m_peakHoldRemainingMs.at(static_cast<size_t>(i)) = static_cast<double>(p->m_peakHoldTimeMs);
        }
    }
}

VuMeterWidget::Type VuMeterWidget::type() const
{
    return p->m_type;
}

Qt::Orientation VuMeterWidget::orientation() const
{
    return p->m_orientation;
}

void VuMeterWidget::setOrientation(Qt::Orientation orientation)
{
    p->m_autoOrientation = false;
    p->setOrientation(orientation);
}

void VuMeterWidget::setChannelSpacing(int size)
{
    p->m_channelSpacing = static_cast<float>(size);
    p->invalidateStaticLayer();
    update();
}

void VuMeterWidget::setBarSize(int size)
{
    p->m_barSize = static_cast<float>(size);
    p->invalidateStaticLayer();
    update();
}

void VuMeterWidget::setBarSpacing(int size)
{
    p->m_barSpacing = static_cast<float>(size);
    p->invalidateStaticLayer();
    update();
}

void VuMeterWidget::setBarSections(int count)
{
    p->m_barSections = count;
    p->invalidateStaticLayer();
    update();
}

void VuMeterWidget::setSectionSpacing(int size)
{
    p->m_sectionSpacing = static_cast<float>(size);
    p->invalidateStaticLayer();
    update();
}

QSize VuMeterWidget::minimumSizeHint() const
{
    if(p->m_autoOrientation && !findToolbar()) {
        return {8, 8};
    }
    const auto meterOrientation = p->m_autoOrientation ? automaticOrientation() : p->m_orientation;
    return meterOrientation == Qt::Horizontal ? QSize{24, 8} : QSize{8, 24};
}

QSize VuMeterWidget::sizeHint() const
{
    const auto meterOrientation = p->m_autoOrientation ? automaticOrientation() : p->m_orientation;
    return meterOrientation == Qt::Horizontal ? QSize{200, 24} : QSize{24, 200};
}

VuMeterWidget::ConfigData VuMeterWidget::factoryConfig() const
{
    return {};
}

VuMeterWidget::ConfigData VuMeterWidget::defaultConfig() const
{
    auto config{factoryConfig()};

    if(const QVariant peakHoldTimeMs = m_settings->fileValue(settingsKey(PeakHoldTimeMsKey));
       peakHoldTimeMs.isValid()) {
        config.peakHoldTimeMs = peakHoldTimeMs.toInt();
    }
    else {
        config.peakHoldTimeMs = static_cast<int>(m_settings->fileValue(settingsKey(PeakHoldTimeKey), 1.5).toDouble()
                                                 * static_cast<double>(Time::MsPerSecond));
    }

    config.falloffTime     = m_settings->fileValue(settingsKey(FalloffTimeKey), config.falloffTime).toInt();
    config.peakFalloffTime = m_settings->fileValue(settingsKey(PeakFalloffTimeKey), config.peakFalloffTime).toInt();
    config.showPeaks       = m_settings->fileValue(settingsKey(ShowPeaksKey), config.showPeaks).toBool();

    const QVariant showTopLabels    = m_settings->fileValue(settingsKey(ShowTopLabelsKey));
    const QVariant showBottomLabels = m_settings->fileValue(settingsKey(ShowBottomLabelsKey));
    const QVariant showLeftLabels   = m_settings->fileValue(settingsKey(ShowLeftLabelsKey));
    const QVariant showRightLabels  = m_settings->fileValue(settingsKey(ShowRightLabelsKey));
    const bool hasLabelSettings     = showTopLabels.isValid() || showBottomLabels.isValid() || showLeftLabels.isValid()
                                   || showRightLabels.isValid();
    if(hasLabelSettings) {
        config.showTopLabels    = showTopLabels.toBool();
        config.showBottomLabels = showBottomLabels.toBool();
        config.showLeftLabels   = showLeftLabels.toBool();
        config.showRightLabels  = showRightLabels.toBool();
    }
    else if(m_settings->fileValue(settingsKey(ShowLegendKey), false).toBool()) {
        config.showBottomLabels = true;
        config.showLeftLabels   = true;
    }
    config.rightAlignScaleLabels
        = m_settings->fileValue(settingsKey(RightAlignScaleLabelsKey), config.rightAlignScaleLabels).toBool();

    config.updateFps       = m_settings->fileValue(settingsKey(UpdateFpsKey), config.updateFps).toInt();
    config.channelSpacing  = m_settings->fileValue(settingsKey(ChannelSpacingKey), config.channelSpacing).toInt();
    config.barSize         = m_settings->fileValue(settingsKey(BarSizeKey), config.barSize).toInt();
    config.barSpacing      = m_settings->fileValue(settingsKey(BarSpacingKey), config.barSpacing).toInt();
    config.barSections     = m_settings->fileValue(settingsKey(BarSectionsKey), config.barSections).toInt();
    config.sectionSpacing  = m_settings->fileValue(settingsKey(SectionSpacingKey), config.sectionSpacing).toInt();
    config.clearWhenPaused = m_settings->fileValue(settingsKey(ClearWhenPausedKey), config.clearWhenPaused).toBool();
    config.meterColours    = m_settings->fileValue(settingsKey(MeterColoursKey), config.meterColours);
    config.background.loadLayout(
        QJsonObject::fromVariantMap(m_settings->fileValue(settingsKey(BackgroundKey)).toMap()));

    return config;
}

const VuMeterWidget::ConfigData& VuMeterWidget::currentConfig() const
{
    return m_config;
}

void VuMeterWidget::saveDefaults(const ConfigData& config) const
{
    auto validated{config};
    validated.background.normalise();

    validated.peakHoldTimeMs  = std::clamp(validated.peakHoldTimeMs, 0, 5000);
    validated.falloffTime     = std::clamp(validated.falloffTime, 0, 500);
    validated.peakFalloffTime = std::clamp(validated.peakFalloffTime, 0, 500);
    validated.updateFps       = Gui::FrameRate::clampFps(validated.updateFps);
    validated.channelSpacing  = std::clamp(validated.channelSpacing, 0, 20);
    validated.barSize         = std::clamp(validated.barSize, 0, 50);
    validated.barSpacing      = std::clamp(validated.barSpacing, 1, 20);
    validated.barSections     = std::clamp(validated.barSections, 1, 20);
    validated.sectionSpacing  = std::clamp(validated.sectionSpacing, 1, 20);

    if(!validated.meterColours.canConvert<Colours>()
       || (validated.meterColours.isValid() && validated.meterColours.value<Colours>().isEmpty())) {
        validated.meterColours = QVariant{};
    }

    m_settings->fileSet(settingsKey(PeakHoldTimeMsKey), validated.peakHoldTimeMs);
    m_settings->fileSet(settingsKey(FalloffTimeKey), validated.falloffTime);
    m_settings->fileSet(settingsKey(PeakFalloffTimeKey), validated.peakFalloffTime);
    m_settings->fileSet(settingsKey(ShowPeaksKey), validated.showPeaks);
    m_settings->fileSet(settingsKey(ShowTopLabelsKey), validated.showTopLabels);
    m_settings->fileSet(settingsKey(ShowBottomLabelsKey), validated.showBottomLabels);
    m_settings->fileSet(settingsKey(ShowLeftLabelsKey), validated.showLeftLabels);
    m_settings->fileSet(settingsKey(ShowRightLabelsKey), validated.showRightLabels);
    m_settings->fileSet(settingsKey(RightAlignScaleLabelsKey), validated.rightAlignScaleLabels);
    m_settings->fileRemove(settingsKey(ShowLegendKey));
    m_settings->fileSet(settingsKey(UpdateFpsKey), validated.updateFps);
    m_settings->fileSet(settingsKey(ChannelSpacingKey), validated.channelSpacing);
    m_settings->fileSet(settingsKey(BarSizeKey), validated.barSize);
    m_settings->fileSet(settingsKey(BarSpacingKey), validated.barSpacing);
    m_settings->fileSet(settingsKey(BarSectionsKey), validated.barSections);
    m_settings->fileSet(settingsKey(SectionSpacingKey), validated.sectionSpacing);
    m_settings->fileSet(settingsKey(ClearWhenPausedKey), validated.clearWhenPaused);
    m_settings->fileSet(settingsKey(MeterColoursKey), validated.meterColours);

    QJsonObject background;
    validated.background.saveLayout(background);
    m_settings->fileSet(settingsKey(BackgroundKey), background.toVariantMap());
}

void VuMeterWidget::clearSavedDefaults() const
{
    m_settings->fileRemove(settingsKey(PeakHoldTimeKey));
    m_settings->fileRemove(settingsKey(PeakHoldTimeMsKey));
    m_settings->fileRemove(settingsKey(FalloffTimeKey));
    m_settings->fileRemove(settingsKey(PeakFalloffTimeKey));
    m_settings->fileRemove(settingsKey(ShowPeaksKey));
    m_settings->fileRemove(settingsKey(ShowLegendKey));
    m_settings->fileRemove(settingsKey(ShowTopLabelsKey));
    m_settings->fileRemove(settingsKey(ShowBottomLabelsKey));
    m_settings->fileRemove(settingsKey(ShowLeftLabelsKey));
    m_settings->fileRemove(settingsKey(ShowRightLabelsKey));
    m_settings->fileRemove(settingsKey(RightAlignScaleLabelsKey));
    m_settings->fileRemove(settingsKey(UpdateFpsKey));
    m_settings->fileRemove(settingsKey(ChannelSpacingKey));
    m_settings->fileRemove(settingsKey(BarSizeKey));
    m_settings->fileRemove(settingsKey(BarSpacingKey));
    m_settings->fileRemove(settingsKey(BarSectionsKey));
    m_settings->fileRemove(settingsKey(SectionSpacingKey));
    m_settings->fileRemove(settingsKey(ClearWhenPausedKey));
    m_settings->fileRemove(settingsKey(MeterColoursKey));
    m_settings->fileRemove(settingsKey(BackgroundKey));
}

void VuMeterWidget::applyConfig(const ConfigData& config)
{
    auto validated{config};
    validated.background.normalise();

    validated.peakHoldTimeMs  = std::clamp(validated.peakHoldTimeMs, 0, 5000);
    validated.falloffTime     = std::clamp(validated.falloffTime, 0, 500);
    validated.peakFalloffTime = std::clamp(validated.peakFalloffTime, 0, 500);
    validated.updateFps       = Gui::FrameRate::clampFps(validated.updateFps);
    validated.channelSpacing  = std::clamp(validated.channelSpacing, 0, 20);
    validated.barSize         = std::clamp(validated.barSize, 0, 50);
    validated.barSpacing      = std::clamp(validated.barSpacing, 1, 20);
    validated.barSections     = std::clamp(validated.barSections, 1, 20);
    validated.sectionSpacing  = std::clamp(validated.sectionSpacing, 1, 20);

    if(!validated.meterColours.canConvert<Colours>()
       || (validated.meterColours.isValid() && validated.meterColours.value<Colours>().isEmpty())) {
        validated.meterColours = QVariant{};
    }

    m_config = std::move(validated);
    applyBackground();

    p->m_peakHoldTimeMs = m_config.peakHoldTimeMs;
    p->m_falloffPerMs   = static_cast<float>(m_config.falloffTime) / DbRange / static_cast<float>(Time::MsPerSecond);
    p->m_peakFalloffPerMs
        = static_cast<float>(m_config.peakFalloffTime) / DbRange / static_cast<float>(Time::MsPerSecond);
    p->m_showPeaks             = m_config.showPeaks;
    p->m_showTopLabels         = m_config.showTopLabels;
    p->m_showBottomLabels      = m_config.showBottomLabels;
    p->m_showLeftLabels        = m_config.showLeftLabels;
    p->m_showRightLabels       = m_config.showRightLabels;
    p->m_rightAlignScaleLabels = m_config.rightAlignScaleLabels;

    p->setUpdateFps(m_config.updateFps);

    p->m_channelSpacing = static_cast<float>(m_config.channelSpacing);
    p->m_barSize        = static_cast<float>(m_config.barSize);
    p->m_barSpacing     = static_cast<float>(m_config.barSpacing);
    p->m_barSections    = m_config.barSections;
    p->m_sectionSpacing = static_cast<float>(m_config.sectionSpacing);
    p->m_colours        = m_config.meterColours.isValid() ? m_config.meterColours.value<Colours>() : Colours{};

    p->updateSize();
    update();

    if(p->m_paused) {
        p->engineStateChanged(Engine::PlaybackState::Paused);
    }

    Q_EMIT configChanged();
}

VuMeterWidget::ConfigData VuMeterWidget::configFromLayout(const QJsonObject& layout) const
{
    ConfigData config{defaultConfig()};

    if(layout.contains("PeakHoldTimeMs"_L1)) {
        config.peakHoldTimeMs = layout.value("PeakHoldTimeMs"_L1).toInt();
    }
    else if(layout.contains("PeakHoldTime"_L1)) {
        config.peakHoldTimeMs
            = static_cast<int>(layout.value("PeakHoldTime"_L1).toDouble() * static_cast<double>(Time::MsPerSecond));
    }

    config.falloffTime           = layout.value("FalloffTime"_L1).toInt(config.falloffTime);
    config.peakFalloffTime       = layout.value("PeakFalloffTime"_L1).toInt(config.peakFalloffTime);
    config.showPeaks             = layout.value("ShowPeaks"_L1).toBool(config.showPeaks);
    config.rightAlignScaleLabels = layout.value("RightAlignScaleLabels"_L1).toBool(config.rightAlignScaleLabels);

    const bool hasLabelSettings = layout.contains("ShowTopLabels"_L1) || layout.contains("ShowBottomLabels"_L1)
                               || layout.contains("ShowLeftLabels"_L1) || layout.contains("ShowRightLabels"_L1);
    if(hasLabelSettings) {
        config.showTopLabels    = layout.value("ShowTopLabels"_L1).toBool();
        config.showBottomLabels = layout.value("ShowBottomLabels"_L1).toBool();
        config.showLeftLabels   = layout.value("ShowLeftLabels"_L1).toBool();
        config.showRightLabels  = layout.value("ShowRightLabels"_L1).toBool();
    }
    else if(layout.contains("ShowLegend"_L1)) {
        config.showTopLabels    = false;
        config.showBottomLabels = layout.value("ShowLegend"_L1).toBool();
        config.showLeftLabels   = config.showBottomLabels;
        config.showRightLabels  = false;
    }

    config.updateFps       = layout.value("UpdateFps"_L1).toInt(config.updateFps);
    config.channelSpacing  = layout.value("ChannelSpacing"_L1).toInt(config.channelSpacing);
    config.barSize         = layout.value("BarSize"_L1).toInt(config.barSize);
    config.barSpacing      = layout.value("BarSpacing"_L1).toInt(config.barSpacing);
    config.barSections     = layout.value("BarSections"_L1).toInt(config.barSections);
    config.sectionSpacing  = layout.value("SectionSpacing"_L1).toInt(config.sectionSpacing);
    config.clearWhenPaused = layout.value("ClearWhenPaused"_L1).toBool(config.clearWhenPaused);
    config.background.loadLayout(layout.value("Background"_L1).toObject());

    if(layout.contains("UseCustomColours"_L1)) {
        if(layout.value("UseCustomColours"_L1).toBool()) {
            Colours colours;

            const auto setColour = [&layout, &colours](const QString& key, Colours::Type type) {
                if(!layout.contains(key)) {
                    return;
                }

                const QColor colour{layout.value(key).toString()};
                if(colour.isValid()) {
                    colours.setColour(type, colour);
                }
            };

            const auto background = layout.value("BackgroundColour"_L1);
            if(background.isString()) {
                if(const QColor colour{background.toString()}; colour.isValid()) {
                    colours.background = colour;
                }
            }
            else if(background.isObject()) {
                if(const auto brush = readBrushSource(background, QString{})) {
                    colours.background = *brush;
                }
            }
            setColour(u"PeakColour"_s, Colours::Type::Peak);
            setColour(u"LegendColour"_s, Colours::Type::Legend);
            setColour(u"GridlinesColour"_s, Colours::Type::Gridlines);

            if(layout.contains("BarGradient"_L1)) {
                if(const auto brush = readBrushSource(layout.value("BarGradient"_L1), QString{})) {
                    colours.setGradient(*brush);
                }
            }
            else if(const QJsonValue value = layout.value("BarGradientColours"_L1); value.isArray()) {
                std::vector<QColor> gradient;
                const QJsonArray array = value.toArray();
                for(const auto& colourValue : array) {
                    const QColor colour{colourValue.toString()};
                    if(colour.isValid()) {
                        gradient.push_back(colour);
                    }
                }
                colours.setLegacyGradient(gradient);
            }
            else {
                std::vector<QColor> gradient;
                const QColor firstColour{layout.value("Gradient1Colour"_L1).toString()};
                const QColor secondColour{layout.value("Gradient2Colour"_L1).toString()};
                if(firstColour.isValid()) {
                    gradient.push_back(firstColour);
                }
                if(secondColour.isValid()) {
                    gradient.push_back(secondColour);
                }
                colours.setLegacyGradient(gradient);
            }

            config.meterColours = colours.isEmpty() ? QVariant{} : QVariant::fromValue(colours);
        }
        else {
            config.meterColours = QVariant{};
        }
    }

    return config;
}

void VuMeterWidget::saveConfigToLayout(const ConfigData& config, QJsonObject& layout) const
{
    layout["PeakHoldTimeMs"_L1]        = config.peakHoldTimeMs;
    layout["FalloffTime"_L1]           = config.falloffTime;
    layout["PeakFalloffTime"_L1]       = config.peakFalloffTime;
    layout["ShowPeaks"_L1]             = config.showPeaks;
    layout["ShowTopLabels"_L1]         = config.showTopLabels;
    layout["ShowBottomLabels"_L1]      = config.showBottomLabels;
    layout["ShowLeftLabels"_L1]        = config.showLeftLabels;
    layout["ShowRightLabels"_L1]       = config.showRightLabels;
    layout["RightAlignScaleLabels"_L1] = config.rightAlignScaleLabels;
    layout.remove("ShowLegend"_L1);
    layout["UpdateFps"_L1]       = config.updateFps;
    layout["ChannelSpacing"_L1]  = config.channelSpacing;
    layout["BarSize"_L1]         = config.barSize;
    layout["BarSpacing"_L1]      = config.barSpacing;
    layout["BarSections"_L1]     = config.barSections;
    layout["SectionSpacing"_L1]  = config.sectionSpacing;
    layout["ClearWhenPaused"_L1] = config.clearWhenPaused;

    QJsonObject background;
    config.background.saveLayout(background);
    layout["Background"_L1] = background;

    const bool customColours      = config.meterColours.isValid() && config.meterColours.canConvert<Colours>()
                                 && !config.meterColours.value<Colours>().isEmpty();
    layout["UseCustomColours"_L1] = customColours;

    if(customColours) {
        const auto colours    = config.meterColours.value<Colours>();
        const auto saveColour = [&layout, &colours](const QString& key, Colours::Type type) {
            if(colours.hasOverride(type)) {
                layout[key] = colours.colour(type).name(QColor::HexArgb);
            }
            else {
                layout.remove(key);
            }
        };

        layout["BackgroundColour"_L1]
            = colours.background ? QJsonValue{brushSourceToJson(*colours.background)} : QJsonValue{};
        saveColour(u"PeakColour"_s, Colours::Type::Peak);
        saveColour(u"LegendColour"_s, Colours::Type::Legend);
        saveColour(u"GridlinesColour"_s, Colours::Type::Gridlines);

        if(const auto& customGradient = colours.customGradient()) {
            layout["BarGradient"_L1] = brushSourceToJson(*customGradient);
        }
        else {
            layout.remove("BarGradient"_L1);
        }
        layout.remove("BarGradientColours"_L1);

        layout.remove("Gradient1Colour"_L1);
        layout.remove("Gradient2Colour"_L1);
    }
    else {
        layout.remove("BackgroundColour"_L1);
        layout.remove("PeakColour"_L1);
        layout.remove("LegendColour"_L1);
        layout.remove("BarGradient"_L1);
        layout.remove("BarGradientColours"_L1);
        layout.remove("Gradient1Colour"_L1);
        layout.remove("Gradient2Colour"_L1);
    }
}

void VuMeterWidget::resizeEvent(QResizeEvent* event)
{
    if(p->m_autoOrientation) {
        p->setOrientation(automaticOrientation());
    }
    p->updateSize();
    FyWidget::resizeEvent(event);
    update();
}

void VuMeterWidget::timerEvent(QTimerEvent* event)
{
    if(event->timerId() == p->m_updateTimer.timerId()) {
        p->calculatePeak();
        p->m_updateTimer.scheduleNext(this);
    }
    FyWidget::timerEvent(event);
}

void VuMeterWidget::paintEvent(QPaintEvent* event)
{
    QPainter painter{this};
    painter.fillRect(rect(),
                     resolveBrush(p->m_colours.backgroundBrush(), palette(), palette().currentColorGroup(), rect()));
    m_background->draw(painter);
    p->ensureStaticLayer();

    const QRect dirty = event->rect();

    if(!p->m_staticLayer.isNull()) {
        painter.drawPixmap(QRectF{dirty}, p->m_staticLayer, p->staticLayerSourceRect(dirty));
    }
    else {
        p->drawLegend(painter);
    }

    const auto first = static_cast<float>(p->isHorizontal() ? dirty.left() : dirty.bottom());

    const int channels = p->m_format.channelCount();
    if(channels <= 0) {
        return;
    }

    const float channelSize = p->barSize();
    for(int channel{0}; channel < channels; ++channel) {
        QRect channelRect;

        if(p->isHorizontal()) {
            channelRect = QRect{0, static_cast<int>(p->channelY(channel)), width(), static_cast<int>(channelSize) + 1};
        }
        else {
            channelRect = QRect{static_cast<int>(p->channelX(channel)), 0, static_cast<int>(channelSize) + 1, height()};
        }
        if(!channelRect.intersects(dirty)) {
            continue;
        }

        p->drawChannel(painter, first, channel, channelSize);
    }
}

void VuMeterWidget::contextMenuEvent(QContextMenuEvent* event)
{
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    populateContextMenu(menu);
    menu->popup(event->globalPos());
}

void VuMeterWidget::openConfigDialog()
{
    showConfigDialog(new VuMeterConfigDialog(this, this), Qt::NonModal);
}

void VuMeterWidget::applyBackground()
{
    m_background->setConfig(m_config.background);
    m_backgroundSource->setConfig(m_config.background);
}

QString VuMeterWidget::settingsKey(QStringView key) const
{
    const QString group = p->m_type == Type::Peak ? u"PeakMeter/"_s : u"VuMeter/"_s;
    return group + key;
}
} // namespace Fooyin::VuMeter

#include "moc_vumeterwidget.cpp"
