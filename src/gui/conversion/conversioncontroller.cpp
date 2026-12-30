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

#include "conversioncontroller.h"

#include "convertersettingsstore.h"
#include "convertersetupdialog.h"

#include <core/engine/audioloader.h>
#include <core/engine/conversion/conversionprocessing.h>
#include <core/engine/conversion/conversionrunner.h>
#include <core/engine/dsp/dspchain.h>
#include <core/library/libraryscanutils.h>
#include <gui/widgets/elapsedprogressdialog.h>
#include <utils/async.h>

#include <QAbstractButton>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLoggingCategory>
#include <QMessageBox>
#include <QTableWidget>
#include <QVBoxLayout>

#include <atomic>
#include <chrono>
#include <future>
#include <set>

Q_LOGGING_CATEGORY(CONV_CTRL, "fy.conversioncontroller")

using namespace std::chrono_literals;
using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
struct ConversionCounts
{
    int succeeded{0};
    int skipped{0};
    int failed{0};
    int cancelled{0};
};

QString conversionStatus(ConversionResultStatus status, bool verifyOutput)
{
    switch(status) {
        case ConversionResultStatus::Succeeded:
            return verifyOutput ? ConversionController::tr("Converted and verified")
                                : ConversionController::tr("Converted");
        case ConversionResultStatus::Skipped:
            return ConversionController::tr("Skipped");
        case ConversionResultStatus::Failed:
            return ConversionController::tr("Failed");
        case ConversionResultStatus::Cancelled:
            return ConversionController::tr("Cancelled");
    }
    return {};
}

QString conversionName(const Track& track)
{
    return !track.effectiveTitle().isEmpty() ? track.effectiveTitle() : QFileInfo{track.filepath()}.fileName();
}

ConversionCounts conversionCounts(const std::vector<ConversionTrackResult>& results)
{
    ConversionCounts counts;
    for(const auto& result : results) {
        switch(result.status) {
            case ConversionResultStatus::Succeeded:
                ++counts.succeeded;
                break;
            case ConversionResultStatus::Skipped:
                ++counts.skipped;
                break;
            case ConversionResultStatus::Failed:
                ++counts.failed;
                break;
            case ConversionResultStatus::Cancelled:
                ++counts.cancelled;
                break;
        }
    }
    return counts;
}

void showConversionResults(QWidget* parent, const std::vector<ConversionTrackResult>& results,
                           const ConversionCounts& counts, bool showDetails, bool verifyOutput)
{
    auto* dialog = new QDialog(parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(ConversionController::tr("Audio Conversion Results"));
    dialog->resize(900, 440);

    auto* table = new QTableWidget(static_cast<int>(results.size()), showDetails ? 4 : 3, dialog);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->setVisible(false);

    QStringList headers{ConversionController::tr("Name"), ConversionController::tr("Status"),
                        ConversionController::tr("Output")};
    if(showDetails) {
        headers.push_back(ConversionController::tr("Details"));
    }
    table->setHorizontalHeaderLabels(headers);

    for(int row{0}; std::cmp_less(row, results.size()); ++row) {
        const auto& result  = results.at(row);
        QStringList details = result.warnings;
        if(!result.error.isEmpty()) {
            details.push_front(result.error);
        }

        auto* nameItem = new QTableWidgetItem(conversionName(result.sourceTrack));
        nameItem->setToolTip(result.sourceTrack.prettyFilepath());
        table->setItem(row, 0, nameItem);
        table->setItem(row, 1, new QTableWidgetItem(conversionStatus(result.status, verifyOutput)));

        auto* outputItem = new QTableWidgetItem(QDir::toNativeSeparators(result.outputPath));
        outputItem->setToolTip(QDir::toNativeSeparators(result.outputPath));
        table->setItem(row, 2, outputItem);

        if(showDetails) {
            auto* detailsItem = new QTableWidgetItem(details.join(u"; "_s));
            detailsItem->setToolTip(details.join(u'\n'));
            table->setItem(row, 3, detailsItem);
        }
    }

    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    if(showDetails) {
        table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    }

    auto* summary = new QLabel(ConversionController::tr("Converted: %1 | Skipped: %2 | Failed: %3 | Cancelled: %4")
                                   .arg(counts.succeeded)
                                   .arg(counts.skipped)
                                   .arg(counts.failed)
                                   .arg(counts.cancelled),
                               dialog);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);

    auto* footer = new QHBoxLayout();
    footer->addWidget(summary, 1);
    footer->addWidget(buttons);

    auto* layout = new QVBoxLayout(dialog);
    layout->addWidget(table);
    layout->addLayout(footer);

    dialog->show();
}

