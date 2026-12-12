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

#include "dirbrowserconfigwidget.h"

#include "widgets/browsingconfigwidget.h"

#include <gui/guiutils.h>
#include <gui/trackselectioncontroller.h>
#include <gui/widgets/backgroundconfigwidget.h>
#include <gui/widgets/brushsourcebutton.h>
#include <gui/widgets/fontbutton.h>

#include <QCheckBox>
#include <QComboBox>
#include <QEvent>
#include <QFileDialog>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QTabWidget>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Fooyin {
DirBrowserConfigDialog::DirBrowserConfigDialog(DirBrowser* browser, QWidget* parent)
    : WidgetConfigDialog{browser, tr("Directory Browser Settings"), parent}
    , m_treeMode{new QRadioButton(tr("Tree"), this)}
    , m_listMode{new QRadioButton(tr("List"), this)}
    , m_showIcons{new QCheckBox(tr("Show icons"), this)}
    , m_indentList{new QCheckBox(tr("Show indent"), this)}
    , m_showHeader{new QCheckBox(tr("Show header"), this)}
    , m_restoreSort{new QCheckBox(tr("Remember sort column"), this)}
    , m_controlsPosition{new QComboBox(this)}
    , m_showControls{new QCheckBox(tr("Show controls"), this)}
    , m_showLocation{new QCheckBox(tr("Show location"), this)}
    , m_showSymLinks{new QCheckBox(tr("Show symlinks"), this)}
    , m_showHidden{new QCheckBox(tr("Show hidden"), this)}
    , m_startupPath{new QLineEdit(this)}
    , m_doubleClick{new QComboBox(this)}
    , m_middleClick{new QComboBox(this)}
    , m_playbackOnSend{new QCheckBox(this)}
    , m_playingRowFont{new FontButton(tr("Font") + u":"_s, true, this)}
    , m_playingRowBrush{new BrushSourceButton(tr("Background") + u":"_s, true, this, true)}
    , m_background{new BackgroundConfigWidget(this)}
{
    auto* generalPage    = new QWidget(this);
    auto* clickBehaviour = new BrowsingActionConfigWidget(
        {.doubleClick = m_doubleClick, .middleClick = m_middleClick, .startPlayback = m_playbackOnSend}, generalPage);

    auto* browserMode       = new QGroupBox(tr("Browser Mode"), generalPage);
    auto* browserModeLayout = new QVBoxLayout(browserMode);
    browserModeLayout->addWidget(m_treeMode);
    browserModeLayout->addWidget(m_listMode);

    auto* browserFilters       = new QGroupBox(tr("Browser Filters"), generalPage);
    auto* browserFiltersLayout = new QVBoxLayout(browserFilters);
    browserFiltersLayout->addWidget(m_showSymLinks);
    browserFiltersLayout->addWidget(m_showHidden);

    m_controlsPosition->addItem(tr("Top"), static_cast<int>(DirBrowser::ControlsPosition::Top));
    m_controlsPosition->addItem(tr("Bottom"), static_cast<int>(DirBrowser::ControlsPosition::Bottom));

    m_restoreSort->setToolTip(tr("Restore the sort column on startup and when changing directories."));

    auto* appearancePage       = new QWidget(this);
    auto* displayOptions       = new QGroupBox(tr("Display Options"), appearancePage);
    auto* displayOptionsLayout = new QGridLayout(displayOptions);

    int row{0};
    displayOptionsLayout->addWidget(m_showIcons, row, 0, 1, 2);
    displayOptionsLayout->addWidget(m_indentList, row++, 1, 1, 2);
    displayOptionsLayout->addWidget(m_showHeader, row, 0, 1, 2);
    displayOptionsLayout->addWidget(m_showControls, row++, 1, 1, 2);
    displayOptionsLayout->addWidget(m_showLocation, row++, 0, 1, 2);
    displayOptionsLayout->addWidget(m_restoreSort, row++, 0, 1, 4);
    displayOptionsLayout->addWidget(new QLabel(tr("Path and controls position") + u":"_s, this), row, 0);
    displayOptionsLayout->addWidget(m_controlsPosition, row++, 1, 1, 2);
    displayOptionsLayout->setColumnStretch(1, 1);
    displayOptionsLayout->setColumnStretch(3, 1);

    m_playingRowBrush->setSwatchOnly(true);

    const int playingRowLabelWidth = std::max(m_playingRowBrush->labelWidthHint(), m_playingRowFont->labelWidthHint());
    m_playingRowBrush->setLabelWidth(playingRowLabelWidth);
    m_playingRowFont->setLabelWidth(playingRowLabelWidth);
    m_playingRowBrush->setToolTip(tr("Use a custom background for the currently playing row."));
    m_playingRowFont->setToolTip(tr("Use a custom font for the currently playing row"));

    auto* playingRowGroup  = new QGroupBox(tr("Playing Row"), appearancePage);
    auto* playingRowLayout = new QGridLayout(playingRowGroup);

    row = 0;
    playingRowLayout->addWidget(m_playingRowBrush, row++, 0);
    playingRowLayout->addWidget(m_playingRowFont, row++, 0);

    m_startupPath->setPlaceholderText(tr("Remember last directory"));
    m_startupPath->setClearButtonEnabled(true);
    m_startupPath->setToolTip(tr("Leave empty to reopen the last directory."));

    auto* browse = new QPushButton(tr("Browse…"), generalPage);
    QObject::connect(browse, &QPushButton::clicked, this, [this]() {
        const QString start
            = m_startupPath->text().isEmpty() ? widget()->currentConfig().rootPath : m_startupPath->text();
        const QString path = QFileDialog::getExistingDirectory(this, tr("Select Startup Directory"), start,
                                                               QFileDialog::DontResolveSymlinks);
        if(!path.isEmpty()) {
            m_startupPath->setText(QDir::toNativeSeparators(path));
        }
    });

    auto* startupGroup  = new QGroupBox(tr("Startup Directory"), generalPage);
    auto* startupLayout = new QHBoxLayout(startupGroup);
    startupLayout->addWidget(m_startupPath);
    startupLayout->addWidget(browse);

    auto* generalLayout = new QGridLayout(generalPage);

    row = 0;
    generalLayout->addWidget(browserMode, row, 0);
    generalLayout->addWidget(browserFilters, row++, 1);
    generalLayout->addWidget(startupGroup, row++, 0, 1, 2);
    generalLayout->addWidget(clickBehaviour, row++, 0, 1, 2);
    generalLayout->setRowStretch(row, 1);

    auto* appearanceLayout = new QGridLayout(appearancePage);

    row = 0;
    appearanceLayout->addWidget(displayOptions, row++, 0);
    appearanceLayout->addWidget(playingRowGroup, row++, 0);
    appearanceLayout->setRowStretch(row, 1);

    auto* tabs = new QTabWidget(this);
    tabs->addTab(generalPage, tr("General"));
    tabs->addTab(appearancePage, tr("Appearance"));
    tabs->addTab(m_background, tr("Background"));
    contentLayout()->addWidget(tabs);

    TrackSelectionController::addAction(m_doubleClick, tr("Expand/collapse"), TrackAction::None);
    TrackSelectionController::addAction(m_doubleClick, tr("Expand/collapse or play now"), TrackAction::Play);
    TrackSelectionController::addStandardActions(m_doubleClick);

    TrackSelectionController::addAction(m_middleClick, tr("None"), TrackAction::None);
    TrackSelectionController::addStandardActions(m_middleClick);
    for(auto* combo : {m_doubleClick, m_middleClick}) {
        combo->setItemText(combo->findData(static_cast<int>(TrackAction::SendNewPlaylist)),
                           tr("Create or append to named playlist"));
    }

    QObject::connect(m_treeMode, &QRadioButton::toggled, this,
                     [this](bool checked) { m_indentList->setEnabled(!checked); });

    QObject::connect(browser, &DirBrowser::configChanged, this, &DirBrowserConfigDialog::syncCurrentConfig);

    loadCurrentConfig();
}

