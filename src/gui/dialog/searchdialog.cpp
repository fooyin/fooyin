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

#include "searchdialog.h"

#include "internalguisettings.h"
#include "playlist/playlistcontroller.h"
#include "playlist/playlistitem.h"
#include "playlist/playlistuicontroller.h"
#include "playlist/playlistview.h"
#include "playlist/playlistwidget.h"

#include <core/application.h>
#include <core/coresettings.h>
#include <gui/coverprovider.h>
#include <gui/guiconstants.h>
#include <gui/iconloader.h>
#include <gui/playlist/playlistinteractor.h>
#include <utils/settings/settingsmanager.h>
#include <utils/signalthrottler.h>
#include <utils/utils.h>

#include <QAction>
#include <QDesktopServices>
#include <QItemSelectionModel>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>

using namespace std::chrono_literals;
using namespace Qt::StringLiterals;

constexpr auto AutoSelect    = "Searching/AutoSelect";
constexpr auto ShowAll       = "Searching/ShowAll";
constexpr auto PlaylistState = "Searching/PlaylistState";
constexpr auto LibraryState  = "Searching/LibraryState";

namespace Fooyin {
SearchDialog::SearchDialog(ActionManager* actionManager, PlaylistInteractor* playlistInteractor,
                           CoverProvider* coverProvider, Application* core, GuiStyleProvider* styleProvider,
                           TrackSelectionController* selectionController, Target target, QWidget* parent)
    : SearchDialog{actionManager, playlistInteractor,  coverProvider, core,
                   styleProvider, selectionController, target,        {},
                   parent}
{ }

SearchDialog::SearchDialog(ActionManager* actionManager, PlaylistInteractor* playlistInteractor,
                           CoverProvider* coverProvider, Application* core, GuiStyleProvider* styleProvider,
                           TrackSelectionController* selectionController, const TrackList& tracks, const QString& title,
                           QWidget* parent)
    : SearchDialog{actionManager,       playlistInteractor, coverProvider, core,  styleProvider,
                   selectionController, Target::Tracks,     tracks,        parent}
{
    m_title = title;
    updateTitle();
}

void SearchDialog::done(int value)
{
    rememberSearch();
    saveState();
    QDialog::done(value);
}

QSize SearchDialog::sizeHint() const
{
    return {800, 480};
}

void SearchDialog::setSearch(const QString& search)
{
    m_searchBar->setText(search);
    this->search();
}

bool SearchDialog::eventFilter(QObject* watched, QEvent* event)
{
    if(event->type() == QEvent::KeyPress && watched == m_view->view()) {
        const auto* keyEvent = static_cast<QKeyEvent*>(event);
        if(keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            rememberSearch();
        }
    }
    if(watched == m_searchBar && event->type() == QEvent::KeyPress) {
        const auto* keyEvent = static_cast<QKeyEvent*>(event);
        if(keyEvent->key() == Qt::Key_Down && keyEvent->modifiers() == Qt::AltModifier) {
            showHistoryMenu();
            return true;
        }
        if(keyEvent->key() == Qt::Key_Down) {
            navigateResults(1);
            return true;
        }
        if(keyEvent->key() == Qt::Key_Up) {
            navigateResults(-1);
            return true;
        }
        if(keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            playCurrentResult();
            return true;
        }
    }

    return QDialog::eventFilter(watched, event);
}

SearchDialog::SearchDialog(ActionManager* actionManager, PlaylistInteractor* playlistInteractor,
                           CoverProvider* coverProvider, Application* core, GuiStyleProvider* styleProvider,
                           TrackSelectionController* selectionController, Target target, const TrackList& tracks,
                           QWidget* parent)
    : QDialog{parent}
    , m_target{target}
    , m_title{m_target == Target::Playlist ? tr("Search Playlist") : tr("Search Library")}
    , m_playlistInteractor{playlistInteractor}
    , m_settings{core->settingsManager()}
    , m_searchBar{new QLineEdit(this)}
    , m_view{m_target == Target::Tracks
                 ? PlaylistWidget::createDetachedTracks(actionManager, playlistInteractor, selectionController,
                                                        coverProvider, core, styleProvider, tracks, this)
             : m_target == Target::Library
                 ? PlaylistWidget::createDetachedLibrarySearch(actionManager, playlistInteractor, selectionController,
                                                               coverProvider, core, styleProvider, this)
                 : PlaylistWidget::createDetachedPlaylistSearch(actionManager, playlistInteractor, selectionController,
                                                                coverProvider, core, styleProvider, this)}
    , m_autoSelect{m_settings->fileValue(AutoSelect, false).toBool()}
    , m_showAll{m_target == Target::Tracks || m_settings->fileValue(ShowAll, false).toBool()}
    , m_historyRecorded{false}
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins({});

    layout->addWidget(m_searchBar);
    layout->addWidget(m_view);

    m_view->view()->installEventFilter(this);

