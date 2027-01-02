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

#include "recordingpage.h"

#include "conversion/encoderprofiledialog.h"
#include "internalguisettings.h"

#include <core/application.h>
#include <core/engine/audioencoderregistry.h>
#include <core/playback/streamrecorder.h>
#include <core/playlist/playlisthandler.h>
#include <gui/guiconstants.h>
#include <gui/widgets/hintlabel.h>
#include <gui/widgets/scriptlineedit.h>
#include <utils/settings/settingsmanager.h>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
class RecordingPageWidget : public SettingsPageWidget
{
    Q_OBJECT

public:
    explicit RecordingPageWidget(Application* core);

    void load() override;
    void apply() override;
    void reset() override;

    [[nodiscard]] QString validationError() const override;

private:
    void display(const RecordingSettings& settings);

    StreamRecorder* m_recorder;
    AudioEncoderRegistry* m_registry;
    SettingsManager* m_settings;
    QButtonGroup* m_mode;
    QCheckBox* m_partial;
    QCheckBox* m_tags;
    PlaylistHandler* m_playlists;
    QButtonGroup* m_destination;
    QComboBox* m_playlistName;
    QLineEdit* m_folder;
    ScriptLineEdit* m_pattern;
    QPushButton* m_encoder;
    QSpinBox* m_limit;
    QSpinBox* m_storage;
    QSpinBox* m_minimum;
    QSpinBox* m_maximum;
    AudioEncoderInfo m_info;
    bool m_resetPending{false};
};
} // namespace

