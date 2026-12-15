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

#include "librarytreeconfigwidget.h"

#include "artwork/artworksourcepreference.h"
#include "librarytreegroupeditordialog.h"
#include "librarytreescriptcontext.h"
#include "widgets/browsingconfigwidget.h"

#include <gui/guiutils.h>
#include <gui/trackselectioncontroller.h>
#include <gui/widgets/backgroundconfigwidget.h>
#include <gui/widgets/brushsourcebutton.h>
#include <gui/widgets/fontbutton.h>
#include <gui/widgets/hintlabel.h>

#include <QCheckBox>
#include <QComboBox>
#include <QEvent>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Fooyin {
LibraryTreeConfigDialog::LibraryTreeConfigDialog(LibraryTreeWidget* libraryTree,
                                                 LibraryTreeGroupRegistry* groupsRegistry, QWidget* parent)
    : WidgetConfigDialog{libraryTree, tr("Library Tree Settings"), parent}
    , m_groupsRegistry{groupsRegistry}
    , m_middleClick{new QComboBox(this)}
    , m_doubleClick{new QComboBox(this)}
    , m_playbackOnSend{new QCheckBox(this)}
    , m_playlistEnabled{new QCheckBox(this)}
    , m_autoSwitch{new QCheckBox(this)}
    , m_preservePlaybackPlaylist{new QCheckBox(this)}
    , m_playlistName{new QLineEdit(this)}
    , m_restoreState{new QCheckBox(tr("Restore state on startup"), this)}
    , m_expandOnSingleClick{new QCheckBox(tr("Single-click expands/collapses nodes"), this)}
    , m_showControls{new QCheckBox(tr("Show controls"), this)}
    , m_controlsPosition{new QComboBox(this)}
    , m_autoExpandSearchResultLimit{new QSpinBox(this)}
    , m_showSummaryNode{new QCheckBox(tr("Show summary node"), this)}
    , m_summaryNodeTitle{new QLineEdit(this)}
    , m_animated{new QCheckBox(tr("Expand/collapse animation"), this)}
    , m_header{new QCheckBox(tr("Show header"), this)}
    , m_showScrollbar{new QCheckBox(tr("Show scrollbar"), this)}
    , m_altColours{new QCheckBox(tr("Alternating row colours"), this)}
    , m_overrideRowHeight{new QCheckBox(tr("Override row height") + u":"_s, this)}
    , m_rowHeight{new QSpinBox(this)}
    , m_coverSource{createArtworkSourceCombo(this)}
    , m_iconWidth{new QSpinBox(this)}
    , m_iconHeight{new QSpinBox(this)}
    , m_artworkCornerRadius{new QSpinBox(this)}
    , m_playingRowFont{new FontButton(tr("Font") + u":"_s, true, this)}
    , m_playingRowBrush{new BrushSourceButton(tr("Background") + u":"_s, true, this, true)}
    , m_background{new BackgroundConfigWidget(this)}
    , m_manageGroupings{new QPushButton(tr("Manage groupings…"), this)}
{
    auto* tabs = new QTabWidget(this);

    auto* generalTab    = new QWidget(tabs);
    auto* styleTab      = new QWidget(tabs);
    auto* backgroundTab = new QWidget(tabs);

    tabs->addTab(generalTab, tr("General"));
    tabs->addTab(styleTab, tr("Appearance"));
    tabs->addTab(backgroundTab, tr("Background"));

    auto* clickBehaviour = new BrowsingActionConfigWidget({.doubleClick    = m_doubleClick,
                                                           .middleClick    = m_middleClick,
                                                           .startPlayback  = m_playbackOnSend,
                                                           .resultsEnabled = m_playlistEnabled,
                                                           .resultsShow    = m_autoSwitch},
                                                          generalTab);
    clickBehaviour->layout()->addWidget(m_expandOnSingleClick);

    auto* selectionPlaylist
        = new ResultsPlaylistConfigWidget(m_playlistEnabled, m_autoSwitch, m_preservePlaybackPlaylist, m_playlistName,
                                          {.doubleClick    = m_doubleClick,
                                           .middleClick    = m_middleClick,
                                           .startPlayback  = m_playbackOnSend,
                                           .resultsEnabled = m_playlistEnabled},
                                          generalTab);

    m_summaryNodeTitle->setPlaceholderText(defaultLibraryTreeSummaryTitle());
    m_summaryNodeTitle->setToolTip(
        tr("Supports <right> for right-aligned text, %trackcount% for tracks, and %childcount% for child nodes."));

    auto* generalGroup       = new QGroupBox(tr("General"), generalTab);
    auto* generalGroupLayout = new QGridLayout(generalGroup);

    int row{0};
    generalGroupLayout->addWidget(m_restoreState, row++, 0, 1, 3);
    generalGroupLayout->addWidget(m_showSummaryNode, row++, 0, 1, 3);
    generalGroupLayout->addWidget(new QLabel(tr("Summary title") + u":"_s, this), row, 0);
    generalGroupLayout->addWidget(m_summaryNodeTitle, row++, 1, 1, 2);
    generalGroupLayout->addWidget(m_manageGroupings, row++, 0, 1, 3);
    generalGroupLayout->setColumnStretch(2, 1);

    m_controlsPosition->addItem(tr("Top"), static_cast<int>(LibraryTreeWidget::ControlsPosition::Top));
    m_controlsPosition->addItem(tr("Bottom"), static_cast<int>(LibraryTreeWidget::ControlsPosition::Bottom));

    m_autoExpandSearchResultLimit->setRange(0, 1000);
    m_autoExpandSearchResultLimit->setSingleStep(5);
    m_autoExpandSearchResultLimit->setSpecialValueText(tr("Disabled"));

    auto* autoExpandLabel = new QLabel(tr("Auto-expand if matching track count is at most") + u":"_s, this);
    autoExpandLabel->setWordWrap(true);

    auto* searchingGroup       = new QGroupBox(tr("Searching"), generalTab);
    auto* searchingGroupLayout = new QGridLayout(searchingGroup);

    row = 0;
    searchingGroupLayout->addWidget(m_showControls, row++, 0, 1, 3);
    searchingGroupLayout->addWidget(new QLabel(tr("Controls position") + u":"_s, this), row, 0);
    searchingGroupLayout->addWidget(m_controlsPosition, row++, 1, 1, 2, Qt::AlignLeft);
    searchingGroupLayout->addWidget(autoExpandLabel, row, 0, 1, 2);
    searchingGroupLayout->addWidget(m_autoExpandSearchResultLimit, row++, 2);
    searchingGroupLayout->setColumnStretch(3, 1);

    auto* appearanceGroup       = new QGroupBox(tr("Appearance"), styleTab);
    auto* appearanceGroupLayout = new QGridLayout(appearanceGroup);

    auto* iconGroup       = new QGroupBox(tr("Artwork"), styleTab);
    auto* iconGroupLayout = new QGridLayout(iconGroup);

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

    m_playingRowBrush->setSwatchOnly(true);

    const int playingRowLabelWidth = std::max(m_playingRowBrush->labelWidthHint(), m_playingRowFont->labelWidthHint());
    m_playingRowBrush->setLabelWidth(playingRowLabelWidth);
    m_playingRowFont->setLabelWidth(playingRowLabelWidth);
    m_playingRowBrush->setToolTip(tr("Use a custom background for the currently playing row."));
    m_playingRowFont->setToolTip(tr("Use a custom font for the currently playing row"));

    auto* playingRowGroup  = new QGroupBox(tr("Playing Row"), styleTab);
    auto* playingRowLayout = new QGridLayout(playingRowGroup);

    playingRowLayout->addWidget(m_playingRowBrush, 0, 0);
    playingRowLayout->addWidget(m_playingRowFont, 1, 0);

    m_rowHeight->setMinimum(1);

    row = 0;
    appearanceGroupLayout->addWidget(m_animated, row++, 0, 1, 4);
    appearanceGroupLayout->addWidget(m_header, row++, 0, 1, 4);
    appearanceGroupLayout->addWidget(m_showScrollbar, row++, 0, 1, 4);
    appearanceGroupLayout->addWidget(m_altColours, row++, 0, 1, 4);
    appearanceGroupLayout->addWidget(m_overrideRowHeight, row, 0);
    appearanceGroupLayout->addWidget(m_rowHeight, row++, 2);

    appearanceGroupLayout->setColumnStretch(appearanceGroupLayout->columnCount() - 1, 1);
    appearanceGroupLayout->setRowStretch(appearanceGroupLayout->rowCount(), 1);

    auto* generalLayout = new QGridLayout(generalTab);

    row = 0;
    generalLayout->addWidget(generalGroup, row, 0);
    generalLayout->addWidget(searchingGroup, row++, 1);
    generalLayout->addWidget(clickBehaviour, row++, 0, 1, 2);
    generalLayout->addWidget(selectionPlaylist, row++, 0, 1, 2);
    generalLayout->setColumnStretch(0, 1);
    generalLayout->setColumnStretch(1, 1);
    generalLayout->setRowStretch(row, 1);

    auto* styleLayout = new QGridLayout(styleTab);

    row = 0;
    styleLayout->addWidget(appearanceGroup, row, 0);
    styleLayout->addWidget(iconGroup, row++, 1);
    styleLayout->addWidget(playingRowGroup, row++, 0, 1, 2);
    styleLayout->setColumnStretch(0, 1);
    styleLayout->setColumnStretch(1, 1);
    styleLayout->setRowStretch(row, 1);

    auto* backgroundLayout = new QVBoxLayout(backgroundTab);
    backgroundLayout->addWidget(m_background);
    backgroundLayout->addStretch();

    auto* mainLayout{contentLayout()};
    row = 0;
    mainLayout->addWidget(tabs, row++, 0);
    mainLayout->setColumnStretch(0, 1);
    mainLayout->setRowStretch(0, 1);

    TrackSelectionController::addAction(m_doubleClick, tr("Expand/collapse"), TrackAction::None);
    TrackSelectionController::addAction(m_doubleClick, tr("Expand/collapse or play now"), TrackAction::Play);
    TrackSelectionController::addStandardActions(m_doubleClick);
    BrowsingActionConfigWidget::addResultsActions(m_doubleClick);

    TrackSelectionController::addAction(m_middleClick, tr("None"), TrackAction::None);
    TrackSelectionController::addStandardActions(m_middleClick);
    BrowsingActionConfigWidget::addResultsActions(m_middleClick);

    QObject::connect(m_overrideRowHeight, &QCheckBox::toggled, m_rowHeight, &QWidget::setEnabled);
    QObject::connect(m_showSummaryNode, &QCheckBox::toggled, m_summaryNodeTitle, &QWidget::setEnabled);
    QObject::connect(m_showControls, &QCheckBox::toggled, m_controlsPosition, &QWidget::setEnabled);
    QObject::connect(m_manageGroupings, &QPushButton::clicked, this, [this]() {
        auto* dialog = new LibraryTreeGroupEditorDialog(m_groupsRegistry, this);
        dialog->open();
    });

    QObject::connect(libraryTree, &LibraryTreeWidget::configChanged, this, &LibraryTreeConfigDialog::syncCurrentConfig);

    loadCurrentConfig();
}

