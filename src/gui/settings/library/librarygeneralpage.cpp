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
#include "internalguisettings.h"
#include "librarymodel.h"

#include <core/coresettings.h>
#include <core/library/libraryinfo.h>
#include <core/library/librarymanager.h>
#include <core/library/librarysourceregistry.h>
#include <core/library/musiclibrary.h>
#include <gui/guiconstants.h>
#include <gui/iconloader.h>
#include <gui/plugins/librarysourceguiplugin.h>
#include <gui/widgets/extendabletableview.h>
#include <gui/widgets/hintlabel.h>
#include <utils/fypaths.h>
#include <utils/helpers.h>
#include <utils/settings/settingsmanager.h>
#include <utils/utils.h>

#include <QCheckBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QToolButton>

#include <map>
#include <ranges>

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
    void setupLibraryActions(QMenu* menu, const Fooyin::LibraryInfo& info);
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
    QObject::connect(refresh, &QAction::triggered, this, [this, library] { Q_EMIT refreshLibrary(library); });

    auto* rescan = new QAction(tr("&Reload tracks"), menu);
    rescan->setEnabled(!isPending && !isScanning);
    QObject::connect(rescan, &QAction::triggered, this, [this, library] { Q_EMIT rescanLibrary(library); });

    menu->addAction(refresh);
    menu->addAction(rescan);

    if(isScanning) {
        auto* cancel = new QAction(tr("&Cancel scan"), menu);
        Gui::setThemeIcon(cancel, Constants::Icons::Close);
        QObject::connect(cancel, &QAction::triggered, this, [this, scanId] { Q_EMIT cancelLibraryScan(scanId); });
        menu->addSeparator();
        menu->addAction(cancel);
    }

    Q_EMIT setupLibraryActions(menu, library);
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
    void setupLibraryActions(QMenu* menu, const LibraryInfo& info) const;
    void updateAddMenu();
    void addLocalFolder() const;

    [[nodiscard]] LibrarySourceGuiPlugin* sourceGui(const QString& providerId) const;
    void setupSource(const LibrarySourceSetupContext& context, const LibraryInfo& library = {}) const;
    void addSource(const LibrarySourceDescriptor& provider) const;

    [[nodiscard]] bool canConfigureSource(const LibraryInfo& library) const;
    void configureSource(const LibraryInfo& library) const;

    void lastLibraryOfConnectionRemoved(const QString& uuid, const QString& name);
    void confirmConnectionRemoval();

    [[nodiscard]] LibraryInfo selectedLibrary() const;
    void manageExclusions(const LibraryInfo& info) const;

    LibraryManager* m_libraryManager;
    MusicLibrary* m_library;
    SettingsManager* m_settings;

    LibraryTableView* m_libraryView;
    LibraryModel* m_model;
    std::map<QString, QString> m_unusedConnections;
    QToolButton* m_manageExclusions;
    QToolButton* m_configureSource;
    QLineEdit* m_restrictTypes;
    QLineEdit* m_excludeTypes;

    QCheckBox* m_rememberLastLibrary;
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
    , m_configureSource{new QToolButton(this)}
    , m_restrictTypes{new QLineEdit(this)}
    , m_excludeTypes{new QLineEdit(this)}
    , m_rememberLastLibrary{new QCheckBox(tr("Restore the last selected library on startup"), this)}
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

    m_libraryView->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_libraryView->addRowAction()->setText(tr("Add Library"));
    m_libraryView->removeRowAction()->setText(tr("Remove Library"));
    m_libraryView->addCustomTool(m_libraryView->removeRowButton(), Qt::AlignRight);

    updateAddMenu();
    QObject::connect(m_libraryManager->sourceRegistry().get(), &LibrarySourceRegistry::providersChanged, this,
                     &LibraryGeneralPageWidget::updateAddMenu);

    m_configureSource->setText(tr("Configure…"));
    m_libraryView->addCustomTool(m_configureSource);
    QObject::connect(m_configureSource, &QToolButton::clicked, this, [this] { configureSource(selectedLibrary()); });

    m_manageExclusions->setText(tr("Manage Exclusions…"));
    m_manageExclusions->setToolTip(tr("Manage excluded files and folders for the selected library"));
    m_libraryView->addCustomTool(m_manageExclusions);

    const auto updateActions = [this] {
        const auto info = selectedLibrary();
        m_libraryView->removeRowAction()->setEnabled(m_libraryView->selectionModel()->hasSelection());
        m_manageExclusions->setEnabled(info.id >= 0 && info.status != LibraryInfo::Status::Pending);
        m_configureSource->setEnabled(canConfigureSource(info));
    };
    QObject::connect(m_libraryView->selectionModel(), &QItemSelectionModel::selectionChanged, this, updateActions);
    QObject::connect(m_model, &LibraryModel::dataChanged, this, updateActions);
    QObject::connect(m_model, &LibraryModel::modelReset, this, updateActions);
    QObject::connect(m_model, &LibraryModel::processingChanged, this, updateActions);
    updateActions();

    QObject::connect(m_manageExclusions, &QToolButton::clicked, this, [this] { manageExclusions(selectedLibrary()); });
    QObject::connect(m_libraryView, &LibraryTableView::setupLibraryActions, this,
                     &LibraryGeneralPageWidget::setupLibraryActions);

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

    mainLayout->addWidget(m_rememberLastLibrary, row++, 0, 1, 2);
    mainLayout->addWidget(fileTypesGroup, row++, 0, 1, 2);
    mainLayout->addWidget(scanningGroup, row, 0);
    mainLayout->addWidget(availabilityGroup, row++, 1);
    mainLayout->setRowStretch(row, 1);
    mainLayout->setColumnStretch(0, 1);
    mainLayout->setColumnStretch(1, 1);

    QObject::connect(m_model, &LibraryModel::processingChanged, m_libraryView,
                     [view = m_libraryView](bool processing) { view->setEnabled(!processing); });
    QObject::connect(m_model, &LibraryModel::lastLibraryRemoved, this,
                     &LibraryGeneralPageWidget::lastLibraryOfConnectionRemoved);
    QObject::connect(m_model, &LibraryModel::requestAddLibrary, this, &LibraryGeneralPageWidget::addLocalFolder);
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

    m_rememberLastLibrary->setChecked(
        m_settings->fileValue(Settings::Gui::Internal::RememberLastLibrary, false).toBool());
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

    m_settings->fileSet(Settings::Gui::Internal::RememberLastLibrary, m_rememberLastLibrary->isChecked());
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

    m_settings->fileSet(Settings::Gui::Internal::RememberLastLibrary, false);
    m_settings->reset<Settings::Core::AutoRefresh>();
    m_settings->reset<Settings::Core::Internal::MonitorLibraryDirectories>();
    m_settings->reset<Settings::Core::Internal::MonitorTrackFiles>();
    m_settings->fileRemove(Settings::Core::Internal::MarkUnavailable);
    m_settings->fileRemove(Settings::Core::Internal::MarkUnavailableStartup);
}