void DirBrowserConfigDialog::changeEvent(QEvent* event)
{
    WidgetConfigDialog::changeEvent(event);

    if(event->type() == QEvent::PaletteChange || event->type() == QEvent::ActivationChange) {
        m_playingRowBrush->setValue(m_playingRowBrush->isChecked() ? m_playingRowBrush->value()
                                                                   : BrushSource{Gui::defaultPlayingRowColour()},
                                    palette(), palette().currentColorGroup());
    }
}

DirBrowser::ConfigData DirBrowserConfigDialog::config() const
{
    return {
        .doubleClickAction = m_doubleClick->currentData().toInt(),
        .middleClickAction = m_middleClick->currentData().toInt(),
        .sendPlayback      = m_playbackOnSend->isChecked(),
        .showIcons         = m_showIcons->isChecked(),
        .indentList        = m_indentList->isChecked(),
        .showHeader        = m_showHeader->isChecked(),
        .restoreSort       = m_restoreSort->isChecked(),
        .mode              = m_listMode->isChecked() ? DirBrowser::Mode::List : DirBrowser::Mode::Tree,
        .controlsPosition  = static_cast<DirBrowser::ControlsPosition>(m_controlsPosition->currentData().toInt()),
        .showControls      = m_showControls->isChecked(),
        .showLocation      = m_showLocation->isChecked(),
        .showSymLinks      = m_showSymLinks->isChecked(),
        .showHidden        = m_showHidden->isChecked(),
        .rootPath          = widget()->currentConfig().rootPath,
        .startupPath       = QDir::fromNativeSeparators(m_startupPath->text()),
        .playingRowFont    = m_playingRowFont->isChecked() ? m_playingRowFont->buttonFont().toString() : QString{},
        .playingRowBrush   = m_playingRowBrush->isChecked() ? std::optional{m_playingRowBrush->value()} : std::nullopt,
        .background        = m_background->config(),
    };
}