void LibraryTreeConfigDialog::changeEvent(QEvent* event)
{
    WidgetConfigDialog::changeEvent(event);

    if(event->type() == QEvent::PaletteChange || event->type() == QEvent::ActivationChange) {
        m_playingRowBrush->setValue(m_playingRowBrush->isChecked() ? m_playingRowBrush->value()
                                                                   : BrushSource{Gui::defaultPlayingRowColour()},
                                    palette(), palette().currentColorGroup());
    }
}

LibraryTreeWidget::ConfigData LibraryTreeConfigDialog::config() const
{
    return {
        .doubleClickAction        = m_doubleClick->currentData().toInt(),
        .middleClickAction        = m_middleClick->currentData().toInt(),
        .sendPlayback             = m_playbackOnSend->isChecked(),
        .playlistEnabled          = m_playlistEnabled->isChecked(),
        .autoSwitch               = m_autoSwitch->isChecked(),
        .preservePlaybackPlaylist = m_preservePlaybackPlaylist->isChecked(),
        .playlistName             = m_playlistName->text(),
        .restoreState             = m_restoreState->isChecked(),
        .expandOnSingleClick      = m_expandOnSingleClick->isChecked(),
        .showControls             = m_showControls->isChecked(),
        .controlsPosition = static_cast<LibraryTreeWidget::ControlsPosition>(m_controlsPosition->currentData().toInt()),
        .autoExpandSearchResultLimit = m_autoExpandSearchResultLimit->value(),
        .animated                    = m_animated->isChecked(),
        .showHeader                  = m_header->isChecked(),
        .showScrollbar               = m_showScrollbar->isChecked(),
        .alternatingRows             = m_altColours->isChecked(),
        .showSummaryNode             = m_showSummaryNode->isChecked(),
        .summaryNodeTitle            = m_summaryNodeTitle->text(),
        .rowHeight                   = m_overrideRowHeight->isChecked() ? m_rowHeight->value() : 0,
        .coverSource                 = artworkSourceFromInt(m_coverSource->currentData().toInt()),
        .iconSize                    = {m_iconWidth->value(), m_iconHeight->value()},
        .artworkCornerRadius         = m_artworkCornerRadius->value(),
        .playingRowFont  = m_playingRowFont->isChecked() ? m_playingRowFont->buttonFont().toString() : QString{},
        .playingRowBrush = m_playingRowBrush->isChecked() ? std::optional{m_playingRowBrush->value()} : std::nullopt,
        .background      = m_background->config(),
    };
}

