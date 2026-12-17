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

#include "libraryexclusionsdialog.h"

#include "core/library/librarymanager.h"
#include "core/library/libraryscanutils.h"
#include "sourcepathmodel.h"

#include <core/library/musiclibrary.h>
#include <gui/widgets/hintlabel.h>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSortFilterProxyModel>
#include <QTreeView>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <map>
#include <set>

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
void expandMatchingBranches(QTreeView* tree, const QString& text, const QModelIndex& parent = {})
{
    const auto* model = tree->model();
    const int rows    = model->rowCount(parent);
    for(int row{0}; row < rows; ++row) {
        const auto index = model->index(row, 0, parent);
        // Only expand ancestors of matches so a folder match doesn't expand its entire subtree
        if(!index.data(Qt::UserRole).toString().contains(text, Qt::CaseInsensitive)) {
            tree->expand(index);
            expandMatchingBranches(tree, text, index);
        }
    }
}

QTreeWidget* createPathTree(QWidget* parent)
{
    auto* paths = new QTreeWidget(parent);
    paths->setColumnCount(2);
    paths->setSelectionMode(QAbstractItemView::ExtendedSelection);
    paths->setRootIsDecorated(false);
    paths->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    paths->header()->setStretchLastSection(true);
    paths->setContextMenuPolicy(Qt::ActionsContextMenu);

    auto* copy = new QAction(LibraryExclusionsDialog::tr("Copy full path"), paths);
    copy->setShortcut(QKeySequence::Copy);
    copy->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    paths->addAction(copy);
    QObject::connect(copy, &QAction::triggered, paths, [paths]() {
        QStringList selectedPaths;
        const auto items = paths->selectedItems();
        for(const auto* item : items) {
            const QString path = item->toolTip(1);
            if(!path.isEmpty()) {
                selectedPaths.push_back(path);
            }
        }
        if(!selectedPaths.empty()) {
            QApplication::clipboard()->setText(selectedPaths.join(u'\n'));
        }
    });

    return paths;
}

void addPathItem(QTreeWidgetItem* item, const QString& path, const LibraryInfo& library, bool folder)
{
    const bool local     = library.providerId.isEmpty();
    QString relativePath = local ? QDir{library.path}.relativeFilePath(path) : path;
    if(folder && relativePath == "."_L1) {
        relativePath = path;
    }
    if(folder && !relativePath.endsWith(u'/')) {
        relativePath += u'/';
    }
    item->setText(1, local ? QDir::toNativeSeparators(relativePath) : relativePath);
    item->setData(1, Qt::UserRole, path);
    item->setToolTip(1, local ? QDir::toNativeSeparators(path) : path);
    item->setData(0, Qt::UserRole, folder);
}
} // namespace

LibraryExclusionsDialog::LibraryExclusionsDialog(const LibraryInfo& libraryInfo, MusicLibrary* library,
                                                 LibraryManager* libraryManager, QWidget* parent)
    : QDialog{parent}
    , m_libraryInfo{libraryInfo}
    , m_library{library}
    , m_libraryManager{libraryManager}
    , m_exclusions{}
    , m_saving{false}
    , m_tools{new QWidget(this)}
    , m_buttons{new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this)}
    , m_paths{createPathTree(this)}
{
    setWindowTitle(tr("Exclusions — %1").arg(libraryInfo.name));
    resize(680, 420);

    m_paths->setHeaderLabels({tr("Type"), tr("Path")});

    auto* addFiles  = new QPushButton(tr("Add files…"), this);
    auto* addFolder = new QPushButton(tr("Add folder…"), this);
    auto* remove    = new QPushButton(tr("Remove exclusion"), this);

    remove->setEnabled(false);

    auto* tools = new QHBoxLayout(m_tools);
    tools->setContentsMargins({});
    tools->addWidget(addFiles);
    tools->addWidget(addFolder);
    tools->addWidget(remove);
    tools->addStretch();

    auto* description = new QLabel(tr("Excluded files and folders are skipped when scanning. "
                                      "Folder exclusions include all files and subfolders."),
                                   this);
    description->setWordWrap(true);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(description);
    layout->addWidget(m_paths, 1);
    layout->addWidget(m_tools);
    layout->addWidget(m_buttons);

    QObject::connect(addFiles, &QPushButton::clicked, this, [this]() {
        if(!m_libraryInfo.providerId.isEmpty()) {
            chooseSourcePaths(false);
            return;
        }
        addPaths(QFileDialog::getOpenFileNames(this, tr("Exclude Files"), m_libraryInfo.path, {}, nullptr,
                                               QFileDialog::DontResolveSymlinks),
                 false);
    });
    QObject::connect(addFolder, &QPushButton::clicked, this, [this]() {
        if(!m_libraryInfo.providerId.isEmpty()) {
            chooseSourcePaths(true);
            return;
        }
        const QString folder = QFileDialog::getExistingDirectory(this, tr("Exclude Folder"), m_libraryInfo.path,
                                                                 QFileDialog::DontResolveSymlinks);
        if(!folder.isEmpty()) {
            addPaths({folder}, true);
        }
    });
    QObject::connect(m_paths, &QTreeWidget::itemSelectionChanged, remove,
                     [this, remove]() { remove->setEnabled(!m_paths->selectedItems().empty()); });
    QObject::connect(remove, &QPushButton::clicked, this, [this]() {
        const auto items = m_paths->selectedItems();
        for(const auto* item : items) {
            auto& paths = item->data(0, Qt::UserRole).toBool() ? m_exclusions.folders : m_exclusions.files;
            paths.erase(item->data(1, Qt::UserRole).toString());
        }
        populate();
    });
    QObject::connect(m_buttons, &QDialogButtonBox::accepted, this, &LibraryExclusionsDialog::accept);
    QObject::connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    setEditorEnabled(false);
    m_libraryManager->exclusions(libraryInfo.id)
        .then(this, [this, description](const std::optional<LibraryExclusions>& exclusions) {
            if(exclusions) {
                m_exclusions        = *exclusions;
                m_initialExclusions = exclusions;
                populate();
                setEditorEnabled(true);
            }
            else {
                description->setText(tr("Could not load library exclusions. Close this dialog and try again."));
            }
        });
}