RecordingPageWidget::RecordingPageWidget(Application* core)
    : m_recorder{core->streamRecorder()}
    , m_registry{core->audioEncoderRegistry()}
    , m_settings{core->settingsManager()}
    , m_mode{new QButtonGroup(this)}
    , m_partial{new QCheckBox(tr("Keep incomplete recordings"), this)}
    , m_tags{new QCheckBox(tr("Write metadata"), this)}
    , m_playlists{core->playlistHandler()}
    , m_destination{new QButtonGroup(this)}
    , m_playlistName{new QComboBox(this)}
    , m_folder{new QLineEdit(this)}
    , m_pattern{new ScriptLineEdit(this)}
    , m_encoder{new QPushButton(this)}
    , m_limit{new QSpinBox(this)}
    , m_storage{new QSpinBox(this)}
    , m_minimum{new QSpinBox(this)}
    , m_maximum{new QSpinBox(this)}
{
    auto* layout = new QGridLayout(this);

    auto* modeGroup  = new QGroupBox(tr("Automatic track recording"), this);
    auto* modeLayout = new QGridLayout(modeGroup);

    int row{0};
    const auto addMode = [this, modeLayout, &row](RecordingMode mode, const QString& text, const QString& tip) {
        auto* button  = new QRadioButton(text, this);
        const auto id = static_cast<int>(mode);
        button->setToolTip(tip);
        m_mode->addButton(button, id);
        modeLayout->addWidget(button, row++, 0);
    };

    addMode(RecordingMode::Off, tr("Off"), tr("Continuous recording can still be started manually."));
    addMode(RecordingMode::Temporary, tr("Keep tracks temporarily"),
            tr("Choose which tracks to save in Stream Recordings.\nUnsaved tracks are removed when fooyin closes."));
    addMode(RecordingMode::Automatic, tr("Save tracks automatically"),
            tr("Save each track to the destination folder when the stream reports a change of artist or title."));

    m_partial->setToolTip(tr("Keep tracks even if recording starts or stops part-way through.\n"
                             "The minimum duration still applies."));
    modeLayout->addWidget(m_partial, row++, 0);

    m_minimum->setToolTip(tr("Discard shorter tracks unless marked for saving.\n"
                             "This limit doesn’t apply to continuous recordings."));
    m_maximum->setToolTip(tr("Split longer tracks at this interval and mark each part as incomplete.\n"
                             "Continuous recordings are never split."));
    m_limit->setToolTip(
        tr("This limit applies separately to temporary and saved recordings.\n"
           "Older temporary files are deleted.\nOlder saved recordings are only removed from the list."));
    m_storage->setToolTip(tr("The oldest temporary recordings are deleted to free up space.\n"
                             "If there’s still not enough space, recording stops."));

    m_minimum->setRange(0, 3600);
    m_minimum->setSuffix(u" s"_s);
    m_maximum->setRange(1, 1440);
    m_maximum->setSuffix(u" min"_s);
    m_limit->setRange(1, 1000);
    m_storage->setRange(1, 1048576);
    m_storage->setSuffix(u" MiB"_s);

    const auto addField = [](QGridLayout* grid, int fieldRow, const QString& text, QWidget* field, int span = 1) {
        auto* label = new QLabel(text + ":"_L1, grid->parentWidget());
        label->setBuddy(field);
        label->setToolTip(field->toolTip());
        grid->addWidget(label, fieldRow, 0);
        grid->addWidget(field, fieldRow, 1, 1, span);
    };

    auto* limits       = new QGroupBox(tr("Limits"), this);
    auto* limitsLayout = new QGridLayout(limits);

    row = 0;
    addField(limitsLayout, row++, tr("Minimum duration"), m_minimum);
    addField(limitsLayout, row++, tr("Maximum duration"), m_maximum);
    addField(limitsLayout, row++, tr("Maximum number of recordings"), m_limit);
    addField(limitsLayout, row++, tr("Maximum temporary storage"), m_storage);
    limitsLayout->setColumnStretch(1, 1);

    auto* saving     = new QGroupBox(tr("Saving"), this);
    auto* saveLayout = new QGridLayout(saving);
    auto* browse     = new QPushButton(tr("Browse…"), this);

    m_folder->setToolTip(tr("Folder for recordings saved manually or automatically"));
    m_pattern->setToolTip(tr("The file extension is added automatically."));
    m_encoder->setToolTip(tr("Choose the audio format and encoding settings for both temporary and saved recordings."));
    m_tags->setToolTip(tr("Write the title, artist and album to the recording when available."));

    row = 0;
    addField(saveLayout, row, tr("Destination"), m_folder);
    saveLayout->addWidget(browse, row++, 2);
    addField(saveLayout, row++, tr("Filename"), m_pattern, 2);
    saveLayout->addWidget(
        new HintLabel(tr("For example, ‘%1’ creates a folder for each station.").arg(u"%station%/%title%"_s), saving),
        row++, 1, 1, 2);
    addField(saveLayout, row++, tr("Encoder"), m_encoder, 2);
    saveLayout->addWidget(m_tags, row++, 0, 1, 3);
    saveLayout->setColumnStretch(1, 1);

    auto* destinationGroup  = new QGroupBox(tr("Playlist && queue"), this);
    auto* destinationLayout = new QGridLayout(destinationGroup);

    const auto addDestination = [this, destinationGroup](RecordingDestination destination, const QString& text) {
        auto* button = new QRadioButton(text, destinationGroup);
        m_destination->addButton(button, static_cast<int>(destination));
        return button;
    };
    auto* none    = addDestination(RecordingDestination::None, tr("Don’t add to a playlist or the playback queue"));
    auto* named   = addDestination(RecordingDestination::Named, tr("Add to named playlist") + u":"_s);
    auto* current = addDestination(RecordingDestination::Current, tr("Add to current playlist"));
    auto* active  = addDestination(RecordingDestination::Active, tr("Add to active playlist"));
    auto* queue   = addDestination(RecordingDestination::Queue, tr("Add to playback queue"));

    named->setToolTip(tr("Create the playlist if needed and append recordings without switching playlists."));
    current->setToolTip(tr("Use the playlist currently displayed."));
    active->setToolTip(
        tr("Use the currently playing playlist.\nIf there is no active playlist, use the current playlist."));
    queue->setToolTip(tr("Append recordings to the queue without starting playback."));

    m_playlistName->setToolTip(named->toolTip());
    m_playlistName->setEditable(true);
    m_playlistName->setInsertPolicy(QComboBox::NoInsert);
    m_playlistName->setEnabled(false);

    QObject::connect(named, &QRadioButton::toggled, m_playlistName, &QComboBox::setEnabled);

    row = 0;
    destinationLayout->addWidget(none, row++, 0, 1, 2);
    destinationLayout->addWidget(named, row, 0);
    destinationLayout->addWidget(m_playlistName, row++, 1);
    destinationLayout->addWidget(current, row++, 0, 1, 2);
    destinationLayout->addWidget(active, row++, 0, 1, 2);
    destinationLayout->addWidget(queue, row++, 0, 1, 2);
    destinationLayout->setColumnStretch(1, 1);

    row = 0;
    layout->addWidget(modeGroup, row, 0);
    layout->addWidget(limits, row++, 1);
    layout->addWidget(saving, row++, 0, 1, 2);
    layout->addWidget(destinationGroup, row++, 0, 1, 2);
    layout->setColumnStretch(0, 1);
    layout->setColumnStretch(1, 1);
    layout->setRowStretch(row, 1);

    QObject::connect(browse, &QPushButton::clicked, this, [this] {
        if(const auto folder = QFileDialog::getExistingDirectory(this, tr("Recording destination"), m_folder->text());
           !folder.isEmpty()) {
            m_folder->setText(folder);
        }
    });
    QObject::connect(m_encoder, &QPushButton::clicked, this, [this] {
        const auto available = m_registry->availableEncoders();
        if(available.empty()) {
            return;
        }

        EncoderProfileDialog dialog{available, m_info.id.isEmpty() ? available.front() : m_info, true, this};
        if(dialog.exec() == QDialog::Accepted) {
            m_info = dialog.encoderInfo();
            m_encoder->setText(m_info.name);
        }
    });
}

