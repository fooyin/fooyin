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

#pragma once

#include "tageditorfield.h"
#include "tageditorpopulator.h"

#include <core/library/musiclibrary.h>
#include <core/track.h>

#include <QBasicTimer>
#include <QString>
#include <QThread>
#include <QWidget>

#include <map>
#include <optional>

class QComboBox;
class QLabel;

namespace Fooyin {
class AudioLoader;
enum class MetadataEditDestination : uint8_t;
class ActionManager;
class AutoHeaderView;
class HeartDelegate;
class OverlayWidget;
class PropertiesDialogSession;
class SettingsManager;
class Spinner;
class StarDelegate;
class ToolButton;
class TrackSelectionController;

namespace TagEditor {
class TagEditorFieldRegistry;
class TagEditorAutocompleteDelegate;
class TagEditorModel;
class TagEditorView;
struct FillValuesResult;

struct TagEdit
{
    Track track;
    std::optional<Track> original;
    Track::Stats stats;
    MetadataEditDestination destination{};
};
using TagEdits = std::map<QString, TagEdit>;

class TagEditorEditor : public QWidget
{
    Q_OBJECT

public:
    explicit TagEditorEditor(ActionManager* actionManager, TagEditorFieldRegistry* registry,
                             std::shared_ptr<AudioLoader> audioLoader, MusicLibrary* library,
                             TrackSelectionController* selection, SettingsManager* settings, QWidget* parent = nullptr);
    ~TagEditorEditor() override;

    void setSession(PropertiesDialogSession* session);
    void setTracks(const TrackList& tracks);
    void setReadOnly(bool readOnly);
    [[nodiscard]] bool hasChanges() const;
    [[nodiscard]] bool canSave() const;
    [[nodiscard]] bool hasOnlyStatChanges() const;
    [[nodiscard]] MetadataEditDestination preferredDestination() const;
    [[nodiscard]] TagEdits pendingEdits() const;
    [[nodiscard]] TagEdits filledEdits(const TrackList& tracks) const;
    [[nodiscard]] TrackList tracks() const;
    TrackList applyChanges();
    bool confirmChanges(const TagEdits& edits);
    void submit(const TagEdits& edits);

    void addTool(QWidget* widget);

    [[nodiscard]] AutoHeaderView* header() const;

    bool eventFilter(QObject* watched, QEvent* event) override;

protected:
    void timerEvent(QTimerEvent* event) override;

Q_SIGNALS:
    void writeRequestStarted(Fooyin::WriteRequest request);
    void pendingChangesStateChanged();
    void autoFillValuesRequested();
    void saveAvailabilityChanged(bool available);

private:
    void configureDelegates(const std::vector<TagEditorField>& items);
    void scheduleRefresh();
    void refreshModel();
    void populationFinished(TagEditorDataPtr result);
    void updateEditState();
    void populateDestinations(bool keepSelection);
    void updateDestination();
    void updatePendingScopeState();

    [[nodiscard]] MetadataEditDestination destinationAt(size_t index, MetadataEditDestination preferred) const;

    TagEditorFieldRegistry* m_registry;
    std::shared_ptr<AudioLoader> m_audioLoader;
    MusicLibrary* m_library;
    SettingsManager* m_settings;
    PropertiesDialogSession* m_session;

    bool m_readOnly;
    bool m_loading;
    bool m_firstReset;
    TagEditorView* m_view;
    OverlayWidget* m_loadingOverlay;
    Spinner* m_spinner;
    TagEditorModel* m_model;
    AutoHeaderView* m_header;
    QWidget* m_destinationTools;
    QComboBox* m_destinationCombo;
    QLabel* m_destinationLabel;
    TagEditorDestinations m_destinations;
    bool m_keepDestination;
    bool m_destinationWritable;

    QThread m_populatorThread;
    TagEditorPopulator m_populator;
    QBasicTimer m_resetTimer;
    QBasicTimer m_loadingTimer;
    uint64_t m_populationRequest;

    TrackList m_tracks;

    std::set<int> m_delegateRows;
    TagEditorAutocompleteDelegate* m_autocompleteDelegate;
    StarDelegate* m_starDelegate;
    HeartDelegate* m_heartDelegate;

    ToolButton* m_toolsButton;
    QAction* m_autoTrackNum;
    QAction* m_autoFillValuesAction;
    QAction* m_changeFields;
};
} // namespace TagEditor
} // namespace Fooyin