void LibraryExclusionsDialog::excludeTracks(const TrackList& tracks, MusicLibrary* library,
                                            LibraryManager* libraryManager, QWidget* parent, bool folders)
{
    std::map<int, std::set<QString>> excludedPaths;
    bool sharedSources{false};

    for(const auto& track : tracks) {
        if(!track.isInLibrary() || !library->libraryInfo(track.libraryId())) {
            continue;
        }
        const auto path = LibraryExclusions::trackPath(track, folders);
        if(path.isEmpty()) {
            continue;
        }
        excludedPaths[track.libraryId()].emplace(path);
        sharedSources = sharedSources || track.hasCue() || track.isInArchive() || track.subsong() > 0;
    }

    if(excludedPaths.empty()) {
        return;
    }

    QDialog dialog{parent};
    dialog.setWindowTitle(folders ? tr("Exclude Folders from Library") : tr("Exclude from Library"));
    dialog.resize(680, 380);

    auto* description = new QLabel(
        folders ? tr("All files in the listed folders and their subfolders will be excluded from the library.")
                : tr("Excluded files disappear from the library and stay excluded when scanning."),
        &dialog);
    description->setWordWrap(true);

    auto* paths = createPathTree(&dialog);
    paths->setHeaderLabels({tr("Library"), folders ? tr("Folder") : tr("File")});

    for(const auto& [id, libraryPaths] : excludedPaths) {
        const auto info = library->libraryInfo(id).value();
        for(const auto& path : libraryPaths) {
            auto* item = new QTreeWidgetItem(paths);
            item->setText(0, info.name);
            addPathItem(item, path, info, folders);
        }
    }

    auto* layout = new QVBoxLayout(&dialog);
    layout->addWidget(description);
    layout->addWidget(paths, 1);

    if(sharedSources && !folders) {
        auto* hint = new HintLabel(
            tr("Excluding a source file excludes all its tracks, including CUE tracks and archive entries."), &dialog);
        layout->addWidget(hint);
    }

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    auto* exclude = buttons->addButton(tr("Exclude"), QDialogButtonBox::AcceptRole);
    exclude->setDefault(true);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    if(dialog.exec() != QDialog::Accepted) {
        return;
    }

    const QPointer parentGuard{parent};
    for(const auto& [id, libraryPaths] : excludedPaths) {
        if(const auto info = library->libraryInfo(id)) {
            LibraryExclusions additions;
            (folders ? additions.folders : additions.files) = libraryPaths;
            libraryManager->addExclusions(id, additions)
                .then(libraryManager, [parentGuard, name = info->name](bool saved) {
                    if(!saved) {
                        QMessageBox::warning(parentGuard, tr("Library Exclusions"),
                                             tr("Could not save exclusions for ‘%1’.").arg(name));
                    }
                });
        }
    }
}

