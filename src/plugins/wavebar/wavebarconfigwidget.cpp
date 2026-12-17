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

#include "wavebarconfigwidget.h"

#include "settings/wavebarsettings.h"
#include "wavebarcolours.h"

#include <gui/widgets/backgroundconfigwidget.h>
#include <gui/widgets/brushsourcebutton.h>
#include <gui/widgets/colourbutton.h>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Fooyin::WaveBar {
WaveBarConfigDialog::WaveBarConfigDialog(WaveBarWidget* waveBar, QWidget* parent)
    : WidgetConfigDialog{waveBar, tr("WaveBar Settings"), parent}
    , m_showLabels{new QCheckBox(tr("Show labels"), this)}
    , m_showRemainingTime{new QCheckBox(tr("Show remaining time"), this)}
    , m_showPlayedThreshold{new QCheckBox(tr("Show played threshold"), this)}
    , m_trackPreference{new QComboBox(this)}
    , m_analyseRemoteFiles{new QCheckBox(tr("Analyse remote files"), this)}
    , m_minMax{new QCheckBox(tr("Min/Max"), this)}
    , m_rms{new QCheckBox(tr("RMS"), this)}
    , m_silence{new QCheckBox(tr("Silence"), this)}
    , m_downmixOff{new QRadioButton(tr("Off"), this)}
    , m_downmixStereo{new QRadioButton(tr("Stereo"), this)}
    , m_downmixMono{new QRadioButton(tr("Mono"), this)}
    , m_showCursor{new QCheckBox(tr("Show progress cursor"), this)}
    , m_channelScale{new QDoubleSpinBox(this)}
    , m_cursorWidth{new QSpinBox(this)}
    , m_barWidth{new QSpinBox(this)}
    , m_barGap{new QSpinBox(this)}
    , m_supersampleFactor{new QComboBox(this)}
    , m_peakDisplayMode{new QComboBox(this)}
    , m_normaliseToPeak{new QCheckBox(tr("Normalise waveform"), this)}
    , m_decibelScale{new QCheckBox(tr("dB scale"), this)}
    , m_maxScale{new QDoubleSpinBox(this)}
    , m_centreGap{new QSpinBox(this)}
    , m_colourGroup{new QGroupBox(tr("Custom colours"), this)}
    , m_bgUnplayed{new BrushSourceButton({}, true, this, true)}
    , m_bgPlayed{new BrushSourceButton({}, true, this, true)}
    , m_maxUnplayed{new BrushSourceButton({}, true, this, true)}
    , m_maxPlayed{new BrushSourceButton({}, true, this, true)}
    , m_maxBorder{new ColourButton(true, this)}
    , m_minUnplayed{new BrushSourceButton({}, true, this, true)}
    , m_minPlayed{new BrushSourceButton({}, true, this, true)}
    , m_minBorder{new ColourButton(true, this)}
    , m_rmsMaxUnplayed{new BrushSourceButton({}, true, this, true)}
    , m_rmsMaxPlayed{new BrushSourceButton({}, true, this, true)}
    , m_rmsMaxBorder{new ColourButton(true, this)}
    , m_rmsMinUnplayed{new BrushSourceButton({}, true, this, true)}
    , m_rmsMinPlayed{new BrushSourceButton({}, true, this, true)}
    , m_rmsMinBorder{new ColourButton(true, this)}
    , m_cursorColour{new ColourButton(true, this)}
    , m_seekingCursorColour{new ColourButton(true, this)}
    , m_playedThresholdColour{new ColourButton(true, this)}
    , m_cacheSizeLabel{new QLabel(this)}
    , m_numSamples{new QComboBox(this)}
    , m_clearCacheButton{new QPushButton(tr("Clear Cache"), this)}
    , m_background{new BackgroundConfigWidget(this)}
{
    auto* tabs = new QTabWidget(this);

    auto* displayPage = new QWidget(tabs);
    auto* coloursPage = new QWidget(tabs);
    auto* globalPage  = new QWidget(tabs);

    tabs->addTab(displayPage, tr("Display"));
    tabs->addTab(coloursPage, tr("Colours"));
    tabs->addTab(m_background, tr("Background"));
    tabs->addTab(globalPage, tr("Global"));

    m_trackPreference->addItem(tr("Playing track"), static_cast<int>(TrackDisplayPreference::PlayingTrack));
    m_trackPreference->addItem(tr("Selected track"), static_cast<int>(TrackDisplayPreference::SelectedTrack));
    m_trackPreference->addItem(tr("Playing (or selected when stopped)"),
                               static_cast<int>(TrackDisplayPreference::PlayingTrackSelectedWhenStopped));
    m_trackPreference->addItem(tr("Playing (blank at startup)"),
                               static_cast<int>(TrackDisplayPreference::PlayingTrackBlankAtStartup));
    m_trackPreference->addItem(tr("Playing (blank when stopped)"),
                               static_cast<int>(TrackDisplayPreference::PlayingTrackBlankWhenStopped));
    m_analyseRemoteFiles->setToolTip(
        tr("Cached waveforms are always shown.\nGenerating a missing waveform may download "
           "the entire track separately from playback."));

    auto* generalGroup       = new QGroupBox(tr("General"), displayPage);
    auto* generalGroupLayout = new QGridLayout(generalGroup);

    int row{0};
    generalGroupLayout->addWidget(new QLabel(tr("Preferred track") + u":"_s, this), row, 0);
    generalGroupLayout->addWidget(m_trackPreference, row++, 1);
    generalGroupLayout->addWidget(m_analyseRemoteFiles, row++, 0, 1, 2);
    generalGroupLayout->setColumnStretch(2, 1);

    auto* appearanceGroup  = new QGroupBox(tr("Appearance"), displayPage);
    auto* appearanceLayout = new QVBoxLayout(appearanceGroup);
    appearanceLayout->addWidget(m_showLabels);
    appearanceLayout->addWidget(m_showRemainingTime);

    auto* modeGroup  = new QGroupBox(tr("Display"), displayPage);
    auto* modeLayout = new QVBoxLayout(modeGroup);
    m_silence->setToolTip(tr("Draw a line in place of silence"));

    modeLayout->addWidget(m_minMax);
    modeLayout->addWidget(m_rms);
    modeLayout->addWidget(m_silence);

    auto* downmixGroupBox = new QGroupBox(tr("Downmix"), displayPage);
    auto* downmixGroup    = new QButtonGroup(this);
    auto* downmixLayout   = new QVBoxLayout(downmixGroupBox);

    downmixGroup->addButton(m_downmixOff);
    downmixGroup->addButton(m_downmixStereo);
    downmixGroup->addButton(m_downmixMono);
    downmixLayout->addWidget(m_downmixOff);
    downmixLayout->addWidget(m_downmixStereo);
    downmixLayout->addWidget(m_downmixMono);

    auto* cursorGroup       = new QGroupBox(tr("Cursor"), displayPage);
    auto* cursorGroupLayout = new QGridLayout(cursorGroup);

    m_cursorWidth->setRange(1, 20);
    m_cursorWidth->setSuffix(u" px"_s);

    row = 0;
    cursorGroupLayout->addWidget(m_showCursor, row++, 0, 1, 2);
    cursorGroupLayout->addWidget(new QLabel(tr("Cursor width") + u":"_s, this), row, 0);
    cursorGroupLayout->addWidget(m_cursorWidth, row++, 1);
    cursorGroupLayout->addWidget(m_showPlayedThreshold, row++, 0, 1, 2);
    cursorGroupLayout->setColumnStretch(2, 1);

    auto* amplitudeGroup       = new QGroupBox(tr("Amplitude"), displayPage);
    auto* amplitudeGroupLayout = new QGridLayout(amplitudeGroup);

    m_channelScale->setRange(0.0, 1.0);
    m_channelScale->setSingleStep(0.1);
    m_channelScale->setPrefix(u"x"_s);
    m_maxScale->setRange(0.0, 2.0);
    m_maxScale->setSingleStep(0.25);
    m_maxScale->setPrefix(u"x"_s);
    m_normaliseToPeak->setToolTip(tr("Scale the displayed waveform so the loudest peak reaches full height"));
    m_decibelScale->setToolTip(tr("Use a decibel scale to make quieter waveform details more visible"));

    const QString supersampleTip{
        tr("Internal horizontal render scale for the waveform.\n"
           "Higher values can improve detail, but may increase CPU usage.\n"
           "For best results at higher values, increase Number of samples as well.\n"
           "Supersampling is intended for 1 px bars with a 0 px gap; other bar sizes can produce artifacts.")};
    m_supersampleFactor->addItem(tr("Off"), 1);
    m_supersampleFactor->addItem(tr("2x"), 2);
    m_supersampleFactor->addItem(tr("4x"), 4);
    m_supersampleFactor->addItem(tr("8x"), 8);
    m_supersampleFactor->setToolTip(supersampleTip);

    m_peakDisplayMode->addItem(tr("Maximum"), static_cast<int>(PeakDisplayMode::Maximum));
    m_peakDisplayMode->addItem(tr("Average"), static_cast<int>(PeakDisplayMode::Average));
    m_peakDisplayMode->addItem(tr("Smoothed average"), static_cast<int>(PeakDisplayMode::SmoothedAverage));
    m_peakDisplayMode->setToolTip(tr("How peaks are combined when waveform data is scaled to the current width"));

    auto* supersampleLabel = new QLabel(tr("Supersampling") + u":"_s, this);
    supersampleLabel->setToolTip(supersampleTip);
    auto* peakDisplayLabel = new QLabel(tr("Peak display") + u":"_s, this);
    peakDisplayLabel->setToolTip(m_peakDisplayMode->toolTip());

    row = 0;
    amplitudeGroupLayout->addWidget(new QLabel(tr("Channel scale") + u":"_s, this), row, 0);
    amplitudeGroupLayout->addWidget(m_channelScale, row++, 1);
    amplitudeGroupLayout->addWidget(new QLabel(tr("Max scale") + u":"_s, this), row, 0);
    amplitudeGroupLayout->addWidget(m_maxScale, row++, 1);
    amplitudeGroupLayout->addWidget(peakDisplayLabel, row, 0);
    amplitudeGroupLayout->addWidget(m_peakDisplayMode, row++, 1);
    amplitudeGroupLayout->addWidget(m_normaliseToPeak, row++, 0, 1, 2);
    amplitudeGroupLayout->addWidget(m_decibelScale, row++, 0, 1, 2);
    amplitudeGroupLayout->setColumnStretch(2, 1);

    auto* renderingGroup       = new QGroupBox(tr("Rendering"), displayPage);
    auto* renderingGroupLayout = new QGridLayout(renderingGroup);

    m_barWidth->setRange(1, 50);
    m_barWidth->setSuffix(u" px"_s);
    m_barGap->setRange(0, 50);
    m_barGap->setSuffix(u" px"_s);
    m_centreGap->setRange(0, 10);
    m_centreGap->setSuffix(u" px"_s);

    row = 0;
    renderingGroupLayout->addWidget(new QLabel(tr("Bar width") + u":"_s, this), row, 0);
    renderingGroupLayout->addWidget(m_barWidth, row++, 1);
    renderingGroupLayout->addWidget(new QLabel(tr("Bar gap") + u":"_s, this), row, 0);
    renderingGroupLayout->addWidget(m_barGap, row++, 1);
    renderingGroupLayout->addWidget(new QLabel(tr("Centre gap") + u":"_s, this), row, 0);
    renderingGroupLayout->addWidget(m_centreGap, row++, 1);
    renderingGroupLayout->addWidget(supersampleLabel, row, 0);
    renderingGroupLayout->addWidget(m_supersampleFactor, row++, 1);
    renderingGroupLayout->setColumnStretch(2, 1);

    auto* coloursLayout = new QGridLayout(m_colourGroup);

    for(auto* button : {m_bgUnplayed, m_bgPlayed, m_maxUnplayed, m_maxPlayed, m_minUnplayed, m_minPlayed,
                        m_rmsMaxUnplayed, m_rmsMaxPlayed, m_rmsMinUnplayed, m_rmsMinPlayed}) {
        button->setSwatchOnly(true);
    }

    row = 0;
    coloursLayout->addWidget(new QLabel(tr("Unplayed"), this), row, 1, Qt::AlignCenter);
    coloursLayout->addWidget(new QLabel(tr("Played"), this), row, 2, Qt::AlignCenter);
    coloursLayout->addWidget(new QLabel(tr("Border"), this), row++, 3, Qt::AlignCenter);
    coloursLayout->addWidget(new QLabel(tr("Background"), this), row, 0);
    coloursLayout->addWidget(m_bgUnplayed, row, 1);
    coloursLayout->addWidget(m_bgPlayed, row++, 2);
    coloursLayout->addWidget(new QLabel(tr("Max"), this), row, 0);
    coloursLayout->addWidget(m_maxUnplayed, row, 1);
    coloursLayout->addWidget(m_maxPlayed, row, 2);
    coloursLayout->addWidget(m_maxBorder, row++, 3);
    coloursLayout->addWidget(new QLabel(tr("Min"), this), row, 0);
    coloursLayout->addWidget(m_minUnplayed, row, 1);
    coloursLayout->addWidget(m_minPlayed, row, 2);
    coloursLayout->addWidget(m_minBorder, row++, 3);
    coloursLayout->addWidget(new QLabel(tr("RMS Max"), this), row, 0);
    coloursLayout->addWidget(m_rmsMaxUnplayed, row, 1);
    coloursLayout->addWidget(m_rmsMaxPlayed, row, 2);
    coloursLayout->addWidget(m_rmsMaxBorder, row++, 3);
    coloursLayout->addWidget(new QLabel(tr("RMS Min"), this), row, 0);
    coloursLayout->addWidget(m_rmsMinUnplayed, row, 1);
    coloursLayout->addWidget(m_rmsMinPlayed, row, 2);
    coloursLayout->addWidget(m_rmsMinBorder, row++, 3);
    coloursLayout->addWidget(new QLabel(tr("Playing"), this), row, 1, Qt::AlignCenter);
    coloursLayout->addWidget(new QLabel(tr("Seeking"), this), row, 2, Qt::AlignCenter);
    coloursLayout->addWidget(new QLabel(tr("Threshold"), this), row++, 3, Qt::AlignCenter);
    coloursLayout->addWidget(new QLabel(tr("Cursor"), this), row, 0);
    coloursLayout->addWidget(m_cursorColour, row, 1);
    coloursLayout->addWidget(m_seekingCursorColour, row, 2);
    coloursLayout->addWidget(m_playedThresholdColour, row, 3);
    coloursLayout->setColumnStretch(1, 1);
    coloursLayout->setColumnStretch(2, 1);
    coloursLayout->setColumnStretch(3, 1);

    auto* cacheGroup       = new QGroupBox(tr("Cache"), globalPage);
    auto* cacheGroupLayout = new QGridLayout(cacheGroup);
    const QString numSamplesTip{tr("Number of samples (per channel) to use for waveform data.\n"
                                   "Higher values produce a more accurate and detailed waveform, "
                                   "but use more disk space in the cache.\n"
                                   "Higher supersampling values work best with higher sample counts.")};
    auto* numSamplesLabel = new QLabel(tr("Number of samples") + u":"_s, this);

    m_numSamples->addItem(QString::number(2048), 2048);
    m_numSamples->addItem(QString::number(4096), 4096);
    m_numSamples->addItem(QString::number(8192), 8192);

    numSamplesLabel->setToolTip(numSamplesTip);
    m_numSamples->setToolTip(numSamplesTip);

    row = 0;
    cacheGroupLayout->addWidget(numSamplesLabel, row, 0);
    cacheGroupLayout->addWidget(m_numSamples, row++, 1);
    cacheGroupLayout->addWidget(m_cacheSizeLabel, row, 0);
    cacheGroupLayout->addWidget(m_clearCacheButton, row++, 1);
    cacheGroupLayout->setColumnStretch(2, 1);

    auto* displayLayout = new QGridLayout(displayPage);

    row = 0;
    displayLayout->addWidget(generalGroup, row++, 0, 1, 3);
    displayLayout->addWidget(appearanceGroup, row, 0);
    displayLayout->addWidget(modeGroup, row, 1);
    displayLayout->addWidget(cursorGroup, row++, 2);
    displayLayout->addWidget(downmixGroupBox, row, 0);
    displayLayout->addWidget(renderingGroup, row, 1);
    displayLayout->addWidget(amplitudeGroup, row++, 2);
    displayLayout->setColumnStretch(0, 1);
    displayLayout->setColumnStretch(1, 1);
    displayLayout->setColumnStretch(2, 1);
    displayLayout->setRowStretch(3, 1);

    auto* coloursLayoutPage = new QVBoxLayout(coloursPage);
    coloursLayoutPage->addWidget(m_colourGroup);
    coloursLayoutPage->addStretch();

    auto* globalLayout = new QVBoxLayout(globalPage);
    globalLayout->addWidget(cacheGroup);
    globalLayout->addStretch();

    auto* layout{contentLayout()};

    row = 0;
    layout->addWidget(tabs, row++, 0);
    layout->setColumnStretch(0, 1);
    layout->setRowStretch(0, 1);

    QObject::connect(m_clearCacheButton, &QPushButton::clicked, waveBar, &WaveBarWidget::requestClearCache);
    QObject::connect(waveBar, &WaveBarWidget::cacheClearFinished, this, &WaveBarConfigDialog::updateCacheSize);

    QObject::connect(waveBar, &WaveBarWidget::configChanged, this, &WaveBarConfigDialog::syncCurrentConfig);

    loadCurrentConfig();
    setGlobalCacheConfig(widget()->globalNumSamples());
    updateCacheSize();
}

