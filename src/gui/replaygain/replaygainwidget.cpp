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

#include "replaygainwidget.h"

#include "guistyleutils.h"
#include "replaygaindelegate.h"
#include "replaygainmodel.h"
#include "replaygainview.h"

#include <core/coresettings.h>
#include <core/engine/audioloader.h>
#include <core/internalcoresettings.h>
#include <core/library/libraryutils.h>
#include <core/library/musiclibrary.h>
#include <core/metadataoverrides.h>
#include <gui/guiconstants.h>
#include <gui/guisettings.h>
#include <gui/guiutils.h>
#include <gui/metadatadestinations.h>
#include <gui/trackselectioncontroller.h>
#include <gui/widgets/toolbutton.h>
#include <utils/actions/actionmanager.h>
#include <utils/settings/settingsmanager.h>

#include <QContextMenuEvent>
#include <QHeaderView>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

constexpr auto ReplayGainKey = "PropertiesDialog/ReplayGain"_L1;

namespace {
void mergeTracks(Fooyin::TrackList& destination, const Fooyin::TrackList& source)
{
    for(const Fooyin::Track& track : source) {
        const auto trackIt = std::ranges::find_if(destination, [&track](const Fooyin::Track& destinationTrack) {
            return destinationTrack.sameIdentityAs(track);
        });

        if(trackIt != destination.end()) {
            *trackIt = track;
        }
        else {
            destination.emplace_back(track);
        }
    }
}

int replayGainColumnWidth(const Fooyin::ReplayGainView* view, const QString& headerText, const QString& sampleText)
{
    const int textWidth = std::max(view->fontMetrics().horizontalAdvance(sampleText),
                                   view->header()->fontMetrics().horizontalAdvance(headerText));
    return textWidth + 24;
}
} // namespace

namespace Fooyin {
ReplayGainWidget::ReplayGainWidget(MusicLibrary* library, AudioLoader* loader, TrackSelectionController* selection,
                                   const TrackList& tracks, SettingsManager* settings, QWidget* parent)
    : PropertiesTabWidget{parent}
    , m_library{library}
    , m_loader{loader}
    , m_settings{settings}
    , m_session{nullptr}
    , m_view{new ReplayGainView(this)}
    , m_model{new ReplayGainModel(this)}
    , m_destinationLabel{new QLabel(this)}
    , m_opusWriteMode{static_cast<OpusRGWriteMode>(m_settings->value<Settings::Core::Internal::OpusHeaderWriteMode>())}
    , m_showHeader{true}
    , m_alternatingColours{true}
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins({});
    layout->setSpacing(0);
    layout->addWidget(m_view, 1);

    auto* footer = new QWidget(this);
    footer->setAutoFillBackground(true);
    footer->setBackgroundRole(QPalette::AlternateBase);
    footer->setForegroundRole(QPalette::Text);

    auto* tools = new QHBoxLayout(footer);
    tools->setContentsMargins(10, 5, 10, 5);

    if(auto* menu = selection->createTrackContextSubmenu(Constants::Menus::Context::ReplayGain, footer, [this] {
           return m_session ? m_session->activeTracks() : TrackList{};
       })) {
        QObject::connect(menu, &QMenu::aboutToShow, this, [this, menu] {
            if(hasPendingScopeChanges() || (m_session && m_session->hasActiveTrackChanges())) {
                menu->clear();
                menu->addAction(tr("Apply pending changes before using ReplayGain tools"))->setEnabled(false);
            }
        });

        auto* button = new ToolButton(footer);
        button->setText(tr("Tools"));
        button->setMenuIndicatorHidden(false);
        button->setPopupMode(ToolButton::InstantPopup);
        button->setMenu(menu);

        tools->addWidget(button);
    }

    tools->addWidget(m_destinationLabel, 1);
    layout->addWidget(footer);

    m_destinationLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_destinationLabel->setWordWrap(true);

    m_view->setItemDelegate(new ReplayGainDelegate(this));
    m_view->setModel(m_model);