void LibraryGeneralPageWidget::setupLibraryActions(QMenu* menu, const LibraryInfo& info) const
{
    const bool configure  = canConfigureSource(info);
    const bool exclusions = info.id >= 0 && info.status != LibraryInfo::Status::Pending;
    if(configure || exclusions) {
        menu->addSeparator();
    }
    if(configure) {
        menu->addAction(tr("Configure…"), this, [this, info] { configureSource(info); });
    }
    if(exclusions) {
        menu->addAction(LibraryTableView::tr("Exclusions…"), this, [this, info] { manageExclusions(info); });
    }
}

void LibraryGeneralPageWidget::updateAddMenu()
{
    auto* action = m_libraryView->addRowAction();
    auto* button = m_libraryView->addRowButton();

    auto providers = m_libraryManager->sourceRegistry()->providers();
    std::erase_if(providers, [this](const auto& provider) { return !sourceGui(provider.id); });

    auto* menu = action->menu();
    if(providers.empty()) {
        action->setMenu(nullptr);
        button->setPopupMode(QToolButton::DelayedPopup);
        if(menu) {
            menu->deleteLater();
        }
        return;
    }

    if(!menu) {
        menu = new QMenu(m_libraryView);
        action->setMenu(menu);
        button->setPopupMode(QToolButton::InstantPopup);
        QObject::connect(m_model, &QAbstractItemModel::rowsInserted, menu,
                         [this](const QModelIndex& /*index*/, int row) {
                             const QModelIndex index = m_model->index(row, 1, {});
                             m_libraryView->setCurrentIndex(index);
                             m_libraryView->edit(index);
                         });
    }

    menu->clear();
    menu->addAction(tr("Local Folder…"), this, &LibraryGeneralPageWidget::addLocalFolder);
    menu->addSeparator();
    for(const auto& provider : providers) {
        menu->addAction(provider.name + u"…"_s, this, [this, provider] { addSource(provider); });
    }
}