WaveBarWidget::ConfigData WaveBarConfigDialog::config() const
{
    auto mode = WaveModes{};

    if(m_minMax->isChecked()) {
        mode |= MinMax;
    }
    if(m_rms->isChecked()) {
        mode |= Rms;
    }
    if(m_silence->isChecked()) {
        mode |= Silence;
    }

    WaveBarWidget::ConfigData config{
        .showLabels          = m_showLabels->isChecked(),
        .showRemainingTime   = m_showRemainingTime->isChecked(),
        .showPlayedThreshold = m_showPlayedThreshold->isChecked(),
        .trackPreference     = m_trackPreference->currentData().toInt(),
        .analyseRemoteFiles  = m_analyseRemoteFiles->isChecked(),
        .showCursor          = m_showCursor->isChecked(),
        .cursorWidth         = m_cursorWidth->value(),
        .mode                = static_cast<int>(mode),
        .downmix  = m_downmixStereo->isChecked() ? static_cast<int>(DownmixOption::Stereo)
                                                 : (m_downmixMono->isChecked() ? static_cast<int>(DownmixOption::Mono)
                                                                               : static_cast<int>(DownmixOption::Off)),
        .barWidth = m_barWidth->value(),
        .barGap   = m_barGap->value(),
        .supersampleFactor = m_supersampleFactor->currentData().toInt(),
        .peakDisplayMode   = m_peakDisplayMode->currentData().toInt(),
        .normaliseToPeak   = m_normaliseToPeak->isChecked(),
        .decibelScale      = m_decibelScale->isChecked(),
        .maxScale          = m_maxScale->value(),
        .centreGap         = m_centreGap->value(),
        .channelScale      = m_channelScale->value(),
        .colourOptions     = QVariant{},
        .background        = m_background->config(),
    };

    Colours colours;
    const auto applyColour = [&colours](ColourButton* button, Colours::Type type) {
        if(button->isChecked()) {
            colours.setColour(type, button->colour());
        }
    };

    const auto applyBrush = [&colours](BrushSourceButton* button, Colours::Type type) {
        if(button->isChecked()) {
            colours.setBrush(type, button->value());
        }
    };

    applyBrush(m_bgUnplayed, Colours::Type::BgUnplayed);
    applyBrush(m_bgPlayed, Colours::Type::BgPlayed);
    applyBrush(m_maxUnplayed, Colours::Type::MaxUnplayed);
    applyBrush(m_maxPlayed, Colours::Type::MaxPlayed);
    applyColour(m_maxBorder, Colours::Type::MaxBorder);
    applyBrush(m_minUnplayed, Colours::Type::MinUnplayed);
    applyBrush(m_minPlayed, Colours::Type::MinPlayed);
    applyColour(m_minBorder, Colours::Type::MinBorder);
    applyBrush(m_rmsMaxUnplayed, Colours::Type::RmsMaxUnplayed);
    applyBrush(m_rmsMaxPlayed, Colours::Type::RmsMaxPlayed);
    applyColour(m_rmsMaxBorder, Colours::Type::RmsMaxBorder);
    applyBrush(m_rmsMinUnplayed, Colours::Type::RmsMinUnplayed);
    applyBrush(m_rmsMinPlayed, Colours::Type::RmsMinPlayed);
    applyColour(m_rmsMinBorder, Colours::Type::RmsMinBorder);
    applyColour(m_cursorColour, Colours::Type::Cursor);
    applyColour(m_seekingCursorColour, Colours::Type::SeekingCursor);
    applyColour(m_playedThresholdColour, Colours::Type::PlayedThreshold);

    if(!colours.isEmpty()) {
        config.colourOptions = QVariant::fromValue(colours);
    }

    return config;
}

