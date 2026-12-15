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

#include "queueviewerconfigwidget.h"

#include "artwork/artworksourcepreference.h"

#include <gui/widgets/backgroundconfigwidget.h>
#include <gui/widgets/hintlabel.h>
#include <gui/widgets/scriptlineedit.h>

#include <QButtonGroup>
#include <QCheckBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QRadioButton>
#include <QSpinBox>
#include <QTabWidget>

using namespace Qt::StringLiterals;

namespace Fooyin {
QueueViewerConfigDialog::QueueViewerConfigDialog(QueueViewer* queueViewer, bool showDisplayMode, QWidget* parent)
    : WidgetConfigDialog{queueViewer, tr("Queue Viewer Settings"), parent}
    , m_background{new BackgroundConfigWidget(this)}
    , m_displayScript{new ScriptTextEdit(this)}
    , m_displayModeLabel{new QLabel(tr("Queue view") + u":"_s, this)}
    , m_playingTracksMode{new QRadioButton(tr("Playing Tracks"), this)}
    , m_upcomingTracksMode{new QRadioButton(tr("Upcoming Tracks"), this)}
    , m_headers{new QCheckBox(tr("Show header"), this)}
    , m_scrollBars{new QCheckBox(tr("Show scrollbar"), this)}
    , m_altRowColours{new QCheckBox(tr("Alternating row colours"), this)}
    , m_showCurrent{new QCheckBox(tr("Show playing queue track"), this)}
    , m_showIcon{new QGroupBox(tr("Artwork"), this)}
    , m_coverSource{createArtworkSourceCombo(this)}
    , m_iconWidth{new QSpinBox(this)}
    , m_iconHeight{new QSpinBox(this)}
    , m_artworkCornerRadius{new QSpinBox(this)}
{
    auto* displayModeGroup = new QButtonGroup(this);
    displayModeGroup->addButton(m_playingTracksMode);
    displayModeGroup->addButton(m_upcomingTracksMode);

    m_displayModeLabel->setVisible(showDisplayMode);
    m_playingTracksMode->setVisible(showDisplayMode);
    m_upcomingTracksMode->setVisible(showDisplayMode);

    auto* rightHint = new HintLabel(tr("Use <code>&lt;right&gt;</code> for right-aligned text."), this);
    rightHint->setWordWrap(true);
    auto* scriptHint = new HintLabel(tr("Use <code>%is_queue_current%</code>, <code>%is_queue_upcoming%</code>, and "
                                        "<code>%is_queue_played%</code> to format entries by queue state."),
                                     this);
    scriptHint->setWordWrap(true);

    auto* generalPage   = new QWidget(this);
    auto* generalLayout = new QGridLayout(generalPage);

    int row{0};
    generalLayout->addWidget(m_displayModeLabel, row, 0);
    generalLayout->addWidget(m_playingTracksMode, row, 1);
    generalLayout->addWidget(m_upcomingTracksMode, row++, 2);
    generalLayout->addWidget(new QLabel(tr("Display script") + u":"_s, this), row, 0);
    generalLayout->setRowStretch(row, 1);
    generalLayout->addWidget(m_displayScript, row++, 1, 1, 2);
    generalLayout->addWidget(rightHint, row++, 1, 1, 3);
    generalLayout->addWidget(scriptHint, row++, 1, 1, 3);
    generalLayout->setColumnStretch(2, 1);

    auto* appearancePage   = new QWidget(this);
    auto* appearanceLayout = new QGridLayout(appearancePage);

    m_showIcon->setCheckable(true);

    auto* iconGroupLayout = new QGridLayout(m_showIcon);

    m_iconWidth->setSuffix(u" px"_s);
    m_iconHeight->setSuffix(u" px"_s);
    m_iconWidth->setMaximum(512);
    m_iconHeight->setMaximum(512);
    m_iconWidth->setSingleStep(5);
    m_iconHeight->setSingleStep(5);
    m_artworkCornerRadius->setRange(0, 100);
    m_artworkCornerRadius->setSingleStep(5);
    m_artworkCornerRadius->setSuffix(u" %"_s);
    m_artworkCornerRadius->setSpecialValueText(tr("Square"));

    auto* iconSizeHint = new HintLabel(tr("Use <b>Ctrl+Scroll</b> in the widget to resize artwork."), this);
    iconSizeHint->setTextFormat(Qt::RichText);

    row = 0;
    iconGroupLayout->addWidget(new QLabel(tr("Artwork source") + u":"_s, this), row, 0);
    iconGroupLayout->addWidget(m_coverSource, row++, 1);
    iconGroupLayout->addWidget(new QLabel(tr("Width") + u":"_s, this), row, 0);
    iconGroupLayout->addWidget(m_iconWidth, row++, 1);
    iconGroupLayout->addWidget(new QLabel(tr("Height") + u":"_s, this), row, 0);
    iconGroupLayout->addWidget(m_iconHeight, row++, 1);
    iconGroupLayout->addWidget(new QLabel(tr("Corner radius") + u":"_s, this), row, 0);
    iconGroupLayout->addWidget(m_artworkCornerRadius, row++, 1);
    iconGroupLayout->addWidget(iconSizeHint, row, 0, 1, 4);
    iconGroupLayout->setColumnStretch(2, 1);

    row = 0;
    appearanceLayout->addWidget(m_headers, row++, 0);
    appearanceLayout->addWidget(m_scrollBars, row++, 0);
    appearanceLayout->addWidget(m_altRowColours, row++, 0);
    appearanceLayout->addWidget(m_showCurrent, row++, 0);
    appearanceLayout->addWidget(m_showIcon, row++, 0);
    appearanceLayout->setRowStretch(row, 1);

    auto* tabs = new QTabWidget(this);
    tabs->addTab(generalPage, tr("General"));
    tabs->addTab(appearancePage, tr("Appearance"));
    tabs->addTab(m_background, tr("Background"));
    contentLayout()->addWidget(tabs);

    if(queueViewer->isWindowWidget()) {
        m_headers->setChecked(false);
        m_headers->setEnabled(false);
    }

    QObject::connect(queueViewer, &QueueViewer::configChanged, this, &QueueViewerConfigDialog::syncCurrentConfig);

    loadCurrentConfig();
}

void QueueViewerConfigDialog::setConfig(const QueueViewer::ConfigData& config)
{
    m_background->setConfig(config.background);
    m_displayScript->setText(config.displayScript);
    m_playingTracksMode->setChecked(config.displayMode == QueueViewer::DisplayMode::PlayingTracks);
    m_upcomingTracksMode->setChecked(config.displayMode == QueueViewer::DisplayMode::UpcomingTracks);
    m_headers->setChecked(config.showHeader);
    m_scrollBars->setChecked(config.showScrollBar);
    m_altRowColours->setChecked(config.alternatingRows);
    m_showCurrent->setChecked(config.showCurrent);
    m_showIcon->setChecked(config.showIcon);
    m_coverSource->setCurrentIndex(m_coverSource->findData(artworkSourceValue(config.coverSource)));
    m_iconWidth->setValue(config.iconSize.width());
    m_iconHeight->setValue(config.iconSize.height());
    m_artworkCornerRadius->setValue(config.artworkCornerRadius);
}

QueueViewer::ConfigData QueueViewerConfigDialog::config() const
{
    return {
        .displayScript       = m_displayScript->text(),
        .showCurrent         = m_showCurrent->isChecked(),
        .showIcon            = m_showIcon->isChecked(),
        .coverSource         = artworkSourceFromInt(m_coverSource->currentData().toInt()),
        .iconSize            = {m_iconWidth->value(), m_iconHeight->value()},
        .artworkCornerRadius = m_artworkCornerRadius->value(),
        .showHeader          = m_headers->isChecked(),
        .showScrollBar       = m_scrollBars->isChecked(),
        .alternatingRows     = m_altRowColours->isChecked(),
        .displayMode         = m_upcomingTracksMode->isChecked() ? QueueViewer::DisplayMode::UpcomingTracks
                                                                 : QueueViewer::DisplayMode::PlayingTracks,
        .background          = m_background->config(),
    };
}

void QueueViewerConfigDialog::mergeExternalConfig(const QueueViewer::ConfigData& previous,
                                                  const QueueViewer::ConfigData& current)
{
    mergeExternalFields(previous, current, &QueueViewer::ConfigData::displayScript,
                        &QueueViewer::ConfigData::showCurrent, &QueueViewer::ConfigData::showIcon,
                        &QueueViewer::ConfigData::coverSource, &QueueViewer::ConfigData::iconSize,
                        &QueueViewer::ConfigData::artworkCornerRadius, &QueueViewer::ConfigData::showHeader,
                        &QueueViewer::ConfigData::showScrollBar, &QueueViewer::ConfigData::alternatingRows,
                        &QueueViewer::ConfigData::displayMode, &QueueViewer::ConfigData::background);
}
} // namespace Fooyin
