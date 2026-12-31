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

#include "spectrumwidget.h"

#include "spectrumcolours.h"
#include "spectrumconfigwidget.h"
#include "spectrumview.h"

#include <gui/coverprovider.h>
#include <gui/guisettings.h>
#include <gui/widgets/backgroundimagesource.h>
#include <utils/settings/settingsmanager.h>

#include <QAction>
#include <QActionGroup>
#include <QColor>
#include <QContextMenuEvent>
#include <QJsonArray>
#include <QJsonObject>
#include <QMenu>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

constexpr auto BandCountKey           = u"Spectrum/BandCount";
constexpr auto BarSpacingKey          = u"Spectrum/BarSpacing";
constexpr auto LegacyBarWidthKey      = u"Spectrum/BarWidth";
constexpr auto LegacyBarAlignmentKey  = u"Spectrum/BarAlignment";
constexpr auto BarSectionsKey         = u"Spectrum/BarSections";
constexpr auto SectionSpacingKey      = u"Spectrum/SectionSpacing";
constexpr auto MinFrequencyKey        = u"Spectrum/MinFrequencyHz";
constexpr auto MaxFrequencyKey        = u"Spectrum/MaxFrequencyHz";
constexpr auto MinNoteKey             = u"Spectrum/MinNote";
constexpr auto MaxNoteKey             = u"Spectrum/MaxNote";
constexpr auto PitchHzKey             = u"Spectrum/PitchHz";
constexpr auto TransposeKey           = u"Spectrum/Transpose";
constexpr auto AmplitudeMinDbKey      = u"Spectrum/AmplitudeMinDb";
constexpr auto AmplitudeMaxDbKey      = u"Spectrum/AmplitudeMaxDb";
constexpr auto ChannelModeKey         = u"Spectrum/ChannelMode";
constexpr auto AmplitudesEnabledKey   = u"Spectrum/AmplitudesEnabled";
constexpr auto AmplitudeHoldTimeKey   = u"Spectrum/AmplitudeHoldTimeMs";
constexpr auto AmplitudeGravityKey    = u"Spectrum/AmplitudeGravity";
constexpr auto PeaksEnabledKey        = u"Spectrum/PeaksEnabled";
constexpr auto PeakHoldTimeKey        = u"Spectrum/PeakHoldTimeMs";
constexpr auto PeakGravityKey         = u"Spectrum/PeakGravity";
constexpr auto UpdateFpsKey           = u"Spectrum/UpdateFps";
constexpr auto FftSizeKey             = u"Spectrum/FftSize";
constexpr auto FftDurationKey         = u"Spectrum/FftDurationMs";
constexpr auto FftSizingModeKey       = u"Spectrum/FftSizingMode";
constexpr auto WindowFunctionKey      = u"Spectrum/WindowFunction";
constexpr auto GradientOrientationKey = u"Spectrum/GradientOrientation";
constexpr auto LabelModeKey           = u"Spectrum/LabelMode";
constexpr auto DrawStyleKey           = u"Spectrum/DrawStyle";
constexpr auto ShowTopLabelsKey       = u"Spectrum/ShowTopLabels";
constexpr auto ShowBottomLabelsKey    = u"Spectrum/ShowBottomLabels";
constexpr auto ShowLeftLabelsKey      = u"Spectrum/ShowLeftLabels";
constexpr auto ShowRightLabelsKey     = u"Spectrum/ShowRightLabels";
constexpr auto ShowHorizontalGridKey  = u"Spectrum/ShowHorizontalGrid";
constexpr auto ShowVerticalGridKey    = u"Spectrum/ShowVerticalGrid";
constexpr auto ShowWhiteKeysKey       = u"Spectrum/ShowWhiteKeys";
constexpr auto ShowBlackKeysKey       = u"Spectrum/ShowBlackKeys";
constexpr auto ShowTooltipKey         = u"Spectrum/ShowTooltip";
constexpr auto FillSpectrumKey        = u"Spectrum/FillSpectrum";
constexpr auto InterpolateKey         = u"Spectrum/Interpolate";
constexpr auto ClearWhenPausedKey     = u"Spectrum/ClearWhenPaused";
constexpr auto AxisFontKey            = u"Spectrum/AxisFont";
constexpr auto ColoursKey             = u"Spectrum/Colours";
constexpr auto BackgroundKey          = u"Spectrum/Background";

namespace Fooyin::Spectrum {
namespace {
int normaliseFftSize(int fftSize)
{
    const int normalized = std::clamp(fftSize, MinFftSize, MaxFftSize);
    if((normalized & (normalized - 1)) == 0) {
        return normalized;
    }

    int power = MinFftSize;
    while(power < normalized && power < MaxFftSize) {
        power <<= 1;
    }
    return std::clamp(power, MinFftSize, MaxFftSize);
}
} // namespace

SpectrumWidget::SpectrumWidget(EngineController* engine, PlayerController* playerController,
                               CoverRepository* coverRepository, TrackSelectionController* selectionController,
                               SettingsManager* settings, QWidget* parent)
    : FyWidget{parent}
    , m_settings{settings}
    , m_backgroundSource{new BackgroundImageSource(new CoverProvider(coverRepository, this), playerController,
                                                   selectionController, this)}
    , m_view{new SpectrumView(engine, this)}
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins({});
    layout->addWidget(m_view);

    QObject::connect(m_view, &SpectrumView::contextMenuRequested, this, &SpectrumWidget::showContextMenu);
    QObject::connect(m_backgroundSource, &BackgroundImageSource::pixmapChanged, m_view,
                     &SpectrumView::setBackgroundPixmap);

    m_config = defaultConfig();
    applyConfig(m_config);

