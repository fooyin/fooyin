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

#include "librarymenu.h"

#include "dialog/statisticsdialog.h"
#include "internalguisettings.h"
#include "trackstatisticsdialog.h"

#include <core/application.h>
#include <core/database/database.h>
#include <core/database/generaldatabase.h>
#include <core/database/trackdatabase.h>
#include <core/library/librarymanager.h>
#include <gui/guiconstants.h>
#include <gui/iconloader.h>
#include <gui/statusevent.h>
#include <gui/widgets/elapsedprogressdialog.h>
#include <utils/actions/actioncontainer.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/settings/settingsdialogcontroller.h>
#include <utils/settings/settingsmanager.h>
#include <utils/utils.h>

#include <QAction>
#include <QActionGroup>
#include <QFileDialog>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>

using namespace Qt::StringLiterals;

constexpr auto RecentlyPlayedQuery = "lastplayed DURING LAST 2 WEEKS SORT DESCENDING BY %lastplayed%"_L1;
constexpr auto RecentlyAddedQuery  = "addedtime DURING LAST 2 WEEKS SORT DESCENDING BY %addedtime%"_L1;

namespace Fooyin {
LibraryMenu::LibraryMenu(Application* core, ActionManager* actionManager, QObject* parent)
    : QObject{parent}
    , m_dbExecutor{&core->database()->executor()}
    , m_library{core->library()}
    , m_libraryManager{core->libraryManager()}
    , m_activeLibraryScanId{-1}
{
    auto* libraryMenu = actionManager->actionContainer(Constants::Menus::Library);

    const QStringList libraryCategory = {tr("Library")};

    auto* dbMenu = actionManager->createMenu(Constants::Menus::Database);
    dbMenu->menu()->setTitle(tr("&Database"));

    auto* cleanDb = new QAction(tr("&Clean"), this);
    cleanDb->setStatusTip(tr("Remove non-library tracks not in any playlists and expired playback statistics"));
    dbMenu->addAction(cleanDb);
    QObject::connect(cleanDb, &QAction::triggered, this, &LibraryMenu::cleanupDatabase);

    auto* optimiseDb = new QAction(tr("&Optimise"), this);
    optimiseDb->setStatusTip(tr("Reduce disk usage and improve query performance"));
    dbMenu->addAction(optimiseDb);
    QObject::connect(optimiseDb, &QAction::triggered, this, &LibraryMenu::optimiseDatabase);

    auto* removeUnavailable = new QAction(tr("Remove &unavailable tracks"), this);
    removeUnavailable->setStatusTip(tr("Remove unavailable tracks from the database and libraries"));
    dbMenu->addAction(removeUnavailable);
    QObject::connect(removeUnavailable, &QAction::triggered, this, &LibraryMenu::removeUnavailbleTracks);

    dbMenu->addSeparator();
    auto* resetStatistics        = new QAction(tr("Reset track statistics…"), this);
    auto* resetStatisticsCommand = actionManager->registerAction(resetStatistics, "Library.ResetPlaybackStatistics");
    resetStatisticsCommand->setCategories(libraryCategory);
    resetStatistics->setStatusTip(
        tr("Reset track statistics for all library tracks and their shared statistics groups"));
    dbMenu->addAction(resetStatisticsCommand);
    QObject::connect(resetStatistics, &QAction::triggered, this, [this, core] {
        TrackStatisticsDialog::openReset(m_library, core->settingsManager(), m_library->libraryTracks(),
                                         Utils::getMainWindow());
    });

    auto* refreshLibrary = new QAction(tr("&Scan for changes"), this);
    Gui::setThemeIcon(refreshLibrary, Constants::Icons::RescanLibrary);
    refreshLibrary->setStatusTip(tr("Update tracks in libraries which have been modified on disk"));
    auto* refreshLibraryCmd = actionManager->registerAction(refreshLibrary, Constants::Actions::Refresh);
    refreshLibraryCmd->setCategories(libraryCategory);
    QObject::connect(refreshLibrary, &QAction::triggered, core->library(), &MusicLibrary::refreshAll);

    auto* refreshFolder = new QAction(tr("Scan &folder for changes…"), this);
    Gui::setThemeIcon(refreshFolder, Constants::Icons::RescanLibrary);
    refreshFolder->setStatusTip(tr("Scan a library folder and its subfolders for changes"));
    auto* refreshFolderCmd = actionManager->registerAction(refreshFolder, Constants::Actions::RefreshFolder);
    refreshFolderCmd->setCategories(libraryCategory);
    refreshFolder->setEnabled(m_libraryManager->hasLibrary());
    QObject::connect(m_libraryManager, &LibraryManager::librariesChanged, this,
                     [this, refreshFolder] { refreshFolder->setEnabled(m_libraryManager->hasLibrary()); });
    QObject::connect(refreshFolder, &QAction::triggered, this, [this, core] { scanFolder(core); });

    auto* rescanLibrary = new QAction(tr("&Reload tracks"), this);
    Gui::setThemeIcon(rescanLibrary, Constants::Icons::RescanLibrary);
    rescanLibrary->setStatusTip(tr("Reload metadata from files for all tracks in libraries"));
    auto* rescanLibraryCmd = actionManager->registerAction(rescanLibrary, Constants::Actions::Rescan);
    rescanLibraryCmd->setCategories(libraryCategory);
    QObject::connect(rescanLibrary, &QAction::triggered, core->library(), &MusicLibrary::rescanAll);

    auto* search = new QAction(tr("S&earch"), this);
    search->setStatusTip(tr("Search all libraries"));
    auto* searchCmd = actionManager->registerAction(search, Constants::Actions::SearchLibrary);
    searchCmd->setCategories(libraryCategory);
    QObject::connect(search, &QAction::triggered, this, [this] { Q_EMIT requestSearch({}); });

    auto* recentlyPlayed = new QAction(tr("Show Recently &Played"), this);
    recentlyPlayed->setStatusTip(tr("Show tracks played in the last few weeks"));
    auto* recentlyPlayedCmd = actionManager->registerAction(recentlyPlayed, "Library.ShowRecentlyPlayed");
    recentlyPlayedCmd->setCategories(libraryCategory);
    QObject::connect(recentlyPlayed, &QAction::triggered, this, [this] { Q_EMIT requestSearch(RecentlyPlayedQuery); });

    auto* recentlyAdded = new QAction(tr("Show Recently &Added"), this);
    recentlyAdded->setStatusTip(tr("Show tracks added in the last few weeks"));
    auto* recentlyAddedCmd = actionManager->registerAction(recentlyAdded, "Library.ShowRecentlyAdded");
    recentlyAddedCmd->setCategories(libraryCategory);
    QObject::connect(recentlyAdded, &QAction::triggered, this, [this] { Q_EMIT requestSearch(RecentlyAddedQuery); });

    auto* quickSearch = new QAction(tr("&Quick Search"), this);
    quickSearch->setStatusTip(tr("Show quick search popup"));
    auto* quickSearchCmd = actionManager->registerAction(quickSearch, Constants::Actions::QuickSearch);
    quickSearchCmd->setCategories(libraryCategory);
    QObject::connect(quickSearch, &QAction::triggered, this, &LibraryMenu::requestQuickSearch);

    auto* statistics = new QAction(tr("S&tatistics"), this);
    statistics->setStatusTip(tr("Show library statistics, listening statistics and playback history"));
    auto* statisticsCmd = actionManager->registerAction(statistics, Constants::Actions::Statistics);
    statisticsCmd->setCategories(libraryCategory);
    QObject::connect(statistics, &QAction::triggered, this, [this, core] {
        auto* dialog = new StatisticsDialog(core->playbackHistoryService(), core->library(), core->libraryManager(),
                                            core->settingsManager(), Utils::getMainWindow());
        QObject::connect(dialog, &StatisticsDialog::showLibraryTracks, this, &LibraryMenu::showLibraryTracks);
        dialog->show();
        dialog->raise();
        dialog->activateWindow();
    });

    auto* openSettings = new QAction(tr("&Configure"), this);
    Gui::setThemeIcon(openSettings, Constants::Icons::Settings);
    openSettings->setStatusTip(tr("Open the library page in the settings dialog"));
    auto* openSettingsCmd = actionManager->registerAction(openSettings, "Library.Configure");
    openSettingsCmd->setCategories(libraryCategory);
    QObject::connect(openSettings, &QAction::triggered, this, [core] {
        core->settingsManager()->settingsDialog()->openAtPage(Constants::Page::LibraryGeneral);
    });

    auto* cancelScan = new QAction(tr("Cancel current scan"), this);
    Gui::setThemeIcon(cancelScan, Constants::Icons::Close);
    cancelScan->setVisible(false);
    cancelScan->setStatusTip(tr("Cancel the current library scan"));

    QObject::connect(m_library, &MusicLibrary::scanProgress, this, [this, cancelScan](const ScanProgress& progress) {
        const bool activeLibraryScan = progress.type == ScanRequest::Library && progress.id >= 0
                                    && progress.phase != ScanProgress::Phase::Finished;

        if(activeLibraryScan) {
            m_activeLibraryScanId = progress.id;
            cancelScan->setText(tr("Cancel current scan"));
            cancelScan->setStatusTip(tr("Cancel the current scan"));
            cancelScan->setVisible(true);
        }
        else {
            m_activeLibraryScanId = -1;
            cancelScan->setVisible(false);
        }
    });
    QObject::connect(cancelScan, &QAction::triggered, this, [this] {
        if(m_activeLibraryScanId >= 0) {
            m_library->cancelScan(m_activeLibraryScanId);
        }
    });
    QObject::connect(m_library, &MusicLibrary::scanSummary, this,
                     [](int id, const ScanRequest::Type type, const ScanSummaryCounts& summary) {
                         if(type != ScanRequest::Library || id < 0) {
                             return;
                         }

                         StatusEvent::post(tr("Library scan finished: %1, %2, %3")
                                               .arg(tr("%Ln track(s) added", "", summary.added),
                                                    tr("%Ln track(s) updated", "", summary.updated),
                                                    tr("%Ln track(s) removed", "", summary.removed)));
                     });

    auto* switchMenu = new QMenu(tr("Switch &Library"), libraryMenu->menu());
    setupSwitchMenu(switchMenu, actionManager);
    libraryMenu->addAction(switchMenu->menuAction());
    libraryMenu->addSeparator();
    libraryMenu->addAction(refreshLibraryCmd);
    libraryMenu->addAction(refreshFolderCmd);
    libraryMenu->addAction(rescanLibraryCmd);
    libraryMenu->addAction(cancelScan);
    libraryMenu->addSeparator();
    libraryMenu->addMenu(dbMenu);
    libraryMenu->addAction(searchCmd);
    libraryMenu->addAction(quickSearchCmd);
    libraryMenu->addSeparator();
    libraryMenu->addAction(recentlyPlayedCmd);
    libraryMenu->addAction(recentlyAddedCmd);
    libraryMenu->addSeparator();
    libraryMenu->addAction(statisticsCmd);
    libraryMenu->addAction(openSettingsCmd);
}

void LibraryMenu::setupSwitchMenu(QMenu* menu, ActionManager* actionManager)
{
    auto* group = new QActionGroup(menu);

    const auto updateSelection = [this] {
        const auto selection = m_library->activeLibrarySelection();
        for(const auto& [id, action] : m_switchActions) {
            action->setChecked(id < 0 ? selection.empty() : selection.size() == 1 && selection.contains(id));
        }
    };

    const auto updateMenu = [this, menu, group, actionManager, updateSelection] {
        const auto& libraries = m_libraryManager->allLibraries();
        menu->menuAction()->setVisible(libraries.size() > 1);
        menu->clear();

        const auto commandId = [](int id) {
            return id < 0 ? Id{"Library.Switch.All"} : Id{u"Library.Switch.%1"_s.arg(id)};
        };

        std::erase_if(m_switchActions, [&](const auto& entry) {
            const auto& [id, action] = entry;
            if(id < 0 || libraries.contains(id)) {
                return false;
            }
            actionManager->unregisterAction(action, commandId(id));
            action->deleteLater();
            return true;
        });

        const auto addLibrary = [&](int id, const QString& name) {
            auto*& action      = m_switchActions[id];
            const QString text = QString{name}.replace(u'&', u"&&"_s);
            if(!action) {
                action = new QAction(text, this);
                action->setCheckable(true);
                auto* command = actionManager->registerAction(action, commandId(id));
                command->setCategories({tr("Library"), tr("Switch")});
                command->setAttribute(ProxyAction::UpdateText);
                group->addAction(command->action());
                QObject::connect(action, &QAction::triggered, this, [this, id] {
                    if(id < 0) {
                        m_library->clearActiveLibrarySelection();
                    }
                    else {
                        m_library->setActiveLibrarySelection({id});
                    }
                });
            }
            action->setText(text);
            auto* command = actionManager->command(commandId(id));
            command->setDescription(name);
            menu->addAction(command->action());
        };

        addLibrary(-1, tr("All Libraries"));
        menu->addSeparator();
        for(const auto& [id, info] : libraries) {
            addLibrary(id, info.name);
        }
        updateSelection();
        Q_EMIT actionManager->commandsChanged();
    };

    updateMenu();
    QObject::connect(m_libraryManager, &LibraryManager::librariesChanged, menu, updateMenu);
    QObject::connect(m_library, &MusicLibrary::activeLibrarySelectionChanged, this, updateSelection);
}

void LibraryMenu::scanFolder(Application* core)
{
    const auto& libraries = core->libraryManager()->allLibraries();
    if(libraries.empty()) {
        return;
    }

    auto* settings = core->settingsManager();
    QString start  = settings->fileValue(Settings::Gui::Internal::LastScanFolder).toString();
    if(start.isEmpty() || !m_library->libraryForPath(start)) {
        start = libraries.begin()->second.path;
    }

    const QString folder
        = QFileDialog::getExistingDirectory(Utils::getMainWindow(), tr("Scan Folder for Changes"), start,
                                            QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
    if(folder.isEmpty()) {
        return;
    }

    if(!core->refreshLibraryFolder(folder)) {
        QMessageBox::warning(
            Utils::getMainWindow(), tr("Scan Folder for Changes"),
            tr("The selected folder is outside your music libraries. Choose a folder within an existing library."));
        return;
    }

    settings->fileSet(Settings::Gui::Internal::LastScanFolder, folder);
}

void LibraryMenu::removeUnavailbleTracks()
{
    auto* progress
        = new ElapsedProgressDialog(tr("Removing unavailable tracks…"), tr("Stop"), 0, 1, Utils::getMainWindow());
    progress->setAttribute(Qt::WA_DeleteOnClose);
    progress->setValue(0);
    progress->setShowRemaining(false);
    progress->setWindowTitle(tr("Removing unavailable tracks"));

    m_deleteRequest = m_library->removeUnavailbleTracks();

    const QPointer progressGuard{progress};
    m_deleteRequest.finished.then(this, [this, progressGuard](const WriteResult& /*result*/) {
        if(progressGuard) {
            progressGuard->setValue(1);
            progressGuard->deleteLater();
        }
        m_deleteRequest = {};
    });

    QObject::connect(progress, &ElapsedProgressDialog::cancelled, progress, [this, progress] {
        if(m_deleteRequest.cancel) {
            m_deleteRequest.cancel();
        }
        m_deleteRequest = {};
        progress->deleteLater();
    });
}

void LibraryMenu::optimiseDatabase()
{
    StatusEvent::post(tr("Optimising database…"), 0);

    m_dbExecutor
        ->submit([](const DbConnectionProvider& dbProvider) {
            if(!dbProvider.db().isOpen()) {
                return false;
            }
            GeneralDatabase generalDb;
            generalDb.initialise(dbProvider);

            generalDb.optimiseDatabase();
            return true;
        })
        .onFailed([] { return false; })
        .then(this, [](bool optimised) {
            StatusEvent::post(optimised ? tr("Database optimised") : tr("Could not optimise database."));
        });
}

void LibraryMenu::cleanupDatabase()
{
    StatusEvent::post(tr("Cleaning database…"), 0);

    m_dbExecutor
        ->submit([](const DbConnectionProvider& dbProvider) {
            if(!dbProvider.db().isOpen()) {
                return false;
            }
            TrackDatabase trackDb;
            trackDb.initialise(dbProvider);

            trackDb.cleanupTracks();
            return true;
        })
        .onFailed([] { return false; })
        .then(this, [](bool cleaned) {
            StatusEvent::post(cleaned ? tr("Database cleaned") : tr("Could not clean database."));
        });
}
} // namespace Fooyin

#include "moc_librarymenu.cpp"