struct SelectedAction
{
    ConversionAction action;
    ConversionActionValues values;
};

class ConversionSession : public QObject
{
    Q_OBJECT

public:
    ConversionSession(std::shared_ptr<AudioLoader> audioLoader, AudioEncoderRegistry* encoderRegistry,
                      DspRegistry* dspRegistry, ConversionController::StartOptions options,
                      const std::vector<ConversionAction>& actions, QWidget* parentWindow, QObject* parent);

    void start();

private:
    void conversionFinished();
    void runNextAction();
    void runAction(const SelectedAction& selected, const std::vector<ConversionOutput>& outputs);
    void warn(const QString& message, const QString& path = {});
    void finish(const TrackList& tracks);

    std::shared_ptr<AudioLoader> m_audioLoader;
    AudioEncoderRegistry* m_encoderRegistry;
    DspRegistry* m_dspRegistry;

    ConversionJob m_job;
    QString m_askFolder;
    bool m_showReport{true};
    bool m_showOutputFiles{false};
    bool m_writeCueSheet{true};
    bool m_embedCueSheet{false};
    bool m_transferReplayGain{true};
    QJsonObject m_unavailableActions;
    std::vector<SelectedAction> m_actions;
    std::vector<ConversionTrackResult> m_results;
    std::vector<std::pair<QString, bool>> m_outputPaths;
    size_t m_nextAction{0};
    std::shared_ptr<ConversionInputObserver> m_sourceObserver;
    std::function<void(const std::vector<ConversionTrackResult>&)> m_completion;
    QWidget* m_parentWindow;
    std::shared_ptr<std::atomic_bool> m_cancelled;
    ElapsedProgressDialog* m_progress;
    QFutureWatcher<std::vector<ConversionTrackResult>>* m_watcher;

Q_SIGNALS:
    void convertedFilesReady(const Fooyin::TrackList& tracks);
};

ConversionSession::ConversionSession(std::shared_ptr<AudioLoader> audioLoader, AudioEncoderRegistry* encoderRegistry,
                                     DspRegistry* dspRegistry, ConversionController::StartOptions options,
                                     const std::vector<ConversionAction>& actions, QWidget* parentWindow,
                                     QObject* parent)
    : QObject{parent}
    , m_audioLoader{std::move(audioLoader)}
    , m_encoderRegistry{encoderRegistry}
    , m_dspRegistry{dspRegistry}
    , m_job{std::move(options.job)}
    , m_askFolder{std::move(options.askFolder)}
    , m_showReport{options.showReport}
    , m_showOutputFiles{options.showOutputFiles}
    , m_writeCueSheet{options.writeCueSheet}
    , m_embedCueSheet{options.embedCueSheet}
    , m_transferReplayGain{options.transferReplayGain}
    , m_unavailableActions{std::move(options.actions)}
    , m_sourceObserver{std::move(options.sourceObserver)}
    , m_completion{std::move(options.completion)}
    , m_parentWindow{parentWindow}
    , m_cancelled{std::make_shared<std::atomic_bool>(false)}
    , m_progress{new ElapsedProgressDialog(tr("Preparing conversion…"), tr("Cancel"), 0, 100, parentWindow)}
    , m_watcher{new QFutureWatcher<std::vector<ConversionTrackResult>>(this)}
{
    for(const auto& action : actions) {
        const auto saved = m_unavailableActions.value(action.id);
        if(!saved.isObject()) {
            continue;
        }

        const auto settings = saved.toObject();

        ConversionActionValues values;
        for(const auto& option : action.options) {
            const auto id
                = settings.contains(option.id) ? settings.value(option.id).toString() : option.choices.front().id;
            if(std::ranges::find(option.choices, id, &ConversionActionChoice::id) == option.choices.end()) {
                break;
            }
            values.emplace(option.id, id);
        }
        if(values.size() == action.options.size()) {
            m_actions.emplace_back(action, std::move(values));
            m_unavailableActions.remove(action.id);
        }
    }

    m_progress->setAttribute(Qt::WA_DeleteOnClose, false);
    m_progress->setWindowTitle(tr("Audio Conversion"));
    m_progress->setModal(false);
    m_progress->setMinimumDuration(250ms);
    m_progress->startTimer();
    m_progress->setValue(0);

    QObject::connect(m_progress, &ElapsedProgressDialog::cancelled, m_progress,
                     [cancelled = m_cancelled] { cancelled->store(true, std::memory_order_release); });
    QObject::connect(m_progress, &QDialog::rejected, m_progress,
                     [cancelled = m_cancelled] { cancelled->store(true, std::memory_order_release); });
    QObject::connect(m_watcher, &QFutureWatcherBase::finished, this, &ConversionSession::conversionFinished);
}