    const auto updateThemeColours = [this] {
        m_view->refreshStyleColours();
    };
    m_settings->subscribe<Settings::Gui::ResolvedAppStyle>(this, updateThemeColours);
}

SpectrumWidget::~SpectrumWidget() = default;

QString SpectrumWidget::name() const
{
    return tr("Spectrum");
}

QString SpectrumWidget::layoutName() const
{
    return u"Spectrum"_s;
}

void SpectrumWidget::saveLayoutData(QJsonObject& layout)
{
    saveConfigToLayout(m_config, layout);
}

void SpectrumWidget::loadLayoutData(const QJsonObject& layout)
{
    applyConfig(configFromLayout(layout));
}

void SpectrumWidget::populateContextMenu(QMenu* menu)
{
    auto* styleMenu  = new QMenu(tr("Style"), menu);
    auto* styleGroup = new QActionGroup(styleMenu);

    auto* bars = new QAction(tr("Bars"), styleGroup);
    bars->setCheckable(true);
    bars->setChecked(m_config.drawStyle == DrawStyle::Bars);
    auto* curve = new QAction(tr("Curve"), styleGroup);
    curve->setCheckable(true);
    curve->setChecked(m_config.drawStyle == DrawStyle::Curve);

    QObject::connect(bars, &QAction::triggered, this, [this] {
        auto config{m_config};
        config.drawStyle = DrawStyle::Bars;
        applyConfig(config);
    });
    QObject::connect(curve, &QAction::triggered, this, [this] {
        auto config{m_config};
        config.drawStyle = DrawStyle::Curve;
        applyConfig(config);
    });

    styleMenu->addAction(bars);
    styleMenu->addAction(curve);

    auto* axisMenu  = new QMenu(tr("Axis"), menu);
    auto* axisGroup = new QActionGroup(axisMenu);

    auto* frequencies = new QAction(tr("Frequencies"), axisGroup);
    frequencies->setCheckable(true);
    frequencies->setChecked(m_config.labelMode == LabelMode::Frequency);
    auto* notes = new QAction(tr("Notes"), axisGroup);
    notes->setCheckable(true);
    notes->setChecked(m_config.labelMode == LabelMode::Notes);

    QObject::connect(frequencies, &QAction::triggered, this, [this] {
        auto config{m_config};
        config.labelMode = LabelMode::Frequency;
        applyConfig(config);
    });
    QObject::connect(notes, &QAction::triggered, this, [this] {
        auto config{m_config};
        config.labelMode = LabelMode::Notes;
        applyConfig(config);
    });

    axisMenu->addAction(frequencies);
    axisMenu->addAction(notes);

    auto* fftSizeMenu  = new QMenu(tr("FFT window"), menu);
    auto* fftSizeGroup = new QActionGroup(fftSizeMenu);

    auto* durationBased = new QAction(tr("Sample rate based (%1 ms)").arg(m_config.fftDurationMs), fftSizeGroup);
    durationBased->setCheckable(true);
    durationBased->setChecked(m_config.fftSizingMode == FftSizingMode::Duration);
    QObject::connect(durationBased, &QAction::triggered, this, [this] {
        auto config{m_config};
        config.fftSizingMode = FftSizingMode::Duration;
        applyConfig(config);
    });
    fftSizeMenu->addAction(durationBased);
    fftSizeMenu->addSeparator();

    for(int fftSize{MinFftSize}; fftSize <= MaxFftSize; fftSize <<= 1) {
        auto* action = new QAction(QString::number(fftSize), fftSizeGroup);
        action->setCheckable(true);
        action->setChecked(m_config.fftSizingMode == FftSizingMode::Samples && m_config.fftSize == fftSize);

        QObject::connect(action, &QAction::triggered, this, [this, fftSize] {
            auto config{m_config};
            config.fftSize       = fftSize;
            config.fftSizingMode = FftSizingMode::Samples;
            applyConfig(config);
        });

        fftSizeMenu->addAction(action);
    }

    auto* showPeaks = new QAction(tr("Show peaks"), menu);
    showPeaks->setCheckable(true);
    showPeaks->setChecked(m_config.peaksEnabled);
    QObject::connect(showPeaks, &QAction::triggered, this, [this](bool checked) {
        auto config{m_config};
        config.peaksEnabled = checked;
        applyConfig(config);
    });

    auto* fillSpectrum = new QAction(tr("Fill spectrum"), menu);
    fillSpectrum->setCheckable(true);
    fillSpectrum->setChecked(m_config.fillSpectrum);
    QObject::connect(fillSpectrum, &QAction::triggered, this, [this](bool checked) {
        auto config{m_config};
        config.fillSpectrum = checked;
        applyConfig(config);
    });

    auto* showTooltip = new QAction(tr("Show tooltip"), menu);
    showTooltip->setCheckable(true);
    showTooltip->setChecked(m_config.showTooltip);
    QObject::connect(showTooltip, &QAction::triggered, this, [this](bool checked) {
        auto config{m_config};
        config.showTooltip = checked;
        applyConfig(config);
    });

    auto* labelsMenu = new QMenu(tr("Labels"), menu);

    auto* topLabels = new QAction(tr("Top"), labelsMenu);
    topLabels->setCheckable(true);
    topLabels->setChecked(m_config.showTopLabels);
    QObject::connect(topLabels, &QAction::triggered, this, [this](bool checked) {
        auto config{m_config};
        config.showTopLabels = checked;
        applyConfig(config);
    });

    auto* bottomLabels = new QAction(tr("Bottom"), labelsMenu);
    bottomLabels->setCheckable(true);
    bottomLabels->setChecked(m_config.showBottomLabels);
    QObject::connect(bottomLabels, &QAction::triggered, this, [this](bool checked) {
        auto config{m_config};
        config.showBottomLabels = checked;
        applyConfig(config);
    });

    auto* leftLabels = new QAction(tr("Left"), labelsMenu);
    leftLabels->setCheckable(true);
    leftLabels->setChecked(m_config.showLeftLabels);
    QObject::connect(leftLabels, &QAction::triggered, this, [this](bool checked) {
        auto config{m_config};
        config.showLeftLabels = checked;
        applyConfig(config);
    });

    auto* rightLabels = new QAction(tr("Right"), labelsMenu);
    rightLabels->setCheckable(true);
    rightLabels->setChecked(m_config.showRightLabels);
    QObject::connect(rightLabels, &QAction::triggered, this, [this](bool checked) {
        auto config{m_config};
        config.showRightLabels = checked;
        applyConfig(config);
    });

    labelsMenu->addAction(topLabels);
    labelsMenu->addAction(bottomLabels);
    labelsMenu->addAction(leftLabels);
    labelsMenu->addAction(rightLabels);

    auto* gridMenu = new QMenu(tr("Gridlines"), menu);

    auto* horizontalGrid = new QAction(tr("Horizontal"), gridMenu);
    horizontalGrid->setCheckable(true);
    horizontalGrid->setChecked(m_config.showHorizontalGrid);
    QObject::connect(horizontalGrid, &QAction::triggered, this, [this](bool checked) {
        auto config{m_config};
        config.showHorizontalGrid = checked;
        applyConfig(config);
    });

    auto* verticalGrid = new QAction(tr("Vertical"), gridMenu);
    verticalGrid->setCheckable(true);
    verticalGrid->setChecked(m_config.showVerticalGrid);
    QObject::connect(verticalGrid, &QAction::triggered, this, [this](bool checked) {
        auto config{m_config};
        config.showVerticalGrid = checked;
        applyConfig(config);
    });

    auto* whiteKeys = new QAction(tr("White keys"), gridMenu);
    whiteKeys->setCheckable(true);
    whiteKeys->setChecked(m_config.showWhiteKeys);
    whiteKeys->setEnabled(m_config.labelMode == LabelMode::Notes);
    QObject::connect(whiteKeys, &QAction::triggered, this, [this](bool checked) {
        auto config{m_config};
        config.showWhiteKeys = checked;
        applyConfig(config);
    });

    auto* blackKeys = new QAction(tr("Black keys"), gridMenu);
    blackKeys->setCheckable(true);
    blackKeys->setChecked(m_config.showBlackKeys);
    blackKeys->setEnabled(m_config.labelMode == LabelMode::Notes);
    QObject::connect(blackKeys, &QAction::triggered, this, [this](bool checked) {
        auto config{m_config};
        config.showBlackKeys = checked;
        applyConfig(config);
    });

    gridMenu->addAction(horizontalGrid);
    gridMenu->addAction(verticalGrid);
    gridMenu->addSeparator();
    gridMenu->addAction(whiteKeys);
    gridMenu->addAction(blackKeys);

    menu->addAction(showPeaks);
    menu->addAction(fillSpectrum);
    menu->addAction(showTooltip);
    menu->addSeparator();
    menu->addMenu(labelsMenu);
    menu->addMenu(gridMenu);
    menu->addSeparator();
    menu->addMenu(styleMenu);
    menu->addMenu(axisMenu);
    menu->addMenu(fftSizeMenu);

    addConfigureAction(menu);
}

