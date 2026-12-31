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

#include "playlistorganiserconfigwidget.h"

#include <gui/widgets/backgroundconfigwidget.h>
#include <gui/widgets/brushsourcebutton.h>
#include <gui/widgets/colourbutton.h>
#include <gui/widgets/hintlabel.h>
#include <gui/widgets/scriptlineedit.h>

#include <QComboBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPalette>
#include <QTabWidget>

using namespace Qt::StringLiterals;

namespace {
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

QColor defaultPlayingBackgroundColour(const QWidget* widget)
{
    QColor colour = widget->palette().highlight().color();
    colour.setAlpha(90);
    return colour;
}
} // namespace

namespace Fooyin {
PlaylistOrganiserConfigDialog::PlaylistOrganiserConfigDialog(PlaylistOrganiser* organiser, QWidget* parent)
    : WidgetConfigDialog{organiser, tr("Playlist Organiser Settings"), parent}
    , m_displayScript{new ScriptTextEdit(this)}
    , m_playingTextColour{new ColourButton(tr("Playing text"), true, this)}
    , m_playingBackgroundColour{new BrushSourceButton(tr("Playing background"), true, this, true)}
    , m_doubleClick{new QComboBox(this)}
    , m_background{new BackgroundConfigWidget(this)}
{
    auto* scriptGroup       = new QGroupBox(tr("Display script"), this);
    auto* scriptGroupLayout = new QGridLayout(scriptGroup);
    auto* scriptHint        = new HintLabel(
        tr("Available variables: <code>%node_name%</code>, <code>%is_group%</code>, <code>%count%</code>, "
           "<code>%playlist_size%</code>, <code>%playlist_duration%</code>"),
        this);
    scriptHint->setTextFormat(Qt::RichText);
    scriptHint->setWordWrap(true);

    scriptGroupLayout->addWidget(m_displayScript, 0, 0, 1, 2);
    auto* alignmentHint = new HintLabel(tr("Use <code>&lt;right&gt;</code> for right-aligned text."), this);
    alignmentHint->setWordWrap(true);
    scriptGroupLayout->addWidget(alignmentHint, 1, 0, 1, 2);
    scriptGroupLayout->addWidget(scriptHint, 2, 0, 1, 2);
    scriptGroupLayout->setColumnStretch(1, 1);

    auto* appearanceGroup       = new QGroupBox(tr("Colours"), this);
    auto* appearanceGroupLayout = new QGridLayout(appearanceGroup);

    const int colourLabelWidth
        = ColourButton::alignLabels({m_playingTextColour}, m_playingBackgroundColour->labelWidthHint());
    m_playingBackgroundColour->setLabelWidth(colourLabelWidth);
    m_playingBackgroundColour->setSwatchOnly(true);

    appearanceGroupLayout->addWidget(m_playingTextColour, 0, 0, 1, 2);
    appearanceGroupLayout->addWidget(m_playingBackgroundColour, 1, 0, 1, 2);
    appearanceGroupLayout->setColumnStretch(1, 1);

    m_doubleClick->addItem(tr("None"), static_cast<int>(PlaylistClickAction::None));
    m_doubleClick->addItem(tr("Rename playlist"), static_cast<int>(PlaylistClickAction::Rename));
    m_doubleClick->addItem(tr("Play playlist"), static_cast<int>(PlaylistClickAction::Play));

    auto* behaviourGroup  = new QGroupBox(tr("Behaviour"), this);
    auto* behaviourLayout = new QGridLayout(behaviourGroup);
    behaviourLayout->addWidget(new QLabel(tr("Double-click action") + u":"_s, this), 0, 0);
    behaviourLayout->addWidget(m_doubleClick, 0, 1);
    behaviourLayout->setColumnStretch(1, 1);

    auto* generalPage = new QWidget(this);
    auto* layout      = new QGridLayout(generalPage);

    int row{0};
    layout->addWidget(scriptGroup, row++, 0);
    layout->addWidget(appearanceGroup, row++, 0);
    layout->addWidget(behaviourGroup, row++, 0);
    layout->setRowStretch(row, 1);

    auto* tabs = new QTabWidget(this);
    tabs->addTab(generalPage, tr("General"));
    tabs->addTab(m_background, tr("Background"));
    contentLayout()->addWidget(tabs);

    QObject::connect(organiser, &PlaylistOrganiser::configChanged, this,
                     &PlaylistOrganiserConfigDialog::syncCurrentConfig);
    loadCurrentConfig();
}

PlaylistOrganiser::ConfigData PlaylistOrganiserConfigDialog::config() const
{
    return {
        .displayScript     = m_displayScript->text(),
        .playingTextColour = m_playingTextColour->isChecked()
                               ? normaliseColour(m_playingTextColour->colour().name(QColor::HexArgb))
                               : QString{},
        .playingBackgroundBrush
        = m_playingBackgroundColour->isChecked() ? std::optional{m_playingBackgroundColour->value()} : std::nullopt,
        .doubleClickAction = playlistClickActionFromInt(m_doubleClick->currentData().toInt()),
        .background        = m_background->config(),
    };
}

void PlaylistOrganiserConfigDialog::setConfig(const PlaylistOrganiser::ConfigData& config)
{
    m_displayScript->setText(config.displayScript);
    m_doubleClick->setCurrentIndex(m_doubleClick->findData(static_cast<int>(config.doubleClickAction)));

    m_playingTextColour->setChecked(!config.playingTextColour.isEmpty());
    m_playingTextColour->setColour(
        colourOrDefault(config.playingTextColour, widget()->palette().color(QPalette::Text)));

    m_playingBackgroundColour->setChecked(config.playingBackgroundBrush.has_value());
    const BrushSource defaultBackground{defaultPlayingBackgroundColour(widget())};
    m_playingBackgroundColour->setValue(config.playingBackgroundBrush ? *config.playingBackgroundBrush
                                                                      : defaultBackground,
                                        widget()->palette(), widget()->palette().currentColorGroup());

    m_background->setConfig(config.background);
}

void PlaylistOrganiserConfigDialog::mergeExternalConfig(const PlaylistOrganiser::ConfigData& previous,
                                                        const PlaylistOrganiser::ConfigData& current)
{
    mergeExternalFields(previous, current, &PlaylistOrganiser::ConfigData::background);
}
} // namespace Fooyin