    QObject::connect(m_library, &MusicLibrary::tracksMetadataChanged, this, &PropertiesTabWidget::tracksReloaded);
    QObject::connect(m_model, &QAbstractItemModel::dataChanged, this, &PropertiesTabWidget::pendingChangesStateChanged);
    QObject::connect(m_model, &QAbstractItemModel::modelReset, this, &PropertiesTabWidget::pendingChangesStateChanged);

    QObject::connect(m_model, &QAbstractItemModel::modelReset, this, [this] {
        QMetaObject::invokeMethod(
            this,
            [this] {
                updateHeaderModes();
                finalise();
            },
            Qt::QueuedConnection);
    });

    m_settings->subscribe<Settings::Gui::ResolvedAppStyle>(
        this, [this, tracker = Gui::StyleChangeTracker{m_settings->value<Settings::Gui::ResolvedAppStyle>()
                                                           .value<ResolvedAppStyle>()}](const QVariant& var) mutable {
            const auto resolvedStyle = var.value<ResolvedAppStyle>();
            const auto changes       = tracker.update(resolvedStyle, {u"QAbstractItemView"_s, u"QHeaderView"_s});
            if(changes.fonts) {
                Gui::updateItemViewStyle(m_view, resolvedStyle.palette);
            }
            else if(changes.palette) {
                Gui::refreshItemViewPalette(m_view, resolvedStyle.palette);
                m_view->viewport()->update();
            }
        });

    loadLayoutData();
    ReplayGainWidget::setTrackScope(tracks);
}

ReplayGainWidget::~ReplayGainWidget()
{
    saveLayoutData();
}

bool ReplayGainWidget::apply()
{
    if(!commitPendingChanges()) {
        return false;
    }

    if(!m_pendingTracks.empty()) {
        std::vector<MetadataWrite> writes;
        writes.reserve(m_pendingTracks.size());
        for(const Track& track : std::as_const(m_pendingTracks)) {
            const auto destination = m_loader->metadataEditDestination(track);
            if(destination == MetadataEditDestination::Unavailable
               || (destination == MetadataEditDestination::Database && track.isOpus())) {
                QMessageBox::warning(this, tr("ReplayGain"),
                                     tr("ReplayGain can no longer be edited for ‘%1’.").arg(track.effectiveTitle()));
                return false;
            }
            if(destination == MetadataEditDestination::Database) {
                writes.push_back({.track         = track,
                                  .destination   = destination,
                                  .changedFields = MetadataOverrides::changedReplayGainFields(
                                      m_library->trackForId(track.id()), track)});
            }
            else {
                writes.push_back(
                    {.track = prepareOpusRGWriteTrack(track, m_opusWriteMode), .destination = destination});
            }
        }

        Q_EMIT writeRequestStarted(m_library->writeMetadata(std::move(writes)));
        m_pendingTracks.clear();
    }

    return true;
}

void ReplayGainWidget::setSession(PropertiesDialogSession* session)
{
    m_session = session;
}

void ReplayGainWidget::setTrackScope(const TrackList& tracks)
{
    std::set<QString> readOnly;
    Gui::MetadataDestinations destinations;
    int skippedOpus{0};
    for(const auto& track : tracks) {
        const auto destination = m_loader->metadataEditDestination(track);
        if(destination == MetadataEditDestination::Database && track.isOpus()) {
            ++skippedOpus;
            readOnly.insert(track.uniqueFilepath());
        }
        else if(destination == MetadataEditDestination::Unavailable) {
            readOnly.insert(track.uniqueFilepath());
        }
        else {
            destinations.add(destination);
        }
    }

    QStringList notices;
    if(const auto label = destinations.label(); !label.isEmpty()) {
        notices << tr("Save to: %1").arg(label);
    }
    if(skippedOpus) {
        notices << tr("ReplayGain is read-only for %Ln Opus track(s) because it requires file writes.", nullptr,
                      skippedOpus);
    }
    m_destinationLabel->setText(notices.join(u'\n'));
    m_destinationLabel->setToolTip(destinations.toolTip());
    m_destinationLabel->setVisible(!notices.empty());

    m_model->resetModel(tracks, std::move(readOnly));
    updateHeaderModes();
    finalise();
}