void RecordingPageWidget::load()
{
    using namespace Settings::Gui::Internal;

    display(m_resetPending ? RecordingSettings{} : m_recorder->settings());

    m_playlistName->clear();
    for(const auto* playlist : m_playlists->playlists()) {
        if(!playlist->isAutoPlaylist() && !playlist->isLocked()) {
            m_playlistName->addItem(playlist->name());
        }
    }
    m_playlistName->setCurrentText(m_resetPending ? m_settings->defaultValue<RecordingPlaylistName>().toString()
                                                  : m_settings->value<RecordingPlaylistName>());

    auto* destination
        = m_resetPending ? nullptr : m_destination->button(m_settings->value<RecordingPlaylistDestination>());
    if(!destination) {
        destination = m_destination->button(static_cast<int>(RecordingDestination::None));
    }
    destination->setChecked(true);
}

void RecordingPageWidget::apply()
{
    auto settings           = m_resetPending ? RecordingSettings{} : m_recorder->settings();
    settings.mode           = static_cast<RecordingMode>(m_mode->checkedId());
    settings.keepPartial    = m_partial->isChecked();
    settings.writeTags      = m_tags->isChecked();
    settings.limit          = m_limit->value();
    settings.storageMiB     = m_storage->value();
    settings.minimumSeconds = m_minimum->value();
    settings.maximumMinutes = m_maximum->value();
    settings.folder         = m_folder->text().trimmed();
    settings.pattern        = m_pattern->text().trimmed();
    if(!m_info.id.isEmpty()) {
        settings.encoder = m_info.profile;
    }

    m_settings->set<Settings::Gui::Internal::RecordingPlaylistDestination>(m_destination->checkedId());
    m_settings->set<Settings::Gui::Internal::RecordingPlaylistName>(m_playlistName->currentText().trimmed());
    m_recorder->configure(settings);
    m_resetPending = false;
}

void RecordingPageWidget::reset()
{
    // The dialog calls load() after reset()
    // Defer reconfiguring the recorder until Apply
    m_resetPending = true;
}

QString RecordingPageWidget::validationError() const
{
    if(!QDir::isAbsolutePath(m_folder->text().trimmed()) || m_pattern->text().trimmed().isEmpty()) {
        return tr("Choose an absolute recording destination and enter a filename pattern.");
    }
    if(m_minimum->value() > m_maximum->value() * 60) {
        return tr("The minimum duration exceeds the maximum duration.");
    }
    if(m_destination->checkedId() == static_cast<int>(RecordingDestination::Named)) {
        const auto name = m_playlistName->currentText().trimmed();
        if(name.isEmpty()) {
            return tr("Enter a playlist name.");
        }

        const auto playlists = m_playlists->playlists();
        for(const auto* playlist : playlists) {
            if(playlist->name().compare(name, Qt::CaseInsensitive) == 0
               && (playlist->isAutoPlaylist() || playlist->isLocked())) {
                return tr("Choose a playlist that isn’t locked or automatic.");
            }
        }
    }
    return {};
}

void RecordingPageWidget::display(const RecordingSettings& settings)
{
    m_mode->button(static_cast<int>(settings.mode))->setChecked(true);
    m_partial->setChecked(settings.keepPartial);
    m_tags->setChecked(settings.writeTags);
    m_limit->setValue(settings.limit);
    m_storage->setValue(settings.storageMiB);
    m_minimum->setValue(settings.minimumSeconds);
    m_maximum->setValue(settings.maximumMinutes);
    m_folder->setText(settings.folder);
    m_pattern->setText(settings.pattern);
    m_info = settings.resolveEncoder(*m_registry).value_or(AudioEncoderInfo{});
    m_encoder->setText(m_info.id.isEmpty() ? tr("Select encoder…") : m_info.name);
}

RecordingPage::RecordingPage(Application* core, QObject* parent)
    : SettingsPage{core->settingsManager()->settingsDialog(), parent}
{
    setId(Constants::Page::Recording);
    setName(tr("General"));
    setCategory({tr("Playback"), tr("Recording")});
    setWidgetCreator([core] { return new RecordingPageWidget(core); });
}
} // namespace Fooyin
#include "moc_recordingpage.cpp"
#include "recordingpage.moc"
