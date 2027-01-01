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
#include <core/metadataoverrides.h>
#include <core/scripting/scripttrackwriter.h>
#include <gui/guiconstants.h>
#include <gui/metadatadestinations.h>
#include <gui/propertiesdialog.h>
#include <gui/trackselectioncontroller.h>
#include <gui/widgets/autoheaderview.h>
#include <gui/widgets/overlaywidget.h>
#include <gui/widgets/spinner.h>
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
#include <QTimer>
#include <QTimerEvent>
#include <QVBoxLayout>

#include <ranges>

using namespace Qt::StringLiterals;

namespace Fooyin::TagEditor {
TagEditorEditor::TagEditorEditor(ActionManager* actionManager, TagEditorFieldRegistry* registry,
                                 std::shared_ptr<AudioLoader> audioLoader, MusicLibrary* library,
                                 TrackSelectionController* selection, SettingsManager* settings, QWidget* parent)
    : QWidget{parent}
    , m_registry{registry}
    , m_audioLoader{std::move(audioLoader)}
    , m_library{library}
    , m_settings{settings}
    , m_session{nullptr}
    , m_readOnly{false}
    , m_loading{false}
    , m_firstReset{true}
    , m_view{new TagEditorView(actionManager, this)}
    , m_loadingOverlay{new OverlayWidget(m_view)}
    , m_spinner{new Spinner(m_loadingOverlay)}
    , m_model{new TagEditorModel(settings, this)}
    , m_header{new AutoHeaderView(Qt::Horizontal, this)}
    , m_destinationTools{new QWidget(this)}
    , m_destinationCombo{new QComboBox(m_destinationTools)}
    , m_destinationLabel{new QLabel(m_destinationTools)}
    , m_keepDestination{false}
    , m_destinationWritable{false}
    , m_populator{m_audioLoader.get(), library}
    , m_populationRequest{0}
    , m_autocompleteDelegate{new TagEditorAutocompleteDelegate(this)}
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

    m_destinationCombo->setPlaceholderText(tr("Unavailable"));
    m_destinationTools->hide();

    auto* destinationLayout = new QHBoxLayout(m_destinationTools);
    destinationLayout->setContentsMargins({});
    destinationLayout->addWidget(new QLabel(tr("Save changes to") + u":"_s, m_destinationTools));
    destinationLayout->addWidget(m_destinationCombo);
    destinationLayout->addWidget(m_destinationLabel);

    m_header->setStretchEnabled(true);
    m_header->setStretchLastSection(true);
    m_view->setHorizontalHeader(m_header);
    m_view->setExtendableModel(m_model);
    m_view->setItemDelegateForColumn(1, m_autocompleteDelegate);
    m_view->setupActions();

    const int spinnerSize = m_spinner->fontMetrics().height() * 2;
    m_spinner->setFixedSize(spinnerSize, spinnerSize);
    m_loadingOverlay->addWidget(m_spinner);
    m_view->viewport()->installEventFilter(this);

    m_toolsButton->setText(tr("Tools"));
    m_toolsButton->setMenuIndicatorHidden(false);
    m_toolsButton->setPopupMode(ToolButton::InstantPopup);
    auto* toolsMenu = new QMenu(m_toolsButton);
    toolsMenu->addAction(m_autoTrackNum);
    toolsMenu->addAction(m_autoFillValuesAction);

    if(auto* replayGain = selection->createTrackContextSubmenu(Fooyin::Constants::Menus::Context::ReplayGain, toolsMenu,
                                                               [this] { return m_tracks; })) {
        toolsMenu->addSeparator();
        toolsMenu->addMenu(replayGain);
        QObject::connect(replayGain, &QMenu::aboutToShow, this, [this, replayGain] {
            if(hasChanges() || (m_session && m_session->hasActiveTrackChanges())) {
                replayGain->clear();
                replayGain->addAction(tr("Apply pending changes before using ReplayGain tools"))->setEnabled(false);
            }
        });
        toolsMenu->addSeparator();
        QObject::connect(toolsMenu, &QMenu::aboutToShow, this,
                         [this, replayGain] { replayGain->setEnabled(!m_tracks.empty()); });
    }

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
    QObject::connect(m_destinationCombo, &QComboBox::currentIndexChanged, this, &TagEditorEditor::updateDestination);

