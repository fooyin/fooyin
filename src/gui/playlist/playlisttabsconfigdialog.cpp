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

#include "playlisttabsconfigdialog.h"

#include <gui/widgets/hintlabel.h>
#include <gui/widgets/scriptlineedit.h>

#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>

using namespace Qt::StringLiterals;

namespace Fooyin {
PlaylistTabsConfigDialog::PlaylistTabsConfigDialog(PlaylistTabs* playlistTabs, QWidget* parent)
    : WidgetConfigDialog{playlistTabs, tr("Playlist Tabs Settings"), parent}
    , m_titleScript{new ScriptLineEdit(this)}
    , m_position{new QComboBox(this)}
    , m_doubleClick{new QComboBox(this)}
    , m_expand{new QCheckBox(tr("Expand tabs to fill empty space"), this)}
    , m_multiRow{new QCheckBox(tr("Use multiple rows when tabs do not fit in one row"), this)}
    , m_showAddButton{new QCheckBox(tr("Show add button"), this)}
    , m_showClearButton{new QCheckBox(tr("Show clear button"), this)}
    , m_showCloseButton{new QCheckBox(tr("Show delete button on tabs"), this)}
    , m_closeOnMiddleClick{new QCheckBox(tr("Delete playlists on middle click"), this)}
{
    m_position->addItem(tr("Top"), static_cast<int>(PlaylistTabPosition::Top));
    m_position->addItem(tr("Bottom"), static_cast<int>(PlaylistTabPosition::Bottom));

    auto* displayGroup  = new QGroupBox(tr("Display"), this);
    auto* displayLayout = new QGridLayout(displayGroup);

    auto* scriptHint = new HintLabel(tr("Available variables: <code>%playlist_name%</code>, <code>%trackcount%</code>, "
                                        "<code>%playlist_duration%</code>, <code>%playlist_size%</code>"),
                                     displayGroup);
    scriptHint->setTextFormat(Qt::RichText);

    int row{0};
    displayLayout->addWidget(new QLabel(tr("Tab title") + u":"_s, displayGroup), row, 0);
    displayLayout->addWidget(m_titleScript, row++, 1, 1, 2);
    displayLayout->addWidget(scriptHint, row++, 0, 1, 3);
    displayLayout->addWidget(new QLabel(tr("Position") + u":"_s, displayGroup), row, 0);
    displayLayout->addWidget(m_position, row++, 1);
    displayLayout->addWidget(m_expand, row++, 0, 1, 3);
    displayLayout->addWidget(m_multiRow, row++, 0, 1, 3);
    displayLayout->addWidget(
        new HintLabel(tr("With some Qt styles, tab borders may appear incomplete when this option is enabled."),
                      displayGroup),
        row++, 0, 1, 3);
    displayLayout->setColumnStretch(2, 1);

    auto* buttonsGroup  = new QGroupBox(tr("Buttons"), this);
    auto* buttonsLayout = new QGridLayout(buttonsGroup);

    row = 0;
    buttonsLayout->addWidget(m_showAddButton, row++, 0);
    buttonsLayout->addWidget(m_showClearButton, row++, 0);
    buttonsLayout->addWidget(m_showCloseButton, row++, 0);

    m_doubleClick->addItem(tr("None"), static_cast<int>(PlaylistClickAction::None));
    m_doubleClick->addItem(tr("Rename playlist"), static_cast<int>(PlaylistClickAction::Rename));
    m_doubleClick->addItem(tr("Play playlist"), static_cast<int>(PlaylistClickAction::Play));

    auto* behaviourGroup  = new QGroupBox(tr("Behaviour"), this);
    auto* behaviourLayout = new QGridLayout(behaviourGroup);

    row = 0;
    behaviourLayout->addWidget(new QLabel(tr("Double-click action") + u":"_s, behaviourGroup), 0, 0);
    behaviourLayout->addWidget(m_doubleClick, row++, 1);
    behaviourLayout->addWidget(m_closeOnMiddleClick, row++, 0, 1, 3);
    behaviourLayout->setColumnStretch(row, 1);

    auto* layout{contentLayout()};

    row = 0;
    layout->addWidget(displayGroup, row++, 0);
    layout->addWidget(buttonsGroup, row++, 0);
    layout->addWidget(behaviourGroup, row++, 0);
    layout->setRowStretch(row, 1);

    QObject::connect(playlistTabs, &PlaylistTabs::configChanged, this, &PlaylistTabsConfigDialog::syncCurrentConfig);

    loadCurrentConfig();
}

PlaylistTabs::ConfigData PlaylistTabsConfigDialog::config() const
{
    return {
        .titleScript        = m_titleScript->text(),
        .position           = static_cast<PlaylistTabPosition>(m_position->currentData().toInt()),
        .expand             = m_expand->isChecked(),
        .multiRow           = m_multiRow->isChecked(),
        .showAddButton      = m_showAddButton->isChecked(),
        .showClearButton    = m_showClearButton->isChecked(),
        .showCloseButton    = m_showCloseButton->isChecked(),
        .closeOnMiddleClick = m_closeOnMiddleClick->isChecked(),
        .doubleClickAction  = playlistClickActionFromInt(m_doubleClick->currentData().toInt()),
    };
}

void PlaylistTabsConfigDialog::setConfig(const PlaylistTabs::ConfigData& config)
{
    m_titleScript->setScript(config.titleScript);
    m_position->setCurrentIndex(m_position->findData(static_cast<int>(config.position)));
    m_expand->setChecked(config.expand);
    m_multiRow->setChecked(config.multiRow);
    m_showAddButton->setChecked(config.showAddButton);
    m_showClearButton->setChecked(config.showClearButton);
    m_showCloseButton->setChecked(config.showCloseButton);
    m_closeOnMiddleClick->setChecked(config.closeOnMiddleClick);
    m_doubleClick->setCurrentIndex(m_doubleClick->findData(static_cast<int>(config.doubleClickAction)));
}

void PlaylistTabsConfigDialog::mergeExternalConfig(const PlaylistTabs::ConfigData& previous,
                                                   const PlaylistTabs::ConfigData& current)
{
    mergeExternalFields(previous, current, &PlaylistTabs::ConfigData::titleScript, &PlaylistTabs::ConfigData::position,
                        &PlaylistTabs::ConfigData::expand, &PlaylistTabs::ConfigData::multiRow,
                        &PlaylistTabs::ConfigData::showAddButton, &PlaylistTabs::ConfigData::showClearButton,
                        &PlaylistTabs::ConfigData::showCloseButton, &PlaylistTabs::ConfigData::closeOnMiddleClick,
                        &PlaylistTabs::ConfigData::doubleClickAction);
}
} // namespace Fooyin
