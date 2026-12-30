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

#include "burnaudiocddialog.h"

#include "burntrackmodel.h"
#include "burntrackview.h"
#include "cddadrivemanager.h"
#include "drive/cdwriter.h"

#include <core/coresettings.h>
#include <gui/conversion/conversioncontroller.h>
#include <gui/guiconstants.h>
#include <gui/guiutils.h>
#include <gui/trackmimedata.h>
#include <utils/async.h>
#include <utils/stringutils.h>
#include <utils/utils.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

constexpr auto DialogStateGroup = "BurnAudioCdDialog"_L1;

namespace Fooyin::Cdda {
namespace {
bool needsTextReplacement(const CdText& text)
{
    const auto unsupported = [](const CdTextFields& fields) {
        const auto outsideLatin1 = [](QChar c) {
            return c.unicode() > 255;
        };
        return std::ranges::any_of(fields.title, outsideLatin1) || std::ranges::any_of(fields.performer, outsideLatin1);
    };
    return unsupported(text.disc)
        || std::ranges::any_of(text.tracks, [&](const auto& item) { return unsupported(item.second); });
}
} // namespace

BurnAudioCdDialog::BurnAudioCdDialog(std::shared_ptr<CdDriveManager> manager, std::shared_ptr<AudioLoader> loader,
                                     ConversionService* conversion, MusicLibrary* library, QWidget* parent)
    : QDialog{parent}
    , m_manager{std::move(manager)}
    , m_loader{std::move(loader)}
    , m_converter{dynamic_cast<ConversionController*>(conversion)}
    , m_library{library}
    , m_tracks{new BurnTrackModel(this)}
    , m_table{new BurnTrackView(m_tracks, this)}
    , m_trackCount{new QLabel(this)}
    , m_capacity{new QProgressBar(this)}
    , m_scanRow{0}
    , m_stop{std::nostopstate}
    , m_drives{new QComboBox(this)}
    , m_refresh{new QPushButton(tr("Refresh"), this)}
    , m_erase{new QPushButton(tr("Erase CD-RW…"), this)}
    , m_media{new QLabel(this)}
    , m_pause{new QSpinBox(this)}
    , m_writer{new QComboBox(this)}
    , m_speed{new QComboBox(this)}
    , m_replayGain{new QComboBox(this)}
    , m_dsp{new QComboBox(this)}
    , m_cdText{new QCheckBox(tr("Write CD-Text"), this)}
    , m_editText{new QPushButton(tr("Edit CD-Text…"), this)}
    , m_eject{new QCheckBox(tr("Eject after recording"), this)}
    , m_estimate{new QLabel(this)}
    , m_prepare{new QPushButton(tr("Pr&epare disc"), this)}
    , m_simulate{new QPushButton(tr("Si&mulate…"), this)}
    , m_burn{new QPushButton(tr("&Burn disc…"), this)}
    , m_buttons{new QDialogButtonBox(QDialogButtonBox::Close, this)}
    , m_status{new QLabel(this)}
    , m_progress{new QProgressBar(this)}
    , m_preparation{nullptr}
    , m_operation{nullptr}
    , m_capacitySectors{0}
    , m_closeAfterPreparation{false}
    , m_simulating{false}
    , m_hasCdrdao{!QStandardPaths::findExecutable(u"cdrdao"_s).isEmpty()}
{
    setWindowTitle(tr("Burn Audio CD"));
    resize(800, 600);

    m_media->setWordWrap(true);

    m_erase->setAutoDefault(false);
    m_erase->hide();

    m_capacity->setTextVisible(false);

    m_estimate->setTextFormat(Qt::PlainText);
    m_estimate->setWordWrap(true);
    m_estimate->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    if(m_hasCdrdao) {
        m_writer->addItem(u"cdrdao"_s, static_cast<int>(CdWriter::Cdrdao));
    }
#ifdef HAVE_LIBBURN
    m_writer->addItem(u"libburn"_s, static_cast<int>(CdWriter::Libburn));
#endif

    m_writer->setToolTip(tr("Select the writer for recording and erasing. Simulations always use cdrdao."));
    m_speed->addItem(tr("Maximum"), 0);
    m_speed->setToolTip(tr("The drive may adjust the requested write speed."));

    auto* options       = new QHBoxLayout();
    auto* recording     = new QGroupBox(tr("Recording"), this);
    auto* recordingForm = new QFormLayout(recording);
    recordingForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    recordingForm->addRow(tr("&Writer") + u":"_s, m_writer);
    recordingForm->setRowVisible(m_writer, m_writer->count() > 1);
    recordingForm->addRow(tr("Write &speed") + u":"_s, m_speed);

    m_cdText->setToolTip(tr("Write track titles, artists and shared album details using the Latin-1 character set."));

    auto* textOptions = new QHBoxLayout();
    textOptions->addWidget(m_cdText);
    textOptions->addWidget(m_editText);
    textOptions->addStretch();

    recordingForm->addRow(textOptions);
    recordingForm->addRow(m_eject);
    options->addWidget(recording, 1);

    m_pause->setRange(0, 99);
    m_pause->setSuffix(tr(" s"));
    m_pause->setSpecialValueText(tr("None (gapless)"));

    m_replayGain->addItem(tr("None"), static_cast<int>(ConversionReplayGainMode::None));
    m_replayGain->addItem(tr("Track gain"), static_cast<int>(ConversionReplayGainMode::Track));
    m_replayGain->addItem(tr("Album gain"), static_cast<int>(ConversionReplayGainMode::Album));
    m_replayGain->setToolTip(tr("Apply ReplayGain with clipping prevention before DSP processing."));

    m_dsp->addItem(tr("None"));
    if(m_converter) {
        for(const auto& preset : m_converter->dspPresets()) {
            m_dsp->addItem(preset.name, preset.id);
        }
    }
    m_dsp->setToolTip(
        tr("Apply the DSP chain from a saved converter preset to each track. Other preset settings are ignored."));

    auto* audio     = new QGroupBox(tr("Audio"), this);
    auto* audioForm = new QFormLayout(audio);
    audioForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    audioForm->addRow(tr("&Pause between tracks") + u":"_s, m_pause);
    audioForm->addRow(tr("&ReplayGain") + u":"_s, m_replayGain);
    audioForm->addRow(tr("&DSP preset") + u":"_s, m_dsp);
    options->addWidget(audio, 1);

    m_status->setTextFormat(Qt::PlainText);
    m_status->setWordWrap(true);

    m_status->hide();
    m_progress->hide();
    m_simulate->setVisible(m_hasCdrdao);

    m_simulate->setAutoDefault(false);
    m_burn->setAutoDefault(false);

    m_simulate->setToolTip(tr("Simulate recording with cdrdao without writing to the disc."));
    m_prepare->setToolTip(tr("Prepare a temporary audio image without writing to the disc."));

    m_buttons->button(QDialogButtonBox::Close)->setText(tr("&Close"));
    m_buttons->addButton(m_prepare, QDialogButtonBox::ActionRole);
    m_buttons->addButton(m_simulate, QDialogButtonBox::ActionRole);
    m_buttons->addButton(m_burn, QDialogButtonBox::ActionRole);

    auto* footer = new QHBoxLayout();
    footer->addWidget(m_status, 1);
    footer->addWidget(m_buttons);

    auto* layout = new QGridLayout(this);
    layout->setColumnStretch(1, 1);

    int row{0};
    layout->addWidget(new QLabel(tr("Drive") + u":"_s, this), row, 0);
    layout->addWidget(m_drives, row, 1);
    layout->addWidget(m_refresh, row++, 2);
    layout->addWidget(m_media, row, 0, 1, 2);
    layout->addWidget(m_erase, row++, 2);
    layout->setRowStretch(row, 1);
    layout->addWidget(m_table, row++, 0, 1, 3);
    layout->addWidget(m_trackCount, row, 0);
    layout->addWidget(m_estimate, row++, 1, 1, 2);
    layout->addWidget(m_capacity, row++, 0, 1, 3);
    layout->addLayout(options, row++, 0, 1, 3);
    layout->addWidget(m_progress, row++, 0, 1, 3);
    layout->addLayout(footer, row++, 0, 1, 3);

    restoreState();
    setProcessingEnabled(true);

    QObject::connect(m_cdText, &QCheckBox::toggled, this, [this](bool checked) {
        m_editText->setEnabled(checked && m_table->isEnabled() && m_tracks->rowCount({}) > 0);
    });
    QObject::connect(m_editText, &QPushButton::clicked, this, &BurnAudioCdDialog::editCdText);
    QObject::connect(m_simulate, &QPushButton::clicked, this, [this] { burnDisc(true); });
    QObject::connect(m_burn, &QPushButton::clicked, this, [this] { burnDisc(false); });
    QObject::connect(m_prepare, &QPushButton::clicked, this, &BurnAudioCdDialog::prepareImage);
    QObject::connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    QObject::connect(m_erase, &QPushButton::clicked, this, &BurnAudioCdDialog::eraseDisc);
    QObject::connect(m_refresh, &QPushButton::clicked, this, &BurnAudioCdDialog::refreshDrives);
    QObject::connect(m_writer, &QComboBox::activated, this, &BurnAudioCdDialog::inspectDrive);
    QObject::connect(m_drives, &QComboBox::activated, this, [this] {
        if(m_preferredDrive != m_drives->currentData().toString()) {
            m_speed->setCurrentIndex(0);
            m_preferredDrive = m_drives->currentData().toString();
        }
        inspectDrive();
    });

    const auto invalidateImage = [this] {
        m_status->hide();
        m_image.reset();
        updateEstimate();
    };
    QObject::connect(m_pause, &QSpinBox::valueChanged, this, invalidateImage);
    QObject::connect(m_replayGain, &QComboBox::currentIndexChanged, this, invalidateImage);
    QObject::connect(m_dsp, &QComboBox::currentIndexChanged, this, invalidateImage);

    QObject::connect(m_tracks, &BurnTrackModel::rowsInserted, this, invalidateImage);
    QObject::connect(m_tracks, &BurnTrackModel::rowsMoved, this, invalidateImage);
    QObject::connect(m_tracks, &BurnTrackModel::modelReset, this, invalidateImage);
    QObject::connect(m_tracks, &BurnTrackModel::externalDrop, this, &BurnAudioCdDialog::handleDrop);

    QObject::connect(m_library, &MusicLibrary::tracksScanned, this, [this](int id, const TrackList& tracks) {
        if(m_scan && id == m_scan->id && m_scanned.size() <= MaximumTracks) {
            const auto count = std::min(tracks.size(), MaximumTracks + 1 - m_scanned.size());
            m_scanned.insert(m_scanned.end(), tracks.begin(), tracks.begin() + count);
        }
    });
    QObject::connect(m_library, &MusicLibrary::scanFailed, this,
                     [this](int id, ScanRequest::Type, const QString& error) {
                         if(m_scan && id == m_scan->id) {
                             m_scanError = error;
                         }
                     });
    QObject::connect(m_library, &MusicLibrary::scanFinished, this, [this](int id, ScanRequest::Type, bool cancelled) {
        if(!m_scan || id != m_scan->id) {
            return;
        }
        m_scan.reset();
        setProcessingEnabled(true);
        updateEstimate();
        if(!m_scanError.isEmpty()) {
            m_estimate->setText(m_scanError);
            m_scanError.clear();
        }
        else if(!cancelled) {
            insertTracks(m_scanRow, m_scanned);
        }
        m_scanned.clear();
    });

    refreshDrives();
}

BurnAudioCdDialog::~BurnAudioCdDialog()
{
    saveState();

    if(m_scan && m_scan->cancel) {
        const auto cancel = std::move(m_scan->cancel);
        m_scan.reset();
        cancel();
    }

    if(m_operation) {
        m_eraseDecision.reset();
        m_operation->waitForFinished();
    }
    else if(m_preparation) {
        // Decoder and DSP plugins are unloaded after the main window is destroyed
        m_stop.request_stop();
        m_preparation->waitForFinished();
    }
}

bool BurnAudioCdDialog::canAddTracks() const
{
    return m_table->isEnabled() && !findChild<QDialog*>();
}

void BurnAudioCdDialog::addTracks(const TrackList& tracks)
{
    if(canAddTracks()) {
        insertTracks(m_tracks->rowCount({}), tracks);
    }
}

void BurnAudioCdDialog::reject()
{
    if(m_preparation) {
        m_closeAfterPreparation = true;
        cancelPreparation();
        return;
    }
    if(m_operation) {
        if(!m_eraseDecision) {
            cancelWrite();
        }
        return;
    }
    QDialog::reject();
}

void BurnAudioCdDialog::saveState()
{
    FyStateSettings settings;
    Utils::saveState(this, settings, DialogStateGroup);
    settings.beginGroup(DialogStateGroup);
    settings.setValue("HeaderState"_L1, m_table->saveHeaderState());
    settings.setValue("Drive"_L1, m_preferredDrive);
    settings.setValue("Writer"_L1, m_writer->currentData());
    settings.setValue("PauseSeconds"_L1, m_pause->value());
    settings.setValue("ReplayGain"_L1, m_replayGain->currentData());
    settings.setValue("DspPreset"_L1, m_dsp->currentData().toString());
    settings.setValue("WriteCdText"_L1, m_cdText->isChecked());
    settings.setValue("Eject"_L1, m_eject->isChecked());
}

void BurnAudioCdDialog::restoreState()
{
    FyStateSettings settings;
    Utils::restoreState(this, settings, DialogStateGroup);
    settings.beginGroup(DialogStateGroup);
    m_table->restoreHeaderState(settings.value("HeaderState"_L1).toByteArray());
    m_preferredDrive = settings.value("Drive"_L1).toString();
    m_writer->setCurrentIndex(std::max(0, m_writer->findData(settings.value("Writer"_L1).toInt())));
    m_pause->setValue(settings.value("PauseSeconds"_L1).toInt());
    m_replayGain->setCurrentIndex(std::max(0, m_replayGain->findData(settings.value("ReplayGain"_L1).toInt())));
    m_dsp->setCurrentIndex(std::max(0, m_dsp->findData(settings.value("DspPreset"_L1).toString())));
    m_cdText->setChecked(settings.value("WriteCdText"_L1, true).toBool());
    m_eject->setChecked(settings.value("Eject"_L1, false).toBool());
}

void BurnAudioCdDialog::insertTracks(int row, const TrackList& tracks)
{
    if(tracks.empty()) {
        m_estimate->setText(tr("No audio tracks found."));
        return;
    }
    if(std::cmp_greater(tracks.size(), MaximumTracks - m_tracks->rowCount({}))) {
        m_estimate->setText(tr("An audio CD can contain at most %Ln track(s).", nullptr, MaximumTracks));
        return;
    }
    if(std::ranges::any_of(tracks, &Track::isStream)) {
        m_estimate->setText(tr("Live streams cannot be written to an audio CD."));
        return;
    }
    m_tracks->insertTracks(row, tracks);
    m_table->scrollTo(m_tracks->index(row, 0));
}

void BurnAudioCdDialog::handleDrop(int row, const QMimeData* mimeData)
{
    if(!canAddTracks()) {
        return;
    }

    if(const auto tracks = TrackMimeData::tracksFrom(mimeData); tracks && !tracks->empty()) {
        insertTracks(row, *tracks);
    }
    else if(mimeData->hasFormat(QString::fromLatin1(Constants::Mime::TrackIds))) {
        insertTracks(
            row, Gui::tracksFromMimeData(m_library, mimeData->data(QString::fromLatin1(Constants::Mime::TrackIds))));
    }
    else if(mimeData->hasUrls()) {
        const auto urls = mimeData->urls();
        if(!std::ranges::all_of(urls, &QUrl::isLocalFile)) {
            m_estimate->setText(tr("Drop local audio files or tracks from fooyin."));
            return;
        }
        m_scanRow = row;
        m_scan    = m_library->scanFiles(urls);
        if(m_scan->id < 0) {
            m_scan.reset();
            m_estimate->setText(tr("Could not start reading tracks."));
            return;
        }
        setProcessingEnabled(false);
        m_prepare->setEnabled(false);
        m_burn->setEnabled(false);
        m_simulate->setEnabled(false);
        m_estimate->setText(tr("Reading tracks…"));
    }
}

void BurnAudioCdDialog::refreshDrives()
{
    m_drives->setEnabled(false);
    m_writer->setEnabled(false);
    m_speed->setEnabled(false);
    m_refresh->setEnabled(false);

    m_erase->hide();
    m_media->setText(tr("Searching for CD drives…"));
    m_capacitySectors = 0;

    updateEstimate();

    Utils::asyncExec([manager = m_manager] {
        return manager->drives();
    }).then(this, [this](const std::vector<CdDriveInfo>& drives) {
        const auto previousDrive = m_drives->currentData();
        m_drives->clear();
        for(const auto& drive : drives) {
            m_drives->addItem(drive.displayName, drive.id);
        }
        if(drives.empty()) {
            m_media->setText(tr("No CD drives found."));
            m_refresh->setEnabled(true);
            return;
        }
        if(m_preferredDrive.isEmpty()) {
            m_preferredDrive = drives.front().id;
        }
        m_drives->setCurrentIndex(std::max(0, m_drives->findData(m_preferredDrive)));
        if(previousDrive != m_drives->currentData()) {
            m_speed->setCurrentIndex(0);
        }
        inspectDrive();
    });
}

void BurnAudioCdDialog::inspectDrive()
{
    m_drives->setEnabled(false);
    m_writer->setEnabled(false);
    m_speed->setEnabled(false);
    m_refresh->setEnabled(false);

    m_erase->hide();
    m_media->setText(tr("Checking drive and disc…"));
    m_capacitySectors = 0;

    updateEstimate();

    Utils::asyncExec([manager = m_manager, id = m_drives->currentData().toString(),
                      writer = static_cast<CdWriter>(m_writer->currentData().toInt())] {
        return inspectWriterMedia(*manager, id, writer);
    }).then(this, [this](const CdWriterMedia& media) {
        if(!media.driveName.isEmpty()) {
            m_drives->setItemText(m_drives->currentIndex(), media.driveName);
        }

        m_erase->setVisible(media.canErase);
        m_erase->setEnabled(!m_stop.stop_possible() && !m_scan);
        m_writer->setEnabled(true);
        m_drives->setEnabled(true);
        m_refresh->setEnabled(true);

        const int previousSpeed = m_speed->currentData().toInt();
        m_speed->clear();
        m_speed->addItem(tr("Maximum"), 0);
        for(const int speed : media.writeSpeeds) {
            const auto multiplier = std::lround(speed * 1000.0 / (BytesPerSector * SectorsPerSecond));
            m_speed->addItem(u"%1×"_s.arg(multiplier), speed);
        }
        m_speed->setCurrentIndex(std::max(0, m_speed->findData(previousSpeed)));
        m_speed->setEnabled(!media.writeSpeeds.empty());

        m_capacitySectors   = media.capacitySectors;
        const auto capacity = static_cast<uint64_t>(media.capacitySectors) * 1000 / SectorsPerSecond;
        m_media->setText(capacity ? tr("%1 · %2 available").arg(media.status, Utils::msToString(capacity))
                                  : media.status);

        updateEstimate();
    });
}

void BurnAudioCdDialog::updateEstimate()
{
    if(m_stop.stop_possible() || m_scan || m_operation) {
        return;
    }

    const int count = m_tracks->rowCount({});
    m_trackCount->setText(tr("%Ln track(s)", nullptr, count));

    m_pause->setEnabled(count > 1);
    m_editText->setEnabled(count > 0 && m_cdText->isChecked());
    m_prepare->setEnabled(count > 0 && !m_image);
    m_burn->setEnabled(m_image && m_image->totalSectors() <= m_capacitySectors);
    m_simulate->setEnabled(m_burn->isEnabled());

    static constexpr int DefaultCapacity = 80 * 60 * SectorsPerSecond;

    const int capacity    = m_capacitySectors > 0 ? m_capacitySectors : DefaultCapacity;
    const auto capacityMs = static_cast<uint64_t>(capacity) * 1000 / SectorsPerSecond;
    const auto capacityText
        = m_capacitySectors > 0 ? Utils::msToString(capacityMs) : tr("%1 (assumed)").arg(Utils::msToString(capacityMs));

    m_capacity->setRange(0, static_cast<int>(capacityMs));
    m_capacity->setPalette(palette());
    m_capacity->setValue(0);
    m_capacity->setToolTip(tr("Disc capacity: %1").arg(capacityText));

    uint64_t total{0};
    if(m_image) {
        total = static_cast<uint64_t>(m_image->totalSectors()) * 1000 / SectorsPerSecond;
    }
    else {
        for(int row{0}; row < count; ++row) {
            const auto duration = m_tracks->track(row).duration();
            if(!duration) {
                m_estimate->setText(
                    tr("Some tracks have an unknown duration. Prepare the disc to calculate its length."));
                return;
            }
            total += duration;
        }
        if(count > 1) {
            total += static_cast<uint64_t>(count - 1) * m_pause->value() * 1000;
        }
    }

    const bool over = total > capacityMs;
    if(total * 10 >= capacityMs * 9) {
        auto colours = palette();
        colours.setColor(QPalette::Highlight, over ? QColor{0xD3, 0x2F, 0x2F} : QColor{0xE6, 0x98, 0x00});
        m_capacity->setPalette(colours);
    }

    m_capacity->setValue(static_cast<int>(std::min(total, capacityMs)));

    const auto balance  = over
                            ? tr("%1 over capacity").arg(Utils::msToString(((total - capacityMs + 999) / 1000) * 1000))
                            : tr("%1 remaining").arg(Utils::msToString(capacityMs - total));
    const auto duration = m_image ? tr("Disc prepared · %1").arg(Utils::msToString(total))
                                  : tr("Estimated duration: %1").arg(Utils::msToString(total));
    m_estimate->setText(tr("%1 of %2 · %3").arg(duration, capacityText, balance));
}

void BurnAudioCdDialog::setProcessingEnabled(bool enabled)
{
    m_table->setEnabled(enabled);
    m_editText->setEnabled(enabled && m_cdText->isChecked() && m_tracks->rowCount({}) > 0);
    m_erase->setEnabled(enabled);
    m_pause->setEnabled(enabled && m_tracks->rowCount({}) > 1);
    m_replayGain->setEnabled(enabled);
    m_dsp->setEnabled(enabled && m_dsp->count() > 1);
}

void BurnAudioCdDialog::prepareImage()
{
    if(m_preparation) {
        cancelPreparation();
        return;
    }

    CdImageOptions options;
    options.pauseSectors = m_pause->value() * SectorsPerSecond;
    options.replayGain   = static_cast<ConversionReplayGainMode>(m_replayGain->currentData().toInt());

    if(m_dsp->currentIndex() > 0) {
        auto chain = m_converter->createPresetDspChain(m_dsp->currentData().toString());
        if(!chain) {
            m_estimate->setText(chain.error());
            return;
        }
        options.dsp = std::move(*chain);
    }

    m_status->hide();
    m_stop = std::stop_source{};
    setProcessingEnabled(false);

    m_prepare->setText(tr("Ca&ncel preparation"));
    m_prepare->setToolTip({});

    const auto showProgress = [this](int index) {
        if(!m_stop.stop_requested() && index < m_tracks->rowCount({})) {
            m_estimate->setText(tr("Preparing track %1 of %2 — %3")
                                    .arg(index + 1)
                                    .arg(m_tracks->rowCount({}))
                                    .arg(m_tracks->track(index).effectiveTitle()));
        }
    };

    showProgress(0);

    m_preparation = new QFutureWatcher<CdBurnResult>(this);
    QObject::connect(m_preparation, &QFutureWatcher<CdBurnResult>::progressValueChanged, this, showProgress);
    QObject::connect(m_preparation, &QFutureWatcher<CdBurnResult>::finished, this, [this] {
        const auto result = m_preparation->result();
        m_preparation->deleteLater();
        m_preparation = nullptr;
        if(m_closeAfterPreparation) {
            QDialog::reject();
            return;
        }

        const bool cancelled = m_stop.stop_requested();

        m_stop = std::stop_source{std::nostopstate};
        setProcessingEnabled(true);

        m_prepare->setText(tr("Pr&epare disc"));
        m_prepare->setToolTip(tr("Prepare a temporary audio image without writing to the disc."));
        if(!cancelled && !result) {
            m_prepare->setEnabled(true);
            m_estimate->setText(result.error());
            return;
        }
        if(!cancelled) {
            m_image = *result;
            if(!m_image->warnings.isEmpty()) {
                m_status->setText(tr("Disc prepared with audio warnings."));
                m_status->show();
            }
        }

        m_prepare->setEnabled(!m_image);
        updateEstimate();
    });

    m_preparation->setFuture(
        QtConcurrent::run([loader = m_loader, tracks = m_tracks->tracks(), options = std::move(options),
                           token = m_stop.get_token()](QPromise<CdBurnResult>& promise) {
            promise.setProgressRange(0, static_cast<int>(tracks.size()));
            promise.addResult(prepareCdImage(*loader, tracks, options, token,
                                             [&promise](int count) { promise.setProgressValue(count); }));
        }));
}

void BurnAudioCdDialog::cancelPreparation()
{
    m_stop.request_stop();
    m_prepare->setEnabled(false);
    m_estimate->setText(tr("Cancelling…"));
}

void BurnAudioCdDialog::editCdText()
{
    auto* dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Edit CD-Text"));
    dialog->resize(560, 420);

    auto* note = new QLabel(
        tr("Changes apply only to this disc. Characters outside Latin-1 will be replaced with question marks."),
        dialog);
    note->setWordWrap(true);

    auto* table = new QTableWidget(m_tracks->rowCount({}) + 1, 2, dialog);
    table->setHorizontalHeaderLabels({tr("Title"), tr("Artist")});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);