    auto* searchMenu = new QAction(tr("Options"), this);
    Gui::setThemeIcon(searchMenu, Constants::Icons::Options);
    QObject::connect(searchMenu, &QAction::triggered, this, &SearchDialog::showOptionsMenu);
    m_searchBar->addAction(searchMenu, QLineEdit::TrailingPosition);
    m_searchBar->installEventFilter(this);
    m_searchBar->setToolTip(tr("Press Alt+Down to show recent searches."));

    QObject::connect(m_view->view(), &QAbstractItemView::doubleClicked, this, [this](const QModelIndex& index) {
        if(index.data(PlaylistItem::Role::Type).toInt() == PlaylistItem::Track) {
            rememberSearch();
        }
    });
    QObject::connect(m_searchBar, &QLineEdit::textChanged, this, [this] { m_historyRecorded = false; });

    QObject::connect(m_view->view()->selectionModel(), &QItemSelectionModel::selectionChanged, this,
                     &SearchDialog::selectInPlaylist);
    QObject::connect(m_view->model(), &PlaylistModel::modelReset, this, [this] {
        updateTitle();
        if(m_autoSelect && m_target == Target::Playlist) {
            m_view->view()->selectAll();
        }
    });
    QObject::connect(m_playlistInteractor->playlistController(), &PlaylistController::currentPlaylistChanged, this,
                     &SearchDialog::search);
    QObject::connect(m_playlistInteractor->playlistController(), &PlaylistController::currentPlaylistTracksChanged,
                     this, &SearchDialog::search);

    auto* throttler = new SignalThrottler(this);
    throttler->setTimeout(100ms);
    QObject::connect(m_searchBar, &QLineEdit::textChanged, throttler, &SignalThrottler::throttle);
    QObject::connect(throttler, &SignalThrottler::triggered, this, &SearchDialog::search);

    updateTitle();
    loadState();
    if(m_showAll) {
        search();
    }
}

void SearchDialog::navigateResults(int delta)
{
    auto* view           = m_view->view();
    auto* selectionModel = view->selectionModel();
    if(!selectionModel) {
        return;
    }

    const QModelIndex current = selectionModel->currentIndex();
    const bool hasCurrentTrack
        = current.data(PlaylistItem::Role::Type).toInt() == PlaylistItem::Track && selectionModel->isSelected(current);

    QModelIndex index;
    int direction{1};
    if(hasCurrentTrack) {
        index = current;
        if(delta < 0) {
            index     = view->indexAbove(index);
            direction = -1;
        }
        else if(delta > 0) {
            index = view->indexBelow(index);
        }
    }
    else {
        index = m_view->model()->index(0, 0, {});
    }

    while(index.isValid() && index.data(PlaylistItem::Role::Type).toInt() != PlaylistItem::Track) {
        index = direction < 0 ? view->indexAbove(index) : view->indexBelow(index);
    }

    if(!index.isValid()) {
        return;
    }

    selectionModel->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    view->scrollTo(index, QAbstractItemView::EnsureVisible);
}

void SearchDialog::playCurrentResult()
{
    rememberSearch();
    if(m_view->view()->selectionModel()->selectedRows().empty()) {
        navigateResults(0);
    }

    m_view->view()->setFocus(Qt::OtherFocusReason);
    m_view->startPlayback();
    m_searchBar->setFocus(Qt::OtherFocusReason);
}

void SearchDialog::search()
{
    m_view->searchEvent(
        {.text = m_searchBar->text(), .emptyMode = m_showAll ? EmptySearchMode::ShowAll : EmptySearchMode::Clear});
}

void SearchDialog::updateTitle()
{
    QString title{m_title};

    if(!m_showAll && m_searchBar->text().isEmpty()) {
        m_view->view()->setEmptyText(tr("Start typing to search"));
    }
    else {
        title += " ("_L1 + tr("%Ln result(s)", "", m_view->trackCount()) + ")"_L1;
        m_view->view()->setEmptyText(tr("No results"));
    }

    setWindowTitle(title);
}