void ConversionSession::start()
{
    const auto future = Utils::asyncExec([audioLoader = m_audioLoader, encoderRegistry = m_encoderRegistry,
                                          dspRegistry = m_dspRegistry, job = m_job, askFolder = m_askFolder,
                                          cancelled = m_cancelled, progress = m_progress, session = this,
                                          sourceObserver = m_sourceObserver, writeCueSheet = m_writeCueSheet,
                                          embedCueSheet = m_embedCueSheet, transferReplayGain = m_transferReplayGain,
                                          maxParallelConversions = ConverterSettings::maxParallelConversions()] {
        ConversionRunner::Request request;
        request.audioLoader     = audioLoader.get();
        request.encoderRegistry = encoderRegistry;
        request.dspRegistry     = dspRegistry;
        request.job             = job;
        request.sourceObserver  = sourceObserver;
        request.askFolder       = askFolder;
        request.cancelCallback  = [cancelled] {
            return cancelled->load(std::memory_order_acquire);
        };
        request.maxParallelConversions = maxParallelConversions;
        request.progressCallback = [progress, fractions = std::vector<double>(job.tracks.size()), totalProgress = 0.0,
                                    finishedCount = size_t{0}, lastUpdate = std::chrono::steady_clock::now() - 100ms](
                                       const ConversionProgress& current) mutable {
            const int i{current.trackIndex};
            if(std::cmp_greater_equal(i, fractions.size())) {
                return;
            }

            const double fraction = current.sourceDurationMs > 0 ? static_cast<double>(current.sourcePositionMs)
                                                                       / static_cast<double>(current.sourceDurationMs)
                                                                 : 0.0;
            if(current.finished && fractions[i] < 1.0) {
                ++finishedCount;
            }

            const double next = std::max(fractions[i], current.finished ? 1.0 : std::clamp(fraction, 0.0, 0.99));
            totalProgress += next - fractions[i];
            fractions[i] = next;

            const bool allFinished = finishedCount == fractions.size();
            const auto now         = std::chrono::steady_clock::now();
            if(!allFinished && now - lastUpdate < 100ms) {
                return;
            }

            lastUpdate = now;
            const auto percentage
                = std::min(99, static_cast<int>(totalProgress / static_cast<double>(fractions.size()) * 100.0));
            const QString text = allFinished
                                   ? tr("Finalising…")
                                   : tr("Converting files (%1 of %2 finished)").arg(finishedCount).arg(fractions.size())
                                         + "\n"_L1 + tr("Current file") + ":\n"_L1 + current.sourcePath;
            QMetaObject::invokeMethod(
                progress,
                [progress, percentage, text] {
                    progress->setText(text);
                    progress->setValue(percentage);
                },
                Qt::QueuedConnection);
        };
        request.existingFileCallback = [cancelled, progress, session](const QString& path) {
            if(cancelled->load(std::memory_order_acquire)) {
                return ExistingFileMode::Ask;
            }

            const auto promise  = std::make_shared<std::promise<ExistingFileMode>>();
            auto decisionFuture = promise->get_future();
            const bool invoked  = QMetaObject::invokeMethod(
                session,
                [cancelled, progress, path, promise, session] {
                    if(cancelled->load(std::memory_order_acquire)) {
                        promise->set_value(ExistingFileMode::Ask);
                        return;
                    }

                    progress->show();

                    auto* prompt = new QMessageBox{QMessageBox::Question, tr("File already exists"),
                                                   tr("The file already exists:\n%1").arg(path),
                                                   QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, progress};
                    prompt->setAttribute(Qt::WA_DeleteOnClose);
                    prompt->setModal(false);
                    prompt->button(QMessageBox::Yes)->setText(tr("Overwrite"));
                    prompt->button(QMessageBox::No)->setText(tr("Skip"));

                    QObject::connect(prompt, &QDialog::finished, session, [cancelled, promise](int result) {
                        if(result == QMessageBox::Yes) {
                            promise->set_value(ExistingFileMode::Overwrite);
                        }
                        else if(result == QMessageBox::No) {
                            promise->set_value(ExistingFileMode::Skip);
                        }
                        else {
                            cancelled->store(true, std::memory_order_release);
                            promise->set_value(ExistingFileMode::Ask);
                        }
                    });

                    prompt->open();
                    prompt->raise();
                    prompt->activateWindow();
                },
                Qt::QueuedConnection);
            return invoked ? decisionFuture.get() : ExistingFileMode::Ask;
        };
        return ConversionRunner::run(request, writeCueSheet, embedCueSheet, transferReplayGain);
    });

    m_watcher->setFuture(future);
}