void WaveBarConfigDialog::setConfig(const WaveBarWidget::ConfigData& config)
{
    m_background->setConfig(config.background);
    m_showLabels->setChecked(config.showLabels);
    m_showRemainingTime->setChecked(config.showRemainingTime);
    m_showPlayedThreshold->setChecked(config.showPlayedThreshold);
    const int trackPreferenceIndex = m_trackPreference->findData(config.trackPreference);
    m_trackPreference->setCurrentIndex(trackPreferenceIndex >= 0 ? trackPreferenceIndex : 0);
    m_analyseRemoteFiles->setChecked(config.analyseRemoteFiles);
    m_showCursor->setChecked(config.showCursor);
    m_cursorWidth->setValue(config.cursorWidth);
    m_channelScale->setValue(config.channelScale);
    m_barWidth->setValue(config.barWidth);
    m_barGap->setValue(config.barGap);
    const int supersampleIndex = m_supersampleFactor->findData(config.supersampleFactor);
    m_supersampleFactor->setCurrentIndex(supersampleIndex >= 0 ? supersampleIndex : 0);
    const int peakDisplayIndex = m_peakDisplayMode->findData(config.peakDisplayMode);
    m_peakDisplayMode->setCurrentIndex(peakDisplayIndex >= 0 ? peakDisplayIndex : 0);
    m_normaliseToPeak->setChecked(config.normaliseToPeak);
    m_decibelScale->setChecked(config.decibelScale);
    m_maxScale->setValue(config.maxScale);
    m_centreGap->setValue(config.centreGap);

    const auto mode = static_cast<WaveModes>(config.mode);
    m_minMax->setChecked(mode & MinMax);
    m_rms->setChecked(mode & Rms);
    m_silence->setChecked(mode & Silence);

    const auto downmix = static_cast<DownmixOption>(config.downmix);
    if(downmix == DownmixOption::Off) {
        m_downmixOff->setChecked(true);
    }
    else if(downmix == DownmixOption::Stereo) {
        m_downmixStereo->setChecked(true);
    }
    else {
        m_downmixMono->setChecked(true);
    }

    const bool customColours = config.colourOptions.isValid() && config.colourOptions.canConvert<Colours>()
                            && !config.colourOptions.value<Colours>().isEmpty();
    const Colours colours    = customColours ? config.colourOptions.value<Colours>() : Colours{};
    const auto loadColour    = [this, &colours](ColourButton* button, Colours::Type type) {
        button->setChecked(colours.hasOverride(type));
        button->setColour(colours.colour(type, palette()));
    };

    const auto loadBrush = [this, &colours](BrushSourceButton* button, Colours::Type type) {
        button->setChecked(colours.hasOverride(type));
        button->setValue(colours.brush(type, widget()->palette()), widget()->palette(), QPalette::Active);
    };

    loadBrush(m_bgUnplayed, Colours::Type::BgUnplayed);
    loadBrush(m_bgPlayed, Colours::Type::BgPlayed);
    loadBrush(m_maxUnplayed, Colours::Type::MaxUnplayed);
    loadBrush(m_maxPlayed, Colours::Type::MaxPlayed);
    loadColour(m_maxBorder, Colours::Type::MaxBorder);
    loadBrush(m_minUnplayed, Colours::Type::MinUnplayed);
    loadBrush(m_minPlayed, Colours::Type::MinPlayed);
    loadColour(m_minBorder, Colours::Type::MinBorder);
    loadBrush(m_rmsMaxUnplayed, Colours::Type::RmsMaxUnplayed);
    loadBrush(m_rmsMaxPlayed, Colours::Type::RmsMaxPlayed);
    loadColour(m_rmsMaxBorder, Colours::Type::RmsMaxBorder);
    loadBrush(m_rmsMinUnplayed, Colours::Type::RmsMinUnplayed);
    loadBrush(m_rmsMinPlayed, Colours::Type::RmsMinPlayed);
    loadColour(m_rmsMinBorder, Colours::Type::RmsMinBorder);
    loadColour(m_cursorColour, Colours::Type::Cursor);
    loadColour(m_seekingCursorColour, Colours::Type::SeekingCursor);
    loadColour(m_playedThresholdColour, Colours::Type::PlayedThreshold);
}