SpectrumWidget::ConfigData SpectrumWidget::factoryConfig() const
{
    return {};
}

SpectrumWidget::ConfigData SpectrumWidget::defaultConfig() const
{
    auto config{factoryConfig()};

    config.bandCount           = m_settings->fileValue(BandCountKey, config.bandCount).toInt();
    config.barSpacing          = m_settings->fileValue(BarSpacingKey, config.barSpacing).toInt();
    config.barSections         = m_settings->fileValue(BarSectionsKey, config.barSections).toInt();
    config.sectionSpacing      = m_settings->fileValue(SectionSpacingKey, config.sectionSpacing).toInt();
    config.minFrequencyHz      = m_settings->fileValue(MinFrequencyKey, config.minFrequencyHz).toInt();
    config.maxFrequencyHz      = m_settings->fileValue(MaxFrequencyKey, config.maxFrequencyHz).toInt();
    config.minNote             = m_settings->fileValue(MinNoteKey, config.minNote).toInt();
    config.maxNote             = m_settings->fileValue(MaxNoteKey, config.maxNote).toInt();
    config.pitchHz             = m_settings->fileValue(PitchHzKey, config.pitchHz).toInt();
    config.transpose           = m_settings->fileValue(TransposeKey, config.transpose).toInt();
    config.amplitudeMinDb      = m_settings->fileValue(AmplitudeMinDbKey, config.amplitudeMinDb).toInt();
    config.amplitudeMaxDb      = m_settings->fileValue(AmplitudeMaxDbKey, config.amplitudeMaxDb).toInt();
    config.amplitudesEnabled   = m_settings->fileValue(AmplitudesEnabledKey, config.amplitudesEnabled).toBool();
    config.amplitudeHoldTimeMs = m_settings->fileValue(AmplitudeHoldTimeKey, config.amplitudeHoldTimeMs).toInt();
    config.amplitudeGravity    = m_settings->fileValue(AmplitudeGravityKey, config.amplitudeGravity).toInt();
    config.peaksEnabled        = m_settings->fileValue(PeaksEnabledKey, config.peaksEnabled).toBool();
    config.peakHoldTimeMs      = m_settings->fileValue(PeakHoldTimeKey, config.peakHoldTimeMs).toInt();
    config.peakGravity         = m_settings->fileValue(PeakGravityKey, config.peakGravity).toInt();
    config.updateFps           = m_settings->fileValue(UpdateFpsKey, config.updateFps).toInt();
    config.fftSize             = m_settings->fileValue(FftSizeKey, config.fftSize).toInt();
    config.fftDurationMs       = m_settings->fileValue(FftDurationKey, config.fftDurationMs).toInt();

    config.fftSizingMode = static_cast<FftSizingMode>(
        m_settings->fileValue(FftSizingModeKey, static_cast<int>(config.fftSizingMode)).toInt());
    if(!m_settings->fileContains(FftSizingModeKey) && m_settings->fileContains(FftSizeKey)) {
        config.fftSizingMode = FftSizingMode::Samples;
    }

    config.windowFunction = static_cast<WindowFunction>(
        m_settings->fileValue(WindowFunctionKey, static_cast<int>(config.windowFunction)).toInt());
    config.gradientOrientation = static_cast<GradientOrientation>(
        m_settings->fileValue(GradientOrientationKey, static_cast<int>(config.gradientOrientation)).toInt());
    config.labelMode
        = static_cast<LabelMode>(m_settings->fileValue(LabelModeKey, static_cast<int>(config.labelMode)).toInt());
    config.drawStyle
        = static_cast<DrawStyle>(m_settings->fileValue(DrawStyleKey, static_cast<int>(config.drawStyle)).toInt());
    config.showTopLabels      = m_settings->fileValue(ShowTopLabelsKey, config.showTopLabels).toBool();
    config.showBottomLabels   = m_settings->fileValue(ShowBottomLabelsKey, config.showBottomLabels).toBool();
    config.showLeftLabels     = m_settings->fileValue(ShowLeftLabelsKey, config.showLeftLabels).toBool();
    config.showRightLabels    = m_settings->fileValue(ShowRightLabelsKey, config.showRightLabels).toBool();
    config.showHorizontalGrid = m_settings->fileValue(ShowHorizontalGridKey, config.showHorizontalGrid).toBool();
    config.showVerticalGrid   = m_settings->fileValue(ShowVerticalGridKey, config.showVerticalGrid).toBool();
    config.showWhiteKeys      = m_settings->fileValue(ShowWhiteKeysKey, config.showWhiteKeys).toBool();
    config.showBlackKeys      = m_settings->fileValue(ShowBlackKeysKey, config.showBlackKeys).toBool();
    config.showTooltip        = m_settings->fileValue(ShowTooltipKey, config.showTooltip).toBool();
    config.fillSpectrum       = m_settings->fileValue(FillSpectrumKey, config.fillSpectrum).toBool();
    config.interpolate        = m_settings->fileValue(InterpolateKey, config.interpolate).toBool();
    config.clearWhenPaused    = m_settings->fileValue(ClearWhenPausedKey, config.clearWhenPaused).toBool();
    config.axisFont           = m_settings->fileValue(AxisFontKey, config.axisFont).toString();
    config.colours            = m_settings->fileValue(ColoursKey, config.colours);
    config.background.loadLayout(QJsonObject::fromVariantMap(m_settings->fileValue(BackgroundKey).toMap()));

    return config;
}

