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

#include "scriptdisplayconfigdialog.h"

#include <gui/widgets/backgroundconfigwidget.h>
#include <gui/widgets/brushsourcebutton.h>
#include <gui/widgets/colourbutton.h>
#include <gui/widgets/fontbutton.h>
#include <gui/widgets/scriptlineedit.h>

#include <QComboBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>

using namespace Qt::StringLiterals;

namespace {
QFont fontFromString(const QString& fontString)
{
    QFont font;
    if(!fontString.isEmpty()) {
        font.fromString(fontString);
    }
    return font;
}

QString normaliseColour(const QString& colour)
{
    const QColor parsedColour{colour};
    return parsedColour.isValid() ? parsedColour.name(QColor::HexArgb) : QString{};
}

QColor colourOrDefault(const QString& colour, const QColor& defaultColour)
{
    const QColor parsedColour{colour};
    return parsedColour.isValid() ? parsedColour : defaultColour;
}
} // namespace

namespace Fooyin {
ScriptDisplayConfigDialog::ScriptDisplayConfigDialog(ScriptDisplay* widget, QWidget* parent)
    : WidgetConfigDialog<ScriptDisplay, ScriptDisplay::ConfigData>{widget, widget->name(), parent}
    , m_script{new ScriptTextEdit(this)}
    , m_trackPreference{new QComboBox(this)}
    , m_doubleClick{new QComboBox(this)}
    , m_middleClick{new QComboBox(this)}
    , m_tabs{new QTabWidget(this)}
    , m_formatTab{new QWidget(this)}
    , m_styleTab{new QWidget(this)}
    , m_background{new BackgroundConfigWidget(this)}
    , m_horizontalAlignment{new QComboBox(this)}
    , m_verticalAlignment{new QComboBox(this)}
    , m_font{new FontButton(tr("Default") + u":"_s, true, this)}
    , m_textColour{new ColourButton(tr("Text"), true, this)}
    , m_backgroundColour{new BrushSourceButton(tr("Background"), true, this, true)}
    , m_linkColour{new ColourButton(tr("Links"), true, this)}
{
    auto* layout{contentLayout()};
    layout->addWidget(m_tabs, 0, 0);
    layout->setRowStretch(0, 1);

    m_tabs->addTab(m_formatTab, tr("Format"));
    m_tabs->addTab(m_styleTab, tr("Appearance"));
    m_tabs->addTab(m_background, tr("Background"));

    m_horizontalAlignment->addItem(tr("Left"), Qt::AlignLeft);
    m_horizontalAlignment->addItem(tr("Centre"), Qt::AlignHCenter);
    m_horizontalAlignment->addItem(tr("Right"), Qt::AlignRight);

    m_verticalAlignment->addItem(tr("Top"), Qt::AlignTop);
    m_verticalAlignment->addItem(tr("Centre"), Qt::AlignVCenter);
    m_verticalAlignment->addItem(tr("Bottom"), Qt::AlignBottom);

    auto* alignmentGroup  = new QGroupBox(tr("Alignment"), m_styleTab);
    auto* alignmentLayout = new QGridLayout(alignmentGroup);

    alignmentLayout->addWidget(new QLabel(tr("Horizontal") + u":"_s, this), 0, 0);
    alignmentLayout->addWidget(m_horizontalAlignment, 0, 1);
    alignmentLayout->addWidget(new QLabel(tr("Vertical") + u":"_s, this), 1, 0);
    alignmentLayout->addWidget(m_verticalAlignment, 1, 1);
    alignmentLayout->setColumnStretch(2, 1);

    auto* fontGroup  = new QGroupBox(tr("Font"), m_styleTab);
    auto* fontLayout = new QGridLayout(fontGroup);

    fontLayout->addWidget(m_font, 0, 0, 1, 2);
    fontLayout->setColumnStretch(2, 1);

    auto* colourGroup  = new QGroupBox(tr("Colours"), m_styleTab);
    auto* colourLayout = new QGridLayout(colourGroup);

    const int colourLabelWidth
        = ColourButton::alignLabels({m_textColour, m_linkColour}, m_backgroundColour->labelWidthHint());
    m_backgroundColour->setLabelWidth(colourLabelWidth);
    m_backgroundColour->setSwatchOnly(true);

    colourLayout->addWidget(m_textColour, 0, 0, 1, 2);
    colourLayout->addWidget(m_backgroundColour, 1, 0, 1, 2);
    colourLayout->addWidget(m_linkColour, 2, 0, 1, 2);
    colourLayout->setColumnStretch(1, 1);

    auto* styleLayout = new QGridLayout(m_styleTab);

    styleLayout->addWidget(alignmentGroup, 0, 0);
    styleLayout->addWidget(fontGroup, 1, 0);
    styleLayout->addWidget(colourGroup, 2, 0);
    styleLayout->setRowStretch(4, 1);

    m_trackPreference->addItem(tr("Playing track"), static_cast<int>(TrackDisplayPreference::PlayingTrack));
    m_trackPreference->addItem(tr("Selected track"), static_cast<int>(TrackDisplayPreference::SelectedTrack));
    m_trackPreference->addItem(tr("Playing (or selected when stopped)"),
                               static_cast<int>(TrackDisplayPreference::PlayingTrackSelectedWhenStopped));
    m_trackPreference->addItem(tr("Playing (no track at startup)"),
                               static_cast<int>(TrackDisplayPreference::PlayingTrackBlankAtStartup));
    m_trackPreference->addItem(tr("Playing (no track when stopped)"),
                               static_cast<int>(TrackDisplayPreference::PlayingTrackBlankWhenStopped));

    for(auto* box : {m_doubleClick, m_middleClick}) {
        box->addItem(tr("None"), static_cast<int>(ScriptDisplay::ClickAction::None));
        box->addItem(tr("Show track"), static_cast<int>(ScriptDisplay::ClickAction::ShowTrack));
        box->addItem(tr("Open containing folder"), static_cast<int>(ScriptDisplay::ClickAction::OpenContainingFolder));
        box->addItem(tr("Open properties"), static_cast<int>(ScriptDisplay::ClickAction::OpenProperties));
        box->setToolTip(tr("This action only applies outside links."));
    }

    auto* formatLayout = new QGridLayout(m_formatTab);

    int row{0};
    formatLayout->addWidget(m_script, row++, 0, 1, 3);
    formatLayout->addWidget(new QLabel(tr("Preferred track") + u":"_s, m_formatTab), row, 0);
    formatLayout->addWidget(m_trackPreference, row++, 1);
    formatLayout->addWidget(new QLabel(tr("Double-click") + u":"_s, m_formatTab), row, 0);
    formatLayout->addWidget(m_doubleClick, row++, 1);
    formatLayout->addWidget(new QLabel(tr("Middle-click") + u":"_s, m_formatTab), row, 0);
    formatLayout->addWidget(m_middleClick, row++, 1);
    formatLayout->setColumnStretch(2, 1);

    QObject::connect(widget, &ScriptDisplay::configChanged, this, &ScriptDisplayConfigDialog::syncCurrentConfig);

    loadCurrentConfig();
}

ScriptDisplay::ConfigData ScriptDisplayConfigDialog::config() const
{
    return {
        .script = m_script->text(),

        .font = m_font->isChecked() ? m_font->buttonFont().toString() : QString{},

        .backgroundBrush = m_backgroundColour->isChecked() ? std::optional{m_backgroundColour->value()} : std::nullopt,
        .fgColour
        = m_textColour->isChecked() ? normaliseColour(m_textColour->colour().name(QColor::HexArgb)) : QString{},
        .linkColour
        = m_linkColour->isChecked() ? normaliseColour(m_linkColour->colour().name(QColor::HexArgb)) : QString{},

        .horizontalAlignment = m_horizontalAlignment->currentData().toInt(),
        .verticalAlignment   = m_verticalAlignment->currentData().toInt(),
        .showScrollBar       = widget()->currentConfig().showScrollBar,
        .trackPreference     = static_cast<TrackDisplayPreference>(m_trackPreference->currentData().toInt()),
        .doubleClickAction   = static_cast<ScriptDisplay::ClickAction>(m_doubleClick->currentData().toInt()),
        .middleClickAction   = static_cast<ScriptDisplay::ClickAction>(m_middleClick->currentData().toInt()),
        .background          = m_background->config(),
    };
}

void ScriptDisplayConfigDialog::setConfig(const ScriptDisplay::ConfigData& config)
{
    m_background->setConfig(config.background);
    m_script->setText(config.script);
    m_trackPreference->setCurrentIndex(m_trackPreference->findData(static_cast<int>(config.trackPreference)));

    m_doubleClick->setCurrentIndex(m_doubleClick->findData(static_cast<int>(config.doubleClickAction)));
    m_middleClick->setCurrentIndex(m_middleClick->findData(static_cast<int>(config.middleClickAction)));

    const QFont defaultFont = config.font.isEmpty() ? widget()->font() : fontFromString(config.font);
    m_font->setChecked(!config.font.isEmpty());
    m_font->setButtonFont(defaultFont);

    m_textColour->setChecked(!config.fgColour.isEmpty());
    m_textColour->setColour(colourOrDefault(config.fgColour, widget()->palette().color(QPalette::WindowText)));

    m_backgroundColour->setChecked(config.backgroundBrush.has_value());
    static constexpr BrushSource defaultBackground{QPalette::Window};
    m_backgroundColour->setValue(config.backgroundBrush ? *config.backgroundBrush : defaultBackground,
                                 widget()->palette(), widget()->palette().currentColorGroup());

    m_linkColour->setChecked(!config.linkColour.isEmpty());
    m_linkColour->setColour(colourOrDefault(config.linkColour, widget()->palette().color(QPalette::Link)));

    if(const int index = m_horizontalAlignment->findData(config.horizontalAlignment); index >= 0) {
        m_horizontalAlignment->setCurrentIndex(index);
    }
    if(const int index = m_verticalAlignment->findData(config.verticalAlignment); index >= 0) {
        m_verticalAlignment->setCurrentIndex(index);
    }
}

void ScriptDisplayConfigDialog::mergeExternalConfig(const ScriptDisplay::ConfigData& previous,
                                                    const ScriptDisplay::ConfigData& current)
{
    mergeExternalFields(previous, current, &ScriptDisplay::ConfigData::script, &ScriptDisplay::ConfigData::font,
                        &ScriptDisplay::ConfigData::backgroundBrush, &ScriptDisplay::ConfigData::fgColour,
                        &ScriptDisplay::ConfigData::linkColour, &ScriptDisplay::ConfigData::horizontalAlignment,
                        &ScriptDisplay::ConfigData::verticalAlignment, &ScriptDisplay::ConfigData::showScrollBar,
                        &ScriptDisplay::ConfigData::trackPreference, &ScriptDisplay::ConfigData::doubleClickAction,
                        &ScriptDisplay::ConfigData::middleClickAction, &ScriptDisplay::ConfigData::background);
}
} // namespace Fooyin
