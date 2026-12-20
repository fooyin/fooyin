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

#include "searchpage.h"

#include "internalguisettings.h"

#include <core/coresettings.h>
#include <core/scripting/trackqueryfilter.h>
#include <gui/guiconstants.h>
#include <gui/guisettings.h>
#include <gui/widgets/colourbutton.h>
#include <gui/widgets/hintlabel.h>
#include <gui/widgets/scriptlineedit.h>
#include <gui/widgets/slidereditor.h>
#include <utils/settings/settingsmanager.h>

#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>
#include <QStyle>

using namespace Qt::StringLiterals;

namespace Fooyin {
class SearchPageWidget : public SettingsPageWidget
{
    Q_OBJECT

public:
    explicit SearchPageWidget(SettingsManager* settings);

    void load() override;
    void apply() override;
    void reset() override;

private:
    void trimHistory(int limit);
    void loadColours();

    SettingsManager* m_settings;

    QCheckBox* m_clearOnSuccess;
    SliderEditor* m_autosearchDelay;
    QCheckBox* m_rememberHistory;
    QSpinBox* m_historyLimit;
    QLineEdit* m_playlistName;
    QCheckBox* m_appendSearchString;
    QCheckBox* m_focusOnSuccess;
    QCheckBox* m_closeOnSuccess;
    QComboBox* m_searchMode;
    ScriptLineEdit* m_searchScript;