bool ReplayGainWidget::hasPendingScopeChanges() const
{
    return m_model->hasChanges();
}

bool ReplayGainWidget::commitPendingChanges()
{
    const TrackList changedTracks = m_model->applyChanges();
    if(changedTracks.empty()) {
        return true;
    }

    mergeTracks(m_pendingTracks, changedTracks);
    Q_EMIT tracksChanged(changedTracks);
    return true;
}

void ReplayGainWidget::updateTracks(const TrackList& tracks)
{
    m_model->updateTracks(tracks);
    updateHeaderModes();
    finalise();
}

void ReplayGainWidget::contextMenuEvent(QContextMenuEvent* event)
{
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    auto* showHeaders = new QAction(tr("Show header"), menu);
    showHeaders->setCheckable(true);
    showHeaders->setChecked(!m_view->isHeaderHidden());
    QAction::connect(showHeaders, &QAction::triggered, this, [this](bool checked) {
        m_showHeader = checked;
        finalise();
        saveLayoutData();
    });

    auto* altColours = new QAction(tr("Alternating row colours"), menu);
    altColours->setCheckable(true);
    altColours->setChecked(m_view->alternatingRowColors());
    QAction::connect(altColours, &QAction::triggered, this, [this](bool checked) {
        m_alternatingColours = checked;
        finalise();
        saveLayoutData();
    });

    menu->addAction(showHeaders);
    menu->addAction(altColours);
    menu->popup(event->globalPos());
}

void ReplayGainWidget::finalise()
{
    m_view->setHeaderHidden(!m_showHeader);
    m_view->setAlternatingRowColors(m_alternatingColours);
}

void ReplayGainWidget::loadLayoutData()
{
    const FyStateSettings settings;
    const QByteArray layoutData = QByteArray::fromBase64(settings.value(ReplayGainKey).toByteArray());
    if(layoutData.isEmpty()) {
        return;
    }

    const QJsonObject layout = QJsonDocument::fromJson(layoutData).object();
    m_showHeader             = layout.value("ShowHeader"_L1).toBool(m_showHeader);
    m_alternatingColours     = layout.value("AlternatingRows"_L1).toBool(m_alternatingColours);
}

void ReplayGainWidget::saveLayoutData() const
{
    QJsonObject layout;
    layout["ShowHeader"_L1]      = m_showHeader;
    layout["AlternatingRows"_L1] = m_alternatingColours;

    const QByteArray layoutData = QJsonDocument{layout}.toJson(QJsonDocument::Compact).toBase64();
    FyStateSettings settings;
    settings.setValue(ReplayGainKey, layoutData);
}

void ReplayGainWidget::updateHeaderModes() const
{
    auto* header = m_view->header();
    header->setStretchLastSection(false);

    if(m_model->columnCount({}) == 2) {
        header->setSectionResizeMode(0, QHeaderView::Stretch);
        header->setSectionResizeMode(1, QHeaderView::Interactive);
        header->resizeSection(
            1, replayGainColumnWidth(m_view, m_model->headerData(1, Qt::Horizontal, Qt::DisplayRole).toString(),
                                     u"+123.45 dB"_s));
    }
    else {
        header->setSectionResizeMode(0, QHeaderView::Stretch);
        for(int i{1}; i < header->count(); ++i) {
            header->setSectionResizeMode(i, QHeaderView::Interactive);
            const QString sampleText = (i == 2 || i == 4) ? u"123.456789"_s : u"+123.45 dB"_s;
            header->resizeSection(
                i, replayGainColumnWidth(m_view, m_model->headerData(i, Qt::Horizontal, Qt::DisplayRole).toString(),
                                         sampleText));
        }
    }
}
} // namespace Fooyin

#include "moc_replaygainwidget.cpp"
