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

#include "librarygeneralpage.h"

#include "core/internalcoresettings.h"
#include "gui/dialog/libraryexclusionsdialog.h"
#include "librarymodel.h"

#include <core/coresettings.h>
#include <core/library/libraryinfo.h>
#include <core/library/musiclibrary.h>
#include <gui/guiconstants.h>
#include <gui/iconloader.h>
#include <gui/widgets/extendabletableview.h>
#include <gui/widgets/hintlabel.h>
#include <utils/fypaths.h>
#include <utils/settings/settingsmanager.h>
#include <utils/utils.h>

#include <QCheckBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QToolButton>

using namespace Qt::StringLiterals;

namespace Fooyin {
class LibraryTableView : public ExtendableTableView
{
    Q_OBJECT

public:
    using ExtendableTableView::ExtendableTableView;

protected:
    void setupContextActions(QMenu* menu, const QPoint& pos) override;

Q_SIGNALS:
    void refreshLibrary(const Fooyin::LibraryInfo& info);
    void rescanLibrary(const Fooyin::LibraryInfo& info);
    void cancelLibraryScan(int id);
    void manageExclusions(const Fooyin::LibraryInfo& info);
};

void LibraryTableView::setupContextActions(QMenu* menu, const QPoint& pos)
{
    const QModelIndex index = indexAt(pos);
    if(!index.isValid()) {
        return;
    }

    const auto library    = index.data(LibraryModel::Info).value<LibraryInfo>();
    const int scanId      = index.data(LibraryModel::ScanRequestId).toInt();
    const bool isPending  = library.status == LibraryInfo::Status::Pending;
    const bool isScanning = library.status == LibraryInfo::Status::Scanning && scanId >= 0;

    auto* refresh = new QAction(tr("&Scan for changes"), menu);
    refresh->setEnabled(!isPending && !isScanning);
    QObject::connect(refresh, &QAction::triggered, this, [this, library]() { Q_EMIT refreshLibrary(library); });

    auto* rescan = new QAction(tr("&Reload tracks"), menu);
    rescan->setEnabled(!isPending && !isScanning);
    QObject::connect(rescan, &QAction::triggered, this, [this, library]() { Q_EMIT rescanLibrary(library); });

    menu->addAction(refresh);
    menu->addAction(rescan);

    if(isScanning) {
        auto* cancel = new QAction(tr("&Cancel scan"), menu);
        Gui::setThemeIcon(cancel, Constants::Icons::Close);
        QObject::connect(cancel, &QAction::triggered, this, [this, scanId]() { Q_EMIT cancelLibraryScan(scanId); });
        menu->addSeparator();
        menu->addAction(cancel);
    }

    if(library.id >= 0 && !isPending) {
        menu->addSeparator();
        const auto* exclusions = menu->addAction(tr("Exclusions…"));
        QObject::connect(exclusions, &QAction::triggered, this,
                         [this, library]() { Q_EMIT manageExclusions(library); });
    }
}

class LibraryGeneralPageWidget : public SettingsPageWidget
{
    Q_OBJECT

public:
    explicit LibraryGeneralPageWidget(LibraryManager* libraryManager, MusicLibrary* library, SettingsManager* settings);

    void load() override;
    void apply() override;
    void reset() override;

private:
    void addLibrary() const;
    [[nodiscard]] LibraryInfo selectedLibrary() const;
    void manageExclusions(const LibraryInfo& info) const;

    LibraryManager* m_libraryManager;
    MusicLibrary* m_library;
    SettingsManager* m_settings;

    LibraryTableView* m_libraryView;
    LibraryModel* m_model;
    QToolButton* m_manageExclusions;

    QLineEdit* m_restrictTypes;
    QLineEdit* m_excludeTypes;

    QCheckBox* m_autoRefresh;
    QCheckBox* m_monitorLibraryDirectories;
    QCheckBox* m_monitorTrackFiles;
    QCheckBox* m_markUnavailable;
    QCheckBox* m_markUnavailableStart;
};

LibraryGeneralPageWidget::LibraryGeneralPageWidget(LibraryManager* libraryManager, MusicLibrary* library,
                                                   SettingsManager* settings)
    : m_libraryManager{libraryManager}
    , m_library{library}
    , m_settings{settings}
    , m_libraryView{new LibraryTableView(this)}
    , m_model{new LibraryModel(m_libraryManager, this)}
    , m_manageExclusions{new QToolButton(this)}
    , m_restrictTypes{new QLineEdit(this)}
    , m_excludeTypes{new QLineEdit(this)}
    , m_autoRefresh{new QCheckBox(tr("Auto refresh on startup"), this)}
    , m_monitorLibraryDirectories{new QCheckBox(tr("Monitor library directories"), this)}
    , m_monitorTrackFiles{new QCheckBox(tr("Monitor track files"), this)}
    , m_markUnavailable{new QCheckBox(tr("Mark unavailable tracks on playback"), this)}
    , m_markUnavailableStart{new QCheckBox(tr("Mark unavailable tracks on startup"), this)}
{
    m_libraryView->setExtendableModel(m_model);

    // Hide Id column
    m_libraryView->hideColumn(0);

    m_libraryView->setExtendableColumn(1);
    m_libraryView->verticalHeader()->hide();
    m_libraryView->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);