void DirBrowserConfigDialog::setConfig(const DirBrowser::ConfigData& config)
{
    m_showIcons->setChecked(config.showIcons);
    m_indentList->setChecked(config.indentList);
    m_showHeader->setChecked(config.showHeader);
    m_restoreSort->setChecked(config.restoreSort);
    m_controlsPosition->setCurrentIndex(m_controlsPosition->findData(static_cast<int>(config.controlsPosition)));
    m_showControls->setChecked(config.showControls);
    m_showLocation->setChecked(config.showLocation);
    m_showSymLinks->setChecked(config.showSymLinks);
    m_showHidden->setChecked(config.showHidden);
    m_startupPath->setText(QDir::toNativeSeparators(config.startupPath));
    m_playbackOnSend->setChecked(config.sendPlayback);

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

    if(config.mode == DirBrowser::Mode::List) {
        m_listMode->setChecked(true);
    }
    else {
        m_treeMode->setChecked(true);
    }

    TrackSelectionController::setCurrentAction(m_doubleClick, config.doubleClickAction);
    TrackSelectionController::setCurrentAction(m_middleClick, config.middleClickAction);
}

void DirBrowserConfigDialog::mergeExternalConfig(const DirBrowser::ConfigData& previous,
                                                 const DirBrowser::ConfigData& current)
{
    mergeExternalFields(
        previous, current, &DirBrowser::ConfigData::doubleClickAction, &DirBrowser::ConfigData::middleClickAction,
        &DirBrowser::ConfigData::sendPlayback, &DirBrowser::ConfigData::showIcons, &DirBrowser::ConfigData::indentList,
        &DirBrowser::ConfigData::showHeader, &DirBrowser::ConfigData::restoreSort, &DirBrowser::ConfigData::mode,
        &DirBrowser::ConfigData::controlsPosition, &DirBrowser::ConfigData::showControls,
        &DirBrowser::ConfigData::showLocation, &DirBrowser::ConfigData::showSymLinks,
        &DirBrowser::ConfigData::showHidden, &DirBrowser::ConfigData::rootPath, &DirBrowser::ConfigData::startupPath,
        &DirBrowser::ConfigData::playingRowFont, &DirBrowser::ConfigData::playingRowBrush,
        &DirBrowser::ConfigData::background);
}
} // namespace Fooyin
