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

#include "recordingswidget.h"

#include "guiapplication.h"
#include "recordingsdelegate.h"
#include "recordingsmodel.h"
#include "recordingsview.h"

#include <gui/guiconstants.h>
#include <gui/guiutils.h>
#include <gui/iconloader.h>
#include <gui/playlist/playlistinteractor.h>
#include <gui/propertiesdialog.h>
#include <gui/widgets/elidedlabel.h>
#include <gui/widgets/toolbutton.h>
#include <utils/actions/actioncontainer.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/async.h>
#include <utils/fileutils.h>

#include <QDesktopServices>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
struct DeletionResult
{
    std::vector<uint64_t> deleted;
    StreamRecordings trashFailed;
    QStringList errors;
};

DeletionResult deleteRecordingFiles(const StreamRecordings& recordings, bool permanent)
{
    DeletionResult result;
    for(const auto& recording : recordings) {
        const auto& path = recording.path;
        if(!QFileInfo{path}.isFile()) {
            result.errors.push_back(path);
        }
        else if(permanent ? QFile::remove(path) : Utils::File::moveToTrash(path)) {
            result.deleted.push_back(recording.id);
        }
        else if(permanent) {
            result.errors.push_back(path);
        }
        else {
            result.trashFailed.push_back(recording);
        }
    }
    return result;
}
} // namespace

RecordingsWidget::RecordingsWidget(StreamRecorder* recorder, GuiApplication* gui, PlaylistInteractor* playlists,
                                   QWidget* parent, Presentation presentation)
    : FyWidget{parent}
    , m_recorder{recorder}
    , m_gui{gui}
    , m_playlists{playlists}
    , m_showMode{new QAction(tr("Show recording mode"), this)}
    , m_indicator{new QLabel(u"<font color='red'>●</font>"_s, this)}
    , m_header{new ElidedLabel(this)}
    , m_list{new RecordingsView(this)}
    , m_model{new RecordingsModel(recorder, this)}
{
    const auto* manager = gui->actionManager();

    auto* options = new ToolButton(this);
    auto* menu    = new QMenu(options);
    menu->addActions(manager->actionContainer(Constants::Menus::Recording)->menu()->actions());
    menu->removeAction(manager->command(Constants::Actions::RecordingShow)->action());

    m_showMode->setCheckable(true);
    m_showMode->setChecked(presentation == Presentation::Dialog);

    if(presentation == Presentation::Embedded) {
        menu->addSeparator();
        menu->addAction(m_showMode);
    }

    Gui::setThemeIcon(options, Constants::Icons::Options);
    options->setToolTip(tr("Recording options"));
    options->setAutoRaise(true);
    options->setMenu(menu);
    options->setPopupMode(QToolButton::InstantPopup);

    auto* header = new QHBoxLayout;
    header->addWidget(m_indicator);
    header->addWidget(m_header, 1);
    header->addWidget(options);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins({});
    layout->addLayout(header);
    layout->addWidget(m_list, 1);

    auto* delegate = new RecordingsDelegate(m_list);
    m_list->setItemDelegate(delegate);
    m_list->setModel(m_model);

    QObject::connect(delegate, &RecordingsDelegate::saveRequested, recorder,
                     [recorder](uint64_t id) { recorder->save(id); });
    QObject::connect(m_list, &RecordingsView::customContextMenuRequested, this, &RecordingsWidget::showMenu);
    QObject::connect(m_showMode, &QAction::toggled, this, &RecordingsWidget::updateStatus);
    QObject::connect(m_recorder, &StreamRecorder::changed, this, &RecordingsWidget::updateStatus);

    updateStatus();
}

QString RecordingsWidget::name() const
{
    return tr("Stream Recordings");
}

QString RecordingsWidget::layoutName() const
{
    return u"StreamRecordings"_s;
}

void RecordingsWidget::saveLayoutData(QJsonObject& layout)
{
    layout["ShowRecordingMode"_L1] = m_showMode->isChecked();
}

void RecordingsWidget::loadLayoutData(const QJsonObject& layout)
{
    m_showMode->setChecked(layout.value("ShowRecordingMode"_L1).toBool());
}