void ConversionSession::conversionFinished()
{
    m_results = m_watcher->future().takeResult();
    if(!m_showOutputFiles && m_actions.empty() && m_unavailableActions.isEmpty()) {
        finish({});
        return;
    }

    std::set<QString> seen;
    for(const auto& result : m_results) {
        if(result.status == ConversionResultStatus::Succeeded && !result.outputPath.isEmpty()) {
            const auto path = QDir::cleanPath(QFileInfo{result.outputPath}.absoluteFilePath());
            if(seen.insert(path).second) {
                m_outputPaths.emplace_back(path, result.audioPreserved);
            }
        }
    }

    const auto unavailable = m_unavailableActions.keys();
    for(const auto& id : unavailable) {
        warn(tr("Conversion action ‘%1’ or one of its selected options is unavailable").arg(id));
    }

    runNextAction();
}

void ConversionSession::runNextAction()
{
    const bool done = m_cancelled->load() || m_nextAction == m_actions.size();
    if(m_outputPaths.empty() || (done && !m_showOutputFiles)) {
        finish({});
        return;
    }

    // Each action may change the tags used by the next action or the output playlist
    m_progress->setBusy(true);
    m_progress->setText(tr("Reading converted files…"));
    Utils::asyncExec([loader = m_audioLoader, paths = m_outputPaths] {
        std::vector<ConversionOutput> outputs;
        outputs.reserve(paths.size());
        for(const auto& [path, preserved] : paths) {
            Track track{path};
            if(!loader->readTrackMetadata(track)) {
                qCWarning(CONV_CTRL) << "Failed to read metadata of file:" << path;
            }
            readFileProperties(track);
            outputs.push_back({.track = track, .audioPreserved = preserved});
        }
        return outputs;
    }).then(this, [this, done](std::vector<ConversionOutput> outputs) {
        if(done || m_cancelled->load()) {
            TrackList tracks;
            tracks.reserve(outputs.size());
            for(auto& output : outputs) {
                tracks.push_back(std::move(output.track));
            }
            finish(tracks);
            return;
        }
        runAction(m_actions[m_nextAction++], outputs);
    });
}

void ConversionSession::runAction(const SelectedAction& selected, const std::vector<ConversionOutput>& outputs)
{
    const auto& action = selected.action;
    m_progress->setText(action.name);

    auto* watcher = new QFutureWatcher<ConversionActionWarning>(this);

    QObject::connect(m_progress, &ElapsedProgressDialog::cancelled, watcher, &QFutureWatcherBase::cancel);
    QObject::connect(m_progress, &QDialog::rejected, watcher, &QFutureWatcherBase::cancel);
    QObject::connect(watcher, &QFutureWatcherBase::progressValueChanged, this, [this, watcher](int value) {
        if(const int maximum = watcher->progressMaximum(); maximum > 0) {
            m_progress->setValue(std::min(99, static_cast<int>(100.0 * value / maximum)));
        }
    });
    QObject::connect(watcher, &QFutureWatcherBase::progressTextChanged, this,
                     [this, name = action.name](const QString& text) { m_progress->setText(name + "\n"_L1 + text); });
    QObject::connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, name = action.name] {
        if(watcher->isCanceled()) {
            warn(tr("‘%1’ was cancelled").arg(name));
        }
        else {
            const auto warnings = watcher->future().results();
            for(const auto& warning : warnings) {
                warn(name + ": "_L1 + warning.message, warning.outputPath);
            }
        }
        watcher->deleteLater();
        runNextAction();
    });

    watcher->setFuture(action.run(outputs, selected.values));
}