    m_manageExclusions->setText(tr("Exclusions…"));
    m_manageExclusions->setToolTip(tr("Manage excluded files and folders for the selected library"));
    m_manageExclusions->setEnabled(false);
    m_libraryView->addCustomTool(m_manageExclusions);

    QObject::connect(m_libraryView->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this]() {
        const auto info = selectedLibrary();
        m_manageExclusions->setEnabled(info.id >= 0 && info.status != LibraryInfo::Status::Pending);
    });
    QObject::connect(m_manageExclusions, &QToolButton::clicked, this,
                     [this]() { manageExclusions(selectedLibrary()); });
    QObject::connect(m_libraryView, &LibraryTableView::manageExclusions, this,
                     &LibraryGeneralPageWidget::manageExclusions);

    m_autoRefresh->setToolTip(tr("Scan libraries for changes on startup"));
    m_monitorLibraryDirectories->setToolTip(
        tr("Watch library directories for external changes such as new or removed files"));
    m_monitorTrackFiles->setToolTip(tr("Watch individual track files for tag changes"));

    auto* fileTypesGroup  = new QGroupBox(tr("File Types"), this);
    auto* fileTypesLayout = new QGridLayout(fileTypesGroup);

    int row{0};
    fileTypesLayout->addWidget(new QLabel(tr("Restrict to") + ":"_L1, this), row, 0);
    fileTypesLayout->addWidget(m_restrictTypes, row++, 1);
    fileTypesLayout->addWidget(new QLabel(tr("Exclude") + ":"_L1, this), row, 0);
    fileTypesLayout->addWidget(m_excludeTypes, row++, 1);
    //: Example of semicolon-separated file extensions (e.g. mp3;m4a)
    fileTypesLayout->addWidget(new HintLabel(tr("e.g. ‘%1’").arg("mp3;m4a"_L1), this), row++, 1);
    fileTypesLayout->setColumnStretch(1, 1);

    auto* scanningGroup  = new QGroupBox(tr("Scanning"), this);
    auto* scanningLayout = new QGridLayout(scanningGroup);

    row = 0;
    scanningLayout->addWidget(m_autoRefresh, row++, 0);
    scanningLayout->addWidget(m_monitorLibraryDirectories, row++, 0);
    scanningLayout->addWidget(m_monitorTrackFiles, row++, 0);

    auto* availabilityGroup  = new QGroupBox(tr("Availability"), this);
    auto* availabilityLayout = new QGridLayout(availabilityGroup);

    row = 0;
    availabilityLayout->addWidget(m_markUnavailable, row++, 0);
    availabilityLayout->addWidget(m_markUnavailableStart, row++, 0);

    auto* mainLayout = new QGridLayout(this);

    row = 0;
    mainLayout->addWidget(m_libraryView, row++, 0, 1, 2);

    if(Utils::isFlatpak()) {
        auto* flatpakHelp = new QToolButton(this);
        flatpakHelp->setText(tr("Flatpak help…"));
        QObject::connect(flatpakHelp, &QToolButton::clicked, this, [this] {
            QMessageBox messageBox{
                QMessageBox::Information, tr("Music Libraries in Flatpak"), {}, QMessageBox::Ok, this};
            messageBox.setTextFormat(Qt::RichText);
            messageBox.setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
            messageBox.setText(
                tr("<p>The Flatpak already permits access to common music locations. If a music directory is not "
                   "shown in the directory picker, cannot be read, or becomes unavailable after restarting fooyin, "
                   "grant access to that directory under <code>Filesystem</code> in Flatseal, or run the following "
                   "command after replacing the example path:</p>"
                   "<pre>flatpak override --user --filesystem=&quot;/path/to/music&quot; org.fooyin.fooyin</pre>"
                   "<p>Restart fooyin after changing its permissions.</p>"));
            messageBox.exec();
        });
        m_libraryView->addCustomTool(flatpakHelp);
    }

    mainLayout->addWidget(fileTypesGroup, row++, 0, 1, 2);
    mainLayout->addWidget(scanningGroup, row, 0);
    mainLayout->addWidget(availabilityGroup, row++, 1);
    mainLayout->setRowStretch(row, 1);
    mainLayout->setColumnStretch(0, 1);
    mainLayout->setColumnStretch(1, 1);

    QObject::connect(m_model, &LibraryModel::processingChanged, m_libraryView,
                     [view = m_libraryView](bool processing) { view->setEnabled(!processing); });
    QObject::connect(m_model, &LibraryModel::requestAddLibrary, this, &LibraryGeneralPageWidget::addLibrary);
    QObject::connect(m_libraryView, &LibraryTableView::refreshLibrary, m_library, &MusicLibrary::refresh);
    QObject::connect(m_libraryView, &LibraryTableView::rescanLibrary, m_library, &MusicLibrary::rescan);
    QObject::connect(m_libraryView, &LibraryTableView::cancelLibraryScan, m_library, &MusicLibrary::cancelScan);
    QObject::connect(m_library, &MusicLibrary::scanProgress, m_model, &LibraryModel::setScanProgress);
    QObject::connect(m_monitorLibraryDirectories, &QCheckBox::toggled, m_monitorTrackFiles, &QWidget::setEnabled);
}