    m_settings->subscribe(MetadataOverrides::DatabaseOnlyKey, this, [this] {
        if(m_loading) {
            m_keepDestination = false;
        }
        else if(!hasChanges()) {
            populateDestinations(false);
        }
    });
    m_settings->subscribe(SettingsKeys::EditValuesOnSingleClick, this, &TagEditorEditor::updateEditState);
}

TagEditorEditor::~TagEditorEditor()
{
    m_populator.request(++m_populationRequest);
    m_populator.closeThread();
    m_populatorThread.quit();
    m_populatorThread.wait();
}

void TagEditorEditor::setSession(PropertiesDialogSession* session)
{
    m_session = session;
}

void TagEditorEditor::setTracks(const TrackList& tracks)
{
    const auto items = m_registry->items();
    configureDelegates(items);

    const bool sameSelection
        = m_tracks.size() == tracks.size()
       && std::equal(m_tracks.begin(), m_tracks.end(), tracks.begin(),
                     [](const Track& left, const Track& right) { return left.sameIdentityAs(right); });
    m_keepDestination = m_keepDestination && sameSelection;
    m_tracks          = tracks;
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

MetadataEditDestination TagEditorEditor::preferredDestination() const
{
    return static_cast<MetadataEditDestination>(m_destinationCombo->currentData().toInt());
}

TagEdits TagEditorEditor::pendingEdits() const
{
    TagEdits edits;
    const auto destination = preferredDestination();
    const auto stats       = m_model->changedStats();
    const auto tracks      = m_model->tracks();
    for(size_t i{0}; const auto& track : tracks) {
        const bool metadata = m_model->hasMetadataChanges(track);
        if(metadata || stats) {
            edits.emplace(track.identityKey(), TagEdit{.track       = track,
                                                       .original    = metadata ? std::optional{track} : std::nullopt,
                                                       .stats       = stats,
                                                       .destination = destinationAt(i, destination)});
        }
        ++i;
    }
    return edits;
}

TagEdits TagEditorEditor::filledEdits(const TrackList& tracks) const
{
    TagEdits edits;
    const auto destination = preferredDestination();
    for(const auto& track : tracks) {
        edits.emplace(track.identityKey(), TagEdit{.track = track, .original = {}, .stats = {}, .destination = {}});
    }
    for(size_t i{0}; const auto& original : m_model->tracks()) {
        if(const auto it = edits.find(original.identityKey()); it != edits.end()) {
            it->second.original    = original;
            it->second.destination = destinationAt(i, destination);
        }
        ++i;
    }
    return edits;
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
        return entry.second.original && entry.second.destination != MetadataEditDestination::Database;
    });
    if(overwrite && !m_settings->fileValue(DontAskAgain).toBool()) {
        QMessageBox message;
        message.setIcon(QMessageBox::Warning);
        message.setText(tr("Are you sure?"));

        Gui::MetadataDestinations destinations;
        for(const auto& edit : edits | std::views::values) {
            if(edit.original) {
                destinations.add(edit.destination);
            }
        }
        message.setInformativeText(destinations.mixed() ? destinations.toolTip()
                                                        : tr("The selected tracks’ metadata will be overwritten."));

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
        const auto& track  = edit.track;
        const bool local   = edit.destination == MetadataEditDestination::Database;
        const auto current = local ? m_library->trackForId(track.id()) : track;
        if((edit.stats & m_library->writableStats(track)) != edit.stats
           || (edit.original
               && (edit.destination == MetadataEditDestination::Unavailable
                   || m_audioLoader->metadataEditDestination(current, edit.destination) != edit.destination))) {
            QMessageBox::warning(this, tr("Tag Editor"),
                                 tr("The save destination has changed or some fields are no longer writable. Reopen "
                                    "the editor and try again."));
            return false;
        }
    }
    return true;
}

