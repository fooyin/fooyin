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

#include "shellintegrationpage.h"

#include <core/coresettings.h>
#include <core/internalcoresettings.h>
#include <gui/guiconstants.h>
#include <gui/guiutils.h>
#include <gui/internalguisettings.h>
#include <gui/widgets/hintlabel.h>
#include <gui/widgets/scriptlineedit.h>
#include <utils/settings/settingsmanager.h>

#include <QButtonGroup>
#include <QCheckBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QRadioButton>

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
class ShellIntegrationPageWidget : public SettingsPageWidget
{
    Q_OBJECT

public:
    explicit ShellIntegrationPageWidget(SettingsManager* settings);

    void load() override;
    void apply() override;
    void reset() override;

private:
    SettingsManager* m_settings;

    QLineEdit* m_restrictTypes;
    QLineEdit* m_excludeTypes;
    ScriptLineEdit* m_externalSortScript;
    QButtonGroup* m_destination;
    QCheckBox* m_alwaysSend;
    QCheckBox* m_startPlayback;
    QCheckBox* m_replaceQueue;
    QCheckBox* m_playQueue;
    QCheckBox* m_openFileAddDirectory;
    QLineEdit* m_externalPlaylist;
};
} // namespace

ShellIntegrationPageWidget::ShellIntegrationPageWidget(SettingsManager* settings)
    : m_settings{settings}
    , m_restrictTypes{new QLineEdit(this)}
    , m_excludeTypes{new QLineEdit(this)}
    , m_externalSortScript{new ScriptLineEdit(this)}
    , m_destination{new QButtonGroup(this)}
    , m_alwaysSend{new QCheckBox(tr("Always replace playlist"), this)}
    , m_startPlayback{new QCheckBox(tr("Start playback"), this)}
    , m_replaceQueue{new QCheckBox(tr("Always replace queue"), this)}
    , m_playQueue{new QCheckBox(tr("Start playback"), this)}
    , m_openFileAddDirectory{new QCheckBox(tr("Load files from the same folder when opening one file"), this)}
    , m_externalPlaylist{new QLineEdit(this)}
{
    auto* fileTypesGroup  = new QGroupBox(tr("File Types"), this);
    auto* fileTypesLayout = new QGridLayout(fileTypesGroup);

    int row{0};
    fileTypesLayout->addWidget(new QLabel(tr("Restrict to") + ":"_L1, this), row, 0);
    fileTypesLayout->addWidget(m_restrictTypes, row++, 1);
    fileTypesLayout->addWidget(new QLabel(tr("Exclude") + ":"_L1, this), row, 0);
    fileTypesLayout->addWidget(m_excludeTypes, row++, 1);
    //: Example of semicolon-separated file extensions (e.g. mp3;m4a)
    fileTypesLayout->addWidget(new HintLabel(tr("e.g. ‘%1’").arg("mp3;m4a"_L1), this), row++, 1);
    fileTypesLayout->setColumnStretch(1, 1);

    auto* playlistGroup       = new QGroupBox(tr("Opening files"), this);
    auto* playlistGroupLayout = new QGridLayout(playlistGroup);

    auto* named   = new QRadioButton(tr("Named playlist") + u":"_s, playlistGroup);
    auto* current = new QRadioButton(tr("Current playlist"), playlistGroup);
    auto* active  = new QRadioButton(tr("Active playlist"), playlistGroup);
    auto* queue   = new QRadioButton(tr("Playback queue"), playlistGroup);
    m_destination->addButton(named, static_cast<int>(FileOpenDestination::Named));
    m_destination->addButton(current, static_cast<int>(FileOpenDestination::Current));
    m_destination->addButton(active, static_cast<int>(FileOpenDestination::Active));
    m_destination->addButton(queue, static_cast<int>(FileOpenDestination::Queue));

    current->setToolTip(tr("Use the playlist currently displayed"));
    active->setToolTip(
        tr("Use the currently playing playlist. If there is no active playlist, use the current playlist."));
    queue->setToolTip(tr("Send files directly to the playback queue"));
    m_replaceQueue->setToolTip(tr("Replace the entire queue with the incoming tracks.\nIn queue-led mode, this also "
                                  "clears the queue’s history."));
    m_playQueue->setToolTip(
        tr("Play the opened file immediately. If the queue is kept, insert the incoming tracks next."));

    QObject::connect(m_destination, &QButtonGroup::idToggled, this, [this](int id, bool checked) {
        if(!checked) {
            return;
        }

        const auto destination = static_cast<FileOpenDestination>(id);
        const bool isPlaylist  = destination != FileOpenDestination::Queue;

        m_externalPlaylist->setEnabled(destination == FileOpenDestination::Named);
        m_alwaysSend->setVisible(isPlaylist);
        m_startPlayback->setVisible(isPlaylist);
        m_replaceQueue->setVisible(!isPlaylist);
        m_playQueue->setVisible(!isPlaylist);
        if(destination == FileOpenDestination::Current || destination == FileOpenDestination::Active) {
            m_alwaysSend->setChecked(false);
        }
    });

    m_alwaysSend->setToolTip(tr("When opening files, always replace the playlist contents with the incoming tracks"));
    m_openFileAddDirectory->setToolTip(
        tr("Add all supported files from the same folder. If playback is enabled, start with the opened file."));

    row = 0;
    playlistGroupLayout->addWidget(Gui::createSectionHeader(tr("Destination"), this), row++, 0, 1, 2);
    playlistGroupLayout->addWidget(named, row, 0);
    playlistGroupLayout->addWidget(m_externalPlaylist, row++, 1);
    playlistGroupLayout->addWidget(current, row++, 0, 1, 2);
    playlistGroupLayout->addWidget(active, row++, 0, 1, 2);
    playlistGroupLayout->addWidget(queue, row++, 0, 1, 2);

    playlistGroupLayout->setRowMinimumHeight(row++, playlistGroupLayout->verticalSpacing());
    playlistGroupLayout->addWidget(Gui::createSectionHeader(tr("Behaviour"), this), row++, 0, 1, 2);
    playlistGroupLayout->addWidget(m_alwaysSend, row++, 0, 1, 2);
    playlistGroupLayout->addWidget(m_startPlayback, row++, 0, 1, 2);
    playlistGroupLayout->addWidget(m_replaceQueue, row++, 0, 1, 2);
    playlistGroupLayout->addWidget(m_playQueue, row++, 0, 1, 2);
    playlistGroupLayout->addWidget(m_openFileAddDirectory, row++, 0, 1, 2);
    playlistGroupLayout->addWidget(new QLabel(tr("Sort incoming tracks by") + ":"_L1, this), row, 0);
    playlistGroupLayout->addWidget(m_externalSortScript, row++, 1);
    playlistGroupLayout->setColumnStretch(1, 1);

    auto* mainLayout = new QGridLayout(this);

    row = 0;
    mainLayout->addWidget(fileTypesGroup, row++, 0);
    mainLayout->addWidget(playlistGroup, row++, 0);
    mainLayout->setRowStretch(row, 1);
}

