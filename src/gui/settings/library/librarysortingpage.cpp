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

#include "librarysortingpage.h"

#include "sortingmodel.h"

#include <core/coresettings.h>
#include <core/library/sortingregistry.h>
#include <gui/guiconstants.h>
#include <gui/scripting/scripteditor.h>
#include <gui/widgets/checkboxdelegate.h>
#include <gui/widgets/multilinedelegate.h>
#include <gui/widgets/scriptlineedit.h>
#include <utils/settings/settingsmanager.h>

#include <QAction>
#include <QHeaderView>
#include <QLabel>
#include <QToolButton>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Fooyin {
class LibrarySortingPageWidget : public SettingsPageWidget
{
    Q_OBJECT

public:
    explicit LibrarySortingPageWidget(SortingRegistry* sortingRegistry, SettingsManager* settings);

    void load() override;
    void apply() override;
    void reset() override;

    [[nodiscard]] QString validationError() const override;

private:
    void updateButtonState();

    SortingRegistry* m_sortRegistry;
    SettingsManager* m_settings;

    ExtendableTableView* m_sortList;
    SortingModel* m_model;

    ScriptLineEdit* m_sortScript;
    ScriptLineEdit* m_libraryViewPlaylistSortScript;
    QToolButton* m_openEditor;
};

LibrarySortingPageWidget::LibrarySortingPageWidget(SortingRegistry* sortingRegistry, SettingsManager* settings)
    : m_sortRegistry{sortingRegistry}
    , m_settings{settings}
    , m_sortList{new ExtendableTableView(this)}
    , m_model{new SortingModel(m_sortRegistry, this)}
    , m_sortScript{new ScriptLineEdit(this)}
    , m_libraryViewPlaylistSortScript{new ScriptLineEdit(this)}
    , m_openEditor{new QToolButton(this)}
{
    setProperty(InlineValidationProperty, true);

    m_sortList->setExtendableModel(m_model);
    m_sortList->setItemDelegateForColumn(0, new CheckBoxDelegate(this));
    m_sortList->setItemDelegateForColumn(3, new MultiLineEditDelegate(this));

    // Hide index column
    m_sortList->hideColumn(1);

    m_sortList->setExtendableColumn(2);
    m_sortList->verticalHeader()->hide();
    m_sortList->horizontalHeader()->setStretchLastSection(true);
    m_sortList->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);

    m_openEditor->setText(tr("Script Editor"));
    m_sortList->addCustomTool(m_openEditor);
    m_libraryViewPlaylistSortScript->setPlaceholderText(tr("Preserve library viewer order"));

    auto* mainLayout = new QGridLayout(this);
    mainLayout->addWidget(m_sortList, 0, 0, 1, 2);
    mainLayout->addWidget(new QLabel(tr("Sort tracks in library by") + ":"_L1, this), 1, 0);
    mainLayout->addWidget(m_sortScript, 2, 0, 1, 2);
    mainLayout->addWidget(new QLabel(tr("Sort tracks added to playlists from library viewers by") + ":"_L1, this), 3,
                          0);
    mainLayout->addWidget(m_libraryViewPlaylistSortScript, 4, 0, 1, 2);
    mainLayout->setRowStretch(0, 1);

    QObject::connect(m_sortList->selectionModel(), &QItemSelectionModel::selectionChanged, this,
                     &LibrarySortingPageWidget::updateButtonState);
    QObject::connect(m_model, &QAbstractItemModel::modelReset, this, &LibrarySortingPageWidget::updateButtonState);

    QObject::connect(m_openEditor, &QToolButton::clicked, this, [this] {
        const auto selection = m_sortList->selectionModel()->selectedIndexes();
        if(selection.size() != 1 || selection.front().column() != 3) {
            return;
        }

        const QModelIndex index = selection.front();
        ScriptEditor::openEditor(
            index.data().toString(),
            [this, index](const QString& script) { m_model->setData(index, script, Qt::EditRole); }, {}, this);
    });
}

void LibrarySortingPageWidget::load()
{
    m_model->populate();
    updateButtonState();
    m_sortScript->setScript(m_settings->value<Settings::Core::LibrarySortScript>());
    m_libraryViewPlaylistSortScript->setScript(m_settings->value<Settings::Core::LibraryViewPlaylistSortScript>());
}

void LibrarySortingPageWidget::apply()
{
    m_model->processQueue();
    m_settings->set<Settings::Core::LibrarySortScript>(m_sortScript->text());
    m_settings->set<Settings::Core::LibraryViewPlaylistSortScript>(m_libraryViewPlaylistSortScript->text());
}

void LibrarySortingPageWidget::reset()
{
    m_sortRegistry->reset();
    m_settings->reset<Settings::Core::LibrarySortScript>();
    m_settings->reset<Settings::Core::LibraryViewPlaylistSortScript>();
}

QString LibrarySortingPageWidget::validationError() const
{
    return m_sortList->validate([this] { return m_model->firstError(); }).message;
}

void LibrarySortingPageWidget::updateButtonState()
{
    const auto selection = m_sortList->selectionModel()->selectedIndexes();
    if(selection.empty()) {
        m_openEditor->setDisabled(true);
        m_sortList->removeRowAction()->setDisabled(true);
        return;
    }

    const bool hasCustom = std::ranges::any_of(
        selection, [](const QModelIndex& index) { return !index.data(Qt::UserRole).value<SortScript>().isDefault; });

    m_sortList->removeRowAction()->setEnabled(hasCustom);
    m_openEditor->setEnabled(selection.size() == 1 && selection.front().column() == 3);
}

LibrarySortingPage::LibrarySortingPage(SortingRegistry* sortingRegistry, SettingsManager* settings, QObject* parent)
    : SettingsPage{settings->settingsDialog(), parent}
{
    setId(Constants::Page::LibrarySorting);
    setName(tr("Sorting"));
    setCategory({tr("Library"), tr("Sorting")});
    setWidgetCreator([sortingRegistry, settings] { return new LibrarySortingPageWidget(sortingRegistry, settings); });
}
} // namespace Fooyin

#include "librarysortingpage.moc"
#include "moc_librarysortingpage.cpp"
