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

#include "rgscannerplugin.h"

#include "opusheadergaindialog.h"
#include "opusreplaygainutils.h"
#include "rgscanner.h"
#include "rgscannerdefs.h"
#include "rgscannerpage.h"
#include "rgscanresults.h"

#include <core/internalcoresettings.h>
#include <core/library/musiclibrary.h>
#include <core/metadataoverrides.h>
#include <gui/guiconstants.h>
#include <gui/trackselectioncontroller.h>
#include <gui/widgets/elapsedprogressdialog.h>
#include <utils/actions/actionmanager.h>
#include <utils/async.h>
#include <utils/settings/settingsmanager.h>
#include <utils/utils.h>

#include <QDialog>
#include <QDialogButtonBox>
#include <QFutureWatcher>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QPromise>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <set>

using namespace Qt::StringLiterals;

namespace Fooyin::RGScanner {
namespace {
void startScan(RGScanner* scanner, const TrackList& tracks, RGScanType type,
               std::function<bool(const Track&)> needsScan = {})
{
    switch(type) {
        case RGScanType::Track:
            scanner->calculatePerTrack(tracks);
            break;
        case RGScanType::SingleAlbum:
            scanner->calculateAsAlbum(tracks);
            break;
        case RGScanType::Album:
            scanner->calculateByAlbumTags(tracks, std::move(needsScan));
            break;
    }
}

void writeScanResults(QPromise<ConversionActionWarning>& promise, const AudioLoader& loader, const TrackList& originals,
                      const TrackList& scanned, RGScanType type, OpusRGWriteMode mode)
{
    auto current = static_cast<int>(originals.size());
    for(const auto& track : scanned) {
        if(promise.isCanceled()) {
            break;
        }

        promise.setProgressValueAndText(current++, RGScannerPlugin::tr("Writing tags…") + "\n"_L1 + track.filepath());

        if(!track.metadataWasRead()) {
            promise.addResult(ConversionActionWarning{.outputPath = track.filepath(),
                                                      .message    = RGScannerPlugin::tr("Failed to read tags")});
            continue;
        }
        if(!track.hasTrackGain() || (type != RGScanType::Track && !track.hasAlbumGain())) {
            promise.addResult(
                ConversionActionWarning{.outputPath = track.filepath(), .message = RGScannerPlugin::tr("Scan failed")});
            continue;
        }

        const auto updated = prepareScanWriteTrack(track, originals, type, mode);
        if(!loader.writeTrackMetadata(updated, AudioReader::Metadata)) {
            promise.addResult(ConversionActionWarning{.outputPath = track.filepath(),
                                                      .message    = RGScannerPlugin::tr("Failed to write tags")});
        }
    }
    promise.finish();
}

QFuture<ConversionActionWarning> scanConvertedFiles(const std::shared_ptr<AudioLoader>& loader,
                                                    const std::vector<ConversionOutput>& outputs, RGScanType type,
                                                    OpusRGWriteMode mode, const QString& condition)
{
    const auto promise = std::make_shared<QPromise<ConversionActionWarning>>();
    promise->start();

    TrackList tracks;
    tracks.reserve(outputs.size());

    std::set<QString> requiredPaths;

    bool needsScan{false};
    for(const auto& [track, audioPreserved] : outputs) {
        const bool missing
            = !track.hasEffectiveTrackGain() || (type != RGScanType::Track && !track.hasEffectiveAlbumGain());
        const bool selected = condition == "always"_L1 || (condition == "changed"_L1 && !audioPreserved)
                           || (condition == "missing"_L1 && missing);
        needsScan           = needsScan || selected;
        if(selected || type != RGScanType::Track) {
            tracks.push_back(track);
        }
        if(selected && type == RGScanType::Album && condition != "always"_L1) {
            requiredPaths.insert(track.filepath());
        }
    }
    if(!needsScan) {
        promise->finish();
        return promise->future();
    }

    const int count = static_cast<int>(tracks.size());
    promise->setProgressRange(0, count * 2);

    auto* scanner = new RGScanner(loader);
    auto* watcher = new QFutureWatcher<ConversionActionWarning>(scanner);
    QObject::connect(watcher, &QFutureWatcherBase::canceled, scanner, &RGScanner::close);
    watcher->setFuture(promise->future());

    QObject::connect(
        scanner, &RGScanner::startingCalculation, scanner,
        [promise, current = 0](const QString& path) mutable { promise->setProgressValueAndText(++current, path); });
    QObject::connect(scanner, &RGScanner::calculationFinished, scanner,
                     [scanner, watcher, promise, loader, tracks, type, mode](const TrackList& scanned) {
                         if(promise->isCanceled()) {
                             return;
                         }
                         QObject::disconnect(watcher, nullptr, scanner, nullptr);
                         scanner->close();
                         const auto write = Utils::asyncExec([promise, loader, tracks, type, mode, scanned] {
                             writeScanResults(*promise, *loader, tracks, scanned, type, mode);
                         });
                     });

    startScan(scanner, tracks, type, [paths = std::move(requiredPaths)](const Track& track) {
        return paths.empty() || paths.contains(track.filepath());
    });
    return promise->future();
}
} // namespace

void RGScannerPlugin::initialise(const CorePluginContext& context)
{
    m_audioLoader = context.audioLoader;
    m_library     = context.library;
    m_settings    = context.settingsManager;

    m_settings->createSetting(QString::fromLatin1(SkipExistingSetting), false);
}

void RGScannerPlugin::initialise(const GuiPluginContext& context)
{
    m_actionManager       = context.actionManager;
    m_selectionController = context.trackSelection;

    new RGScannerPage(m_settings, this);
    setupReplayGainMenu();
}

std::vector<ConversionAction> RGScannerPlugin::conversionActions() const
{
    return {{
        .id      = u"rgscanner.scan"_s,
        .name    = tr("ReplayGain"),
        .toolTip = tr("Scan converted files and write ReplayGain tags"),
        .options = {
            {.id=u"mode"_s, .name=tr("Scan mode"), .choices={{.id=u"albums"_s, .name=tr("Scan as albums (by tags)")},
                                           {.id=u"track"_s, .name=tr("Scan per track")},
                                           {.id=u"album"_s, .name=tr("Scan as a single album")}}},
            {.id=u"condition"_s, .name=tr("When to scan"), .choices={{.id=u"always"_s, .name=tr("Always")},
                                                   {.id=u"changed"_s, .name=tr("If audio changed")},
                                                   {.id=u"missing"_s, .name=tr("If missing")}}},
        },
        .run =
            [loader = m_audioLoader, settings = m_settings](const std::vector<ConversionOutput>& outputs,
                                                            const ConversionActionValues& values) {
                const auto& mode = values.at(u"mode"_s);
                const auto type = mode == "track"_L1 ? RGScanType::Track
                                : mode == "album"_L1 ? RGScanType::SingleAlbum
                                                     : RGScanType::Album;
                const auto writeMode
                    = static_cast<OpusRGWriteMode>(settings->value<Settings::Core::Internal::OpusHeaderWriteMode>());
                return scanConvertedFiles(loader, outputs, type, writeMode, values.at(u"condition"_s));
            },
    }};
}

void RGScannerPlugin::calculateReplayGain(RGScanType type)
{
    auto tracksToScan = m_selectionController->selectedTracks();
    if(tracksToScan.empty()) {
        return;
    }

    std::function<bool(const Track&)> needsScan;
    if(m_settings->value(SkipExistingSetting).toBool()) {
        needsScan = [type](const Track& track) {
            return !track.hasEffectiveTrackGain() || !track.hasEffectiveTrackPeak()
                || (type != RGScanType::Track && (!track.hasEffectiveAlbumGain() || !track.hasEffectiveAlbumPeak()));
        };

        if(type == RGScanType::Track) {
            std::erase_if(tracksToScan, std::not_fn(needsScan));
        }
        if(std::ranges::none_of(tracksToScan, needsScan)) {
            QMessageBox::information(Utils::getMainWindow(), tr("ReplayGain"),
                                     tr("All selected tracks already have the requested ReplayGain information."));
            return;
        }
    }

    const auto total = static_cast<int>(tracksToScan.size());
    auto* progress
        = new ElapsedProgressDialog(tr("Scanning tracks…"), tr("Stop"), 0, total + 1, Utils::getMainWindow());
    progress->setAttribute(Qt::WA_DeleteOnClose);
    progress->setValue(0);
    progress->setWindowTitle(tr("ReplayGain Scan Progress"));

    auto* scanner = new RGScanner(m_audioLoader, this);
    QObject::connect(scanner, &RGScanner::calculationFinished, this,
                     [this, scanner, progress, tracksToScan, type](const TrackList& tracks) {
                         const auto finishTime = progress->elapsedTime();
                         scanner->close();
                         progress->deleteLater();

                         auto* rgResults = new RGScanResults(m_library, *m_audioLoader, m_settings, tracksToScan,
                                                             tracks, type, finishTime, Utils::getMainWindow());
                         rgResults->setAttribute(Qt::WA_DeleteOnClose);
                         rgResults->show();
                     });

    QObject::connect(scanner, &RGScanner::startingCalculation, progress, [scanner, progress](const QString& filepath) {
        if(progress->wasCancelled()) {
            scanner->close();
            progress->deleteLater();
            return;
        }
        progress->setValue(progress->value() + 1);
        progress->setText(tr("Current file") + ":\n"_L1 + filepath);
    });

    QObject::connect(scanner, &RGScanner::tracksSkipped, progress, &ElapsedProgressDialog::setValue);
    startScan(scanner, tracksToScan, type, std::move(needsScan));
    progress->startTimer();
}

void RGScannerPlugin::setupReplayGainMenu()
{
    m_selectionController->registerTrackContextSubmenu(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::TrackSelection,
        Constants::Menus::Context::ReplayGain, tr("ReplayGain"), Constants::Menus::Context::TrackFinalSeparator);

    auto* rgTrackAction        = new QAction(tr("Calculate ReplayGain values per-file"), this);
    auto* rgSingleAlbumAction  = new QAction(tr("Calculate ReplayGain values as a single album"), this);
    auto* rgAlbumAction        = new QAction(tr("Calculate ReplayGain values as albums (by tags)"), this);
    auto* opusHeaderGainAction = new QAction(tr("Edit Opus header gain"), this);
    auto* rgRemoveAction       = new QAction(tr("Remove ReplayGain information"), this);
    auto* rgRestoreAction      = new QAction(tr("Restore original ReplayGain information"), this);
    rgTrackAction->setStatusTip(
        tr("Calculate ReplayGain values for selected files, considering each file individually"));
    rgSingleAlbumAction->setStatusTip(
        tr("Calculate ReplayGain values for selected files, considering all files as part of one album"));
    rgAlbumAction->setStatusTip(tr("Calculate ReplayGain values for selected files, dividing into albums by tags"));
    opusHeaderGainAction->setStatusTip(tr("Manipulate the Opus header gain field"));
    rgRemoveAction->setStatusTip(tr("Remove ReplayGain values from the selected tracks"));
    rgRestoreAction->setStatusTip(tr("Discard ReplayGain changes saved in fooyin only"));

    auto* skipExisting = new QAction(tr("Skip tracks/albums with existing ReplayGain information"), this);
    skipExisting->setCheckable(true);
    skipExisting->setChecked(m_settings->value(SkipExistingSetting).toBool());
    m_settings->subscribe(SkipExistingSetting, skipExisting,
                          [skipExisting](const QVariant& value) { skipExisting->setChecked(value.toBool()); });
    QObject::connect(skipExisting, &QAction::triggered, this,
                     [this](bool checked) { m_settings->set(SkipExistingSetting, checked); });

    const auto canWriteInfo = [](const TrackSelection& selection) -> bool {
        return std::ranges::any_of(selection.tracks, [](const Track& track) { return !track.isInArchive(); });
    };
    const auto hasWritableOpus = [](const TrackSelection& selection) -> bool {
        return std::ranges::any_of(selection.tracks, isWritableOpusTrack);
    };

    QObject::connect(rgTrackAction, &QAction::triggered, this, [this] { calculateReplayGain(RGScanType::Track); });
    QObject::connect(rgSingleAlbumAction, &QAction::triggered, this,
                     [this] { calculateReplayGain(RGScanType::SingleAlbum); });
    QObject::connect(rgAlbumAction, &QAction::triggered, this, [this] { calculateReplayGain(RGScanType::Album); });
    QObject::connect(opusHeaderGainAction, &QAction::triggered, this, [this] {
        TrackList tracks;
        for(const Track& track : m_selectionController->selectedTracks()) {
            if(isWritableOpusTrack(track)) {
                tracks.emplace_back(track);
            }
        }

        if(tracks.empty()) {
            return;
        }

        auto* dialog = createOpusHeaderGainDialog(m_audioLoader, m_library, m_settings, tracks, Utils::getMainWindow());
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->show();
    });
    QObject::connect(rgRemoveAction, &QAction::triggered, this, [this] { updateReplayGain(false); });
    QObject::connect(rgRestoreAction, &QAction::triggered, this, [this] { updateReplayGain(true); });

    const auto registerReplayGainAction
        = [this](QAction* action, const Id& id, const auto& updateState, bool hide = false) {
              m_selectionController->registerTrackContextAction(
                  this, TrackContextMenuArea::Track, Constants::Menus::Context::ReplayGain, id, action->text(),
                  [action, updateState, hide](QMenu* menu, const TrackSelection& selection) {
                      if(hide) {
                          action->setVisible(updateState(selection));
                      }
                      else {
                          action->setEnabled(updateState(selection));
                      }
                      menu->addAction(action);
                  });
          };

    registerReplayGainAction(rgTrackAction, "ReplayGain.Scan.Track",
                             [canWriteInfo](const TrackSelection& selection) { return canWriteInfo(selection); });
    registerReplayGainAction(rgSingleAlbumAction, "ReplayGain.Scan.SingleAlbum",
                             [canWriteInfo](const TrackSelection& selection) { return canWriteInfo(selection); });
    registerReplayGainAction(rgAlbumAction, "ReplayGain.Scan.Album", [canWriteInfo](const TrackSelection& selection) {
        return canWriteInfo(selection) && selection.tracks.size() > 1;
    });
    m_selectionController->registerTrackContextAction(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::ReplayGain, "ReplayGain.Scan.SkipExisting",
        skipExisting->text(),
        [skipExisting](QMenu* menu, const TrackSelection&) { Utils::addNonClosingMenuAction(menu, skipExisting); });
    registerReplayGainAction(
        opusHeaderGainAction, "ReplayGain.OpusHeaderGain",
        [hasWritableOpus](const TrackSelection& selection) { return hasWritableOpus(selection); }, true);
    registerReplayGainAction(rgRemoveAction, "ReplayGain.RemoveInfo", [this](const TrackSelection& selection) {
        return std::ranges::any_of(selection.tracks, [this](const Track& track) {
            if(!track.hasRGInfo() && !track.hasOpusHeaderGain()) {
                return false;
            }
            const auto destination = m_audioLoader->metadataEditDestination(track);
            return destination != MetadataEditDestination::Unavailable
                && (destination != MetadataEditDestination::Database || !track.isOpus());
        });
    });
    registerReplayGainAction(
        rgRestoreAction, "ReplayGain.RestoreInfo",
        [](const TrackSelection& selection) {
            return std::ranges::any_of(selection.tracks, MetadataOverrides::hasReplayGain);
        },
        true);
}

void RGScannerPlugin::updateReplayGain(bool restore)
{
    std::vector<MetadataWrite> writes;
    int skippedOpus{0};
    for(auto track : m_selectionController->selectedTracks()) {
        auto destination = m_audioLoader->metadataEditDestination(track);
        if(restore) {
            if(!MetadataOverrides::restoreReplayGain(track)) {
                continue;
            }
            destination = MetadataEditDestination::Database;
        }
        else if(!track.hasRGInfo() && !track.hasOpusHeaderGain()) {
            continue;
        }
        else if(destination == MetadataEditDestination::Database) {
            if(track.isOpus()) {
                ++skippedOpus;
                continue;
            }
            track.clearRGInfo();
        }
        else if(destination != MetadataEditDestination::Unavailable) {
            removeReplayGainInfoFromFile(track);
        }
        else {
            continue;
        }
        writes.push_back({.track = track, .destination = destination});
    }

    if(skippedOpus) {
        QMessageBox::information(Utils::getMainWindow(), tr("ReplayGain"),
                                 tr("%Ln Opus track(s) will be skipped because Opus ReplayGain requires file writes.",
                                    nullptr, skippedOpus));
    }
    if(writes.empty()) {
        return;
    }

    auto* dialog = new QDialog(Utils::getMainWindow());
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("ReplayGain"));
    dialog->setModal(true);

    auto* label = new QLabel(restore ? tr("Restoring ReplayGain…") : tr("Removing ReplayGain…"), dialog);
    label->setAlignment(Qt::AlignCenter);

    auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Cancel, dialog);
    buttonBox->button(QDialogButtonBox::Cancel)->setText(tr("Stop"));
    QObject::connect(buttonBox, &QDialogButtonBox::rejected, dialog, &QDialog::reject);

    auto* layout = new QVBoxLayout(dialog);
    layout->addWidget(label);
    layout->addWidget(buttonBox);

    auto request = m_library->writeMetadata(std::move(writes));
    QObject::connect(dialog, &QDialog::rejected, dialog, request.cancel);
    dialog->show();
    request.finished.then(dialog, [dialog](const WriteResult& result) {
        if(result.failed) {
            QMessageBox::warning(dialog, dialog->windowTitle(),
                                 tr("Failed to update ReplayGain for %n track(s).", nullptr, result.failed));
        }
        dialog->accept();
    });
}
} // namespace Fooyin::RGScanner

#include "moc_rgscannerplugin.cpp"