void RecordingsWidget::updateStatus()
{
    const bool continuous = m_recorder->continuous();
    const auto mode       = m_recorder->settings().mode;

    m_indicator->setVisible(m_showMode->isChecked() && m_recorder->recording());
    if(!m_showMode->isChecked()) {
        m_header->setText(name());
    }
    else if(continuous) {
        m_header->setText(tr("Recording continuously"));
    }
    else if(mode == RecordingMode::Temporary) {
        m_header->setText(tr("Keeping tracks temporarily"));
    }
    else if(mode == RecordingMode::Automatic) {
        m_header->setText(tr("Saving tracks automatically"));
    }
    else {
        m_header->setText(tr("Recording off"));
    }

    m_list->setEmptyText(mode == RecordingMode::Off && !continuous
                             ? tr("Choose ‘Keep tracks temporarily’ to save tracks after hearing them.")
                             : tr("Waiting for a live stream…"));
}

void RecordingsWidget::showMenu(const QPoint& pos)
{
    if(!m_list->indexAt(pos).isValid()) {
        return;
    }

    StreamRecordings selected;
    const auto indexes = m_list->selectionModel()->selectedRows();
    for(const auto& index : indexes) {
        selected.push_back(m_model->recordingAt(index.row()));
    }
    if(selected.empty()) {
        return;
    }

    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    const auto row = selected.front();

    const auto canSave = [](const StreamRecording& r) {
        return !r.saved && !(r.active && r.saveRequested);
    };

    if(std::ranges::any_of(selected, canSave)) {
        menu->addAction(tr("Save"), this, [this, selected, canSave] {
            for(const auto& recording : selected) {
                if(canSave(recording)) {
                    m_recorder->save(recording.id);
                }
            }
        });
    }

    if(selected.size() == 1 && !row.saved) {
        menu->addAction(tr("Save as…"), this, [this, row] {
            const QString extension = QFileInfo{row.path}.suffix();
            auto file
                = QFileDialog::getSaveFileName(this, tr("Save recording"), row.destination, u"*.%1"_s.arg(extension),
                                               nullptr, QFileDialog::DontConfirmOverwrite);
            if(file.isEmpty()) {
                return;
            }
            if(!file.endsWith(u'.' + extension, Qt::CaseInsensitive)) {
                file += u'.' + extension;
            }
            m_recorder->save(row.id, file);
        });
    }

    if(selected.size() == 1 && row.saved) {
        const auto url = QUrl::fromLocalFile(row.path);

        menu->addAction(tr("Play"), this, [this, url] { m_playlists->filesToQueue({url}, url, false, true); });
        menu->addAction(tr("Add to playlist"), this, [this, url] { m_playlists->filesToCurrentPlaylist({url}); });
        menu->addAction(tr("Open containing folder"), this, [path = row.path] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo{path}.absolutePath()));
        });
        menu->addAction(tr("Properties"), this, [this, url] {
            m_playlists->filesToTracks(
                {url}, [dialog = m_gui->propertiesDialog()](const TrackList& tracks) { dialog->show(tracks); });
        });
    }

    if(std::ranges::none_of(selected, &StreamRecording::active)) {
        menu->addSeparator();
        menu->addAction(tr("Remove from list"), this, [this, selected] {
            if(std::ranges::any_of(selected, [](const auto& r) { return !r.saved; })
               && QMessageBox::question(this, name(), tr("Discard the selected temporary recordings?"))
                      != QMessageBox::Yes) {
                return;
            }
            for(const auto& r : selected) {
                m_recorder->discard(r.id);
            }
        });

        if(std::ranges::all_of(selected, &StreamRecording::saved)) {
            menu->addAction(tr("Delete"), this, [this, selected] { deleteRecordings(selected, false); });
        }
    }

    menu->popup(m_list->viewport()->mapToGlobal(pos));
}

void RecordingsWidget::deleteRecordings(const StreamRecordings& recordings, bool permanent)
{
    QStringList paths;
    for(const auto& recording : recordings) {
        paths.push_back(recording.path);
    }

    const auto prompt = permanent ? Gui::FileDeletionPrompt::TrashFailed : Gui::FileDeletionPrompt::MoveToTrash;
    Gui::confirmFileDeletion(this, this, paths, prompt, [this, recordings, permanent] {
        Utils::asyncExec([recordings, permanent] {
            return deleteRecordingFiles(recordings, permanent);
        }).then(m_recorder, [widget = QPointer{this}, recorder = m_recorder](const DeletionResult& result) {
            for(const auto id : result.deleted) {
                recorder->discard(id);
            }
            if(widget && !result.errors.isEmpty()) {
                QMessageBox::warning(widget, tr("Delete Recordings"),
                                     tr("Could not delete the following files:") + u"\n"_s + result.errors.join(u'\n'));
            }
            if(widget && !result.trashFailed.empty()) {
                widget->deleteRecordings(result.trashFailed, true);
            }
        });
    });
}
} // namespace Fooyin
