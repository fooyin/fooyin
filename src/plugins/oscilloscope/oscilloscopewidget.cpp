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

#include "oscilloscopewidget.h"

#include "oscilloscopecolours.h"

#include <core/engine/enginecontroller.h>
#include <core/engine/visualisationservice.h>
#include <core/player/playercontroller.h>
#include <gui/configdialog.h>
#include <gui/coverprovider.h>
#include <gui/framerate.h>
#include <gui/guiutils.h>
#include <gui/widgets/backgroundimagesource.h>
#include <gui/widgets/widgetbackground.h>
#include <utils/settings/settingsmanager.h>
#include <utils/timeconstants.h>

#include <QActionGroup>
#include <QContextMenuEvent>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QMenu>
#include <QPainter>
#include <QPolygonF>
#include <QResizeEvent>

using namespace Qt::StringLiterals;

constexpr auto CurveDurationKey   = u"Oscilloscope/CurveDurationMs";
constexpr auto ZoomKey            = u"Oscilloscope/ZoomPercent";
constexpr auto UpdateFpsKey       = u"Oscilloscope/UpdateFps";
constexpr auto DownmixModeKey     = u"Oscilloscope/DownmixMode";
constexpr auto ShowZeroLineKey    = u"Oscilloscope/ShowZeroLine";
constexpr auto ClearWhenPausedKey = u"Oscilloscope/ClearWhenPaused";
constexpr auto ColoursKey         = u"Oscilloscope/Colours";
constexpr auto BackgroundKey      = u"Oscilloscope/Background";

constexpr auto StereoLaneGapPx  = 4.0F;
constexpr auto MinLanePaddingPx = 2.0F;
constexpr auto LanePaddingRatio = 0.05F;
constexpr auto ClockSettleMs    = 150;
constexpr auto ClockResetMs     = 300.0;

#include "oscilloscopeconfigwidget.h"

