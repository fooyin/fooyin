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

#include "rgscanresults.h"

#include "opusreplaygainutils.h"
#include "rgscanresultsmodel.h"

#include <core/internalcoresettings.h>
#include <core/library/musiclibrary.h>
#include <gui/metadatadestinations.h>
#include <gui/widgets/extendabletableview.h>
#include <utils/settings/settingsmanager.h>
#include <utils/stringutils.h>

#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Fooyin::RGScanner {
namespace {
const Track* findOriginalTrack(const TrackList& tracks, const Track& scannedTrack)
{
    const auto it = std::ranges::find_if(
        tracks, [&scannedTrack](const Track& originalTrack) { return originalTrack.sameIdentityAs(scannedTrack); });
    return it != tracks.cend() ? &*it : nullptr;
}

Track mergePerTrackReplayGainWriteData(const Track& scannedTrack, const TrackList& originalTracks)
{
    Track writeTrack{scannedTrack};
    const Track* originalTrack = findOriginalTrack(originalTracks, scannedTrack);
    if(!originalTrack) {
        return writeTrack;
    }

    if(originalTrack->hasAlbumGain()) {
        writeTrack.setRGAlbumGain(originalTrack->rgAlbumGain());
    }

    if(originalTrack->hasAlbumPeak()) {
        writeTrack.setRGAlbumPeak(originalTrack->rgAlbumPeak());
    }

    return writeTrack;
}
} // namespace

Track prepareScanWriteTrack(const Track& scanned, const TrackList& originals, RGScanType type, OpusRGWriteMode mode)
{
    Track track = type == RGScanType::Track ? mergePerTrackReplayGainWriteData(scanned, originals) : scanned;
    track       = prepareOpusRGWriteTrack(track, mode);
    if(scanned.isOpus() && mode == OpusRGWriteMode::LeaveNull && scanned.hasOpusHeaderGain()) {
        track.setOpusHeaderGainQ78(0);
    }
    return track;
}

RGScanResults::RGScanResults(MusicLibrary* library, const AudioLoader& loader, SettingsManager* settings,
                             const TrackList& originalTracks, const TrackList& tracks, const RGScanType scanType,
                             std::chrono::milliseconds timeTaken, QWidget* parent)
    : QDialog{parent}
    , m_library{library}
    , m_resultsView{new ExtendableTableView(this)}
    , m_resultsModel{new RGScanResultsModel(tracks, this)}
    , m_status{new QLabel(tr("Time taken") + ": "_L1 + Utils::msToString(timeTaken, false), this)}
    , m_buttonBox{new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this)}
{
    setWindowTitle(tr("ReplayGain Scan Results"));
    setModal(true);

    m_resultsView->setModel(m_resultsModel);
    m_resultsView->addRowAction()->setVisible(false);
    m_resultsView->removeRowAction()->setVisible(false);
    m_resultsView->addRowButton()->hide();
    m_resultsView->removeRowButton()->hide();
    m_resultsView->setContextMenuPolicy(Qt::NoContextMenu);
    m_resultsView->addCustomTool(m_status);
    m_resultsView->verticalHeader()->hide();
    m_resultsView->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_resultsView->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_resultsView->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_resultsView->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    m_resultsView->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);

    const auto mode = static_cast<OpusRGWriteMode>(settings->value<Settings::Core::Internal::OpusHeaderWriteMode>());

    Gui::MetadataDestinations destinations;
    int skippedOpus{0};
    int unavailable{0};
    for(const auto& track : tracks) {
        const auto destination = loader.metadataEditDestination(track);
        if(destination == MetadataEditDestination::Database && track.isOpus()) {
            ++skippedOpus;
            continue;
        }
        if(destination == MetadataEditDestination::Unavailable || !track.hasTrackGain()) {
            ++unavailable;
            continue;
        }

        destinations.add(destination);
        if(destination == MetadataEditDestination::Database && !track.isDatabaseOnlyMetadata()) {
            // The scan snapshot may predate other edits, including a newer album scan
            std::set fields{u"REPLAYGAIN_TRACK_GAIN"_s, u"REPLAYGAIN_TRACK_PEAK"_s};
            if(scanType != RGScanType::Track) {
                fields.insert({u"REPLAYGAIN_ALBUM_GAIN"_s, u"REPLAYGAIN_ALBUM_PEAK"_s});
            }
            m_writes.push_back({.track = track, .destination = destination, .changedFields = std::move(fields)});
        }
        else {
            m_writes.push_back(
                {.track = prepareScanWriteTrack(track, originalTracks, scanType, mode), .destination = destination});
        }
    }

    auto* applyButton = m_buttonBox->button(QDialogButtonBox::Ok);
    applyButton->setText(tr("&Save ReplayGain"));
    applyButton->setEnabled(!m_writes.empty());
    applyButton->setToolTip(destinations.toolTip());
    if(!m_writes.empty()) {
        auto* destination = new QLabel(tr("Save to: %1").arg(destinations.label()), m_resultsView);
        destination->setToolTip(destinations.toolTip());
        m_resultsView->addCustomTool(destination, Qt::AlignRight);
    }

    QStringList notices;
    if(skippedOpus) {
        notices << tr("%Ln Opus track(s) will be skipped because Opus ReplayGain requires file writes.", nullptr,
                      skippedOpus);
    }
    if(unavailable) {
        notices << tr("ReplayGain could not be calculated or saved for %Ln track(s).", nullptr, unavailable);
    }
    QObject::connect(m_buttonBox, &QDialogButtonBox::accepted, this, &QDialog::accept);
    QObject::connect(m_buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_resultsView);
    if(!notices.empty()) {
        layout->addWidget(new QLabel(notices.join(u'\n'), this));
    }
    layout->addWidget(m_buttonBox);
}

void RGScanResults::accept()
{
    if(m_writes.empty()) {
        return;
    }

    m_status->setText(tr("Saving ReplayGain…"));
    m_buttonBox->button(QDialogButtonBox::Ok)->setEnabled(false);

    auto request = m_library->writeMetadata(std::move(m_writes));
    request.finished.then(this, [this](const WriteResult& result) {
        if(result.failed) {
            QMessageBox::warning(this, windowTitle(),
                                 tr("Failed to save ReplayGain for %Ln track(s).", nullptr, result.failed));
        }
        QDialog::accept();
    });
    QObject::connect(this, &QDialog::rejected, this, request.cancel);
}

QSize RGScanResults::sizeHint() const
{
    QSize size = m_resultsView->sizeHint();
    size.rheight() += 200;
    size.rwidth() += 400;
    return size;
}

QSize RGScanResults::minimumSizeHint() const
{
    return QDialog::minimumSizeHint();
}
} // namespace Fooyin::RGScanner
