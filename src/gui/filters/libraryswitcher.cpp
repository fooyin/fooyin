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

#include "libraryswitcher.h"

#include "filterconstants.h"

#include <core/library/librarymanager.h>
#include <core/library/musiclibrary.h>
#include <gui/guiconstants.h>
#include <gui/widgets/multicolumncombobox.h>
#include <utils/itemregistry.h>
#include <utils/settings/settingsdialogcontroller.h>
#include <utils/settings/settingsmanager.h>

#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QSignalBlocker>
#include <QStringList>

using namespace Qt::StringLiterals;

namespace Fooyin::Filters {
LibrarySwitcher::LibrarySwitcher(LibraryManager* libraryManager, MusicLibrary* library, SettingsManager* settings,
                                 QWidget* parent)
    : FyWidget{parent}
    , m_libraryManager{libraryManager}
    , m_library{library}
    , m_settings{settings}
    , m_label{new QLabel(tr("Library") + u": "_s, this)}
    , m_entries{new MultiColumnComboBox(this)}
    , m_allLibraryName{tr("All")}
    , m_showLabel{true}
    , m_rememberLastLibrary{false}
    , m_lastLibraryId{-1}
{
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins({});
    layout->addWidget(m_label);
    layout->addWidget(m_entries, 1);

    m_label->setContentsMargins(5, 0, 0, 0);
    m_label->setContextMenuPolicy(Qt::CustomContextMenu);

    QObject::connect(m_entries, &QComboBox::currentIndexChanged, this, [this] { activateCurrent(); });
    m_entries->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(m_label, &QWidget::customContextMenuRequested, this,
                     [this](const QPoint& pos) { showContextMenu(m_label->mapToGlobal(pos)); });
    QObject::connect(m_entries, &QWidget::customContextMenuRequested, this,
                     [this](const QPoint& pos) { showContextMenu(m_entries->mapToGlobal(pos)); });
    QObject::connect(libraryManager, &LibraryManager::librariesChanged, this, &LibrarySwitcher::populate);
    QObject::connect(m_library, &MusicLibrary::activeLibrarySelectionChanged, this, [this] { populate(); });

    setShowLabel(m_showLabel);
}

QString LibrarySwitcher::name() const
{
    return tr("Library Switcher");
}

QString LibrarySwitcher::layoutName() const
{
    return u"LibrarySwitcher"_s;
}

void LibrarySwitcher::saveLayoutData(QJsonObject& layout)
{
    layout["ShowLabel"_L1]           = m_showLabel;
    layout["AllLibraryName"_L1]      = m_allLibraryName;
    layout["RememberLastLibrary"_L1] = m_rememberLastLibrary;
    if(m_rememberLastLibrary) {
        layout["LastLibrary"_L1] = m_entries->currentData().toInt();
    }
}

void LibrarySwitcher::loadLayoutData(const QJsonObject& layout)
{
    setShowLabel(layout.value("ShowLabel"_L1).toBool());
    if(const QString name = layout.value("AllLibraryName"_L1).toString().trimmed(); !name.isEmpty()) {
        m_allLibraryName = name;
    }

    m_rememberLastLibrary = layout.value("RememberLastLibrary"_L1).toBool(m_rememberLastLibrary);
    m_lastLibraryId       = layout.value("LastLibrary"_L1).toInt(m_lastLibraryId);
}

void LibrarySwitcher::populateContextMenu(QMenu* menu)
{
    auto* showLabel = menu->addAction(tr("Show label"));
    showLabel->setCheckable(true);
    showLabel->setChecked(m_showLabel);
    QObject::connect(showLabel, &QAction::triggered, this, &LibrarySwitcher::setShowLabel);

    const auto* rename = menu->addAction(tr("Rename ‘All’ entry"));
    QObject::connect(rename, &QAction::triggered, this, [this] {
        bool ok{false};
        const QString newName = QInputDialog::getText(this, tr("Rename ‘All’ entry"), tr("Name:"), QLineEdit::Normal,
                                                      m_allLibraryName, &ok);

        if(ok && !newName.trimmed().isEmpty()) {
            m_allLibraryName = newName.trimmed();
            populate();
        }
    });

    auto* rememberLast = menu->addAction(tr("Remember last library"));
    rememberLast->setCheckable(true);
    rememberLast->setChecked(m_rememberLastLibrary);
    QObject::connect(rememberLast, &QAction::triggered, this,
                     [this](bool checked) { m_rememberLastLibrary = checked; });

    menu->addSeparator();

    const auto* manage = menu->addAction(tr("Manage libraries…"));
    QObject::connect(manage, &QAction::triggered, this,
                     [this] { m_settings->settingsDialog()->openAtPage(Id{Fooyin::Constants::Page::LibraryGeneral}); });
}

void LibrarySwitcher::finalise()
{
    populate();

    if(m_rememberLastLibrary) {
        {
            const QSignalBlocker blocker{m_entries};
            const int lastIndex = m_entries->findData(m_lastLibraryId);
            m_entries->setCurrentIndex(lastIndex >= 0 ? lastIndex : 0);
        }
        activateCurrent();
    }
}

void LibrarySwitcher::contextMenuEvent(QContextMenuEvent* event)
{
    showContextMenu(event->globalPos());
}

void LibrarySwitcher::populate()
{
    const QSignalBlocker blocker{m_entries};
    m_entries->clear();
    m_entries->addItem(m_allLibraryName, -1);

    const LibraryIdList activeLibraries = m_library->activeLibrarySelection();

    int activeIndex{0};
    for(const auto& [id, info] : m_libraryManager->allLibraries()) {
        m_entries->addItem(info.name, id);
        if(activeLibraries.size() == 1 && *activeLibraries.begin() == id) {
            activeIndex = m_entries->count() - 1;
        }
    }
    m_entries->setCurrentIndex(activeIndex);
}

void LibrarySwitcher::activateCurrent()
{
    const int id = m_entries->currentData().toInt();
    if(id < 0) {
        m_library->clearActiveLibrarySelection();
        return;
    }

    m_library->setActiveLibrarySelection({id});
}

void LibrarySwitcher::setShowLabel(bool showLabel)
{
    m_showLabel = showLabel;
    m_label->setVisible(m_showLabel);
    updateGeometry();
}

void LibrarySwitcher::showContextMenu(const QPoint& globalPos)
{
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    populateContextMenu(menu);
    menu->popup(globalPos);
}
} // namespace Fooyin::Filters

#include "moc_libraryswitcher.cpp"