void SearchDialog::showOptionsMenu()
{
    auto* menu = new QMenu(tr("Options"), this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    if(m_target == Target::Playlist) {
        auto* autoSelect = new QAction(tr("Auto-select on search"), menu);
        QObject::connect(autoSelect, &QAction::triggered, this, [this](const bool checked) {
            m_autoSelect = checked;
            m_settings->fileSet(AutoSelect, checked);
        });
        autoSelect->setCheckable(true);
        autoSelect->setChecked(m_autoSelect);
        menu->addAction(autoSelect);
    }

    if(m_target != Target::Tracks) {
        auto* showAll = new QAction(tr("Show all when search is empty"), menu);
        QObject::connect(showAll, &QAction::triggered, this, [this](const bool checked) {
            m_showAll = checked;
            m_settings->fileSet(ShowAll, checked);
            search();
        });
        showAll->setCheckable(true);
        showAll->setChecked(m_showAll);
        menu->addAction(showAll);
    }

    menu->addSeparator();
    populateHistoryMenu(menu->addMenu(tr("Recent searches")));

    auto* rememberHistory = menu->addAction(tr("Remember search history"));
    rememberHistory->setCheckable(true);
    rememberHistory->setChecked(m_settings->value<Settings::Gui::Internal::RememberSearchHistory>());
    QObject::connect(rememberHistory, &QAction::triggered, this, [this](bool checked) {
        m_settings->set<Settings::Gui::Internal::RememberSearchHistory>(checked);
    });

    menu->addSeparator();

    auto* searching = new QAction(tr("Help"), menu);
    QObject::connect(searching, &QAction::triggered, this,
                     [] { QDesktopServices::openUrl(QString::fromLatin1(Constants::Urls::Searching)); });
    menu->addAction(searching);

    QStyleOptionFrame opt;
    opt.initFrom(m_searchBar);

    const QRect rect = m_searchBar->style()->subElementRect(QStyle::SE_LineEditContents, &opt, m_searchBar);
    const QPoint pos{rect.right() - 5, rect.center().y()};

    menu->popup(m_searchBar->mapToGlobal(pos));
}

void SearchDialog::showHistoryMenu()
{
    auto* menu = new QMenu(tr("Recent searches"), this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    populateHistoryMenu(menu);
    menu->popup(m_searchBar->mapToGlobal(m_searchBar->rect().bottomLeft()));
}

void SearchDialog::populateHistoryMenu(QMenu* menu)
{
    const auto history = FyStateSettings{}.value(Settings::Gui::Internal::SearchHistory).toStringList();
    if(history.isEmpty()) {
        menu->addAction(tr("No recent searches"))->setEnabled(false);
    }

    for(const auto& query : history) {
        QString label = m_searchBar->fontMetrics().elidedText(query.simplified(), Qt::ElideRight, 400);
        label.replace(u'&', "&&"_L1);

        const auto* action = menu->addAction(label);
        QObject::connect(action, &QAction::triggered, this, [this, query] {
            setSearch(query);
            m_searchBar->setFocus(Qt::OtherFocusReason);
        });
    }

    menu->addSeparator();

    auto* remove = menu->addAction(tr("Remove current search from history"));
    remove->setEnabled(history.contains(m_searchBar->text()));
    QObject::connect(remove, &QAction::triggered, this, [this] {
        FyStateSettings stateSettings;
        auto entries = stateSettings.value(Settings::Gui::Internal::SearchHistory).toStringList();
        entries.removeAll(m_searchBar->text());
        stateSettings.setValue(Settings::Gui::Internal::SearchHistory, entries);
        m_historyRecorded = true;
    });

    auto* clear = menu->addAction(tr("Clear history"));
    clear->setEnabled(!history.isEmpty());
    QObject::connect(clear, &QAction::triggered, this, [this] {
        FyStateSettings{}.remove(Settings::Gui::Internal::SearchHistory);
        m_historyRecorded = true;
    });
}

void SearchDialog::rememberSearch()
{
    const QString query = m_searchBar->text();
    if(m_historyRecorded || query.trimmed().isEmpty()
       || !m_settings->value<Settings::Gui::Internal::RememberSearchHistory>()) {
        return;
    }

    FyStateSettings stateSettings;
    auto history = stateSettings.value(Settings::Gui::Internal::SearchHistory).toStringList();
    history.removeAll(query);
    history.prepend(query);
    const int limit = std::clamp(m_settings->value<Settings::Gui::Internal::SearchHistoryLimit>(), 1,
                                 Settings::Gui::Internal::MaxSearchHistoryLimit);
    stateSettings.setValue(Settings::Gui::Internal::SearchHistory, history.mid(0, limit));
    m_historyRecorded = true;
}

void SearchDialog::selectInPlaylist()
{
    if(m_target != Target::Playlist) {
        return;
    }

    std::vector<int> trackIds;

    const auto selected = m_view->view()->selectionModel()->selectedIndexes();
    for(const QModelIndex& index : selected) {
        trackIds.emplace_back(index.data(PlaylistItem::Role::TrackId).toInt());
    }

    m_playlistInteractor->playlistController()->uiController()->selectTrackIds(trackIds);
}

void SearchDialog::saveState()
{
    QJsonObject layout;
    m_view->saveLayoutData(layout);
    layout["Geometry"_L1] = QString::fromUtf8(saveGeometry().toBase64());

    const QByteArray state = QJsonDocument{layout}.toJson(QJsonDocument::Compact).toBase64();

    if(m_target == Target::Playlist) {
        m_settings->fileSet(PlaylistState, state);
    }
    else {
        m_settings->fileSet(LibraryState, state);
    }
}

void SearchDialog::loadState()
{
    QByteArray state;

    if(m_target == Target::Playlist) {
        state = m_settings->fileValue(PlaylistState).toByteArray();
    }
    else {
        state = m_settings->fileValue(LibraryState).toByteArray();
    }

    if(!state.isEmpty()) {
        const QJsonObject layout = QJsonDocument::fromJson(QByteArray::fromBase64(state)).object();
        if(!layout.isEmpty()) {
            m_view->loadLayoutData(layout);

            if(layout.contains("Geometry"_L1)) {
                restoreGeometry(QByteArray::fromBase64(layout.value("Geometry"_L1).toString().toUtf8()));
            }
        }
    }

    m_view->finalise();
}
} // namespace Fooyin

#include "moc_searchdialog.cpp"