    ColourButton* m_failBgColour;
    ColourButton* m_failFgColour;
};

SearchPageWidget::SearchPageWidget(SettingsManager* settings)
    : m_settings{settings}
    , m_clearOnSuccess{new QCheckBox(tr("Clear search string when successful"), this)}
    , m_autosearchDelay{new SliderEditor(tr("Autosearch delay"), this)}
    , m_rememberHistory{new QCheckBox(tr("Remember search history"), this)}
    , m_historyLimit{new QSpinBox(this)}
    , m_playlistName{new QLineEdit(this)}
    , m_appendSearchString{new QCheckBox(tr("Append search string to the playlist name"), this)}
    , m_focusOnSuccess{new QCheckBox(tr("Switch focus to playlist on successful search"), this)}
    , m_closeOnSuccess{new QCheckBox(tr("Close quick search when successful"), this)}
    , m_searchMode{new QComboBox(this)}
    , m_searchScript{new ScriptLineEdit(this)}
    , m_failBgColour{new ColourButton(tr("Error background") + ":"_L1, true, this)}
    , m_failFgColour{new ColourButton(tr("Error foreground") + ":"_L1, true, this)}
{
    auto* matchingGroup       = new QGroupBox(tr("Search Matching"), this);
    auto* matchingGroupLayout = new QGridLayout(matchingGroup);

    auto* searchGroup       = new QGroupBox(tr("Search"), this);
    auto* searchGroupLayout = new QGridLayout(searchGroup);

    m_autosearchDelay->setRange(0, 3);
    m_autosearchDelay->setPageStep(1);
    m_autosearchDelay->addSpecialValue(0, tr("Very fast"));
    m_autosearchDelay->addSpecialValue(1, tr("Fast"));
    m_autosearchDelay->addSpecialValue(2, tr("Medium"));
    m_autosearchDelay->addSpecialValue(3, tr("Slow"));

    m_searchMode->addItem(tr("Match beginnings of words"), 0);
    m_searchMode->addItem(tr("Match anywhere"), 1);

    int row{0};
    matchingGroupLayout->addWidget(new QLabel(tr("Search mode") + ":"_L1, this), row, 0);
    matchingGroupLayout->addWidget(m_searchMode, row++, 1);
    matchingGroupLayout->addWidget(new QLabel(tr("Search script") + ":"_L1, this), row, 0);
    matchingGroupLayout->addWidget(m_searchScript, row++, 1, 1, 2);
    matchingGroupLayout->addWidget(
        new HintLabel(tr("These settings are used for plain text searches, not query expressions."), this), row++, 0, 1,
        3);
    matchingGroupLayout->setColumnStretch(2, 1);

    row = 0;
    searchGroupLayout->addWidget(m_clearOnSuccess, row++, 0, 1, 2);
    searchGroupLayout->addWidget(m_closeOnSuccess, row++, 0, 1, 2);
    searchGroupLayout->addWidget(new HintLabel(tr("Only applies when autosearch is disabled."), this), row++, 0, 1, 2);
    searchGroupLayout->addWidget(m_autosearchDelay, row++, 0, 1, 2);
    searchGroupLayout->addWidget(m_failBgColour, row, 0);
    searchGroupLayout->addWidget(m_failFgColour, row++, 1);
    searchGroupLayout->setColumnStretch(0, 1);
    searchGroupLayout->setColumnStretch(1, 1);

    auto* limitLabel = new QLabel(tr("Maximum number of searches") + ":"_L1, this);
    m_historyLimit->setRange(1, Settings::Gui::Internal::MaxSearchHistoryLimit);

    auto* historyGroup  = new QGroupBox(tr("Search History"), this);
    auto* historyLayout = new QGridLayout(historyGroup);

    row = 0;
    historyLayout->addWidget(m_rememberHistory, row++, 0, 1, 3);
    historyLayout->addWidget(limitLabel, row, 0);
    historyLayout->addWidget(m_historyLimit, row++, 1);
    historyLayout->setColumnStretch(2, 1);

    QObject::connect(m_rememberHistory, &QCheckBox::toggled, limitLabel, &QWidget::setEnabled);
    QObject::connect(m_rememberHistory, &QCheckBox::toggled, m_historyLimit, &QWidget::setEnabled);

    auto* resultsGroup       = new QGroupBox(tr("Results Playlist"), this);
    auto* resultsGroupLayout = new QGridLayout(resultsGroup);

    row = 0;
    resultsGroupLayout->addWidget(new QLabel(tr("Playlist name") + ":"_L1, this), row, 0);
    resultsGroupLayout->addWidget(m_playlistName, row++, 1);
    resultsGroupLayout->addWidget(m_appendSearchString, row++, 0, 1, 2);
    resultsGroupLayout->addWidget(m_focusOnSuccess, row++, 0, 1, 2);

    auto* layout = new QGridLayout(this);

    row = 0;
    layout->addWidget(matchingGroup, row++, 0);
    layout->addWidget(searchGroup, row++, 0);
    layout->addWidget(historyGroup, row++, 0);
    layout->addWidget(resultsGroup, row++, 0);
    layout->setRowStretch(layout->rowCount(), 1);
}

void SearchPageWidget::load()
{
    m_clearOnSuccess->setChecked(m_settings->value<Settings::Gui::SearchSuccessClear>());
    m_closeOnSuccess->setChecked(m_settings->value<Settings::Gui::SearchSuccessClose>());
    m_autosearchDelay->setValue(m_settings->value<Settings::Gui::SearchAutoDelay>());
    m_rememberHistory->setChecked(m_settings->value<Settings::Gui::Internal::RememberSearchHistory>());
    m_historyLimit->setValue(m_settings->value<Settings::Gui::Internal::SearchHistoryLimit>());
    m_searchMode->setCurrentIndex(m_searchMode->findData(
        m_settings->fileValue(Settings::Core::SearchModeKey, TrackQueryFilter::DefaultSearchMode).toInt()));
    m_searchScript->setScript(
        m_settings
            ->fileValue(Settings::Core::SearchScriptKey, QString::fromLatin1(TrackQueryFilter::DefaultSearchScript))
            .toString());

    loadColours();

    m_playlistName->setText(m_settings->value<Settings::Gui::SearchPlaylistName>());
    m_appendSearchString->setChecked(m_settings->value<Settings::Gui::SearchPlaylistAppendSearch>());
    m_focusOnSuccess->setChecked(m_settings->value<Settings::Gui::SearchSuccessFocus>());
}

void SearchPageWidget::apply()
{
    m_settings->set<Settings::Gui::SearchSuccessClear>(m_clearOnSuccess->isChecked());
    m_settings->set<Settings::Gui::SearchSuccessClose>(m_closeOnSuccess->isChecked());
    m_settings->set<Settings::Gui::SearchAutoDelay>(m_autosearchDelay->value());
    m_settings->set<Settings::Gui::Internal::RememberSearchHistory>(m_rememberHistory->isChecked());
    m_settings->set<Settings::Gui::Internal::SearchHistoryLimit>(m_historyLimit->value());
    trimHistory(m_historyLimit->value());
    m_settings->fileSet(Settings::Core::SearchModeKey, m_searchMode->currentData().toInt());
    m_settings->fileSet(Settings::Core::SearchScriptKey, m_searchScript->text());
    m_settings->set<Settings::Gui::SearchPlaylistName>(m_playlistName->text());
    m_settings->set<Settings::Gui::SearchPlaylistAppendSearch>(m_appendSearchString->isChecked());
    m_settings->set<Settings::Gui::SearchSuccessFocus>(m_focusOnSuccess->isChecked());

    if(m_failBgColour->isChecked()) {
        m_settings->set<Settings::Gui::SearchErrorBg>(m_failBgColour->colour());
    }
    else {
        m_settings->reset<Settings::Gui::SearchErrorBg>();
    }
    if(m_failFgColour->isChecked()) {
        m_settings->set<Settings::Gui::SearchErrorFg>(m_failFgColour->colour());
    }
    else {
        m_settings->reset<Settings::Gui::SearchErrorFg>();
    }

    loadColours();
}

void SearchPageWidget::reset()
{
    m_settings->reset<Settings::Gui::SearchSuccessClear>();
    m_settings->reset<Settings::Gui::SearchSuccessClose>();
    m_settings->reset<Settings::Gui::SearchAutoDelay>();
    m_settings->reset<Settings::Gui::Internal::RememberSearchHistory>();
    m_settings->reset<Settings::Gui::Internal::SearchHistoryLimit>();
    trimHistory(m_settings->value<Settings::Gui::Internal::SearchHistoryLimit>());
    m_settings->fileRemove(Settings::Core::SearchModeKey);
    m_settings->fileRemove(Settings::Core::SearchScriptKey);
    m_settings->reset<Settings::Gui::SearchPlaylistName>();
    m_settings->reset<Settings::Gui::SearchPlaylistAppendSearch>();
    m_settings->reset<Settings::Gui::SearchSuccessFocus>();

    m_settings->reset<Settings::Gui::SearchErrorBg>();
    m_settings->reset<Settings::Gui::SearchErrorFg>();
}

void SearchPageWidget::trimHistory(int limit)
{
    FyStateSettings stateSettings;
    const auto history = stateSettings.value(Settings::Gui::Internal::SearchHistory).toStringList();
    if(history.size() > limit) {
        stateSettings.setValue(Settings::Gui::Internal::SearchHistory, history.mid(0, limit));
    }
}

void SearchPageWidget::loadColours()
{
    const auto failBg = m_settings->value<Settings::Gui::SearchErrorBg>();
    m_failBgColour->setChecked(!failBg.isNull());

    if(!failBg.isNull()) {
        m_failBgColour->setColour(failBg.value<QColor>());
    }
    else {
        m_failBgColour->setColour(m_playlistName->style()->standardPalette().color(QPalette::Base));
    }

    const auto failFg = m_settings->value<Settings::Gui::SearchErrorFg>();
    m_failFgColour->setChecked(!failFg.isNull());

    if(!failFg.isNull()) {
        m_failFgColour->setColour(failFg.value<QColor>());
    }
    else {
        m_failFgColour->setColour(m_playlistName->style()->standardPalette().color(QPalette::Text));
    }
}

SearchPage::SearchPage(SettingsManager* settings, QObject* parent)
    : SettingsPage{settings->settingsDialog(), parent}
{
    setId(Constants::Page::LibrarySearching);
    setName(tr("General"));
    setCategory({tr("Library"), tr("Searching")});
    setWidgetCreator([settings] { return new SearchPageWidget(settings); });
}
} // namespace Fooyin

#include "moc_searchpage.cpp"
#include "searchpage.moc"