const SpectrumWidget::ConfigData& SpectrumWidget::currentConfig() const
{
    return m_config;
}

void SpectrumWidget::saveDefaults(const ConfigData& config) const
{
    auto validated{config};
    validated.background.normalise();
    validated.bandCount      = std::clamp(validated.bandCount, MinBandCount, MaxBandCount);
    validated.barSpacing     = std::clamp(validated.barSpacing, MinBarSpacing, MaxBarSpacing);
    validated.barSections    = std::clamp(validated.barSections, MinBarSections, MaxBarSections);
    validated.sectionSpacing = std::clamp(validated.sectionSpacing, MinSectionSpacing, MaxSectionSpacing);
    validated.minFrequencyHz = std::clamp(validated.minFrequencyHz, MinFrequencyHz, MaxFrequencyHz);
    validated.maxFrequencyHz = std::clamp(validated.maxFrequencyHz, validated.minFrequencyHz + 1, MaxFrequencyHz);
    validated.minNote        = std::clamp(validated.minNote, MinNote, MaxNote - 12);
    validated.maxNote        = std::clamp(validated.maxNote, validated.minNote + 12, MaxNote);
    validated.pitchHz        = std::clamp(validated.pitchHz, MinPitchHz, MaxPitchHz);
    validated.transpose      = std::clamp(validated.transpose, MinTranspose, MaxTranspose);
    validated.amplitudeMinDb = std::clamp(validated.amplitudeMinDb, MinAmplitudeDb, MaxAmplitudeDb);
    validated.amplitudeMaxDb = std::clamp(validated.amplitudeMaxDb, validated.amplitudeMinDb + 1, MaxAmplitudeDb);
    validated.amplitudeHoldTimeMs
        = std::clamp(validated.amplitudeHoldTimeMs, MinAmplitudeHoldTimeMs, MaxAmplitudeHoldTimeMs);
    validated.amplitudeGravity = std::clamp(validated.amplitudeGravity, MinAmplitudeGravity, MaxAmplitudeGravity);
    validated.peakHoldTimeMs   = std::clamp(validated.peakHoldTimeMs, MinPeakHoldTimeMs, MaxPeakHoldTimeMs);
    validated.peakGravity      = std::clamp(validated.peakGravity, MinPeakGravity, MaxPeakGravity);
    validated.updateFps        = std::clamp(validated.updateFps, MinUpdateFps, MaxUpdateFps);
    validated.fftSize          = normaliseFftSize(validated.fftSize);
    validated.fftDurationMs    = std::clamp(validated.fftDurationMs, MinFftDurationMs, MaxFftDurationMs);
    validated.fftSizingMode    = std::clamp(validated.fftSizingMode, FftSizingMode::Samples, FftSizingMode::Duration);
    validated.windowFunction
        = std::clamp(validated.windowFunction, WindowFunction::BlackmanHarris, WindowFunction::None);
    validated.gradientOrientation
        = std::clamp(validated.gradientOrientation, GradientOrientation::Vertical, GradientOrientation::Horizontal);
    validated.labelMode = std::clamp(validated.labelMode, LabelMode::Frequency, LabelMode::Notes);
    validated.drawStyle = std::clamp(validated.drawStyle, DrawStyle::Bars, DrawStyle::Curve);

    if(!validated.colours.canConvert<Colours>()
       || (validated.colours.isValid() && validated.colours.value<Colours>().isEmpty())) {
        validated.colours = QVariant{};
    }

    m_settings->fileSet(BandCountKey, validated.bandCount);
    m_settings->fileSet(BarSpacingKey, validated.barSpacing);
    m_settings->fileRemove(LegacyBarWidthKey);
    m_settings->fileRemove(LegacyBarAlignmentKey);
    m_settings->fileSet(BarSectionsKey, validated.barSections);
    m_settings->fileSet(SectionSpacingKey, validated.sectionSpacing);
    m_settings->fileSet(MinFrequencyKey, validated.minFrequencyHz);
    m_settings->fileSet(MaxFrequencyKey, validated.maxFrequencyHz);
    m_settings->fileSet(MinNoteKey, validated.minNote);
    m_settings->fileSet(MaxNoteKey, validated.maxNote);
    m_settings->fileSet(PitchHzKey, validated.pitchHz);
    m_settings->fileSet(TransposeKey, validated.transpose);
    m_settings->fileSet(AmplitudeMinDbKey, validated.amplitudeMinDb);
    m_settings->fileSet(AmplitudeMaxDbKey, validated.amplitudeMaxDb);
    m_settings->fileSet(AmplitudesEnabledKey, validated.amplitudesEnabled);
    m_settings->fileSet(AmplitudeHoldTimeKey, validated.amplitudeHoldTimeMs);
    m_settings->fileSet(AmplitudeGravityKey, validated.amplitudeGravity);
    m_settings->fileSet(PeaksEnabledKey, validated.peaksEnabled);
    m_settings->fileSet(PeakHoldTimeKey, validated.peakHoldTimeMs);
    m_settings->fileSet(PeakGravityKey, validated.peakGravity);
    m_settings->fileSet(UpdateFpsKey, validated.updateFps);
    m_settings->fileSet(FftSizeKey, validated.fftSize);
    m_settings->fileSet(FftDurationKey, validated.fftDurationMs);
    m_settings->fileSet(FftSizingModeKey, static_cast<int>(validated.fftSizingMode));
    m_settings->fileSet(WindowFunctionKey, static_cast<int>(validated.windowFunction));
    m_settings->fileSet(GradientOrientationKey, static_cast<int>(validated.gradientOrientation));
    m_settings->fileSet(LabelModeKey, static_cast<int>(validated.labelMode));
    m_settings->fileSet(DrawStyleKey, static_cast<int>(validated.drawStyle));
    m_settings->fileSet(ShowTopLabelsKey, validated.showTopLabels);
    m_settings->fileSet(ShowBottomLabelsKey, validated.showBottomLabels);
    m_settings->fileSet(ShowLeftLabelsKey, validated.showLeftLabels);
    m_settings->fileSet(ShowRightLabelsKey, validated.showRightLabels);
    m_settings->fileSet(ShowHorizontalGridKey, validated.showHorizontalGrid);
    m_settings->fileSet(ShowVerticalGridKey, validated.showVerticalGrid);
    m_settings->fileSet(ShowWhiteKeysKey, validated.showWhiteKeys);
    m_settings->fileSet(ShowBlackKeysKey, validated.showBlackKeys);
    m_settings->fileSet(ShowTooltipKey, validated.showTooltip);
    m_settings->fileSet(FillSpectrumKey, validated.fillSpectrum);
    m_settings->fileSet(InterpolateKey, validated.interpolate);
    m_settings->fileSet(ClearWhenPausedKey, validated.clearWhenPaused);
    m_settings->fileSet(AxisFontKey, validated.axisFont);
    m_settings->fileSet(ColoursKey, validated.colours);

    QJsonObject background;
    validated.background.saveLayout(background);
    m_settings->fileSet(BackgroundKey, background.toVariantMap());
}

