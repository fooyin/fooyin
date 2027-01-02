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

#include "recordingactionhandler.h"

#include "guiapplication.h"
#include "internalguisettings.h"
#include "recordingswidget.h"

#include <core/application.h>
#include <core/internalcoresettings.h>
#include <core/playback/streamrecorder.h>
#include <core/playlist/playlisthandler.h>
#include <gui/guiconstants.h>
#include <gui/iconloader.h>
#include <gui/playlist/playlistinteractor.h>
#include <utils/actions/actioncontainer.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/fileutils.h>
#include <utils/settings/settingsdialogcontroller.h>
#include <utils/settings/settingsmanager.h>

#include <QActionGroup>
#include <QDialog>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QStyle>
#include <QVBoxLayout>

namespace Fooyin {
namespace {
void addSavedRecording(const SettingsManager* settings, PlaylistInteractor* playlists, const QString& path)
{
    const auto destination
        = static_cast<RecordingDestination>(settings->value<Settings::Gui::Internal::RecordingPlaylistDestination>());
    const auto url = QUrl::fromLocalFile(path);
    switch(destination) {
        case RecordingDestination::None:
            return;
        case RecordingDestination::Named: {
            const auto name = settings->value<Settings::Gui::Internal::RecordingPlaylistName>();
            playlists->filesToTracks({url}, [handler = playlists->handler(), name](const TrackList& tracks) {
                if(tracks.empty() || name.isEmpty()) {
                    return;
                }
                if(const auto* playlist = handler->createPlaylist(name)) {
                    handler->appendToPlaylist(playlist->id(), tracks);
                }
            });
            return;
        }
        case RecordingDestination::Current:
            playlists->filesToCurrentPlaylist({url});
            return;
        case RecordingDestination::Active:
            playlists->filesToTracks({url}, [playlists](const TrackList& tracks) {
                if(playlists->handler()->activePlaylist()) {
                    playlists->tracksToActivePlaylist(tracks);
                }
                else {
                    playlists->tracksToCurrentPlaylist(tracks);
                }
            });
            return;
        case RecordingDestination::Queue:
            playlists->filesToQueue({url}, {}, false, false);
            return;
    }
}
} // namespace

RecordingActionHandler::RecordingActionHandler(Application* core, GuiApplication* gui, PlaylistInteractor* playlists,
                                               QWidget* window)
    : m_recorder{core->streamRecorder()}
    , m_manager{gui->actionManager()}
    , m_options{m_manager->createMenu(Constants::Menus::Recording)}
{
    m_options->menu()->setTitle(tr("Stream recording"));

    registerContinuousAction();
    registerModeActions();
    registerToggleAction();

    auto* playback = m_manager->actionContainer(Constants::Menus::Playback);
    playback->addSeparator();
    playback->addMenu(m_options);

    m_options->addSeparator();

    const auto* show = addAction(tr("Stream Recordings"), Constants::Actions::RecordingShow);
    m_manager->actionContainer(Constants::Menus::View)
        ->addAction(m_manager->command(Constants::Actions::RecordingShow));

    QObject::connect(show, &QAction::triggered, this,
                     [this, gui, playlists, window, dialog = QPointer<QDialog>{}]() mutable {
                         if(!dialog) {
                             dialog = new QDialog(window);
                             dialog->setAttribute(Qt::WA_DeleteOnClose);
                             dialog->setWindowTitle(tr("Stream Recordings"));

                             auto* layout = new QVBoxLayout(dialog);
                             layout->addWidget(new RecordingsWidget(m_recorder, gui, playlists, dialog,
                                                                    RecordingsWidget::Presentation::Dialog));

                             dialog->resize(400, 480);
                         }
                         dialog->show();
                         dialog->raise();
                         dialog->activateWindow();
                     });

    auto* settings = core->settingsManager();

    auto* openFolder = addAction(tr("Open recordings folder"), Constants::Actions::RecordingOpenFolder);

    const auto updateFolder = [this, openFolder] {
        const QFileInfo folder{m_recorder->settings().folder};
        openFolder->setEnabled(folder.isAbsolute() && folder.isDir());
    };
    QObject::connect(m_options->menu(), &QMenu::aboutToShow, this, updateFolder);
    QObject::connect(m_recorder, &StreamRecorder::recordingAdded, this, updateFolder);
    QObject::connect(m_recorder, &StreamRecorder::saved, this, updateFolder);
    QObject::connect(openFolder, &QAction::triggered, this, [this, openFolder, updateFolder] {
        updateFolder();
        if(openFolder->isEnabled()) {
            Utils::File::openDirectory(m_recorder->settings().folder);
        }
    });
    settings->subscribe<Settings::Core::Internal::RecordingFolder>(this, updateFolder);
    updateFolder();

    QObject::connect(addAction(tr("Recording settings…"), Constants::Actions::RecordingSettings), &QAction::triggered,
                     this, [settings] { settings->settingsDialog()->openAtPage(Constants::Page::Recording); });

    QObject::connect(m_recorder, &StreamRecorder::saved, this,
                     [settings, playlists](const QString& path) { addSavedRecording(settings, playlists, path); });
    QObject::connect(m_recorder, &StreamRecorder::failed, this, [window](const QString& message) {
        auto* alert = new QMessageBox(QMessageBox::Warning, tr("Stream Recordings"), message, QMessageBox::Ok, window);
        alert->setTextFormat(Qt::PlainText);
        alert->setAttribute(Qt::WA_DeleteOnClose);
        alert->open();
    });
}

QAction* RecordingActionHandler::addAction(const QString& text, const Id& id)
{
    auto* action  = new QAction(text, this);
    auto* command = m_manager->registerAction(action, id);
    command->setCategories({tr("Playback")});
    m_options->addAction(command);
    return action;
}

void RecordingActionHandler::registerContinuousAction()
{
    auto* record = new QAction(this);
    Gui::setThemeIcon(record, Constants::Icons::Record);

    const auto updateRecord = [this, record] {
        record->setEnabled(m_recorder->available());
        record->setText(m_recorder->continuous() ? tr("Stop continuous recording") : tr("Record continuously"));
    };

    QObject::connect(record, &QAction::triggered, m_recorder,
                     [recorder = m_recorder] { recorder->recordContinuously(!recorder->continuous()); });
    QObject::connect(m_recorder, &StreamRecorder::changed, record, updateRecord);

    updateRecord();

    auto* recordCommand = m_manager->registerAction(record, Constants::Actions::RecordingContinuous);
    recordCommand->setAttribute(ProxyAction::UpdateText);
    recordCommand->setDescription(tr("Record continuously"));
    recordCommand->setCategories({tr("Playback")});
    recordCommand->setDefaultShortcut(QKeySequence{Qt::CTRL | Qt::SHIFT | Qt::Key_R});
    m_options->addAction(recordCommand);
}

void RecordingActionHandler::registerModeActions()
{
    auto* section = new QAction(tr("Automatic track recording"), this);
    section->setSeparator(true);
    m_options->addAction(section);

    auto* group = new QActionGroup(this);

    const auto addMode = [this, group](const QString& title, const Id& id, RecordingMode value) {
        auto* action = addAction(title, id);
        action->setCheckable(true);
        group->addAction(m_manager->command(id)->action());
        action->setChecked(m_recorder->settings().mode == value);
        QObject::connect(action, &QAction::triggered, this, [this, value] { setMode(value); });
        QObject::connect(m_recorder, &StreamRecorder::changed, action,
                         [this, action, value] { action->setChecked(m_recorder->settings().mode == value); });
    };

    addMode(tr("Off"), Constants::Actions::RecordingOff, RecordingMode::Off);
    addMode(tr("Keep tracks temporarily"), Constants::Actions::RecordingTemporary, RecordingMode::Temporary);
    addMode(tr("Save tracks automatically"), Constants::Actions::RecordingAutomatic, RecordingMode::Automatic);
}

void RecordingActionHandler::registerToggleAction()
{
    auto* toggle = new QAction(tr("Toggle stream recording"), this);
    Gui::setThemeIcon(toggle, Constants::Icons::Record);
    toggle->setCheckable(true);
    m_manager->registerAction(toggle, Constants::Actions::RecordingToggle)->setCategories({tr("Playback")});

    const auto syncToggle = [this, toggle] {
        toggle->setChecked(m_recorder->continuous() || m_recorder->settings().mode != RecordingMode::Off);
    };

    QObject::connect(m_recorder, &StreamRecorder::changed, toggle, syncToggle);

    syncToggle();

    QObject::connect(toggle, &QAction::triggered, this,
                     [this, lastMode = RecordingMode::Temporary](bool enabled) mutable {
                         const auto mode = m_recorder->settings().mode;
                         if(mode != RecordingMode::Off) {
                             lastMode = mode;
                         }
                         setMode(enabled ? lastMode : RecordingMode::Off);
                     });
}

void RecordingActionHandler::setMode(RecordingMode mode)
{
    auto settings = m_recorder->settings();
    settings.mode = mode;
    m_recorder->configure(settings);
    if(m_recorder->continuous()) {
        m_recorder->recordContinuously(false);
    }
}
} // namespace Fooyin

#include "moc_recordingactionhandler.cpp"
