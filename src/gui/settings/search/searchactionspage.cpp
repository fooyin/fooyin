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

#include "searchactionspage.h"

#include "internalguisettings.h"
#include "search/searchactionregistry.h"
#include "searchactionsmodel.h"

#include <gui/guiconstants.h>
#include <gui/scripting/scripteditor.h>
#include <gui/widgets/checkboxdelegate.h>
#include <gui/widgets/extendabletableview.h>
#include <gui/widgets/hintlabel.h>
#include <gui/widgets/multilinedelegate.h>
#include <utils/settings/settingsmanager.h>

#include <QAction>
#include <QButtonGroup>
#include <QCheckBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QLineEdit>
#include <QPersistentModelIndex>
#include <QRadioButton>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace Fooyin {
using namespace Settings::Gui::Internal;

namespace {
class SearchActionsPageWidget : public SettingsPageWidget
{
    Q_OBJECT

public:
    SearchActionsPageWidget(SearchActionRegistry* registry, SettingsManager* settings);

    void load() override;
    void apply() override;
    void reset() override;

private:
    void updateButtonState();

    SearchActionRegistry* m_registry;
    SettingsManager* m_settings;

    ExtendableTableView* m_table;
    SearchActionsModel* m_model;
    QToolButton* m_openEditor;
    QCheckBox* m_caseSensitive;
    QRadioButton* m_searchDialog;
    QRadioButton* m_newPlaylist;
    QButtonGroup* m_playlistNames;
    QLineEdit* m_customName;
};

SearchActionsPageWidget::SearchActionsPageWidget(SearchActionRegistry* registry, SettingsManager* settings)
    : m_registry{registry}
    , m_settings{settings}
    , m_table{new ExtendableTableView(this)}
    , m_model{new SearchActionsModel(registry, this)}
    , m_openEditor{new QToolButton(this)}
    , m_caseSensitive{new QCheckBox(tr("Case-sensitive matching"), this)}
    , m_searchDialog{new QRadioButton(tr("Open results in the library search window"), this)}
    , m_newPlaylist{new QRadioButton(tr("Open results in a new playlist"), this)}
    , m_playlistNames{new QButtonGroup(this)}
    , m_customName{new QLineEdit(this)}
{
    m_table->setExtendableModel(m_model);
    m_table->setExtendableColumn(1);
    m_table->setItemDelegateForColumn(0, new CheckBoxDelegate(this));
    m_table->setItemDelegateForColumn(2, new MultiLineEditDelegate(this));
    m_table->verticalHeader()->hide();
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setStretchLastSection(true);

    m_openEditor->setText(tr("Script Editor"));
    m_table->addCustomTool(m_openEditor);

    auto* destinationGroup  = new QGroupBox(tr("Search Results"), this);
    auto* destinationLayout = new QVBoxLayout(destinationGroup);
    destinationLayout->addWidget(m_searchDialog);
    destinationLayout->addWidget(m_newPlaylist);

    auto* resultsGroup = new QGroupBox(tr("Results Playlist"), this);

    auto* actionName   = new QRadioButton(tr("Use the search action name"), resultsGroup);
    auto* patternValue = new QRadioButton(tr("Use the pattern result"), resultsGroup);
    auto* customName   = new QRadioButton(tr("Use a custom name"), resultsGroup);

    m_playlistNames->addButton(actionName, static_cast<int>(SearchActionPlaylistNameMode::ActionName));
    m_playlistNames->addButton(patternValue, static_cast<int>(SearchActionPlaylistNameMode::PatternValue));
    m_playlistNames->addButton(customName, static_cast<int>(SearchActionPlaylistNameMode::CustomName));

    m_customName->setPlaceholderText(tr("Use the search action name if empty"));

    auto* resultsLayout = new QGridLayout(resultsGroup);

    int row{0};
    resultsLayout->addWidget(actionName, row++, 0, 1, 2);
    resultsLayout->addWidget(patternValue, row++, 0, 1, 2);
    resultsLayout->addWidget(customName, row, 0);
    resultsLayout->addWidget(m_customName, row++, 1);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(new HintLabel(tr("Tracks match when the pattern returns the same text for both. "
                                       "An empty name or pattern result disables the action."),
                                    this));
    layout->addWidget(m_table, 1);
    layout->addWidget(m_caseSensitive);
    layout->addWidget(destinationGroup);
    layout->addWidget(resultsGroup);

    resultsGroup->setEnabled(false);
    m_customName->setEnabled(false);

    QObject::connect(m_newPlaylist, &QRadioButton::toggled, resultsGroup, &QWidget::setEnabled);
    QObject::connect(customName, &QRadioButton::toggled, m_customName, &QWidget::setEnabled);

    QObject::connect(m_table->selectionModel(), &QItemSelectionModel::selectionChanged, this,
                     &SearchActionsPageWidget::updateButtonState);
    QObject::connect(m_model, &QAbstractItemModel::modelReset, this, &SearchActionsPageWidget::updateButtonState);
    QObject::connect(m_openEditor, &QToolButton::clicked, this, [this] {
        const auto indexes = m_table->selectionModel()->selectedIndexes();
        if(indexes.size() != 1 || indexes.front().column() == 0) {
            return;
        }

        const QPersistentModelIndex index{indexes.front()};
        ScriptEditor::openEditor(
            index.data().toString(),
            [this, index](const QString& script) {
                if(index.isValid()) {
                    m_model->setData(index, script, Qt::EditRole);
                }
            },
            {}, this);
    });
}

void SearchActionsPageWidget::load()
{
    m_caseSensitive->setChecked(m_settings->value<SearchActionCaseSensitive>());

    const bool newPlaylist = m_settings->value<SearchResultsInNewPlaylist>();
    (newPlaylist ? m_newPlaylist : m_searchDialog)->setChecked(true);

    auto* button = m_playlistNames->button(m_settings->value<SearchActionPlaylistNaming>());
    if(!button) {
        button = m_playlistNames->button(m_settings->defaultValue<SearchActionPlaylistNaming>().toInt());
    }
    button->setChecked(true);

    m_customName->setText(m_settings->value<SearchActionCustomPlaylistName>());

    m_model->populate();
    updateButtonState();
}

void SearchActionsPageWidget::apply()
{
    m_settings->set<SearchActionCaseSensitive>(m_caseSensitive->isChecked());
    m_settings->set<SearchResultsInNewPlaylist>(m_newPlaylist->isChecked());
    m_settings->set<SearchActionPlaylistNaming>(m_playlistNames->checkedId());
    m_settings->set<SearchActionCustomPlaylistName>(m_customName->text().trimmed());

    m_model->apply();
}

void SearchActionsPageWidget::reset()
{
    m_settings->reset<SearchActionCaseSensitive>();
    m_settings->reset<SearchResultsInNewPlaylist>();
    m_settings->reset<SearchActionPlaylistNaming>();
    m_settings->reset<SearchActionCustomPlaylistName>();

    m_registry->reset();
    load();
}

void SearchActionsPageWidget::updateButtonState()
{
    const auto indexes = m_table->selectionModel()->selectedIndexes();
    m_table->removeRowAction()->setEnabled(!indexes.empty() && std::ranges::all_of(indexes, [](const auto& index) {
        return !index.data(Qt::UserRole).toBool();
    }));
    m_openEditor->setEnabled(indexes.size() == 1 && indexes.front().column() != 0);
}
} // namespace

SearchActionsPage::SearchActionsPage(SearchActionRegistry* registry, SettingsManager* settings, QObject* parent)
    : SettingsPage{settings->settingsDialog(), parent}
{
    setId(Constants::Page::LibrarySearchActions);
    setName(tr("Search for Same"));
    setCategory({tr("Library"), tr("Searching")});
    setRelativePosition(SettingsPageRelativePosition::After, Constants::Page::LibrarySearching);
    setWidgetCreator([registry, settings] { return new SearchActionsPageWidget(registry, settings); });
}
} // namespace Fooyin

#include "moc_searchactionspage.cpp"
#include "searchactionspage.moc"
