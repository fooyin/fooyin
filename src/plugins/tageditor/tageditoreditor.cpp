/*
 * Fooyin
 * Copyright © 2023, Luke Taylor <luket@pm.me>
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

#include "tageditoreditor.h"

#include "settings/tageditorfieldregistry.h"
#include "tageditorautocompletedelegate.h"
#include "tageditorconstants.h"
#include "tageditormodel.h"
#include "tageditorsettings.h"
#include "tageditorview.h"

#include <core/constants.h>
#include <core/coresettings.h>
#include <core/engine/audioloader.h>
#include <core/library/librarysource.h>
#include <core/playlist/cuemetadata.h>
#include <core/scripting/scripttrackwriter.h>
#include <gui/widgets/autoheaderview.h>
#include <gui/widgets/multilinedelegate.h>
#include <gui/widgets/toolbutton.h>
#include <utils/actions/actionmanager.h>
#include <utils/heartdelegate.h>
#include <utils/settings/settingsdialogcontroller.h>
#include <utils/settings/settingsmanager.h>
#include <utils/stardelegate.h>

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QStandardItemModel>
#include <QTimer>
#include <QTimerEvent>
#include <QVBoxLayout>

#include <ranges>

using namespace Qt::StringLiterals;

namespace Fooyin::TagEditor {
TagEditorEditor::TagEditorEditor(ActionManager* actionManager, TagEditorFieldRegistry* registry,
                                 std::shared_ptr<AudioLoader> audioLoader, MusicLibrary* library,
                                 SettingsManager* settings, QWidget* parent)
    : QWidget{parent}
    , m_registry{registry}
    , m_audioLoader{std::move(audioLoader)}
    , m_library{library}
    , m_settings{settings}
    , m_readOnly{false}
    , m_loading{false}
    , m_firstReset{true}
    , m_view{new TagEditorView(actionManager, this)}
    , m_model{new TagEditorModel(settings, this)}
    , m_header{new AutoHeaderView(Qt::Horizontal, this)}
    , m_destinationTools{new QWidget(this)}
    , m_cueDestination{new QComboBox(m_destinationTools)}
    , m_destinationWritable{false}
    , m_populationRequest{0}
    , m_autocompleteDelegate{new TagEditorAutocompleteDelegate(this)}
    , m_multilineDelegate{nullptr}
    , m_starDelegate{nullptr}
    , m_heartDelegate{nullptr}
    , m_toolsButton{new ToolButton(this)}
    , m_autoTrackNum{new QAction(tr("Auto &track number"), this)}
    , m_autoFillValuesAction{new QAction(tr("Automatically &fill values…"), this)}
    , m_changeFields{new QAction(tr("&Change default fields…"), this)}
{
    setObjectName(u"TagEditorEditor"_s);

    qRegisterMetaType<TagEditorDataPtr>("Fooyin::TagEditor::TagEditorDataPtr");
    m_populator.moveToThread(&m_populatorThread);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins({});
    layout->addWidget(m_view);

    m_cueDestination->addItem(tr("Automatic"), static_cast<int>(CueEditDestination::Automatic));
    m_cueDestination->addItem(tr("Audio files"), static_cast<int>(CueEditDestination::AudioFiles));
    m_cueDestination->addItem(tr("CUE sheet"), static_cast<int>(CueEditDestination::CueSheet));
    m_destinationTools->hide();

    auto* destinationLayout = new QHBoxLayout(m_destinationTools);
    destinationLayout->setContentsMargins({});
    destinationLayout->addWidget(new QLabel(tr("Save changes to") + u":"_s, m_destinationTools));
    destinationLayout->addWidget(m_cueDestination);

    m_header->setStretchEnabled(true);
    m_header->setStretchLastSection(true);
    m_view->setHorizontalHeader(m_header);
    m_view->setExtendableModel(m_model);
    m_view->setItemDelegateForColumn(1, m_autocompleteDelegate);
    m_view->setupActions();

    m_toolsButton->setText(tr("Tools"));
    m_toolsButton->setMenuIndicatorHidden(false);
    m_toolsButton->setPopupMode(ToolButton::InstantPopup);
    auto* toolsMenu = new QMenu(m_toolsButton);
    toolsMenu->addAction(m_autoTrackNum);
    toolsMenu->addAction(m_autoFillValuesAction);
    toolsMenu->addAction(m_changeFields);
    m_toolsButton->setMenu(toolsMenu);
    m_view->addCustomTool(m_toolsButton);
    m_view->addCustomTool(m_destinationTools, Qt::AlignRight);

    QObject::connect(m_header, &AutoHeaderView::stateRestored, this, [this] { m_firstReset = false; });
    QObject::connect(m_model, &QAbstractItemModel::rowsInserted, m_view, &QTableView::resizeRowsToContents);
    QObject::connect(
        m_model, &QAbstractItemModel::modelReset, this,
        [this] {
            m_view->resizeRowsToContents();

            if(m_firstReset && m_model->rowCount({}) > 0) {
                m_firstReset = false;
                QTimer::singleShot(0, this, [this] { m_header->resizeColumnToContents(0); });
            }
        },
        Qt::QueuedConnection);
    QObject::connect(m_model, &QAbstractItemModel::dataChanged, this, &TagEditorEditor::updatePendingScopeState);
    QObject::connect(m_model, &QAbstractItemModel::rowsInserted, this, &TagEditorEditor::updatePendingScopeState);
    QObject::connect(m_model, &QAbstractItemModel::rowsRemoved, this, &TagEditorEditor::updatePendingScopeState);
    QObject::connect(m_view->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
        const QModelIndexList selected = m_view->selectionModel()->selectedIndexes();
        m_view->removeRowAction()->setEnabled(!m_readOnly && m_destinationWritable && !m_loading && !selected.empty());
    });
    QObject::connect(m_autoTrackNum, &QAction::triggered, m_model, &TagEditorModel::autoNumberTracks);
    QObject::connect(m_autoFillValuesAction, &QAction::triggered, this, &TagEditorEditor::autoFillValuesRequested);
    QObject::connect(m_changeFields, &QAction::triggered, this,
                     [this] { m_settings->settingsDialog()->openAtPage(Constants::Page::TagEditorFields); });
    QObject::connect(&m_populator, &TagEditorPopulator::populated, this, &TagEditorEditor::populationFinished);
    QObject::connect(m_cueDestination, &QComboBox::currentIndexChanged, this, &TagEditorEditor::updateDestination);

    m_settings->subscribe(SettingsKeys::EditValuesOnSingleClick, this, &TagEditorEditor::updateEditState);
}

TagEditorEditor::~TagEditorEditor()
{
    m_populator.request(++m_populationRequest);
    m_populator.closeThread();
    m_populatorThread.quit();
    m_populatorThread.wait();
}

void TagEditorEditor::setTracks(const TrackList& tracks)
{
    const auto items = m_registry->items();
    configureDelegates(items);

    const bool sameSelection
        = m_tracks.size() == tracks.size()
       && std::equal(m_tracks.begin(), m_tracks.end(), tracks.begin(),
                     [](const Track& left, const Track& right) { return left.sameIdentityAs(right); });
    if(!sameSelection) {
        const QSignalBlocker blocker{m_cueDestination};
        m_cueDestination->setCurrentIndex(0);
    }

    const bool loveWritable = std::ranges::all_of(
        tracks, [this](const Track& track) { return m_library->writableStats(track).testFlag(Track::Stat::Loved); });
    m_model->setStatCapabilities(m_library->ratingSteps(tracks), loveWritable);
    m_tracks = tracks;
    for(auto& track : m_tracks) {
        CueMetadataIO::setEditDestination(track, CueEditDestination::Automatic);
    }
    updateDestination();
    scheduleRefresh();

    const auto refreshEditor = [this] {
        const auto fieldItems = m_registry->items();
        configureDelegates(fieldItems);
        scheduleRefresh();
    };

    QObject::disconnect(m_registry, nullptr, this, nullptr);
    QObject::connect(m_registry, &TagEditorFieldRegistry::itemAdded, this, refreshEditor);
    QObject::connect(m_registry, &TagEditorFieldRegistry::itemChanged, this, refreshEditor);
    QObject::connect(m_registry, &TagEditorFieldRegistry::itemRemoved, this, refreshEditor);
}

void TagEditorEditor::setReadOnly(bool readOnly)
{
    m_readOnly = readOnly;
    updateEditState();
}

bool TagEditorEditor::hasChanges() const
{
    return !m_loading && m_model->haveChanges();
}

bool TagEditorEditor::canSave() const
{
    return !m_readOnly && !m_loading
        && (m_destinationWritable || (hasOnlyStatChanges() && std::ranges::all_of(m_tracks, &Track::isInDatabase)));
}

bool TagEditorEditor::hasOnlyStatChanges() const
{
    return !m_loading && m_model->haveOnlyStatChanges();
}

Track::Stats TagEditorEditor::changedStats() const
{
    return m_model->changedStats();
}

TrackList TagEditorEditor::tracks() const
{
    return m_model->tracks();
}

TrackList TagEditorEditor::applyChanges()
{
    if(!canSave() || !m_model->haveChanges()) {
        return {};
    }

    m_model->applyChanges();
    updatePendingScopeState();
    return m_model->tracks();
}

bool TagEditorEditor::confirmChanges(const TagEdits& edits)
{
    static constexpr auto DontAskAgain = "TagEditor/DontAskAgain";

    const bool overwrite = std::ranges::any_of(edits, [](const auto& entry) {
        return entry.second.metadata
            && !(entry.second.track.isDatabaseOnlyMetadata() && entry.second.track.isInDatabase());
    });
    if(overwrite && !m_settings->fileValue(DontAskAgain).toBool()) {
        QMessageBox message;
        message.setIcon(QMessageBox::Warning);
        message.setText(tr("Are you sure?"));
        message.setInformativeText(tr("The selected tracks’ metadata will be overwritten."));

        auto* dontAskAgain = new QCheckBox(tr("Don’t ask again"), &message);
        message.setCheckBox(dontAskAgain);

        message.setStandardButtons(QMessageBox::Yes | QMessageBox::No);
        message.setDefaultButton(QMessageBox::No);

        if(message.exec() != QMessageBox::Yes) {
            return false;
        }
        if(dontAskAgain->isChecked()) {
            m_settings->fileSet(DontAskAgain, true);
        }
    }

    // The source may have changed while the dialog was open
    for(const auto& edit : edits | std::views::values) {
        const auto& track = edit.track;
        if((edit.stats & m_library->writableStats(track)) != edit.stats
           || (edit.metadata && !track.isMetadataEditable(m_audioLoader->canWriteMetadata(track)))) {
            QMessageBox::warning(this, tr("Tag Editor"), tr("Some of the selected fields are no longer writable."));
            return false;
        }
    }
    return true;
}

void TagEditorEditor::submit(const TagEdits& edits)
{
    TrackList metadata;
    std::map<Track::Stats, TrackList> statistics;
    for(const auto& edit : edits | std::views::values) {
        const auto& track = edit.track;
        const bool source = isLibrarySourcePath(track.filepath());
        if(edit.metadata) {
            auto& updated = metadata.emplace_back(track);
            // Source statistics are written independently of the metadata request
            if(source && track.isInDatabase()) {
                updated.replaceStatistics(m_library->trackForId(track.id()), Track::Stat::All);
            }
        }
        if(edit.stats && (source || !edit.metadata)) {
            statistics[edit.stats].push_back(track);
        }
    }

    if(!metadata.empty()) {
        Q_EMIT writeRequestStarted(m_library->writeTrackMetadata(metadata));
    }
    for(const auto& [stats, tracks] : statistics) {
        m_library->updateTrackStats(tracks, stats);
    }
}

void TagEditorEditor::addTool(QWidget* widget)
{
    m_view->addCustomTool(widget);
}

AutoHeaderView* TagEditorEditor::header() const
{
    return m_header;
}

void TagEditorEditor::timerEvent(QTimerEvent* event)
{
    if(event->timerId() == m_resetTimer.timerId()) {
        m_resetTimer.stop();
        refreshModel();
    }

    QWidget::timerEvent(event);
}

void TagEditorEditor::configureDelegates(const std::vector<TagEditorField>& items)
{
    for(const int row : m_delegateRows) {
        m_view->setItemDelegateForRow(row, nullptr);
    }
    m_delegateRows.clear();
    m_view->setRatingRow(-1);
    m_model->setRatingRow(-1);
    m_model->setLoveRow(-1);

    for(int row{0}; const auto& item : items) {
        if(!item.isEnabled) {
            continue;
        }

        if(!isTextRatingField(item.scriptField)
           && item.scriptField.compare(QLatin1StringView{Fooyin::Constants::MetaData::RatingEditor},
                                       Qt::CaseInsensitive)
                  == 0) {
            if(!m_starDelegate) {
                m_starDelegate = new StarDelegate(this);
            }
            m_view->setItemDelegateForRow(row, m_starDelegate);
            m_view->setRatingRow(row);
            m_model->setRatingRow(row);
            m_delegateRows.emplace(row);
        }
        else if(item.scriptField.compare(QLatin1StringView{Fooyin::Constants::MetaData::LoveEditor},
                                         Qt::CaseInsensitive)
                == 0) {
            if(!m_heartDelegate) {
                m_heartDelegate = new HeartDelegate(this);
            }
            m_view->setItemDelegateForRow(row, m_heartDelegate);
            m_view->setLovedRow(row);
            m_model->setLoveRow(row);
            m_delegateRows.emplace(row);
        }
        else if(item.multiline) {
            if(!m_multilineDelegate) {
                m_multilineDelegate = new MultiLineEditDelegate(this);
            }
            m_view->setItemDelegateForRow(row, m_multilineDelegate);
            m_delegateRows.emplace(row);
        }

        ++row;
    }
}

void TagEditorEditor::scheduleRefresh()
{
    m_populator.request(++m_populationRequest);

    m_loading = true;
    updateEditState();
    updatePendingScopeState();
    m_resetTimer.start(50, this);
}

void TagEditorEditor::refreshModel()
{
    if(!m_populatorThread.isRunning()) {
        m_populatorThread.start();
    }

    const auto items      = m_registry->items();
    const auto separators = multiValueSeparators(*m_settings);

    auto* populator = &m_populator;
    QMetaObject::invokeMethod(
        populator, [populator, requestId = m_populationRequest, tracks = m_tracks, items, separators,
                    token = populator->prepareWork()] { populator->run(requestId, tracks, items, separators, token); });
}

void TagEditorEditor::populationFinished(TagEditorDataPtr result)
{
    if(!result || result->requestId != m_populationRequest) {
        return;
    }

    m_autocompleteDelegate->setCompletionValues(result->completionValues);
    m_model->populate(std::move(result));
    m_loading = false;
    updateEditState();
    updatePendingScopeState();
}

void TagEditorEditor::updateEditState()
{
    const bool readOnly                = m_readOnly || !m_destinationWritable || m_loading;
    const bool editValuesOnSingleClick = m_settings->value(SettingsKeys::EditValuesOnSingleClick).toBool();

    QAbstractItemView::EditTriggers triggers{QAbstractItemView::NoEditTriggers};
    if(!readOnly) {
        triggers |= QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed;
        if(editValuesOnSingleClick) {
            triggers |= QAbstractItemView::SelectedClicked;
        }
    }
    m_view->setTagEditTriggers(triggers);

    m_view->addRowAction()->setDisabled(readOnly);
    m_view->removeRowAction()->setDisabled(readOnly || m_view->selectionModel()->selectedIndexes().empty());
    m_autoTrackNum->setDisabled(readOnly || std::ranges::any_of(m_tracks, [](const Track& track) {
                                    return track.hasCue()
                                        && CueMetadataIO::editDestination(track) == CueEditDestination::CueSheet;
                                }));
    m_autoFillValuesAction->setDisabled(readOnly);

    Q_EMIT saveAvailabilityChanged(canSave());
}

void TagEditorEditor::updateDestination()
{
    const bool hasCue = std::ranges::any_of(m_tracks, &Track::hasCue);

    const auto writable = [this](const Track& original, CueEditDestination destination) {
        if(!original.hasCue() && destination == CueEditDestination::CueSheet) {
            return false;
        }
        Track track{original};
        CueMetadataIO::setEditDestination(track, destination);
        return track.isMetadataEditable(m_audioLoader->canWriteMetadata(track));
    };

    const auto* items = qobject_cast<QStandardItemModel*>(m_cueDestination->model());
    for(int row{0}; row < m_cueDestination->count(); ++row) {
        const auto destination = static_cast<CueEditDestination>(m_cueDestination->itemData(row).toInt());
        const bool available   = !m_tracks.empty() && std::ranges::all_of(m_tracks, [&](const Track& track) {
            return writable(track, destination);
        });
        if(items) {
            items->item(row)->setEnabled(available);
        }
    }

    const auto destination = static_cast<CueEditDestination>(m_cueDestination->currentData().toInt());
    m_destinationWritable  = !m_tracks.empty() && std::ranges::all_of(m_tracks, [&](const Track& track) {
        return writable(track, destination);
    });

    const auto destinationName = [](const Track& track) {
        return !track.hasCue() || CueMetadataIO::editDestination(track) == CueEditDestination::AudioFiles
                 ? tr("Audio files")
             : track.hasEmbeddedCue() ? tr("Embedded CUE sheet")
                                      : tr("CUE sheet");
    };

    QStringList automatic;
    QStringList resolved;
    for(auto& track : m_tracks) {
        CueMetadataIO::setEditDestination(track, CueEditDestination::Automatic);
        const QString automaticName = destinationName(track);
        if(!automatic.contains(automaticName)) {
            automatic.append(automaticName);
        }
        CueMetadataIO::setEditDestination(track, destination);
        const QString name = destinationName(track);
        if(!resolved.contains(name)) {
            resolved.append(name);
        }
    }

    m_cueDestination->setItemText(m_cueDestination->findData(static_cast<int>(CueEditDestination::Automatic)),
                                  automatic.isEmpty() ? tr("Automatic")
                                                      : tr("Automatic (%1)").arg(automatic.join(u", "_s)));

    const bool hasEmbeddedCue = std::ranges::any_of(m_tracks, &Track::hasEmbeddedCue);
    const bool hasExternalCue
        = std::ranges::any_of(m_tracks, [](const Track& track) { return track.hasCue() && !track.hasEmbeddedCue(); });
    m_cueDestination->setItemText(
        m_cueDestination->findData(static_cast<int>(CueEditDestination::CueSheet)),
        hasEmbeddedCue ? (hasExternalCue ? tr("CUE sheet (external & embedded)") : tr("CUE sheet (embedded)"))
                       : tr("CUE sheet"));

    m_cueDestination->setToolTip(
        tr("Save changes to: %1.\nValues from a higher-priority metadata source can override saved edits.")
            .arg(resolved.join(u", "_s)));

    m_destinationTools->setVisible(hasCue);
    m_model->setEditDestination(destination);
    updateEditState();
}

void TagEditorEditor::updatePendingScopeState()
{
    Q_EMIT saveAvailabilityChanged(canSave());
    Q_EMIT pendingChangesStateChanged();
}
} // namespace Fooyin::TagEditor

#include "moc_tageditoreditor.cpp"