void LibraryTreeConfigDialog::setConfig(const LibraryTreeWidget::ConfigData& config)
{
    TrackSelectionController::setCurrentAction(m_doubleClick, config.doubleClickAction);
    TrackSelectionController::setCurrentAction(m_middleClick, config.middleClickAction);

    m_playbackOnSend->setChecked(config.sendPlayback);
    m_playlistEnabled->setChecked(config.playlistEnabled);
    m_autoSwitch->setChecked(config.autoSwitch);
    m_preservePlaybackPlaylist->setChecked(config.preservePlaybackPlaylist);
    m_playlistName->setText(config.playlistName);
    m_restoreState->setChecked(config.restoreState);
    m_expandOnSingleClick->setChecked(config.expandOnSingleClick);
    m_showControls->setChecked(config.showControls);
    m_controlsPosition->setCurrentIndex(m_controlsPosition->findData(static_cast<int>(config.controlsPosition)));
    m_controlsPosition->setEnabled(m_showControls->isChecked());
    m_autoExpandSearchResultLimit->setValue(config.autoExpandSearchResultLimit);
    m_animated->setChecked(config.animated);
    m_header->setChecked(config.showHeader);
    m_showScrollbar->setChecked(config.showScrollbar);
    m_altColours->setChecked(config.alternatingRows);
    m_showSummaryNode->setChecked(config.showSummaryNode);
    m_summaryNodeTitle->setText(config.summaryNodeTitle);
    m_summaryNodeTitle->setEnabled(m_showSummaryNode->isChecked());
    m_overrideRowHeight->setChecked(config.rowHeight > 0);
    m_rowHeight->setValue(config.rowHeight > 0 ? config.rowHeight : 1);
    m_rowHeight->setEnabled(m_overrideRowHeight->isChecked());
    m_coverSource->setCurrentIndex(m_coverSource->findData(artworkSourceValue(config.coverSource)));
    m_iconWidth->setValue(config.iconSize.width());
    m_iconHeight->setValue(config.iconSize.height());
    m_artworkCornerRadius->setValue(config.artworkCornerRadius);

    m_playingRowFont->setChecked(!config.playingRowFont.isEmpty());
    if(config.playingRowFont.isEmpty()) {
        m_playingRowFont->setButtonFont(widget()->font());
    }
    else {
        m_playingRowFont->setButtonFont(config.playingRowFont);
    }
    m_playingRowBrush->setChecked(config.playingRowBrush.has_value());
    const BrushSource defaultBrush{Gui::defaultPlayingRowColour()};
    m_playingRowBrush->setValue(config.playingRowBrush ? *config.playingRowBrush : defaultBrush, palette(),
                                palette().currentColorGroup());

    m_background->setConfig(config.background);
}