void SpectrumWidget::clearSavedDefaults() const
{
    m_settings->fileRemove(BandCountKey);
    m_settings->fileRemove(BarSpacingKey);
    m_settings->fileRemove(LegacyBarWidthKey);
    m_settings->fileRemove(LegacyBarAlignmentKey);
    m_settings->fileRemove(BarSectionsKey);
    m_settings->fileRemove(SectionSpacingKey);
    m_settings->fileRemove(MinFrequencyKey);
    m_settings->fileRemove(MaxFrequencyKey);
    m_settings->fileRemove(MinNoteKey);
    m_settings->fileRemove(MaxNoteKey);
    m_settings->fileRemove(PitchHzKey);
    m_settings->fileRemove(TransposeKey);
    m_settings->fileRemove(AmplitudeMinDbKey);
    m_settings->fileRemove(AmplitudeMaxDbKey);
    m_settings->fileRemove(ChannelModeKey);
    m_settings->fileRemove(AmplitudesEnabledKey);
    m_settings->fileRemove(AmplitudeHoldTimeKey);
    m_settings->fileRemove(AmplitudeGravityKey);
    m_settings->fileRemove(PeaksEnabledKey);
    m_settings->fileRemove(PeakHoldTimeKey);
    m_settings->fileRemove(PeakGravityKey);
    m_settings->fileRemove(UpdateFpsKey);
    m_settings->fileRemove(FftSizeKey);
    m_settings->fileRemove(FftDurationKey);
    m_settings->fileRemove(FftSizingModeKey);
    m_settings->fileRemove(WindowFunctionKey);
    m_settings->fileRemove(GradientOrientationKey);
    m_settings->fileRemove(LabelModeKey);
    m_settings->fileRemove(DrawStyleKey);
    m_settings->fileRemove(ShowTopLabelsKey);
    m_settings->fileRemove(ShowBottomLabelsKey);
    m_settings->fileRemove(ShowLeftLabelsKey);
    m_settings->fileRemove(ShowRightLabelsKey);
    m_settings->fileRemove(ShowHorizontalGridKey);
    m_settings->fileRemove(ShowVerticalGridKey);
    m_settings->fileRemove(ShowWhiteKeysKey);
    m_settings->fileRemove(ShowBlackKeysKey);
    m_settings->fileRemove(ShowTooltipKey);
    m_settings->fileRemove(FillSpectrumKey);
    m_settings->fileRemove(InterpolateKey);
    m_settings->fileRemove(ClearWhenPausedKey);
    m_settings->fileRemove(AxisFontKey);
    m_settings->fileRemove(ColoursKey);
    m_settings->fileRemove(BackgroundKey);
}