void TagEditorEditor::submit(const TagEdits& edits)
{
    std::vector<MetadataWrite> metadata;
    std::map<Track::Stats, TrackList> statistics;
    for(const auto& edit : edits | std::views::values) {
        const auto& track = edit.track;
        const bool separateStats
            = isLibrarySourcePath(track.filepath()) || edit.destination == MetadataEditDestination::Database;
        if(edit.original) {
            auto& write = metadata.emplace_back(
                MetadataWrite{.track         = track,
                              .destination   = edit.destination,
                              .changedFields = MetadataOverrides::changedFields(*edit.original, track)});
            if(separateStats && track.isInDatabase()) {
                write.track.replaceStatistics(m_library->trackForId(track.id()), Track::Stat::All);
            }
        }
        if(edit.stats && (separateStats || !edit.original)) {
            statistics[edit.stats].push_back(track);
        }
    }

    if(!metadata.empty()) {
        Q_EMIT writeRequestStarted(m_library->writeMetadata(std::move(metadata)));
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

bool TagEditorEditor::eventFilter(QObject* watched, QEvent* event)
{
    if(watched == m_view->viewport() && (event->type() == QEvent::Move || event->type() == QEvent::Resize)) {
        m_loadingOverlay->setGeometry(m_view->viewport()->geometry());
    }

    return QWidget::eventFilter(watched, event);
}

void TagEditorEditor::timerEvent(QTimerEvent* event)
{
    if(event->timerId() == m_resetTimer.timerId()) {
        m_resetTimer.stop();
        refreshModel();
        return;
    }
    if(event->timerId() == m_loadingTimer.timerId()) {
        m_loadingTimer.stop();

        auto colour = m_view->palette().color(QPalette::Base);
        colour.setAlpha(180);

        m_loadingOverlay->setColour(colour);
        m_loadingOverlay->raise();
        m_loadingOverlay->show();

        m_spinner->start();
        return;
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

        ++row;
    }
}

void TagEditorEditor::scheduleRefresh()
{
    m_populator.request(++m_populationRequest);

    if(!m_loading) {
        m_loading = true;
        m_loadingTimer.start(150, this);
    }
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

    m_model->setStatCapabilities(result->ratingSteps, result->loveWritable);
    m_destinations = std::move(result->destinations);
    populateDestinations(m_keepDestination);

    m_keepDestination = true;
    m_autocompleteDelegate->setCompletionValues(result->completionValues);
    m_model->populate(std::move(result));
    m_loadingTimer.stop();
    m_spinner->stop();
    m_loadingOverlay->hide();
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

    m_destinationTools->setEnabled(!m_loading);

    m_view->addRowAction()->setDisabled(readOnly);
    m_view->removeRowAction()->setDisabled(readOnly || m_view->selectionModel()->selectedIndexes().empty());
    m_autoTrackNum->setDisabled(readOnly || !m_model->trackNumberWritable());
    m_autoFillValuesAction->setDisabled(readOnly);

    Q_EMIT saveAvailabilityChanged(canSave());
}

void TagEditorEditor::populateDestinations(bool keepSelection)
{
    const QSignalBlocker blocker{m_destinationCombo};
    const auto previous = m_destinationCombo->currentData();
    m_destinationCombo->clear();

    const bool hasCue = m_destinations.embeddedCue || m_destinations.externalCue;
    Gui::MetadataDestinations automatic;
    for(const auto target : m_destinations.automatic) {
        automatic.add(target);
    }

    if(!m_destinations.automatic.empty() && !automatic.hasUnavailable()
       && (automatic.mixed() || !automatic.hasLocalEdits())) {
        const auto label = hasCue            ? tr("Automatic (%1)").arg(automatic.label())
                         : automatic.mixed() ? tr("Files where possible")
                                             : automatic.label();
        m_destinationCombo->addItem(label, static_cast<int>(MetadataEditDestination::Automatic));
    }

    if(!m_destinations.audioFiles.empty()) {
        m_destinationCombo->addItem(tr("Audio files"), static_cast<int>(MetadataEditDestination::AudioFile));
    }
    if(!m_destinations.cueSheets.empty()) {
        const auto label
            = m_destinations.embeddedCue
                ? (m_destinations.externalCue ? tr("CUE sheet (external & embedded)") : tr("CUE sheet (embedded)"))
                : tr("CUE sheet");
        m_destinationCombo->addItem(label, static_cast<int>(MetadataEditDestination::CueSheet));
    }
    if(m_destinations.indexed) {
        m_destinationCombo->addItem(tr("fooyin only"), static_cast<int>(MetadataEditDestination::Database));
    }

    int selected = keepSelection ? m_destinationCombo->findData(previous) : -1;
    if(selected < 0) {
        const bool local = m_settings->value(MetadataOverrides::DatabaseOnlyKey).toBool()
                        || (automatic.hasLocalEdits() && !automatic.mixed());
        selected         = m_destinationCombo->findData(
            static_cast<int>(local ? MetadataEditDestination::Database : MetadataEditDestination::Automatic));
    }
    m_destinationCombo->setCurrentIndex(selected);
    updateDestination();
}

void TagEditorEditor::updateDestination()
{
    const auto destination = preferredDestination();
    m_destinationWritable  = m_destinationCombo->currentIndex() >= 0;

    Gui::MetadataDestinations resolved;
    bool trackNumberWritable = true;
    for(size_t i{0}; i < m_destinations.automatic.size(); ++i) {
        const auto target = destinationAt(i, destination);
        m_destinationWritable &= target != MetadataEditDestination::Unavailable;
        resolved.add(target);
        if(target == MetadataEditDestination::CueSheet || target == MetadataEditDestination::EmbeddedCueSheet) {
            trackNumberWritable = false;
        }
    }

    const bool hasCue = m_destinations.embeddedCue || m_destinations.externalCue;
    const bool showChoice
        = m_destinationCombo->count() > 1 || (!m_destinationWritable && m_destinationCombo->count() > 0);
    m_destinationLabel->setText(resolved.label());
    m_destinationLabel->setVisible(!showChoice);
    m_destinationCombo->setVisible(showChoice);

    QString tooltip = resolved.toolTip();
    if(resolved.hasLocalEdits()) {
        tooltip
            += tr("\nTracks with local overrides keep their changes in fooyin until the original values are restored.");
    }
    if(hasCue && destination != MetadataEditDestination::Database) {
        tooltip += tr("\nValues from a higher-priority metadata source can override saved edits.");
    }
    m_destinationTools->setToolTip(tooltip);

    m_destinationTools->setVisible(!m_tracks.empty());
    m_model->setTrackNumberWritable(trackNumberWritable);
    updateEditState();
}

void TagEditorEditor::updatePendingScopeState()
{
    Q_EMIT saveAvailabilityChanged(canSave());
    Q_EMIT pendingChangesStateChanged();
}

MetadataEditDestination TagEditorEditor::destinationAt(size_t index, MetadataEditDestination preferred) const
{
    switch(preferred) {
        case MetadataEditDestination::Automatic:
            return m_destinations.automatic.at(index);
        case MetadataEditDestination::AudioFile:
            return m_destinations.audioFiles.at(index);
        case MetadataEditDestination::CueSheet:
            return m_destinations.cueSheets.at(index);
        case MetadataEditDestination::Database:
            return MetadataEditDestination::Database;
        default:
            return MetadataEditDestination::Unavailable;
    }
}
} // namespace Fooyin::TagEditor

#include "moc_tageditoreditor.cpp"