void LibraryExclusionsDialog::accept()
{
    if(!m_initialExclusions || m_saving) {
        return;
    }

    const auto info = m_library->libraryInfo(m_libraryInfo.id);
    if(!info) {
        QMessageBox::information(this, tr("Library Unavailable"), tr("This library has been removed."));
        return;
    }
    if(m_exclusions == *m_initialExclusions) {
        QDialog::accept();
        return;
    }

    m_saving = true;
    setEditorEnabled(false);
    m_libraryManager->setExclusions(info->id, m_exclusions).then(this, [this](bool saved) {
        m_saving = false;
        if(saved) {
            QDialog::accept();
        }
        else {
            setEditorEnabled(true);
            QMessageBox::warning(this, tr("Library Exclusions"), tr("Could not save library exclusions."));
        }
    });
}

void LibraryExclusionsDialog::reject()
{
    if(!m_saving) {
        QDialog::reject();
    }
}

void LibraryExclusionsDialog::chooseSourcePaths(bool folders)
{
    QDialog dialog{this};
    auto* model = new SourcePathModel(m_library->libraryTracks(), m_libraryInfo.id, m_exclusions, folders, &dialog);
    if(model->rowCount({}) == 0) {
        QMessageBox::information(this, tr("Library Exclusions"),
                                 folders ? tr("No more folders are available to exclude.")
                                         : tr("No more files are available to exclude."));
        return;
    }

    dialog.setWindowTitle(folders ? tr("Exclude Folders") : tr("Exclude Files"));
    dialog.resize(620, 400);

    auto* search = new QLineEdit(&dialog);
    search->setPlaceholderText(tr("Filter paths…"));
    search->setClearButtonEnabled(true);

    auto* paths  = new QTreeView(&dialog);
    auto* filter = new QSortFilterProxyModel(paths);
    filter->setSourceModel(model);
    filter->setRecursiveFilteringEnabled(true);
    filter->setFilterCaseSensitivity(Qt::CaseInsensitive);
    filter->setFilterRole(Qt::UserRole);
    paths->setModel(filter);
    paths->setHeaderHidden(true);
    paths->setUniformRowHeights(true);
    paths->setEditTriggers(QAbstractItemView::NoEditTriggers);
    paths->setSelectionMode(QAbstractItemView::SingleSelection);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    auto* ok      = buttons->button(QDialogButtonBox::Ok);
    ok->setEnabled(false);

    QObject::connect(model, &QAbstractItemModel::dataChanged, ok,
                     [model, ok]() { ok->setEnabled(!model->checkedPaths().empty()); });

    auto* layout = new QVBoxLayout(&dialog);
    layout->addWidget(search);
    layout->addWidget(paths);
    layout->addWidget(buttons);

    QObject::connect(search, &QLineEdit::textChanged, paths, [filter, paths](const QString& text) {
        filter->setFilterFixedString(text);
        if(!text.isEmpty()) {
            expandMatchingBranches(paths, text);
        }
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if(dialog.exec() == Accepted) {
        auto& excluded      = folders ? m_exclusions.folders : m_exclusions.files;
        const auto& checked = model->checkedPaths();
        excluded.insert(checked.begin(), checked.end());
        populate();
    }
}

void LibraryExclusionsDialog::addPaths(const QStringList& paths, bool folders)
{
    const QDir root{m_libraryInfo.path};
    for(const auto& path : paths) {
        const QString normalisedPath = normalisePath(path);
        const QString relativePath   = root.relativeFilePath(normalisedPath);
        if(QDir::isAbsolutePath(relativePath) || relativePath == ".."_L1 || relativePath.startsWith("../"_L1)
           || relativePath == "."_L1) {
            QMessageBox::information(
                this, tr("Path Outside Library"),
                tr("Select a file or subfolder within ‘%1’.").arg(QDir::toNativeSeparators(root.path())));
            continue;
        }

        auto& exclusions = folders ? m_exclusions.folders : m_exclusions.files;
        exclusions.emplace(normalisedPath);
    }

    populate();
}

void LibraryExclusionsDialog::populate()
{
    m_paths->clear();

    const auto append = [this](const auto& paths, bool folders) {
        for(const auto& path : paths) {
            auto* item = new QTreeWidgetItem(m_paths);
            item->setText(0, folders ? tr("Folder") : tr("File"));
            addPathItem(item, path, m_libraryInfo, folders);
        }
    };
    append(m_exclusions.folders, true);
    append(m_exclusions.files, false);
}

void LibraryExclusionsDialog::setEditorEnabled(bool enabled)
{
    m_tools->setEnabled(enabled);
    m_paths->setEnabled(enabled);
    m_buttons->button(QDialogButtonBox::Save)->setEnabled(enabled);
    m_buttons->button(QDialogButtonBox::Cancel)->setEnabled(!m_saving);
}
} // namespace Fooyin

#include "moc_libraryexclusionsdialog.cpp"
