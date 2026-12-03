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

#include "oscilloscopeconfigwidget.h"

#include "oscilloscopecolours.h"

#include <gui/framerate.h>
#include <gui/widgets/backgroundconfigwidget.h>
#include <gui/widgets/brushsourcebutton.h>
#include <gui/widgets/colourbutton.h>

#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QTabWidget>

using namespace Qt::StringLiterals;

namespace Fooyin::Oscilloscope {
OscilloscopeConfigDialog::OscilloscopeConfigDialog(OscilloscopeWidget* oscilloscope, QWidget* parent)
    : WidgetConfigDialog{oscilloscope, tr("Oscilloscope Settings"), parent}
    , m_curveDurationMs{new QComboBox(this)}
    , m_zoomPercent{new QComboBox(this)}
    , m_updateFps{new QComboBox(this)}
    , m_downmixMode{new QComboBox(this)}
    , m_showZeroLine{new QCheckBox(tr("Show zero line"), this)}
    , m_clearWhenPaused{new QCheckBox(tr("Clear when paused"), this)}
    , m_colourGroup{new QGroupBox(tr("Custom colours"), this)}
    , m_backgroundColour{new BrushSourceButton(tr("Background colour") + ":"_L1, true, this, true)}
    , m_waveformColour{new BrushSourceButton(tr("Waveform colour") + ":"_L1, true, this, true)}
    , m_zeroLineColour{new ColourButton(tr("Zero line colour") + ":"_L1, true, this)}
    , m_background{new BackgroundConfigWidget(this)}
{
    auto* generalGroup  = new QGroupBox(tr("General"), this);
    auto* generalLayout = new QGridLayout(generalGroup);

    for(const int durationMs : OscilloscopeWidget::CurveDurationPresets) {
        m_curveDurationMs->addItem(QString::number(durationMs), durationMs);
    }
    m_curveDurationMs->setEditable(true);
    m_curveDurationMs->setInsertPolicy(QComboBox::NoInsert);
    m_curveDurationMs->lineEdit()->setValidator(new QIntValidator(
        OscilloscopeWidget::MinCurveDurationMs, OscilloscopeWidget::MaxCurveDurationMs, m_curveDurationMs));
    m_curveDurationMs->setToolTip(tr("Time span of audio displayed across the oscilloscope"));

    for(const int zoomPercent : OscilloscopeWidget::ZoomPresets) {
        m_zoomPercent->addItem(QString::number(zoomPercent), zoomPercent);
    }
    m_zoomPercent->setEditable(true);
    m_zoomPercent->setInsertPolicy(QComboBox::NoInsert);
    m_zoomPercent->lineEdit()->setValidator(
        new QIntValidator(OscilloscopeWidget::MinZoomPercent, OscilloscopeWidget::MaxZoomPercent, m_zoomPercent));
    m_zoomPercent->setToolTip(tr("Vertical amplitude scale; high values may overlap stereo channels"));

    m_updateFps->setEditable(true);
    m_updateFps->setValidator(new QIntValidator(Gui::FrameRate::minFps(), Gui::FrameRate::maxFps(), m_updateFps));

    for(const auto preset : Gui::FrameRate::Presets) {
        const int fps = Gui::FrameRate::toFps(preset);
        m_updateFps->addItem(QString::number(fps), fps);
    }
    m_updateFps->setToolTip(tr("Maximum waveform refresh rate; lower values can reduce motion blending"));

    m_downmixMode->addItem(tr("Stereo"), static_cast<int>(OscilloscopeWidget::DownmixMode::Stereo));
    m_downmixMode->addItem(tr("Mono"), static_cast<int>(OscilloscopeWidget::DownmixMode::Mono));
    m_downmixMode->setToolTip(tr("Display separate stereo channels or combine them into mono"));
    m_clearWhenPaused->setToolTip(tr("Clear the waveform when playback is paused. Disable to keep it visible."));

    int row = 0;
    generalLayout->addWidget(new QLabel(tr("Curve duration (ms)") + ":"_L1, this), row, 0);
    generalLayout->addWidget(m_curveDurationMs, row++, 1);
    generalLayout->addWidget(new QLabel(tr("Zoom (%)") + ":"_L1, this), row, 0);
    generalLayout->addWidget(m_zoomPercent, row++, 1);
    generalLayout->addWidget(new QLabel(tr("Update FPS") + ":"_L1, this), row, 0);
    generalLayout->addWidget(m_updateFps, row++, 1);
    generalLayout->addWidget(new QLabel(tr("Downmix mode") + ":"_L1, this), row, 0);
    generalLayout->addWidget(m_downmixMode, row++, 1);
    generalLayout->addWidget(m_showZeroLine, row++, 0, 1, 2);
    generalLayout->addWidget(m_clearWhenPaused, row++, 0, 1, 2);
    generalLayout->setColumnStretch(2, 1);

    auto* coloursLayout = new QGridLayout(m_colourGroup);

    const int colourLabelWidth = ColourButton::alignLabels(
        {m_zeroLineColour}, std::max(m_backgroundColour->labelWidthHint(), m_waveformColour->labelWidthHint()));
    m_backgroundColour->setLabelWidth(colourLabelWidth);
    m_waveformColour->setLabelWidth(colourLabelWidth);
    m_backgroundColour->setSwatchOnly(true);
    m_waveformColour->setSwatchOnly(true);

    row = 0;
    coloursLayout->addWidget(m_backgroundColour, row++, 0, 1, 2);
    coloursLayout->addWidget(m_waveformColour, row++, 0, 1, 2);
    coloursLayout->addWidget(m_zeroLineColour, row++, 0, 1, 2);
    coloursLayout->setColumnStretch(1, 1);

    auto* generalPage       = new QWidget(this);
    auto* generalPageLayout = new QGridLayout(generalPage);

    generalPageLayout->addWidget(generalGroup, 0, 0);
    generalPageLayout->addWidget(m_colourGroup, 1, 0);
    generalPageLayout->setRowStretch(2, 1);

    auto* tabs = new QTabWidget(this);
    tabs->addTab(generalPage, tr("General"));
    tabs->addTab(m_background, tr("Background"));
    contentLayout()->addWidget(tabs, 0, 0);

    QObject::connect(oscilloscope, &OscilloscopeWidget::configChanged, this,
                     &OscilloscopeConfigDialog::syncCurrentConfig);

    loadCurrentConfig();
}

OscilloscopeWidget::ConfigData OscilloscopeConfigDialog::config() const
{
    bool fpsValid{false};
    const int fps = m_updateFps->currentText().toInt(&fpsValid);

    OscilloscopeWidget::ConfigData config{
        .curveDurationMs = m_curveDurationMs->currentText().toInt(),
        .zoomPercent     = m_zoomPercent->currentText().toInt(),
        .updateFps       = fpsValid ? Gui::FrameRate::clampFps(fps) : OscilloscopeWidget::DefaultUpdateFps,
        .downmixMode     = static_cast<OscilloscopeWidget::DownmixMode>(m_downmixMode->currentData().toInt()),
        .showZeroLine    = m_showZeroLine->isChecked(),
        .clearWhenPaused = m_clearWhenPaused->isChecked(),
        .colours         = QVariant{},
        .background      = m_background->config(),
    };

    Colours colours;
    if(m_backgroundColour->isChecked()) {
        colours.background = m_backgroundColour->value();
    }
    if(m_waveformColour->isChecked()) {
        colours.waveform = m_waveformColour->value();
    }
    if(m_zeroLineColour->isChecked()) {
        colours.zeroLine = m_zeroLineColour->colour();
    }
    if(!colours.isEmpty()) {
        config.colours = QVariant::fromValue(colours);
    }

    return config;
}

void OscilloscopeConfigDialog::setConfig(const OscilloscopeWidget::ConfigData& config)
{
    m_background->setConfig(config.background);
    const int durationIndex = m_curveDurationMs->findData(config.curveDurationMs);
    if(durationIndex >= 0) {
        m_curveDurationMs->setCurrentIndex(durationIndex);
    }
    else {
        m_curveDurationMs->setEditText(QString::number(config.curveDurationMs));
    }

    const int zoomIndex = m_zoomPercent->findData(config.zoomPercent);
    if(zoomIndex >= 0) {
        m_zoomPercent->setCurrentIndex(zoomIndex);
    }
    else {
        m_zoomPercent->setEditText(QString::number(config.zoomPercent));
    }

    const int fps      = Gui::FrameRate::clampFps(config.updateFps);
    const int fpsIndex = m_updateFps->findData(fps);
    m_updateFps->setCurrentIndex(fpsIndex);
    if(fpsIndex < 0) {
        m_updateFps->setEditText(QString::number(fps));
    }

    int downmixIndex = m_downmixMode->findData(static_cast<int>(config.downmixMode));
    if(downmixIndex < 0) {
        downmixIndex = m_downmixMode->findData(static_cast<int>(OscilloscopeWidget::DownmixMode::Stereo));
    }
    m_downmixMode->setCurrentIndex(downmixIndex);
    m_showZeroLine->setChecked(config.showZeroLine);
    m_clearWhenPaused->setChecked(config.clearWhenPaused);

    const bool customColours = config.colours.isValid() && config.colours.canConvert<Colours>()
                            && !config.colours.value<Colours>().isEmpty();
    const Colours colours    = customColours ? config.colours.value<Colours>() : Colours{};

    const auto palette = widget()->palette();
    m_backgroundColour->setChecked(colours.background.has_value());
    m_backgroundColour->setValue(colours.backgroundBrush(), palette, palette.currentColorGroup());
    m_waveformColour->setChecked(colours.waveform.has_value());
    m_waveformColour->setValue(colours.waveformBrush(), palette, palette.currentColorGroup());
    m_zeroLineColour->setChecked(colours.zeroLine.isValid());
    m_zeroLineColour->setColour(colours.zeroLineColour(palette));
}

void OscilloscopeConfigDialog::mergeExternalConfig(const OscilloscopeWidget::ConfigData& previous,
                                                   const OscilloscopeWidget::ConfigData& current)
{
    mergeExternalFields(previous, current, &OscilloscopeWidget::ConfigData::curveDurationMs,
                        &OscilloscopeWidget::ConfigData::zoomPercent, &OscilloscopeWidget::ConfigData::updateFps,
                        &OscilloscopeWidget::ConfigData::downmixMode, &OscilloscopeWidget::ConfigData::showZeroLine,
                        &OscilloscopeWidget::ConfigData::clearWhenPaused, &OscilloscopeWidget::ConfigData::colours,
                        &OscilloscopeWidget::ConfigData::background);
}
} // namespace Fooyin::Oscilloscope

#include "moc_oscilloscopeconfigwidget.cpp"