void WaveBarConfigDialog::mergeExternalConfig(const WaveBarWidget::ConfigData& previous,
                                              const WaveBarWidget::ConfigData& current)
{
    mergeExternalFields(previous, current, &WaveBarWidget::ConfigData::showLabels,
                        &WaveBarWidget::ConfigData::showRemainingTime, &WaveBarWidget::ConfigData::showPlayedThreshold,
                        &WaveBarWidget::ConfigData::trackPreference, &WaveBarWidget::ConfigData::analyseRemoteFiles,
                        &WaveBarWidget::ConfigData::showCursor, &WaveBarWidget::ConfigData::cursorWidth,
                        &WaveBarWidget::ConfigData::mode, &WaveBarWidget::ConfigData::downmix,
                        &WaveBarWidget::ConfigData::barWidth, &WaveBarWidget::ConfigData::barGap,
                        &WaveBarWidget::ConfigData::supersampleFactor, &WaveBarWidget::ConfigData::peakDisplayMode,
                        &WaveBarWidget::ConfigData::normaliseToPeak, &WaveBarWidget::ConfigData::decibelScale,
                        &WaveBarWidget::ConfigData::maxScale, &WaveBarWidget::ConfigData::centreGap,
                        &WaveBarWidget::ConfigData::channelScale, &WaveBarWidget::ConfigData::colourOptions,
                        &WaveBarWidget::ConfigData::background);
}

