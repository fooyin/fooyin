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

#include "tageditorpropertiestab.h"

#include "core/coresettings.h"
#include "tagfilldialog.h"

#include <gui/widgets/autoheaderview.h>
#include <utils/settings/settingsmanager.h>

#include <QDialog>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

constexpr auto HeaderState = "TagEditor/HeaderState";

namespace Fooyin::TagEditor {
TagEditorPropertiesTab::TagEditorPropertiesTab(ActionManager* actionManager, TagEditorFieldRegistry* registry,
                                               std::shared_ptr<AudioLoader> audioLoader, MusicLibrary* library,
                                               TrackSelectionController* selection, SettingsManager* settings,
                                               QWidget* parent)
    : PropertiesTabWidget{parent}
    , m_settings{settings}
    , m_audioLoader{std::move(audioLoader)}
    , m_session{nullptr}
    , m_activeTrackIndex{-1}
    , m_editor{new TagEditorEditor(actionManager, registry, m_audioLoader, library, selection, settings, this)}
{
    setObjectName(u"TagEditorPropertiesTab"_s);
    setMinimumSize(300, 400);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins({});
    layout->addWidget(m_editor);

    QObject::connect(m_editor, &TagEditorEditor::pendingChangesStateChanged, this,
                     &TagEditorPropertiesTab::pendingChangesStateChanged);
    QObject::connect(m_editor, &TagEditorEditor::autoFillValuesRequested, this,
                     &TagEditorPropertiesTab::autoFillValues);

    QObject::connect(m_editor, &TagEditorEditor::writeRequestStarted, this, &PropertiesTabWidget::writeRequestStarted);
    restoreState();
}

TagEditorPropertiesTab::~TagEditorPropertiesTab()
{
    saveState();
}

void TagEditorPropertiesTab::setTracks(const TrackList& tracks)
{
    m_tracks = tracks;
    m_pending.clear();
    m_activeTrackIndex = tracks.size() == 1 ? 0 : -1;
    refreshTrackScope();
}

void TagEditorPropertiesTab::setReadOnly(bool readOnly)
{
    m_editor->setReadOnly(readOnly);
}

void TagEditorPropertiesTab::setSession(PropertiesDialogSession* session)
{
    m_session = session;
    m_editor->setSession(session);
}

void TagEditorPropertiesTab::setTrackScope(const TrackList& tracks)
{
    if(!m_session) {
        m_activeTrackIndex = tracks.size() == 1 ? 0 : -1;
    }

    refreshTrackScope();
}

bool TagEditorPropertiesTab::hasPendingScopeChanges() const
{
    return m_editor->hasChanges();
}

bool TagEditorPropertiesTab::commitPendingChanges()
{
    if(m_editor->hasChanges() && !m_editor->canSave()) {
        return false;
    }

    const TrackList changedTracks = commitCurrentScopeEdits();
    if(!changedTracks.empty()) {
        Q_EMIT tracksChanged(changedTracks);
    }
    return true;
}

bool TagEditorPropertiesTab::apply()
{
    if(!commitPendingChanges() || !m_editor->confirmChanges(m_pending)) {
        return false;
    }
    m_editor->submit(m_pending);
    m_pending.clear();
    return true;
}

void TagEditorPropertiesTab::updateTracks(const TrackList& tracks)
{
    if(!m_session) {
        const TrackList changedTracks = commitCurrentScopeEdits();
        if(!changedTracks.empty()) {
            Q_EMIT tracksChanged(changedTracks);
        }
        mergeTracks(m_tracks, tracks);
    }

    refreshTrackScope();
}

void TagEditorPropertiesTab::autoFillValues()
{
    if(m_fillDialog) {
        m_fillDialog->raise();
        m_fillDialog->activateWindow();
        return;
    }

    const TrackList committedTracks = commitCurrentScopeEdits();
    if(!committedTracks.empty()) {
        Q_EMIT tracksChanged(committedTracks);
    }

    const TrackList tracks = m_editor->tracks();
    if(tracks.empty()) {
        return;
    }

    m_fillDialog = openFillDialog(
        tracks, m_settings, m_audioLoader, this,
        [this](const FillValuesResult& result) { handleFillDialogAccepted(result); }, m_editor->preferredDestination());
}

void TagEditorPropertiesTab::handleFillDialogAccepted(const FillValuesResult& result)
{
    if(result.matchedTracks == 0 && result.unmatchedTracks == 0 && result.changedTracks == 0) {
        return;
    }

    if(!result.tracks.empty()) {
        stageTrackChanges(result.tracks);
        refreshTrackScope();
    }
}

TrackList TagEditorPropertiesTab::commitCurrentScopeEdits()
{
    if(!m_editor->hasChanges()) {
        return {};
    }

    const auto edits = m_editor->pendingEdits();

    TrackList changedTracks;
    for(const auto& track : m_editor->applyChanges()) {
        const auto key = track.identityKey();
        if(const auto it = edits.find(key); it != edits.end()) {
            auto& edit = m_pending[key];
            edit.track = track;
            if(it->second.original) {
                edit.destination = it->second.destination;
                if(!edit.original) {
                    edit.original = it->second.original;
                }
            }
            edit.stats |= it->second.stats;
            changedTracks.push_back(track);
        }
    }
    if(!m_session) {
        mergeTracks(m_tracks, changedTracks);
    }
    return changedTracks;
}

void TagEditorPropertiesTab::stageTrackChanges(const TrackList& tracks)
{
    if(tracks.empty()) {
        return;
    }

    mergeTracks(m_tracks, tracks);
    for(auto& [key, filled] : m_editor->filledEdits(tracks)) {
        auto& edit       = m_pending[key];
        edit.track       = filled.track;
        edit.destination = filled.destination;
        if(!edit.original) {
            edit.original = filled.original;
        }
    }
    Q_EMIT tracksChanged(tracks);
}

void TagEditorPropertiesTab::refreshTrackScope()
{
    m_editor->setTracks(activeTracks());
}

TrackList TagEditorPropertiesTab::activeTracks() const
{
    if(m_session) {
        return m_session->activeTracks();
    }

    if(m_activeTrackIndex < 0 || std::cmp_greater_equal(m_activeTrackIndex, m_tracks.size())) {
        return m_tracks;
    }

    return {m_tracks.at(static_cast<TrackList::size_type>(m_activeTrackIndex))};
}

void TagEditorPropertiesTab::mergeTracks(TrackList& destination, const TrackList& source)
{
    for(const Track& updatedTrack : source) {
        const auto destinationIt = std::ranges::find_if(
            destination, [&updatedTrack](const Track& track) { return track.sameIdentityAs(updatedTrack); });

        if(destinationIt != destination.end()) {
            *destinationIt = updatedTrack;
            continue;
        }

        destination.emplace_back(updatedTrack);
    }
}

void TagEditorPropertiesTab::saveState() const
{
    FyStateSettings settings;
    QByteArray state = m_editor->header()->saveHeaderState();
    state            = qCompress(state, 9);
    settings.setValue(HeaderState, state.toBase64());
}

void TagEditorPropertiesTab::restoreState() const
{
    const FyStateSettings settings;

    if(settings.contains(HeaderState)) {
        const auto headerState = settings.value(HeaderState).toString().toUtf8();

        if(!headerState.isEmpty() && headerState.isValidUtf8()) {
            auto state = QByteArray::fromBase64(headerState);
            state      = qUncompress(state);
            m_editor->header()->restoreHeaderState(state);
            return;
        }
    }
}
} // namespace Fooyin::TagEditor

#include "moc_tageditorpropertiestab.cpp"