void ConversionSession::warn(const QString& message, const QString& path)
{
    for(auto& result : m_results) {
        if(result.status == ConversionResultStatus::Succeeded
           && (path.isEmpty() || QFileInfo{result.outputPath}.absoluteFilePath() == path)) {
            result.warnings.append(message);
        }
    }
}

void ConversionSession::finish(const TrackList& tracks)
{
    const auto& results{m_results};
    m_progress->setValue(100);
    const ConversionCounts counts = conversionCounts(results);

    bool hasDetails{false};
    for(const ConversionTrackResult& result : results) {
        hasDetails = hasDetails || !result.error.isEmpty() || !result.warnings.empty();
    }

    if(m_showReport || counts.failed > 0 || counts.cancelled > 0 || hasDetails) {
        m_progress->hide();
        showConversionResults(m_parentWindow, results, counts, hasDetails, m_job.preset.other.verifyOutput);
    }

    if(m_showOutputFiles && !tracks.empty()) {
        Q_EMIT convertedFilesReady(tracks);
    }

    if(m_completion) {
        m_completion(results);
    }

    m_progress->deleteLater();
    deleteLater();
}
} // namespace

ConversionController::ConversionController(std::shared_ptr<AudioLoader> audioLoader,
                                           AudioEncoderRegistry* encoderRegistry, DspRegistry* dspRegistry,
                                           DspChainStore* dspChainStore, DspSettingsRegistry* dspSettingsRegistry,
                                           SettingsManager* settings, QWidget* parentWindow, QObject* parent)
    : QObject{parent}
    , m_audioLoader{std::move(audioLoader)}
    , m_encoderRegistry{encoderRegistry}
    , m_dspRegistry{dspRegistry}
    , m_dspChainStore{dspChainStore}
    , m_dspSettingsRegistry{dspSettingsRegistry}
    , m_settings{settings}
    , m_parentWindow{parentWindow}
{ }

void ConversionController::registerAction(ConversionAction action)
{
    std::set<QString> ids;
    for(const auto& option : action.options) {
        if(option.id.isEmpty() || option.choices.empty() || !ids.insert(option.id).second) {
            return;
        }

        std::set<QString> choices;
        for(const auto& choice : option.choices) {
            if(choice.id.isEmpty() || !choices.insert(choice.id).second) {
                return;
            }
        }
    }

    if(!action.id.isEmpty() && action.run
       && std::ranges::find(m_actions, action.id, &ConversionAction::id) == m_actions.end()) {
        m_actions.push_back(std::move(action));
    }
}

void ConversionController::showSetup(const TrackList& tracks)
{
    showSetup(tracks, {}, {}, {});
}

void ConversionController::showSetup(const TrackList& tracks, const QString& suggestedFilenamePattern,
                                     std::shared_ptr<ConversionInputObserver> sourceObserver,
                                     std::function<void(const std::vector<ConversionTrackResult>&)> completion)
{
    if(tracks.empty()) {
        return;
    }

    auto* setup = new ConverterSetupDialog(m_encoderRegistry, m_dspChainStore, m_settings, tracks, m_actions,
                                           m_parentWindow, m_dspSettingsRegistry);
    setup->setAttribute(Qt::WA_DeleteOnClose);
    setup->setModal(false);
    setup->applySuggestedFilenamePattern(suggestedFilenamePattern);

    QObject::connect(setup, &QDialog::finished, this,
                     [this, setup, sourceObserver = std::move(sourceObserver),
                      completion = std::move(completion)](int result) mutable {
                         if(result != QDialog::Accepted) {
                             Q_EMIT conversionPresetsChanged();
                             return;
                         }

                         ConversionJob job          = setup->job();
                         const bool showReport      = setup->showReport();
                         const bool showOutputFiles = setup->showOutputFiles();
                         ConverterSettings::setLastUsedConversionPreset({
                             .name               = u"[last used]"_s,
                             .preset             = job.preset,
                             .showReport         = showReport,
                             .showOutputFiles    = showOutputFiles,
                             .writeCueSheet      = setup->writeCueSheet(),
                             .embedCueSheet      = setup->embedCueSheet(),
                             .transferReplayGain = setup->transferReplayGain(),
                             .actions            = setup->conversionActions(),
                         });
                         Q_EMIT conversionPresetsChanged();
                         start({
                             .job                = std::move(job),
                             .askFolder          = setup->askFolder(),
                             .showReport         = showReport,
                             .showOutputFiles    = showOutputFiles,
                             .sourceObserver     = std::move(sourceObserver),
                             .completion         = std::move(completion),
                             .writeCueSheet      = setup->writeCueSheet(),
                             .embedCueSheet      = setup->embedCueSheet(),
                             .transferReplayGain = setup->transferReplayGain(),
                             .actions            = setup->conversionActions(),
                         });
                     });

    setup->show();
    setup->raise();
    setup->activateWindow();
}