void WaveBarConfigDialog::apply()
{
    WidgetConfigDialog::apply();
    applyGlobalCacheConfig();
}

void WaveBarConfigDialog::saveDefaults()
{
    WidgetConfigDialog::saveDefaults();
    applyGlobalCacheConfig();
}

void WaveBarConfigDialog::restoreSavedDefaults()
{
    WidgetConfigDialog::restoreSavedDefaults();
    setGlobalCacheConfig(widget()->globalNumSamples());
    updateCacheSize();
}

void WaveBarConfigDialog::restoreFactoryDefaults()
{
    WidgetConfigDialog::restoreFactoryDefaults();
    setGlobalCacheConfig(2048);
    updateCacheSize();
}

void WaveBarConfigDialog::clearSavedDefaults()
{
    WidgetConfigDialog::clearSavedDefaults();
    setGlobalCacheConfig(2048);
    updateCacheSize();
}

void WaveBarConfigDialog::setGlobalCacheConfig(int numSamples)
{
    const int index = m_numSamples->findData(numSamples);
    m_numSamples->setCurrentIndex(index >= 0 ? index : 0);
}

int WaveBarConfigDialog::globalNumSamples() const
{
    return m_numSamples->currentData().toInt();
}

void WaveBarConfigDialog::updateCacheSize()
{
    m_cacheSizeLabel->setText(WaveBarWidget::cacheSizeText());
}

void WaveBarConfigDialog::applyGlobalCacheConfig()
{
    if(widget()->setGlobalNumSamples(globalNumSamples())) {
        widget()->requestClearCache();
    }
    updateCacheSize();
}
} // namespace Fooyin::WaveBar