void LibraryTreeConfigDialog::mergeExternalConfig(const LibraryTreeWidget::ConfigData& previous,
                                                  const LibraryTreeWidget::ConfigData& current)
{
    mergeExternalFields(
        previous, current, &LibraryTreeWidget::ConfigData::doubleClickAction,
        &LibraryTreeWidget::ConfigData::middleClickAction, &LibraryTreeWidget::ConfigData::sendPlayback,
        &LibraryTreeWidget::ConfigData::playlistEnabled, &LibraryTreeWidget::ConfigData::autoSwitch,
        &LibraryTreeWidget::ConfigData::preservePlaybackPlaylist, &LibraryTreeWidget::ConfigData::playlistName,
        &LibraryTreeWidget::ConfigData::restoreState, &LibraryTreeWidget::ConfigData::expandOnSingleClick,
        &LibraryTreeWidget::ConfigData::controlsPosition, &LibraryTreeWidget::ConfigData::showControls,
        &LibraryTreeWidget::ConfigData::autoExpandSearchResultLimit, &LibraryTreeWidget::ConfigData::animated,
        &LibraryTreeWidget::ConfigData::showHeader, &LibraryTreeWidget::ConfigData::showScrollbar,
        &LibraryTreeWidget::ConfigData::alternatingRows, &LibraryTreeWidget::ConfigData::showSummaryNode,
        &LibraryTreeWidget::ConfigData::summaryNodeTitle, &LibraryTreeWidget::ConfigData::rowHeight,
        &LibraryTreeWidget::ConfigData::coverSource, &LibraryTreeWidget::ConfigData::iconSize,
        &LibraryTreeWidget::ConfigData::artworkCornerRadius, &LibraryTreeWidget::ConfigData::playingRowFont,
        &LibraryTreeWidget::ConfigData::playingRowBrush, &LibraryTreeWidget::ConfigData::background);
}
} // namespace Fooyin