void SpectrumWidget::applyConfig(const ConfigData& config)
{
    auto validated{config};
    validated.background.normalise();
    validated.bandCount      = std::clamp(validated.bandCount, MinBandCount, MaxBandCount);
    validated.barSpacing     = std::clamp(validated.barSpacing, MinBarSpacing, MaxBarSpacing);
    validated.barSections    = std::clamp(validated.barSections, MinBarSections, MaxBarSections);
    validated.sectionSpacing = std::clamp(validated.sectionSpacing, MinSectionSpacing, MaxSectionSpacing);
    validated.minFrequencyHz = std::clamp(validated.minFrequencyHz, MinFrequencyHz, MaxFrequencyHz);
    validated.maxFrequencyHz = std::clamp(validated.maxFrequencyHz, validated.minFrequencyHz + 1, MaxFrequencyHz);
    validated.minNote        = std::clamp(validated.minNote, MinNote, MaxNote - 12);
    validated.maxNote        = std::clamp(validated.maxNote, validated.minNote + 12, MaxNote);
    validated.pitchHz        = std::clamp(validated.pitchHz, MinPitchHz, MaxPitchHz);
    validated.transpose      = std::clamp(validated.transpose, MinTranspose, MaxTranspose);
    validated.amplitudeMinDb = std::clamp(validated.amplitudeMinDb, MinAmplitudeDb, MaxAmplitudeDb);
    validated.amplitudeMaxDb = std::clamp(validated.amplitudeMaxDb, validated.amplitudeMinDb + 1, MaxAmplitudeDb);
    validated.amplitudeHoldTimeMs
        = std::clamp(validated.amplitudeHoldTimeMs, MinAmplitudeHoldTimeMs, MaxAmplitudeHoldTimeMs);
    validated.amplitudeGravity = std::clamp(validated.amplitudeGravity, MinAmplitudeGravity, MaxAmplitudeGravity);
    validated.peakHoldTimeMs   = std::clamp(validated.peakHoldTimeMs, MinPeakHoldTimeMs, MaxPeakHoldTimeMs);
    validated.peakGravity      = std::clamp(validated.peakGravity, MinPeakGravity, MaxPeakGravity);
    validated.updateFps        = std::clamp(validated.updateFps, MinUpdateFps, MaxUpdateFps);
    validated.fftSize          = normaliseFftSize(validated.fftSize);
    validated.fftDurationMs    = std::clamp(validated.fftDurationMs, MinFftDurationMs, MaxFftDurationMs);
    validated.fftSizingMode    = std::clamp(validated.fftSizingMode, FftSizingMode::Samples, FftSizingMode::Duration);
    validated.windowFunction
        = std::clamp(validated.windowFunction, WindowFunction::BlackmanHarris, WindowFunction::None);
    validated.gradientOrientation
        = std::clamp(validated.gradientOrientation, GradientOrientation::Vertical, GradientOrientation::Horizontal);
    validated.labelMode = std::clamp(validated.labelMode, LabelMode::Frequency, LabelMode::Notes);
    validated.drawStyle = std::clamp(validated.drawStyle, DrawStyle::Bars, DrawStyle::Curve);

    if(!validated.colours.canConvert<Colours>()
       || (validated.colours.isValid() && validated.colours.value<Colours>().isEmpty())) {
        validated.colours = QVariant{};
    }

    m_config = std::move(validated);
    applyBackground();
    m_view->setConfig(m_config);

    Q_EMIT configChanged();
}