void LibraryGeneralPageWidget::addLocalFolder() const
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

LibrarySourceGuiPlugin* LibraryGeneralPageWidget::sourceGui(const QString& providerId) const
{
    return qobject_cast<LibrarySourceGuiPlugin*>(m_libraryManager->sourceRegistry()->providerPlugin(providerId));
}

void LibraryGeneralPageWidget::setupSource(const LibrarySourceSetupContext& context, const LibraryInfo& library) const
{
    if(auto* gui = sourceGui(context.providerId)) {
        gui->configureSource(context, m_libraryView,
                             [this, library, provider = context.providerId](LibrarySourceSetupResult result) {
                                 result.connection.providerId = provider;
                                 m_model->stageSources(std::move(result), library);
                             });
    }
}

void LibraryGeneralPageWidget::addSource(const LibrarySourceDescriptor& provider) const
{
    auto context                    = m_model->setupContext(provider.id);
    context.initial.connection.name = Utils::findUniqueString(
        provider.name, context.connections, [](const auto& choice) { return choice.connection.name; });
    setupSource(context);
}

bool LibraryGeneralPageWidget::canConfigureSource(const LibraryInfo& library) const
{
    const QUrl url{library.path};
    return isLibrarySourceUrl(url) && sourceGui(url.scheme());
}

void LibraryGeneralPageWidget::configureSource(const LibraryInfo& library) const
{
    const auto context = m_model->setupContext(QUrl{library.path}.scheme(), library);
    if(!context.initial.libraries.empty()) {
        setupSource(context, library);
    }
}

void LibraryGeneralPageWidget::lastLibraryOfConnectionRemoved(const QString& uuid, const QString& name)
{
    if(m_unusedConnections.empty()) {
        QMetaObject::invokeMethod(this, &LibraryGeneralPageWidget::confirmConnectionRemoval, Qt::QueuedConnection);
    }
    m_unusedConnections.emplace(uuid, name);
}

void LibraryGeneralPageWidget::confirmConnectionRemoval()
{
    auto connections = std::exchange(m_unusedConnections, {});
    QStringList names;
    for(const auto& name : connections | std::views::values) {
        names.push_back(name);
    }

    const bool single = names.size() == 1;
    const auto title  = single ? tr("Remove Connection") : tr("Remove Connections");
    const auto message
        = single
            ? tr("This is the last library using ‘%1’. Remove the connection and its saved credentials as well?")
                  .arg(names.front())
            : tr("Remove these unused connections and their saved credentials as well?\n\n%1").arg(names.join(u'\n'));
    auto* question = new QMessageBox{QMessageBox::Question, title, message, QMessageBox::Yes | QMessageBox::No, this};
    question->setAttribute(Qt::WA_DeleteOnClose);
    question->setTextFormat(Qt::PlainText);
    question->setInformativeText(
        single ? tr("Removing this connection will leave tracks from the associated library in local fooyin "
                    "playlists, but they will no longer be playable, even if the library is added again.")
               : tr("Removing these connections will leave tracks from the associated libraries in local fooyin "
                    "playlists, but they will no longer be playable, even if the libraries are added again."));
    question->setDefaultButton(QMessageBox::No);

    QObject::connect(question, &QDialog::finished, this, [this, connections = std::move(connections)](int result) {
        if(result == QMessageBox::Yes) {
            for(const auto& uuid : connections | std::views::keys) {
                m_model->removeUnusedConnection(uuid);
            }
        }
    });

    question->open();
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