namespace Fooyin::Oscilloscope {
OscilloscopeWidget::OscilloscopeWidget(EngineController* engine, PlayerController* playerController,
                                       CoverRepository* coverRepository, TrackSelectionController* selectionController,
                                       SettingsManager* settings, QWidget* parent)
    : FyWidget{parent}
    , m_settings{settings}
    , m_backgroundSource{new BackgroundImageSource(new CoverProvider(coverRepository, this), playerController,
                                                   selectionController, this)}
    , m_background{new WidgetBackground(this)}
    , m_session{engine->visualisationService()->createSession()}
    , m_orientation{Qt::Horizontal}
    , m_autoOrientation{true}
    , m_window{}
    , m_active{false}
    , m_paused{false}
    , m_clockSettling{false}
    , m_presentationTimeMs{0.0}
{
    m_session->requestBacklog(static_cast<uint64_t>(MaxCurveDurationMs));

    handleEngineStateChanged(engine->engineState());

    QObject::connect(engine, &EngineController::engineStateChanged, this,
                     &OscilloscopeWidget::handleEngineStateChanged);
    QObject::connect(playerController, &PlayerController::positionMoved, this, &OscilloscopeWidget::resetPresentation);

    QObject::connect(m_backgroundSource, &BackgroundImageSource::pixmapChanged, m_background,
                     &WidgetBackground::setPixmap);

    m_config = defaultConfig();
    applyConfig(m_config);
}

QString OscilloscopeWidget::name() const
{
    return tr("Oscilloscope");
}

QString OscilloscopeWidget::layoutName() const
{
    return u"Oscilloscope"_s;
}

void OscilloscopeWidget::saveLayoutData(QJsonObject& layout)
{
    saveConfigToLayout(m_config, layout);

    if(!m_autoOrientation) {
        layout["Orientation"_L1] = m_orientation;
    }
}

void OscilloscopeWidget::loadLayoutData(const QJsonObject& layout)
{
    applyConfig(configFromLayout(layout));

    if(layout.contains("Orientation"_L1)) {
        const auto orientation = static_cast<Qt::Orientation>(layout.value("Orientation"_L1).toInt());
        if(orientation == Qt::Horizontal || orientation == Qt::Vertical) {
            m_autoOrientation = false;
            setOrientation(orientation);
        }
    }
}

void OscilloscopeWidget::populateContextMenu(QMenu* menu)
{
    auto* zeroLineAction = menu->addAction(tr("Show zero line"));
    zeroLineAction->setCheckable(true);
    zeroLineAction->setChecked(m_config.showZeroLine);
    QObject::connect(zeroLineAction, &QAction::triggered, this, [this](bool checked) {
        auto config{m_config};
        config.showZeroLine = checked;
        applyConfig(config);
    });

    auto* downmixMenu  = menu->addMenu(tr("Downmix mode"));
    auto* downmixGroup = new QActionGroup(downmixMenu);
    downmixGroup->setExclusive(true);

    const auto addDownmixAction = [this, downmixMenu, downmixGroup](const QString& text, DownmixMode mode) {
        auto* action = downmixMenu->addAction(text);
        action->setActionGroup(downmixGroup);
        action->setCheckable(true);
        action->setChecked(m_config.downmixMode == mode);
        QObject::connect(action, &QAction::triggered, this, [this, mode] {
            auto config{m_config};
            config.downmixMode = mode;
            applyConfig(config);
        });
    };

    addDownmixAction(tr("Stereo"), DownmixMode::Stereo);
    addDownmixAction(tr("Mono"), DownmixMode::Mono);

    auto* durationMenu  = menu->addMenu(tr("Curve duration"));
    auto* durationGroup = new QActionGroup(durationMenu);
    durationGroup->setExclusive(true);

    for(const int durationMs : CurveDurationPresets) {
        auto* action = durationMenu->addAction(tr("%1 ms").arg(durationMs));
        action->setActionGroup(durationGroup);
        action->setCheckable(true);
        action->setChecked(m_config.curveDurationMs == durationMs);
        QObject::connect(action, &QAction::triggered, this, [this, durationMs] {
            auto config{m_config};
            config.curveDurationMs = durationMs;
            applyConfig(config);
        });
    }

    auto* zoomMenu  = menu->addMenu(tr("Zoom"));
    auto* zoomGroup = new QActionGroup(zoomMenu);
    zoomGroup->setExclusive(true);

    for(const int zoomPercent : ZoomPresets) {
        auto* action = zoomMenu->addAction(tr("%1%").arg(zoomPercent));
        action->setActionGroup(zoomGroup);
        action->setCheckable(true);
        action->setChecked(m_config.zoomPercent == zoomPercent);
        QObject::connect(action, &QAction::triggered, this, [this, zoomPercent] {
            auto config{m_config};
            config.zoomPercent = zoomPercent;
            applyConfig(config);
        });
    }

    Gui::addOrientationMenu(menu, this,
                            {.title      = tr("Orientation"),
                             .automatic  = tr("Automatic"),
                             .horizontal = tr("Horizontal"),
                             .vertical   = tr("Vertical")},
                            m_autoOrientation, m_orientation, [this](std::optional<Qt::Orientation> orientation) {
                                m_autoOrientation = !orientation.has_value();
                                if(orientation) {
                                    setOrientation(*orientation);
                                }
                                else {
                                    updateOrientation();
                                }
                            });

    menu->addSeparator();
    addConfigureAction(menu, false);
}

OscilloscopeWidget::ConfigData OscilloscopeWidget::factoryConfig() const
{
    return {};
}

OscilloscopeWidget::ConfigData OscilloscopeWidget::defaultConfig() const
{
    auto config{factoryConfig()};

    config.curveDurationMs = m_settings->fileValue(CurveDurationKey, config.curveDurationMs).toInt();
    config.zoomPercent     = m_settings->fileValue(ZoomKey, config.zoomPercent).toInt();
    config.updateFps       = m_settings->fileValue(UpdateFpsKey, config.updateFps).toInt();
    config.downmixMode
        = static_cast<DownmixMode>(m_settings->fileValue(DownmixModeKey, static_cast<int>(config.downmixMode)).toInt());
    config.showZeroLine    = m_settings->fileValue(ShowZeroLineKey, config.showZeroLine).toBool();
    config.clearWhenPaused = m_settings->fileValue(ClearWhenPausedKey, config.clearWhenPaused).toBool();
    config.colours         = m_settings->fileValue(ColoursKey, config.colours);
    config.background.loadLayout(QJsonObject::fromVariantMap(m_settings->fileValue(BackgroundKey).toMap()));

    return config;
}

const OscilloscopeWidget::ConfigData& OscilloscopeWidget::currentConfig() const
{
    return m_config;
}

void OscilloscopeWidget::saveDefaults(const ConfigData& config) const
{
    auto validated{config};
    validated.background.normalise();

    validated.curveDurationMs = std::clamp(validated.curveDurationMs, MinCurveDurationMs, MaxCurveDurationMs);
    validated.zoomPercent     = std::clamp(validated.zoomPercent, MinZoomPercent, MaxZoomPercent);
    validated.updateFps       = Gui::FrameRate::clampFps(validated.updateFps);

    if(!validated.colours.canConvert<Colours>()
       || (validated.colours.isValid() && validated.colours.value<Colours>().isEmpty())) {
        validated.colours = QVariant{};
    }

    m_settings->fileSet(CurveDurationKey, validated.curveDurationMs);
    m_settings->fileSet(ZoomKey, validated.zoomPercent);
    m_settings->fileSet(UpdateFpsKey, validated.updateFps);
    m_settings->fileSet(DownmixModeKey, static_cast<int>(validated.downmixMode));
    m_settings->fileSet(ShowZeroLineKey, validated.showZeroLine);
    m_settings->fileSet(ClearWhenPausedKey, validated.clearWhenPaused);
    m_settings->fileSet(ColoursKey, validated.colours);

    QJsonObject background;
    validated.background.saveLayout(background);
    m_settings->fileSet(BackgroundKey, background.toVariantMap());
}

void OscilloscopeWidget::clearSavedDefaults() const
{
    m_settings->fileRemove(CurveDurationKey);
    m_settings->fileRemove(ZoomKey);
    m_settings->fileRemove(UpdateFpsKey);
    m_settings->fileRemove(DownmixModeKey);
    m_settings->fileRemove(ShowZeroLineKey);
    m_settings->fileRemove(ClearWhenPausedKey);
    m_settings->fileRemove(ColoursKey);
    m_settings->fileRemove(BackgroundKey);
}

void OscilloscopeWidget::applyConfig(const ConfigData& config)
{
    auto validated{config};
    validated.background.normalise();

    validated.curveDurationMs = std::clamp(validated.curveDurationMs, MinCurveDurationMs, MaxCurveDurationMs);
    validated.zoomPercent     = std::clamp(validated.zoomPercent, MinZoomPercent, MaxZoomPercent);
    validated.updateFps       = Gui::FrameRate::clampFps(validated.updateFps);

    if(!validated.colours.canConvert<Colours>()
       || (validated.colours.isValid() && validated.colours.value<Colours>().isEmpty())) {
        validated.colours = QVariant{};
    }

    m_config = std::move(validated);
    applyBackground();
    updateSessionConfig();
    if(m_paused && m_config.clearWhenPaused) {
        clearWindow();
    }
    update();

    Q_EMIT configChanged();
}

OscilloscopeWidget::ConfigData OscilloscopeWidget::configFromLayout(const QJsonObject& layout) const
{
    ConfigData config{defaultConfig()};

    config.curveDurationMs = layout.value("CurveDurationMs"_L1).toInt(config.curveDurationMs);
    config.zoomPercent     = layout.value("ZoomPercent"_L1).toInt(config.zoomPercent);
    config.updateFps       = layout.value("UpdateFps"_L1).toInt(config.updateFps);
    config.downmixMode
        = static_cast<DownmixMode>(layout.value("DownmixMode"_L1).toInt(static_cast<int>(config.downmixMode)));
    config.showZeroLine    = layout.value("ShowZeroLine"_L1).toBool(config.showZeroLine);
    config.clearWhenPaused = layout.value("ClearWhenPaused"_L1).toBool(config.clearWhenPaused);
    config.background.loadLayout(layout.value("Background"_L1).toObject());

    if(layout.contains("UseCustomColours"_L1)) {
        if(layout.value("UseCustomColours"_L1).toBool()) {
            Colours colours;

            const auto readBrush = [&layout](const QString& key, std::optional<BrushSource>& target) {
                const auto value = layout.value(key);
                if(value.isString()) {
                    if(const QColor colour{value.toString()}; colour.isValid()) {
                        target = colour;
                    }
                }
                else if(value.isObject()) {
                    if(const auto brush = readBrushSource(value, key)) {
                        target = *brush;
                    }
                }
            };

            readBrush(u"BackgroundColour"_s, colours.background);
            readBrush(u"WaveformColour"_s, colours.waveform);
            colours.zeroLine = QColor{layout.value("ZeroLineColour"_L1).toString()};

            config.colours = colours.isEmpty() ? QVariant{} : QVariant::fromValue(colours);
        }
        else {
            config.colours = QVariant{};
        }
    }

    return config;
}

void OscilloscopeWidget::saveConfigToLayout(const ConfigData& config, QJsonObject& layout) const
{
    layout["CurveDurationMs"_L1] = config.curveDurationMs;
    layout["ZoomPercent"_L1]     = config.zoomPercent;
    layout["UpdateFps"_L1]       = config.updateFps;
    layout["DownmixMode"_L1]     = static_cast<int>(config.downmixMode);
    layout["ShowZeroLine"_L1]    = config.showZeroLine;
    layout["ClearWhenPaused"_L1] = config.clearWhenPaused;

    QJsonObject background;
    config.background.saveLayout(background);
    layout["Background"_L1] = background;

    const bool customColours      = config.colours.isValid() && config.colours.canConvert<Colours>()
                                 && !config.colours.value<Colours>().isEmpty();
    layout["UseCustomColours"_L1] = customColours;

    const Colours colours = customColours ? config.colours.value<Colours>() : Colours{};
    const auto saveBrush  = [&layout](const QString& key, const std::optional<BrushSource>& brush) {
        if(brush) {
            layout[key] = brushSourceToJson(*brush);
        }
        else {
            layout.remove(key);
        }
    };

    saveBrush(u"BackgroundColour"_s, colours.background);
    saveBrush(u"WaveformColour"_s, colours.waveform);
    if(colours.zeroLine.isValid()) {
        layout["ZeroLineColour"_L1] = colours.zeroLine.name(QColor::HexArgb);
    }
    else {
        layout.remove("ZeroLineColour"_L1);
    }
}

QSize OscilloscopeWidget::minimumSizeHint() const
{
    if(m_autoOrientation && !findToolbar()) {
        return {8, 8};
    }
    const auto orientation = m_autoOrientation ? automaticOrientation() : m_orientation;
    return orientation == Qt::Horizontal ? QSize{24, 8} : QSize{8, 24};
}

QSize OscilloscopeWidget::sizeHint() const
{
    const auto orientation = m_autoOrientation ? automaticOrientation() : m_orientation;
    return orientation == Qt::Horizontal ? QSize{200, 24} : QSize{24, 200};
}

void OscilloscopeWidget::paintEvent(QPaintEvent* /*event*/)
{
    QPainter painter{this};
    painter.setRenderHint(QPainter::Antialiasing, false);
    paint(painter, rect(), palette());
}

void OscilloscopeWidget::resizeEvent(QResizeEvent* event)
{
    updateOrientation();
    FyWidget::resizeEvent(event);
}

void OscilloscopeWidget::timerEvent(QTimerEvent* event)
{
    if(event->timerId() == m_updateTimer.timerId()) {
        tick();
        m_updateTimer.scheduleNext(this);
    }
    FyWidget::timerEvent(event);
}

void OscilloscopeWidget::contextMenuEvent(QContextMenuEvent* event)
{
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    populateContextMenu(menu);
    menu->popup(event->globalPos());
}

void OscilloscopeWidget::openConfigDialog()
{
    showConfigDialog(new OscilloscopeConfigDialog(this, this), Qt::NonModal);
}

void OscilloscopeWidget::applyBackground()
{
    m_background->setConfig(m_config.background);
    m_backgroundSource->setConfig(m_config.background);
}

void OscilloscopeWidget::setOrientation(Qt::Orientation orientation)
{
    if(std::exchange(m_orientation, orientation) == orientation) {
        return;
    }
    updateGeometry();
    update();
}

void OscilloscopeWidget::updateOrientation()
{
    if(!m_autoOrientation) {
        return;
    }
    setOrientation(automaticOrientation());
}

void OscilloscopeWidget::handleEngineStateChanged(Engine::PlaybackState state)
{
    m_paused = state == Engine::PlaybackState::Paused;
    m_active = state == Engine::PlaybackState::Playing || m_paused;

    if(!m_active || (m_paused && m_config.clearWhenPaused)) {
        clearWindow();
        return;
    }

    if(m_paused) {
        m_updateTimer.stop();
        m_presentationClock.invalidate();
        return;
    }

    if(m_active && !m_paused) {
        settlePresentationClock();
        startUpdateTimer();
    }
}

void OscilloscopeWidget::clearWindow()
{
    m_window = {};
    m_presentationClock.invalidate();
    m_presentationTimeMs = 0.0;
    m_updateTimer.stop();
    m_clockSettling = false;

    update();
}

void OscilloscopeWidget::resetPresentation()
{
    m_presentationClock.invalidate();
    m_presentationTimeMs = 0.0;

    if(m_active && !m_paused) {
        settlePresentationClock();
        startUpdateTimer();
    }
}

int OscilloscopeWidget::displayedLanes() const
{
    return m_config.downmixMode == DownmixMode::Mono ? 1 : 2;
}

Colours OscilloscopeWidget::colours() const
{
    return m_config.colours.isValid() && m_config.colours.canConvert<Colours>() ? m_config.colours.value<Colours>()
                                                                                : Colours{};
}

void OscilloscopeWidget::updateSessionConfig()
{
    m_session->requestBacklog(static_cast<uint64_t>(std::max(m_config.curveDurationMs, MaxCurveDurationMs)));
    m_session->setChannelMode(m_config.downmixMode == DownmixMode::Mono ? VisualisationSession::ChannelMode::Mono
                                                                        : VisualisationSession::ChannelMode::Default);

    if(m_active && !m_paused) {
        startUpdateTimer();
    }
}

void OscilloscopeWidget::startUpdateTimer()
{
    m_updateTimer.start(m_config.updateFps, this);
}

void OscilloscopeWidget::settlePresentationClock()
{
    m_presentationClock.invalidate();
    m_clockSettling = true;
    m_clockSettleTimer.restart();
}

void OscilloscopeWidget::tick()
{
    if(m_paused) {
        m_updateTimer.stop();
        return;
    }

    if(m_clockSettling) {
        if(m_clockSettleTimer.elapsed() < ClockSettleMs) {
            return;
        }
        m_clockSettling = false;
    }

    const uint64_t rawTimeMs = m_session->currentTimeMs();
    if(rawTimeMs == 0) {
        return;
    }

    if(!m_presentationClock.isValid()) {
        m_presentationTimeMs = static_cast<double>(rawTimeMs);
        m_presentationClock.start();
    }
    else {
        const double elapsedMs
            = static_cast<double>(m_presentationClock.nsecsElapsed()) / static_cast<double>(Time::NsPerMs);
        m_presentationClock.restart();

        const double predictedTimeMs = m_presentationTimeMs + std::max(0.0, elapsedMs);
        const double clockErrorMs    = static_cast<double>(rawTimeMs) - predictedTimeMs;
        m_presentationTimeMs = std::abs(clockErrorMs) > ClockResetMs ? static_cast<double>(rawTimeMs) : predictedTimeMs;
    }

    const auto visibleDurationMs  = static_cast<uint64_t>(m_config.curveDurationMs);
    const auto presentationTimeMs = static_cast<uint64_t>(std::max(0.0, m_presentationTimeMs));

    VisualisationSession::PcmWindow window;
    if(m_session->getPcmWindowEndingAt(window, presentationTimeMs, visibleDurationMs)) {
        const int requiredFrames = window.format.framesForDuration(visibleDurationMs);
        if(window.frameCount < requiredFrames) {
            return;
        }

        m_window = std::move(window);
        update();
    }
}

void OscilloscopeWidget::paint(QPainter& painter, const QRect& rect, const QPalette& palette) const
{
    const Colours customColours{colours()};
    const auto background
        = resolveBrush(customColours.backgroundBrush(), palette, palette.currentColorGroup(), rect, m_orientation);
    const auto& waveform  = customColours.waveformBrush();
    const QColor zeroLine = customColours.zeroLineColour(palette);

    painter.fillRect(rect, Qt::transparent);
    painter.fillRect(rect, background);

    m_background->draw(painter);

    const int laneCount = displayedLanes();
    if(rect.width() <= 0 || rect.height() <= 0 || laneCount <= 0) {
        return;
    }

    const bool horizontal = m_orientation == Qt::Horizontal;
    const float gap       = laneCount == 2 ? StereoLaneGapPx : 0.0F;
    const float laneSize
        = std::max(1.0F, ((horizontal ? static_cast<float>(rect.height()) : static_cast<float>(rect.width())) - gap)
                             / static_cast<float>(laneCount));

    QPen zeroPen{zeroLine};
    zeroPen.setCosmetic(true);

    for(int lane{0}; lane < laneCount; ++lane) {
        const float laneStart = (horizontal ? static_cast<float>(rect.top()) : static_cast<float>(rect.left()))
                              + (static_cast<float>(lane) * (laneSize + gap));
        const float centerX   = horizontal ? 0.0F : laneStart + (laneSize * 0.5F);
        const float centerY   = horizontal ? laneStart + (laneSize * 0.5F) : 0.0F;

        if(m_config.showZeroLine) {
            painter.setPen(zeroPen);
            if(horizontal) {
                painter.drawLine(
                    QLineF{static_cast<float>(rect.left()), centerY, static_cast<float>(rect.right()), centerY});
            }
            else {
                painter.drawLine(
                    QLineF{centerX, static_cast<float>(rect.top()), centerX, static_cast<float>(rect.bottom())});
            }
        }

        if(!m_window.isValid() || m_window.format.channelCount() <= 0 || m_window.frameCount <= 0) {
            continue;
        }

        const float lanePadding = std::max(MinLanePaddingPx, laneSize * LanePaddingRatio);
        const float amplitude   = std::max(1.0F, ((laneSize - (lanePadding * 2.0F)) * 0.5F));
        const auto samples      = m_window.interleavedSamples();
        const int channels      = m_window.format.channelCount();
        const int frames        = m_window.frameCount;

        const QRectF waveformBounds = horizontal ? QRectF{static_cast<qreal>(rect.left()), centerY - amplitude,
                                                          static_cast<qreal>(rect.width()), amplitude * 2.0F}
                                                 : QRectF{centerX - amplitude, static_cast<qreal>(rect.top()),
                                                          amplitude * 2.0F, static_cast<qreal>(rect.height())};
        QPen waveformPen{resolveBrush(waveform, palette, palette.currentColorGroup(), waveformBounds, m_orientation),
                         1.0};
        waveformPen.setCosmetic(true);
        waveformPen.setCapStyle(Qt::RoundCap);
        painter.setPen(waveformPen);

        const int channelIndex
            = m_config.downmixMode == DownmixMode::Mono || channels == 1 ? 0 : std::min(lane, channels - 1);
        const float zoom    = static_cast<float>(m_config.zoomPercent) / 100.0F;
        const auto sampleAt = [&](size_t frameIndex) {
            return samples[(frameIndex * static_cast<size_t>(channels)) + static_cast<size_t>(channelIndex)] * zoom;
        };

        QPolygonF points;
        const int deviceAxis
            = std::max(1, qRound(static_cast<qreal>(horizontal ? rect.width() : rect.height()) * devicePixelRatioF()));
        const int pointCount = std::min(frames, deviceAxis);
        points.reserve(pointCount);

        const float axisScale = pointCount > 1 ? static_cast<float>((horizontal ? rect.width() : rect.height()) - 1)
                                                     / static_cast<float>(pointCount - 1)
                                               : 0.0F;
        for(int pointIndex{0}; pointIndex < pointCount; ++pointIndex) {
            float sampleValue{0.0F};
            if(pointCount == frames) {
                sampleValue = sampleAt(static_cast<size_t>(pointIndex));
            }
            else {
                const int beginFrame = static_cast<int>((static_cast<qint64>(pointIndex) * frames) / pointCount);
                const int endFrame   = static_cast<int>((static_cast<qint64>(pointIndex + 1) * frames) / pointCount);
                double sum{0.0};
                for(int frameIndex{beginFrame}; frameIndex < endFrame; ++frameIndex) {
                    sum += static_cast<double>(sampleAt(static_cast<size_t>(frameIndex)));
                }
                sampleValue = static_cast<float>(sum / static_cast<double>(endFrame - beginFrame));
            }

            const float drawX = horizontal
                                  ? static_cast<float>(rect.left()) + (static_cast<float>(pointIndex) * axisScale)
                                  : centerX + (sampleValue * amplitude);
            const float drawY = horizontal
                                  ? centerY - (sampleValue * amplitude)
                                  : static_cast<float>(rect.top()) + (static_cast<float>(pointIndex) * axisScale);
            points.append(QPointF{drawX, drawY});
        }

        if(points.size() > 1) {
            painter.drawPolyline(points);
        }
        else if(!points.isEmpty()) {
            painter.drawPoint(points.constFirst());
        }
        painter.setPen(zeroPen);
    }
}
} // namespace Fooyin::Oscilloscope

#include "moc_oscilloscopewidget.cpp"