SpectrumWidget::ConfigData SpectrumWidget::configFromLayout(const QJsonObject& layout) const
{
    ConfigData config{defaultConfig()};

    config.bandCount           = layout.value("BandCount"_L1).toInt(config.bandCount);
    config.barSpacing          = layout.value("BarSpacing"_L1).toInt(config.barSpacing);
    config.barSections         = layout.value("BarSections"_L1).toInt(config.barSections);
    config.sectionSpacing      = layout.value("SectionSpacing"_L1).toInt(config.sectionSpacing);
    config.minFrequencyHz      = layout.value("MinFrequencyHz"_L1).toInt(config.minFrequencyHz);
    config.maxFrequencyHz      = layout.value("MaxFrequencyHz"_L1).toInt(config.maxFrequencyHz);
    config.minNote             = layout.value("MinNote"_L1).toInt(config.minNote);
    config.maxNote             = layout.value("MaxNote"_L1).toInt(config.maxNote);
    config.pitchHz             = layout.value("PitchHz"_L1).toInt(config.pitchHz);
    config.transpose           = layout.value("Transpose"_L1).toInt(config.transpose);
    config.amplitudeMinDb      = layout.value("AmplitudeMinDb"_L1).toInt(config.amplitudeMinDb);
    config.amplitudeMaxDb      = layout.value("AmplitudeMaxDb"_L1).toInt(config.amplitudeMaxDb);
    config.amplitudesEnabled   = layout.value("AmplitudesEnabled"_L1).toBool(config.amplitudesEnabled);
    config.amplitudeHoldTimeMs = layout.value("AmplitudeHoldTimeMs"_L1).toInt(config.amplitudeHoldTimeMs);
    config.amplitudeGravity    = layout.value("AmplitudeGravity"_L1).toInt(config.amplitudeGravity);
    config.peaksEnabled        = layout.value("PeaksEnabled"_L1).toBool(config.peaksEnabled);
    config.peakHoldTimeMs      = layout.value("PeakHoldTimeMs"_L1).toInt(config.peakHoldTimeMs);
    config.peakGravity         = layout.value("PeakGravity"_L1).toInt(config.peakGravity);
    config.updateFps           = layout.value("UpdateFps"_L1).toInt(config.updateFps);
    config.fftSize             = layout.value("FftSize"_L1).toInt(config.fftSize);
    config.fftDurationMs       = layout.value("FftDurationMs"_L1).toInt(config.fftDurationMs);

    if(layout.contains("FftSizingMode"_L1)) {
        config.fftSizingMode = static_cast<FftSizingMode>(layout.value("FftSizingMode"_L1).toInt());
    }
    else if(layout.contains("FftSize"_L1)) {
        config.fftSizingMode = FftSizingMode::Samples;
    }

    config.windowFunction
        = static_cast<WindowFunction>(layout.value("WindowFunction"_L1).toInt(static_cast<int>(config.windowFunction)));
    config.gradientOrientation = static_cast<GradientOrientation>(
        layout.value("GradientOrientation"_L1).toInt(static_cast<int>(config.gradientOrientation)));
    config.labelMode = static_cast<LabelMode>(layout.value("LabelMode"_L1).toInt(static_cast<int>(config.labelMode)));
    config.drawStyle = static_cast<DrawStyle>(layout.value("DrawStyle"_L1).toInt(static_cast<int>(config.drawStyle)));
    config.showTopLabels      = layout.value("ShowTopLabels"_L1).toBool(config.showTopLabels);
    config.showBottomLabels   = layout.value("ShowBottomLabels"_L1).toBool(config.showBottomLabels);
    config.showLeftLabels     = layout.value("ShowLeftLabels"_L1).toBool(config.showLeftLabels);
    config.showRightLabels    = layout.value("ShowRightLabels"_L1).toBool(config.showRightLabels);
    config.showHorizontalGrid = layout.value("ShowHorizontalGrid"_L1).toBool(config.showHorizontalGrid);
    config.showVerticalGrid   = layout.value("ShowVerticalGrid"_L1).toBool(config.showVerticalGrid);
    config.showWhiteKeys      = layout.value("ShowWhiteKeys"_L1).toBool(config.showWhiteKeys);
    config.showBlackKeys      = layout.value("ShowBlackKeys"_L1).toBool(config.showBlackKeys);
    config.showTooltip        = layout.value("ShowTooltip"_L1).toBool(config.showTooltip);
    config.fillSpectrum       = layout.value("FillSpectrum"_L1).toBool(config.fillSpectrum);
    config.interpolate        = layout.value("Interpolate"_L1).toBool(config.interpolate);
    config.clearWhenPaused    = layout.value("ClearWhenPaused"_L1).toBool(config.clearWhenPaused);
    config.axisFont           = layout.value("AxisFont"_L1).toString(config.axisFont);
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
                    colours.setBackground(colour);
                }
            }
            else if(background.isObject()) {
                if(const auto brush = readBrushSource(background, QString{})) {
                    colours.setBackground(*brush);
                }
            }
            setColour(u"PeaksColour"_s, Colours::Type::Peaks);
            setColour(u"TextColour"_s, Colours::Type::Text);
            setColour(u"HorizontalGridColour"_s, Colours::Type::HorizontalGrid);
            setColour(u"VerticalGridColour"_s, Colours::Type::VerticalGrid);
            setColour(u"OctaveGridColour"_s, Colours::Type::OctaveGrid);
            setColour(u"WhiteKeyColour"_s, Colours::Type::WhiteKey);
            setColour(u"BlackKeyColour"_s, Colours::Type::BlackKey);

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
                const QColor topColour{layout.value("BarTopColour"_L1).toString()};
                const QColor bottomColour{layout.value("BarBottomColour"_L1).toString()};
                if(topColour.isValid()) {
                    gradient.push_back(topColour);
                }
                if(bottomColour.isValid()) {
                    gradient.push_back(bottomColour);
                }
                colours.setLegacyGradient(gradient);
            }

            config.colours = colours.isEmpty() ? QVariant{} : QVariant::fromValue(colours);
        }
        else {
            config.colours = QVariant{};
        }
    }

    return config;
}

