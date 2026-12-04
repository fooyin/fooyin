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

#include "vumeterconfigwidget.h"

#include "vumetercolours.h"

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
#include <QLocale>
#include <QSizePolicy>
#include <QSpinBox>
#include <QTabWidget>

using namespace Qt::StringLiterals;

constexpr auto DefaultFps = Fooyin::Gui::FrameRate::Preset::Fps40;

namespace Fooyin::VuMeter {
VuMeterConfigDialog::VuMeterConfigDialog(VuMeter::VuMeterWidget* vuMeter, QWidget* parent)
    : WidgetConfigDialog{
          vuMeter, vuMeter->type() == VuMeterWidget::Type::Peak ? tr("Peak Meter Settings") : tr("VU Meter Settings"),
          parent}
    , m_peakHold{new QSpinBox(this)}
    , m_falloff{new QSpinBox(this)}
    , m_peakFalloff{new QSpinBox(this)}
    , m_updateFps{new QComboBox(this)}
    , m_clearWhenPaused{new QCheckBox(tr("Clear when paused"), this)}
    , m_showTopLabels{new QCheckBox(tr("Top labels"), this)}
    , m_showBottomLabels{new QCheckBox(tr("Bottom labels"), this)}
    , m_showLeftLabels{new QCheckBox(tr("Left labels"), this)}
    , m_showRightLabels{new QCheckBox(tr("Right labels"), this)}
    , m_rightAlignScaleLabels{new QCheckBox(tr("Right-align scale labels"), this)}
    , m_peaksGroup{new QGroupBox(tr("Peaks"), this)}
    , m_channelSpacing{new QSpinBox(this)}
    , m_barSize{new QSpinBox(this)}
    , m_barSpacing{new QSpinBox(this)}
    , m_barSections{new QSpinBox(this)}
    , m_sectionSpacing{new QSpinBox(this)}
    , m_colourGroup{new QGroupBox(tr("Custom colours"), this)}
    , m_barGradientEnabled{new QCheckBox(tr("Bar gradient") + ":"_L1, this)}
    , m_bgColour{new BrushSourceButton(tr("Background colour") + u":"_s, true, this, true)}
    , m_peakColour{new ColourButton(tr("Peak colour") + ":"_L1, true, this)}
    , m_legendColour{new ColourButton(tr("Legend colour") + ":"_L1, true, this)}
    , m_gridlinesColour{new ColourButton(tr("Gridlines") + ":"_L1, true, this)}
    , m_barGradient{new BrushSourceButton(this, true)}
    , m_background{new BackgroundConfigWidget(this)}
{
    m_peakHold->setRange(0, 5000);
    m_peakHold->setSingleStep(100);
    m_peakHold->setSuffix(u" ms"_s);
    m_falloff->setRange(0, 500);
    m_falloff->setSingleStep(10);
    m_falloff->setSuffix(u" dB/s"_s);
    m_peakFalloff->setRange(0, 500);
    m_peakFalloff->setSingleStep(10);
    m_peakFalloff->setSuffix(u" dB/s"_s);

    m_barGradient->setSwatchOnly(true);
    m_bgColour->setSwatchOnly(true);

    m_updateFps->setEditable(true);
    m_updateFps->setValidator(new QIntValidator(Gui::FrameRate::minFps(), Gui::FrameRate::maxFps(), m_updateFps));

    for(const auto preset : Gui::FrameRate::Presets) {
        const int fps = Gui::FrameRate::toFps(preset);
        m_updateFps->addItem(QString::number(fps), fps);
    }

    m_clearWhenPaused->setToolTip(tr("Clear the meter levels and peaks when playback is paused."));

    auto* displayGroup  = new QGroupBox(tr("Display"), this);
    auto* displayLayout = new QGridLayout(displayGroup);

    int row = 0;
    displayLayout->addWidget(new QLabel(tr("Falloff") + ":"_L1, this), row, 0);
    displayLayout->addWidget(m_falloff, row++, 1);
    displayLayout->addWidget(new QLabel(tr("Refresh rate") + ":"_L1, this), row, 0);
    displayLayout->addWidget(m_updateFps, row++, 1);
    displayLayout->addWidget(m_clearWhenPaused, row++, 0, 1, 2);
    displayLayout->setColumnStretch(2, 1);

    auto* axesGroup  = new QGroupBox(tr("Axes"), this);
    auto* axesLayout = new QGridLayout(axesGroup);

    row = 0;
    axesLayout->addWidget(m_showTopLabels, row, 0);
    axesLayout->addWidget(m_showBottomLabels, row++, 1);
    axesLayout->addWidget(m_showLeftLabels, row, 0);
    axesLayout->addWidget(m_showRightLabels, row++, 1);
    axesLayout->addWidget(m_rightAlignScaleLabels, row++, 0, 1, 2);

    m_peaksGroup->setCheckable(true);

    auto* peaksLayout = new QGridLayout(m_peaksGroup);

    row = 0;
    peaksLayout->addWidget(new QLabel(tr("Hold time") + ":"_L1, this), row, 0);
    peaksLayout->addWidget(m_peakHold, row++, 1);
    peaksLayout->addWidget(new QLabel(tr("Falloff") + ":"_L1, this), row, 0);
    peaksLayout->addWidget(m_peakFalloff, row++, 1);
    peaksLayout->setColumnStretch(2, 1);

    auto* dimensionGroup  = new QGroupBox(tr("Dimension"), this);
    auto* dimensionLayout = new QGridLayout(dimensionGroup);

    m_channelSpacing->setRange(0, 20);
    m_channelSpacing->setSuffix(u" px"_s);
    m_barSize->setRange(0, 50);
    m_barSize->setSuffix(u" px"_s);
    m_barSpacing->setRange(1, 20);
    m_barSpacing->setSuffix(u" px"_s);
    m_barSections->setRange(1, 20);
    m_sectionSpacing->setRange(1, 20);
    m_sectionSpacing->setSuffix(u" px"_s);

    row = 0;
    dimensionLayout->addWidget(new QLabel(tr("Channel spacing") + ":"_L1, this), row, 0);
    dimensionLayout->addWidget(m_channelSpacing, row++, 1);
    dimensionLayout->addWidget(new QLabel(tr("Bar size") + ":"_L1, this), row, 0);
    dimensionLayout->addWidget(m_barSize, row++, 1);
    dimensionLayout->addWidget(new QLabel(tr("Bar spacing") + ":"_L1, this), row, 0);
    dimensionLayout->addWidget(m_barSpacing, row++, 1);
    row = 0;
    dimensionLayout->addWidget(new QLabel(tr("Sections") + ":"_L1, this), row, 2);
    dimensionLayout->addWidget(m_barSections, row++, 3);
    dimensionLayout->addWidget(new QLabel(tr("Section spacing") + ":"_L1, this), row, 2);
    dimensionLayout->addWidget(m_sectionSpacing, row++, 3);
    dimensionLayout->setColumnStretch(4, 1);

    auto* coloursLayout = new QGridLayout(m_colourGroup);

    const int colourLabelWidth
        = ColourButton::alignLabels({m_peakColour, m_legendColour, m_gridlinesColour},
                                    std::max(m_bgColour->labelWidthHint(), m_barGradientEnabled->sizeHint().width()));
    m_bgColour->setLabelWidth(colourLabelWidth);
    m_barGradientEnabled->setMinimumWidth(colourLabelWidth);

    row = 0;
    coloursLayout->addWidget(m_bgColour, row++, 0, 1, 3);
    coloursLayout->addWidget(m_peakColour, row++, 0, 1, 3);
    coloursLayout->addWidget(m_legendColour, row++, 0, 1, 3);
    coloursLayout->addWidget(m_gridlinesColour, row++, 0, 1, 3);
    coloursLayout->addWidget(m_barGradientEnabled, row, 0);
    coloursLayout->addWidget(m_barGradient, row++, 1, 1, 2);
    coloursLayout->setColumnStretch(2, 1);

    QObject::connect(m_barGradientEnabled, &QCheckBox::toggled, m_barGradient, &QWidget::setEnabled);

    auto* generalPage       = new QWidget(this);
    auto* generalPageLayout = new QGridLayout(generalPage);

    row = 0;
    generalPageLayout->addWidget(displayGroup, row, 0);
    generalPageLayout->addWidget(m_peaksGroup, row++, 1);
    generalPageLayout->addWidget(axesGroup, row++, 0, 1, 2);
    generalPageLayout->addWidget(dimensionGroup, row++, 0, 1, 2);
    generalPageLayout->setRowStretch(row++, 1);
    generalPageLayout->setColumnStretch(0, 1);
    generalPageLayout->setColumnStretch(1, 1);

    auto* coloursPage       = new QWidget(this);
    auto* coloursPageLayout = new QGridLayout(coloursPage);

    coloursPageLayout->addWidget(m_colourGroup, 0, 0);
    coloursPageLayout->setRowStretch(1, 1);

    auto* tabs = new QTabWidget(this);
    tabs->addTab(generalPage, tr("General"));
    tabs->addTab(coloursPage, tr("Colours"));
    tabs->addTab(m_background, tr("Background"));

    auto* layout = contentLayout();
    layout->addWidget(tabs, 0, 0);
    layout->setRowStretch(0, 1);

    QObject::connect(vuMeter, &VuMeterWidget::configChanged, this, &VuMeterConfigDialog::syncCurrentConfig);

    loadCurrentConfig();
}

VuMeterWidget::ConfigData VuMeterConfigDialog::config() const
{
    bool fpsValid{false};
    const int fps = m_updateFps->currentText().toInt(&fpsValid);

    VuMeterWidget::ConfigData config{
        .peakHoldTimeMs        = m_peakHold->value(),
        .falloffTime           = m_falloff->value(),
        .peakFalloffTime       = m_peakFalloff->value(),
        .showPeaks             = m_peaksGroup->isChecked(),
        .showTopLabels         = m_showTopLabels->isChecked(),
        .showBottomLabels      = m_showBottomLabels->isChecked(),
        .showLeftLabels        = m_showLeftLabels->isChecked(),
        .showRightLabels       = m_showRightLabels->isChecked(),
        .rightAlignScaleLabels = m_rightAlignScaleLabels->isChecked(),
        .updateFps             = fpsValid ? Gui::FrameRate::clampFps(fps) : Gui::FrameRate::toFps(DefaultFps),
        .channelSpacing        = m_channelSpacing->value(),
        .barSize               = m_barSize->value(),
        .barSpacing            = m_barSpacing->value(),
        .barSections           = m_barSections->value(),
        .sectionSpacing        = m_sectionSpacing->value(),
        .clearWhenPaused       = m_clearWhenPaused->isChecked(),
        .meterColours          = QVariant{},
        .background            = m_background->config(),
    };

    Colours colours;
    if(m_bgColour->isChecked()) {
        colours.background = m_bgColour->value();
    }
    if(m_peakColour->isChecked()) {
        colours.setColour(Colours::Type::Peak, m_peakColour->colour());
    }
    if(m_legendColour->isChecked()) {
        colours.setColour(Colours::Type::Legend, m_legendColour->colour());
    }
    if(m_gridlinesColour->isChecked()) {
        colours.setColour(Colours::Type::Gridlines, m_gridlinesColour->colour());
    }
    if(m_barGradientEnabled->isChecked()) {
        colours.setGradient(m_barGradient->value());
    }
    if(!colours.isEmpty()) {
        config.meterColours = QVariant::fromValue(colours);
    }

    return config;
}

void VuMeterConfigDialog::setConfig(const VuMeterWidget::ConfigData& config)
{
    m_background->setConfig(config.background);
    m_peakHold->setValue(config.peakHoldTimeMs);
    m_falloff->setValue(config.falloffTime);
    m_peakFalloff->setValue(config.peakFalloffTime);
    m_peaksGroup->setChecked(config.showPeaks);
    m_showTopLabels->setChecked(config.showTopLabels);
    m_showBottomLabels->setChecked(config.showBottomLabels);
    m_showLeftLabels->setChecked(config.showLeftLabels);
    m_showRightLabels->setChecked(config.showRightLabels);
    m_rightAlignScaleLabels->setChecked(config.rightAlignScaleLabels);

    const int fps      = Gui::FrameRate::clampFps(config.updateFps);
    const int fpsIndex = m_updateFps->findData(fps);
    m_updateFps->setCurrentIndex(fpsIndex);
    if(fpsIndex < 0) {
        m_updateFps->setEditText(QString::number(fps));
    }

    m_channelSpacing->setValue(config.channelSpacing);
    m_barSize->setValue(config.barSize);
    m_barSpacing->setValue(config.barSpacing);
    m_barSections->setValue(config.barSections);
    m_sectionSpacing->setValue(config.sectionSpacing);
    m_clearWhenPaused->setChecked(config.clearWhenPaused);

    const bool customColours = config.meterColours.isValid() && config.meterColours.canConvert<Colours>()
                            && !config.meterColours.value<Colours>().isEmpty();
    const Colours colours    = customColours ? config.meterColours.value<Colours>() : Colours{};

    m_bgColour->setChecked(colours.background.has_value());
    m_bgColour->setValue(colours.backgroundBrush(), widget()->palette(), widget()->palette().currentColorGroup());
    m_peakColour->setChecked(colours.hasOverride(Colours::Type::Peak));
    m_peakColour->setColour(colours.colour(Colours::Type::Peak, palette()));
    m_legendColour->setChecked(colours.hasOverride(Colours::Type::Legend));
    m_legendColour->setColour(colours.colour(Colours::Type::Legend, palette()));
    m_gridlinesColour->setChecked(colours.hasOverride(Colours::Type::Gridlines));
    m_gridlinesColour->setColour(colours.colour(Colours::Type::Gridlines, palette()));
    m_barGradientEnabled->setChecked(colours.customGradient().has_value());
    m_barGradient->setValue(colours.gradient(), widget()->palette(), QPalette::Active);
    m_barGradient->setEnabled(m_barGradientEnabled->isChecked());
}

void VuMeterConfigDialog::mergeExternalConfig(const VuMeterWidget::ConfigData& previous,
                                              const VuMeterWidget::ConfigData& current)
{
    mergeExternalFields(previous, current, &VuMeterWidget::ConfigData::peakHoldTimeMs,
                        &VuMeterWidget::ConfigData::falloffTime, &VuMeterWidget::ConfigData::peakFalloffTime,
                        &VuMeterWidget::ConfigData::showPeaks, &VuMeterWidget::ConfigData::showTopLabels,
                        &VuMeterWidget::ConfigData::showBottomLabels, &VuMeterWidget::ConfigData::showLeftLabels,
                        &VuMeterWidget::ConfigData::showRightLabels, &VuMeterWidget::ConfigData::rightAlignScaleLabels,
                        &VuMeterWidget::ConfigData::updateFps, &VuMeterWidget::ConfigData::channelSpacing,
                        &VuMeterWidget::ConfigData::barSize, &VuMeterWidget::ConfigData::barSpacing,
                        &VuMeterWidget::ConfigData::barSections, &VuMeterWidget::ConfigData::sectionSpacing,
                        &VuMeterWidget::ConfigData::clearWhenPaused, &VuMeterWidget::ConfigData::meterColours,
                        &VuMeterWidget::ConfigData::background);
}
} // namespace Fooyin::VuMeter
