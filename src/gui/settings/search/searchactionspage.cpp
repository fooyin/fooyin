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
#include "settings/scriptactionseditor.h"
#include "settings/scriptactionsmodel.h"

#include <gui/guiconstants.h>
#include <gui/widgets/hintlabel.h>
#include <utils/settings/settingsmanager.h>

#include <QButtonGroup>
#include <QCheckBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLineEdit>
#include <QRadioButton>
#include <QVBoxLayout>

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

    [[nodiscard]] QString validationError() const override;

private:
    SettingsManager* m_settings;

    ScriptActionsModel<SearchActionRegistry>* m_model;
    ScriptActionsEditor* m_table;
    QCheckBox* m_caseSensitive;
    QRadioButton* m_searchDialog;
    QRadioButton* m_newPlaylist;
    QButtonGroup* m_playlistNames;
    QLineEdit* m_customName;
};

SearchActionsPageWidget::SearchActionsPageWidget(SearchActionRegistry* registry, SettingsManager* settings)
    : m_settings{settings}
    , m_model{new ScriptActionsModel(registry, this)}
    , m_table{new ScriptActionsEditor(m_model, true, this)}
    , m_caseSensitive{new QCheckBox(tr("Case-sensitive matching"), this)}
    , m_searchDialog{new QRadioButton(tr("Open results in the library search window"), this)}
    , m_newPlaylist{new QRadioButton(tr("Open results in a new playlist"), this)}
    , m_playlistNames{new QButtonGroup(this)}
    , m_customName{new QLineEdit(this)}
{
    setProperty(InlineValidationProperty, true);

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

    m_model->reset();
    load();
}

QString SearchActionsPageWidget::validationError() const
{
    return m_table->validate([this] { return m_model->firstError(); }).message;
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