std::vector<ConversionPresetInfo> ConversionController::presets() const
{
    return presetList(false);
}

std::vector<ConversionPresetInfo> ConversionController::dspPresets() const
{
    return presetList(true);
}

std::expected<std::unique_ptr<DspChain>, QString>
ConversionController::createPresetDspChain(const QString& presetId) const
{
    const auto presets = ConverterSettings::conversionPresets();
    for(const auto& stored : presets) {
        if(stored.preset.id != presetId || stored.preset.processing.dspChain.empty()) {
            continue;
        }

        if(!m_dspRegistry) {
            return std::unexpected{tr("DSP processing is unavailable.")};
        }
        return ConversionRunner::createDspChain(stored.preset.processing.dspChain, m_dspRegistry);
    }

    return std::unexpected{tr("The selected DSP preset is no longer available.")};
}

bool ConversionController::startPreset(const QString& presetId, const TrackList& tracks)
{
    return startPreset(presetId, tracks, {}, {}, {});
}

bool ConversionController::startPreset(const QString& presetId, const TrackList& tracks,
                                       const QString& suggestedFilenamePattern,
                                       std::shared_ptr<ConversionInputObserver> sourceObserver,
                                       std::function<void(const std::vector<ConversionTrackResult>&)> completion)
{
    if(presetId.isEmpty() || tracks.empty()) {
        return false;
    }

    const auto presets = ConverterSettings::conversionPresets();
    const auto stored
        = std::ranges::find(presets, presetId, [](const StoredConversionPreset& preset) { return preset.preset.id; });
    if(stored == presets.cend()) {
        return false;
    }

    QString askFolder;
    if(stored->preset.destination.mode == DestinationMode::Ask) {
        askFolder = QFileDialog::getExistingDirectory(m_parentWindow, tr("Choose destination"), QDir::homePath());
        if(askFolder.isEmpty()) {
            return false;
        }
    }

    StoredConversionPreset selected{*stored};
    if(!suggestedFilenamePattern.trimmed().isEmpty()
       && selected.preset.destination.filenamePattern.trimmed() == u"%filename%"_s) {
        selected.preset.destination.filenamePattern = suggestedFilenamePattern.trimmed();
    }

    StoredConversionPreset lastUsed{selected};
    lastUsed.name        = u"[last used]"_s;
    lastUsed.preset.name = lastUsed.name;
    ConverterSettings::setLastUsedConversionPreset(lastUsed);
    ConverterSettings::setCurrentConversionPreset(lastUsed);
    Q_EMIT conversionPresetsChanged();

    start({
        .job                = {.tracks = tracks, .preset = std::move(selected.preset)},
        .askFolder          = std::move(askFolder),
        .showReport         = selected.showReport,
        .showOutputFiles    = selected.showOutputFiles,
        .sourceObserver     = std::move(sourceObserver),
        .completion         = std::move(completion),
        .writeCueSheet      = selected.writeCueSheet,
        .embedCueSheet      = selected.embedCueSheet,
        .transferReplayGain = selected.transferReplayGain,
        .actions            = selected.actions,
    });
    return true;
}

void ConversionController::start(StartOptions options)
{
    if(options.job.tracks.empty()) {
        return;
    }

    auto* session = new ConversionSession{m_audioLoader, m_encoderRegistry, m_dspRegistry, std::move(options),
                                          m_actions,     m_parentWindow,    this};
    QObject::connect(session, &ConversionSession::convertedFilesReady, this,
                     &ConversionController::convertedFilesReady);
    session->start();
}

std::vector<ConversionPresetInfo> ConversionController::presetList(bool requireDsp) const
{
    std::vector<ConversionPresetInfo> result;
    const auto presets = ConverterSettings::conversionPresets();
    for(const auto& stored : presets) {
        if(!stored.preset.id.isEmpty() && (!requireDsp || !stored.preset.processing.dspChain.empty())) {
            result.push_back({.id = stored.preset.id, .name = stored.name});
        }
    }
    return result;
}
} // namespace Fooyin

#include "conversioncontroller.moc"
#include "moc_conversioncontroller.cpp"