    const auto text = m_tracks->cdText();
    for(int row{0}; row < table->rowCount(); ++row) {
        const auto& fields = row == 0 ? text.disc : text.tracks.at(row);
        table->setVerticalHeaderItem(row, new QTableWidgetItem(row == 0 ? tr("Disc") : QString::number(row)));
        table->setItem(row, 0, new QTableWidgetItem(fields.title));
        table->setItem(row, 1, new QTableWidgetItem(fields.performer));
    }

    auto* buttons   = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    auto* normalise = buttons->addButton(tr("Normalise to Latin-1"), QDialogButtonBox::ActionRole);
    normalise->setAutoDefault(false);
    normalise->setToolTip(
        tr("Convert all titles and artists to Latin-1 and replace unsupported characters with question marks."));
    QObject::connect(normalise, &QPushButton::clicked, table, [table] {
        for(int row{0}; row < table->rowCount(); ++row) {
            for(int column{0}; column < table->columnCount(); ++column) {
                auto* item = table->item(row, column);
                item->setText(Utils::normaliseToLatin1(item->text().simplified()));
            }
        }
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    QObject::connect(dialog, &QDialog::accepted, this, [this, table] {
        CdText edited;
        for(int row{0}; row < table->rowCount(); ++row) {
            auto& fields     = row == 0 ? edited.disc : edited.tracks[row];
            fields.title     = table->item(row, 0)->text().simplified();
            fields.performer = table->item(row, 1)->text().simplified();
        }
        m_tracks->setCdText(edited);
    });

    auto* layout = new QVBoxLayout(dialog);
    layout->addWidget(note);
    layout->addWidget(table);
    layout->addWidget(buttons);

    dialog->open();
}

void BurnAudioCdDialog::eraseDisc()
{
    m_eraseDecision.emplace();
    m_eraseDecision->start();
    beginDriveOperation();
    m_operation->setFuture(
        QtConcurrent::run([this, manager = m_manager, id = m_drives->currentData().toString(),
                           writer   = static_cast<CdWriter>(m_writer->currentData().toInt()),
                           decision = m_eraseDecision->future()](QPromise<QString>& promise) mutable {
            promise.setProgressRange(0, 100);
            const auto confirm = [&] {
                if(!QMetaObject::invokeMethod(this, &BurnAudioCdDialog::confirmErase, Qt::QueuedConnection)) {
                    return CdEraseMode::Cancel;
                }
                decision.waitForFinished();
                return decision.isCanceled() ? CdEraseMode::Cancel : decision.result();
            };
            promise.addResult(eraseCdRw(*manager, id, writer, confirm, [&promise](int percent, const QString& status) {
                promise.setProgressValueAndText(percent, status);
            }));
        }));
}

void BurnAudioCdDialog::confirmErase()
{
    auto* prompt = new QMessageBox(
        QMessageBox::Warning, tr("Erase CD-RW"),
        tr("Erase the CD-RW in ‘%1’ (%2)?").arg(m_drives->currentText(), m_drives->currentData().toString()),
        QMessageBox::Cancel, this);
    prompt->setAttribute(Qt::WA_DeleteOnClose);
    prompt->setTextFormat(Qt::PlainText);
    prompt->setInformativeText(
        tr("All tracks and files on this disc will be lost. Once erasing starts, it cannot be cancelled."));

    auto* quick = new QCheckBox(tr("Quick erase"), prompt);
    quick->setChecked(true);
    quick->setToolTip(
        tr("A quick erase clears the disc headers. A full erase clears the entire disc and takes longer."));
    prompt->setCheckBox(quick);

    const auto* erase = prompt->addButton(tr("Erase disc"), QMessageBox::DestructiveRole);
    prompt->setDefaultButton(QMessageBox::Cancel);

    QObject::connect(prompt, &QDialog::finished, this, [this, prompt, erase, quick] {
        auto choice = CdEraseMode::Cancel;
        if(prompt->clickedButton() == erase) {
            choice = quick->isChecked() ? CdEraseMode::Quick : CdEraseMode::Full;
            m_status->setText(tr("Erasing CD-RW…"));
        }
        m_eraseDecision->addResult(choice);
        m_eraseDecision->finish();
    });

    prompt->open();
}

void BurnAudioCdDialog::burnDisc(bool simulate)
{
    if(m_operation) {
        cancelWrite();
        return;
    }

    if(!m_image || m_image->totalSectors() > m_capacitySectors) {
        return;
    }

    CdWriteOptions settings;
    settings.writer   = static_cast<CdWriter>(m_writer->currentData().toInt());
    settings.simulate = simulate;
    settings.speed    = m_speed->currentData().toInt();
    settings.eject    = m_eject->isChecked();
    if(m_cdText->isChecked()) {
        settings.text = m_tracks->cdText();
    }

    const auto driveId = m_drives->currentData().toString();
    const auto question
        = simulate ? tr("Simulate recording using ‘%1’?") : tr("Write the prepared audio CD using ‘%1’?");

    QMessageBox confirm{QMessageBox::Question, simulate ? tr("Simulate recording") : tr("Burn Audio CD"),
                        question.arg(m_drives->currentText()), QMessageBox::Cancel, this};
    confirm.setTextFormat(Qt::PlainText);

    QString details
        = simulate
            ? tr("cdrdao will test recording on %1 without writing to the disc. The disc will stay in the drive.")
                  .arg(driveId)
            : tr("%1 will write and finalise the disc on %2. You won’t be able to add more tracks.")
                  .arg(m_writer->currentText(), driveId);
#ifdef Q_OS_WIN
    // QProcess::terminate() posts WM_CLOSE, which the cdrdao console process can't handle
    const bool canCancel = !simulate && settings.writer == CdWriter::Libburn;
    if(!canCancel) {
        details += u"\n\n"_s + tr("On Windows, cdrdao cannot be cancelled once it starts.");
    }
#endif
    if(needsTextReplacement(settings.text)) {
        details += u"\n\n"_s + tr("CD-Text will replace characters outside Latin-1 with question marks.");
    }
    if(!m_image->warnings.isEmpty()) {
        confirm.setIcon(QMessageBox::Warning);
        details += u"\n\n"_s + tr("The decoder reported audio warnings. Review the details before continuing.");
        confirm.setDetailedText(m_image->warnings.join(u"\n\n"_s));
    }
    confirm.setInformativeText(details);

    const auto* burn = confirm.addButton(simulate ? tr("Simulate") : tr("Burn disc"), QMessageBox::AcceptRole);
    confirm.setDefaultButton(QMessageBox::Cancel);
    confirm.exec();
    if(confirm.clickedButton() != burn) {
        return;
    }

    m_simulating = simulate;
    m_stop       = std::stop_source{};

    beginDriveOperation();
#ifdef Q_OS_WIN
    m_burn->setEnabled(canCancel);
#endif
    m_operation->setFuture(
        QtConcurrent::run([manager = m_manager, driveId, image = m_image, settings = std::move(settings),
                           token = m_stop.get_token()](QPromise<QString>& promise) {
            promise.setProgressRange(0, 100);
            promise.addResult(writeAudioCd(
                *manager, driveId, *image, settings, token,
                [&promise](int percent, const QString& status) { promise.setProgressValueAndText(percent, status); }));
        }));
}

void BurnAudioCdDialog::beginDriveOperation()
{
    m_drives->setEnabled(false);
    m_writer->setEnabled(false);
    m_speed->setEnabled(false);
    m_refresh->setEnabled(false);
    setProcessingEnabled(false);
    m_cdText->setEnabled(false);
    m_editText->setEnabled(false);
    m_eject->setEnabled(false);

    m_prepare->hide();
    m_simulate->hide();
    m_buttons->button(QDialogButtonBox::Close)->hide();
    m_burn->setVisible(!m_eraseDecision);

    m_burn->setText(m_simulating ? tr("Ca&ncel simulation") : tr("Ca&ncel recording…"));
    m_status->setText(m_simulating ? tr("Starting cdrdao…") : tr("Checking drive and disc…"));
    m_status->show();
    m_progress->setRange(0, m_eraseDecision ? 0 : 100);
    m_progress->setValue(0);
    m_progress->show();

    m_operation = new QFutureWatcher<QString>(this);
    QObject::connect(m_operation, &QFutureWatcher<QString>::progressValueChanged, this, [this](int value) {
        if(value > 0) {
            m_progress->setMaximum(100);
        }
        m_progress->setValue(value);
        if(value == 100) {
            m_burn->setEnabled(false);
        }
    });
    QObject::connect(m_operation, &QFutureWatcher<QString>::progressTextChanged, this, [this](const QString& text) {
        if(!m_stop.stop_requested()) {
            m_status->setText(text);
        }
    });
    QObject::connect(m_operation, &QFutureWatcher<QString>::finished, this, &BurnAudioCdDialog::finishDriveOperation);
}

void BurnAudioCdDialog::cancelWrite()
{
    if(!m_burn->isEnabled()) {
        return;
    }

    if(m_simulating) {
        m_stop.request_stop();
        m_burn->setEnabled(false);
        m_status->setText(tr("Cancelling simulation…"));
        return;
    }

    QMessageBox confirm{QMessageBox::Warning, tr("Cancel recording"),
                        tr("Cancelling recording may leave the disc unusable."), QMessageBox::NoButton, this};
    auto* keep         = confirm.addButton(tr("Continue recording"), QMessageBox::RejectRole);
    const auto* cancel = confirm.addButton(tr("Cancel recording"), QMessageBox::DestructiveRole);
    confirm.setDefaultButton(keep);
    QObject::connect(m_operation, &QFutureWatcher<QString>::finished, &confirm, &QDialog::reject);
    confirm.exec();
    if(confirm.clickedButton() == cancel && m_operation && m_burn->isEnabled()) {
        m_stop.request_stop();
        m_burn->setEnabled(false);
        m_status->setText(tr("Waiting for the drive to stop…"));
    }
}

void BurnAudioCdDialog::finishDriveOperation()
{
    const auto error = m_operation->result();

    m_operation->deleteLater();
    m_operation = nullptr;
    m_stop      = std::stop_source{std::nostopstate};
    m_progress->hide();
    m_cdText->setEnabled(true);
    m_editText->setEnabled(m_cdText->isChecked());
    m_eject->setEnabled(true);
    m_burn->hide();
    m_prepare->show();
    m_simulate->setVisible(m_hasCdrdao);
    m_buttons->button(QDialogButtonBox::Close)->show();

    setProcessingEnabled(true);
    m_burn->setText(tr("&Burn disc…"));
    m_burn->show();

    auto success = m_eraseDecision ? tr("CD-RW erased successfully.") : tr("Audio CD written successfully.");
    if(m_simulating) {
        success      = tr("Simulation completed successfully.");
        m_simulating = false;
    }
    m_eraseDecision.reset();
    m_status->setText(error.isEmpty() ? success : error);
    refreshDrives();
}
} // namespace Fooyin::Cdda