void ShellIntegrationPageWidget::load()
{
    const QStringList restrictExtensions
        = m_settings->fileValue(Settings::Core::Internal::ExternalRestrictTypes).toStringList();
    const QStringList excludeExtensions
        = m_settings->fileValue(Settings::Core::Internal::ExternalExcludeTypes).toStringList();

    m_restrictTypes->setText(restrictExtensions.join(u';'));
    m_excludeTypes->setText(excludeExtensions.join(u';'));

    auto* destination = m_destination->button(m_settings->value<Settings::Gui::Internal::OpenFilesDestination>());
    if(!destination) {
        destination = m_destination->button(static_cast<int>(FileOpenDestination::Named));
    }
    destination->setChecked(true);

    m_alwaysSend->setChecked(m_settings->value<Settings::Core::OpenFilesSendTo>());
    m_startPlayback->setChecked(m_settings->value<Settings::Core::Internal::OpenFilesStartPlayback>());
    m_replaceQueue->setChecked(m_settings->value<Settings::Gui::Internal::OpenFilesReplaceQueue>());
    m_playQueue->setChecked(m_settings->value<Settings::Gui::Internal::OpenFilesPlayQueue>());
    m_openFileAddDirectory->setChecked(m_settings->value<Settings::Core::OpenFileAddDirectory>());
    m_externalPlaylist->setText(m_settings->value<Settings::Core::OpenFilesPlaylist>());
    m_externalSortScript->setScript(m_settings->value<Settings::Core::ExternalSortScript>());
}

void ShellIntegrationPageWidget::apply()
{
    m_settings->fileSet(Settings::Core::Internal::ExternalRestrictTypes,
                        m_restrictTypes->text().split(u';', Qt::SkipEmptyParts));
    m_settings->fileSet(Settings::Core::Internal::ExternalExcludeTypes,
                        m_excludeTypes->text().split(u';', Qt::SkipEmptyParts));

    m_settings->set<Settings::Gui::Internal::OpenFilesDestination>(m_destination->checkedId());
    m_settings->set<Settings::Core::OpenFilesSendTo>(m_alwaysSend->isChecked());
    m_settings->set<Settings::Core::Internal::OpenFilesStartPlayback>(m_startPlayback->isChecked());
    m_settings->set<Settings::Gui::Internal::OpenFilesReplaceQueue>(m_replaceQueue->isChecked());
    m_settings->set<Settings::Gui::Internal::OpenFilesPlayQueue>(m_playQueue->isChecked());
    m_settings->set<Settings::Core::OpenFileAddDirectory>(m_openFileAddDirectory->isChecked());
    m_settings->set<Settings::Core::OpenFilesPlaylist>(m_externalPlaylist->text());
    m_settings->set<Settings::Core::ExternalSortScript>(m_externalSortScript->text());
}

void ShellIntegrationPageWidget::reset()
{
    m_settings->fileRemove(Settings::Core::Internal::ExternalRestrictTypes);
    m_settings->fileRemove(Settings::Core::Internal::ExternalExcludeTypes);

    m_settings->reset<Settings::Gui::Internal::OpenFilesDestination>();
    m_settings->reset<Settings::Core::OpenFilesSendTo>();
    m_settings->reset<Settings::Core::Internal::OpenFilesStartPlayback>();
    m_settings->reset<Settings::Gui::Internal::OpenFilesReplaceQueue>();
    m_settings->reset<Settings::Gui::Internal::OpenFilesPlayQueue>();
    m_settings->reset<Settings::Core::OpenFileAddDirectory>();
    m_settings->reset<Settings::Core::OpenFilesPlaylist>();
    m_settings->reset<Settings::Core::ExternalSortScript>();
}

ShellIntegrationPage::ShellIntegrationPage(SettingsManager* settings, QObject* parent)
    : SettingsPage{settings->settingsDialog(), parent}
{
    setId(Constants::Page::ShellIntegration);
    setName(tr("General"));
    setCategory({tr("Integrations"), tr("System")});
    setRelativePosition(SettingsPageRelativePosition::After, Constants::Page::Plugins);
    setWidgetCreator([settings] { return new ShellIntegrationPageWidget(settings); });
}
} // namespace Fooyin

#include "moc_shellintegrationpage.cpp"
#include "shellintegrationpage.moc"