void SpectrumWidget::saveConfigToLayout(const ConfigData& config, QJsonObject& layout) const
{
    layout["BandCount"_L1]           = config.bandCount;
    layout["BarSpacing"_L1]          = config.barSpacing;
    layout["BarSections"_L1]         = config.barSections;
    layout["SectionSpacing"_L1]      = config.sectionSpacing;
    layout["MinFrequencyHz"_L1]      = config.minFrequencyHz;
    layout["MaxFrequencyHz"_L1]      = config.maxFrequencyHz;
    layout["MinNote"_L1]             = config.minNote;
    layout["MaxNote"_L1]             = config.maxNote;
    layout["PitchHz"_L1]             = config.pitchHz;
    layout["Transpose"_L1]           = config.transpose;
    layout["AmplitudeMinDb"_L1]      = config.amplitudeMinDb;
    layout["AmplitudeMaxDb"_L1]      = config.amplitudeMaxDb;
    layout["AmplitudesEnabled"_L1]   = config.amplitudesEnabled;
    layout["AmplitudeHoldTimeMs"_L1] = config.amplitudeHoldTimeMs;
    layout["AmplitudeGravity"_L1]    = config.amplitudeGravity;
    layout["PeaksEnabled"_L1]        = config.peaksEnabled;
    layout["PeakHoldTimeMs"_L1]      = config.peakHoldTimeMs;
    layout["PeakGravity"_L1]         = config.peakGravity;
    layout["UpdateFps"_L1]           = config.updateFps;
    layout["FftSize"_L1]             = config.fftSize;
    layout["FftDurationMs"_L1]       = config.fftDurationMs;
    layout["FftSizingMode"_L1]       = static_cast<int>(config.fftSizingMode);
    layout["WindowFunction"_L1]      = static_cast<int>(config.windowFunction);
    layout["GradientOrientation"_L1] = static_cast<int>(config.gradientOrientation);
    layout["LabelMode"_L1]           = static_cast<int>(config.labelMode);
    layout["DrawStyle"_L1]           = static_cast<int>(config.drawStyle);
    layout["ShowTopLabels"_L1]       = config.showTopLabels;
    layout["ShowBottomLabels"_L1]    = config.showBottomLabels;
    layout["ShowLeftLabels"_L1]      = config.showLeftLabels;
    layout["ShowRightLabels"_L1]     = config.showRightLabels;
    layout["ShowHorizontalGrid"_L1]  = config.showHorizontalGrid;
    layout["ShowVerticalGrid"_L1]    = config.showVerticalGrid;
    layout["ShowWhiteKeys"_L1]       = config.showWhiteKeys;
    layout["ShowBlackKeys"_L1]       = config.showBlackKeys;
    layout["ShowTooltip"_L1]         = config.showTooltip;
    layout["FillSpectrum"_L1]        = config.fillSpectrum;
    layout["Interpolate"_L1]         = config.interpolate;
    layout["ClearWhenPaused"_L1]     = config.clearWhenPaused;
    layout["AxisFont"_L1]            = config.axisFont;

    QJsonObject background;
    config.background.saveLayout(background);
    layout["Background"_L1] = background;

    const bool customColours      = config.colours.isValid() && config.colours.canConvert<Colours>()
                                 && !config.colours.value<Colours>().isEmpty();
    layout["UseCustomColours"_L1] = customColours;

    if(!customColours) {
        return;
    }

    const auto colours    = config.colours.value<Colours>();
    const auto saveColour = [&layout, &colours](const QString& key, Colours::Type type) {
        const QColor colour = colours.customColour(type);
        if(colour.isValid()) {
            layout[key] = colour.name(QColor::HexArgb);
        }
        else {
            layout.remove(key);
        }
    };

    const auto& backgroundBrush   = colours.customBackground();
    layout["BackgroundColour"_L1] = backgroundBrush ? QJsonValue{brushSourceToJson(*backgroundBrush)} : QJsonValue{};
    saveColour(u"PeaksColour"_s, Colours::Type::Peaks);
    saveColour(u"TextColour"_s, Colours::Type::Text);
    saveColour(u"HorizontalGridColour"_s, Colours::Type::HorizontalGrid);
    saveColour(u"VerticalGridColour"_s, Colours::Type::VerticalGrid);
    saveColour(u"OctaveGridColour"_s, Colours::Type::OctaveGrid);
    saveColour(u"WhiteKeyColour"_s, Colours::Type::WhiteKey);
    saveColour(u"BlackKeyColour"_s, Colours::Type::BlackKey);

    if(const auto& customGradient = colours.customGradient()) {
        layout["BarGradient"_L1] = brushSourceToJson(*customGradient);
    }
    else {
        layout.remove("BarGradient"_L1);
    }
    layout.remove("BarGradientColours"_L1);

    layout.remove("BarTopColour"_L1);
    layout.remove("BarBottomColour"_L1);
}

QSize SpectrumWidget::minimumSizeHint() const
{
    return findToolbar() ? QSize{32, 12} : QSize{32, 24};
}

QSize SpectrumWidget::sizeHint() const
{
    return findToolbar() ? QSize{200, 32} : QSize{100, 60};
}

void SpectrumWidget::contextMenuEvent(QContextMenuEvent* event)
{
    showContextMenu(event->globalPos());
}

void SpectrumWidget::openConfigDialog()
{
    showConfigDialog(new SpectrumConfigDialog(this, this), Qt::NonModal);
}

void SpectrumWidget::applyBackground()
{
    m_view->setBackgroundConfig(m_config.background);
    m_backgroundSource->setConfig(m_config.background);
}

void SpectrumWidget::showContextMenu(const QPoint& globalPos)
{
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    populateContextMenu(menu);
    menu->popup(globalPos);
}
} // namespace Fooyin::Spectrum

#include "moc_spectrumwidget.cpp"