void LibraryGeneralPageWidget::load()
{
    m_model->populate();

    const QStringList restrictExtensions
        = m_settings->fileValue(Settings::Core::Internal::LibraryRestrictTypes).toStringList();
    const QStringList excludeExtensions
        = m_settings->fileValue(Settings::Core::Internal::LibraryExcludeTypes, QStringList{u"cue"_s}).toStringList();

    m_restrictTypes->setText(restrictExtensions.join(u';'));
    m_excludeTypes->setText(excludeExtensions.join(u';'));

    m_autoRefresh->setChecked(m_settings->value<Settings::Core::AutoRefresh>());
    m_monitorLibraryDirectories->setChecked(m_settings->value<Settings::Core::Internal::MonitorLibraryDirectories>());
    m_monitorTrackFiles->setChecked(m_settings->value<Settings::Core::Internal::MonitorTrackFiles>());
    m_monitorTrackFiles->setEnabled(m_monitorLibraryDirectories->isChecked());
    m_markUnavailable->setChecked(m_settings->fileValue(Settings::Core::Internal::MarkUnavailable, false).toBool());
    m_markUnavailableStart->setChecked(
        m_settings->fileValue(Settings::Core::Internal::MarkUnavailableStartup, false).toBool());
}

void LibraryGeneralPageWidget::apply()
{
    m_model->processQueue();

    m_settings->fileSet(Settings::Core::Internal::LibraryRestrictTypes,
                        m_restrictTypes->text().split(u';', Qt::SkipEmptyParts));
    m_settings->fileSet(Settings::Core::Internal::LibraryExcludeTypes,
                        m_excludeTypes->text().split(u';', Qt::SkipEmptyParts));

    m_settings->set<Settings::Core::AutoRefresh>(m_autoRefresh->isChecked());
    m_settings->set<Settings::Core::Internal::MonitorLibraryDirectories>(m_monitorLibraryDirectories->isChecked());
    m_settings->set<Settings::Core::Internal::MonitorTrackFiles>(m_monitorTrackFiles->isChecked());
    m_settings->fileSet(Settings::Core::Internal::MarkUnavailable, m_markUnavailable->isChecked());
    m_settings->fileSet(Settings::Core::Internal::MarkUnavailableStartup, m_markUnavailableStart->isChecked());
}

void LibraryGeneralPageWidget::reset()
{
    m_settings->fileRemove(Settings::Core::Internal::LibraryRestrictTypes);
    m_settings->fileRemove(Settings::Core::Internal::LibraryExcludeTypes);

    m_settings->reset<Settings::Core::AutoRefresh>();
    m_settings->reset<Settings::Core::Internal::MonitorLibraryDirectories>();
    m_settings->reset<Settings::Core::Internal::MonitorTrackFiles>();
    m_settings->fileRemove(Settings::Core::Internal::MarkUnavailable);
    m_settings->fileRemove(Settings::Core::Internal::MarkUnavailableStartup);
}

void LibraryGeneralPageWidget::addLibrary() const
{
    const QString dir = QFileDialog::getExistingDirectory(m_libraryView, tr("Directory"), QDir::homePath(),
                                                          QFileDialog::DontResolveSymlinks);

    if(dir.isEmpty()) {
        m_model->markForAddition({});
        return;
    }

    const QFileInfo info{QDir::cleanPath(dir)};
    const QString name = info.fileName();

    m_model->markForAddition({.name = name, .path = dir});
}

LibraryInfo LibraryGeneralPageWidget::selectedLibrary() const
{
    const auto indexes = m_libraryView->selectionModel()->selectedIndexes();
    if(indexes.empty() || std::ranges::any_of(indexes, [&indexes](const QModelIndex& index) {
           return index.row() != indexes.front().row();
       })) {
        return {};
    }
    return indexes.front().data(LibraryModel::Info).value<LibraryInfo>();
}

void LibraryGeneralPageWidget::manageExclusions(const LibraryInfo& info) const
{
    if(info.id >= 0 && m_library->libraryInfo(info.id)) {
        LibraryExclusionsDialog dialog{info, m_library, m_libraryManager, m_libraryView};
        dialog.exec();
    }
}

LibraryGeneralPage::LibraryGeneralPage(LibraryManager* libraryManager, MusicLibrary* library, SettingsManager* settings,
                                       QObject* parent)
    : SettingsPage{settings->settingsDialog(), parent}
{
    setId(Constants::Page::LibraryGeneral);
    setName(tr("General"));
    setCategory({tr("Library")});
    setWidgetCreator([libraryManager, library, settings] {
        return new LibraryGeneralPageWidget(libraryManager, library, settings);
    });
}
} // namespace Fooyin

#include "librarygeneralpage.moc"
#include "moc_librarygeneralpage.cpp"
