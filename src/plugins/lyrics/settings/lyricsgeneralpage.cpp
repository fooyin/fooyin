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

#include "lyricsgeneralpage.h"

#include "lyricsconstants.h"
#include "lyricssettings.h"

#include <gui/guiconstants.h>
#include <gui/widgets/colourbutton.h>
#include <gui/widgets/hintlabel.h>
#include <gui/widgets/scriptlineedit.h>
#include <gui/widgets/slidereditor.h>
#include <utils/settings/settingsmanager.h>

#include <QCheckBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>

using namespace Qt::StringLiterals;

namespace Fooyin::Lyrics {
namespace {
class LyricsGeneralPageWidget : public SettingsPageWidget
{
    Q_OBJECT

public:
    explicit LyricsGeneralPageWidget(SettingsManager* settings);

    void load() override;
    void apply() override;
    void reset() override;

private:
    SettingsManager* m_settings;

    QCheckBox* m_autoSearch;
    QCheckBox* m_skipRemaining;
    QCheckBox* m_skipExternal;

    QLabel* m_skipLabel;
    ScriptLineEdit* m_autoSearchSkipScript;
    ScriptLineEdit* m_titleParam;
    ScriptLineEdit* m_artistParam;
    ScriptLineEdit* m_albumParam;
    SliderEditor* m_matchThreshold;
    ColourButton* m_editingColour;
    ColourButton* m_playbackColour;
    QCheckBox* m_followPlayback;
};
} // namespace

LyricsGeneralPageWidget::LyricsGeneralPageWidget(SettingsManager* settings)
    : m_settings{settings}
    , m_autoSearch{new QCheckBox(tr("Automatically search for lyrics on starting playback"), this)}
    , m_skipRemaining{new QCheckBox(tr("Skip remaining sources when lyrics are found"), this)}
    , m_skipExternal{new QCheckBox(tr("Skip external sources if local lyrics are found"), this)}
    , m_skipLabel{new QLabel(tr("Skip automatic searches if") + ":"_L1, this)}
    , m_autoSearchSkipScript{new ScriptLineEdit(this)}
    , m_titleParam{new ScriptLineEdit(this)}
    , m_artistParam{new ScriptLineEdit(this)}
    , m_albumParam{new ScriptLineEdit(this)}
    , m_matchThreshold{new SliderEditor(tr("Minimum match threshold"), this)}
    , m_editingColour{new ColourButton(tr("Editing line colour") + u":"_s, true, this)}
    , m_playbackColour{new ColourButton(tr("Playback line colour") + u":"_s, true, this)}
    , m_followPlayback{new QCheckBox(tr("Follow the playing line"), this)}
{
    m_autoSearchSkipScript->setToolTip(tr("Return any text to skip automatic searches, or nothing to allow them.\n"
                                          "Local lyrics will still be loaded."));

    auto* behaviourGroup  = new QGroupBox(tr("Search Behaviour"), this);
    auto* behaviourLayout = new QGridLayout(behaviourGroup);

    int row{0};
    behaviourLayout->addWidget(m_autoSearch, row++, 0, 1, 2);
    behaviourLayout->addWidget(m_skipLabel, row, 0);
    behaviourLayout->addWidget(m_autoSearchSkipScript, row++, 1);
    behaviourLayout->addWidget(m_skipRemaining, row++, 0, 1, 2);
    behaviourLayout->addWidget(m_skipExternal, row++, 0, 1, 2);

    auto* paramsGroup  = new QGroupBox(tr("Search parameters"), this);
    auto* paramsLayout = new QGridLayout(paramsGroup);

    m_matchThreshold->setRange(0, 100);
    m_autoSearch->setToolTip(tr("Only local lyrics will be used if unchecked"));

    row = 0;
    paramsLayout->addWidget(new QLabel(tr("Title") + ":"_L1, this), row, 0);
    paramsLayout->addWidget(m_titleParam, row++, 1);
    paramsLayout->addWidget(new QLabel(tr("Artist") + ":"_L1, this), row, 0);
    paramsLayout->addWidget(m_artistParam, row++, 1);
    paramsLayout->addWidget(new QLabel(tr("Album") + ":"_L1, this), row, 0);
    paramsLayout->addWidget(m_albumParam, row++, 1);
    paramsLayout->addWidget(m_matchThreshold, row++, 0, 1, 2);

    ColourButton::alignLabels({m_editingColour, m_playbackColour});

    auto* editorGroup  = new QGroupBox(tr("Lyrics editor"), this);
    auto* editorLayout = new QGridLayout(editorGroup);

    m_followPlayback->setToolTip(
        tr("Scroll to the playing line when it moves out of view without changing the selection."));

    row = 0;
    editorLayout->addWidget(m_followPlayback, row++, 0);
    editorLayout->addWidget(m_editingColour, row++, 0);
    editorLayout->addWidget(m_playbackColour, row++, 0);

    auto* layout = new QGridLayout(this);

    row = 0;
    layout->addWidget(behaviourGroup, row++, 0);
    layout->addWidget(paramsGroup, row++, 0);
    layout->addWidget(editorGroup, row++, 0);
    layout->setRowStretch(layout->rowCount(), 1);

    QObject::connect(m_autoSearch, &QCheckBox::toggled, m_autoSearchSkipScript, &QWidget::setEnabled);
    QObject::connect(m_autoSearch, &QCheckBox::toggled, m_skipLabel, &QWidget::setEnabled);
}

void LyricsGeneralPageWidget::load()
{
    m_autoSearch->setChecked(m_settings->fileValue(Settings::AutoSearch, false).toBool());
    m_skipLabel->setEnabled(m_autoSearch->isChecked());
    m_autoSearchSkipScript->setScript(
        m_settings->fileValue(Settings::AutoSearchSkip, Defaults::autoSearchSkipScript()).toString());
    m_autoSearchSkipScript->setEnabled(m_autoSearch->isChecked());
    m_skipRemaining->setChecked(m_settings->fileValue(Settings::SkipRemaining, true).toBool());
    m_skipExternal->setChecked(m_settings->fileValue(Settings::SkipExternal, true).toBool());
    m_titleParam->setScript(m_settings->fileValue(Settings::TitleField, u"%title%"_s).toString());
    m_artistParam->setScript(m_settings->fileValue(Settings::ArtistField, u"%artist%"_s).toString());
    m_albumParam->setScript(m_settings->fileValue(Settings::AlbumField, u"%album%"_s).toString());
    m_matchThreshold->setValue(m_settings->fileValue(Settings::MatchThreshold, 75).toInt());
    m_followPlayback->setChecked(m_settings->value(Settings::EditorFollowPlayback).toBool());

    const auto editingColour = m_settings->value(Settings::EditorEditingColour).value<QColor>();
    m_editingColour->setChecked(editingColour.isValid());
    m_editingColour->setColour(editingColour.isValid() ? editingColour : Defaults::editorEditingColour(palette()));

    const auto playbackColour = m_settings->value(Settings::EditorPlaybackColour).value<QColor>();
    m_playbackColour->setChecked(playbackColour.isValid());
    m_playbackColour->setColour(playbackColour.isValid() ? playbackColour : Defaults::editorPlaybackColour(palette()));
}

void LyricsGeneralPageWidget::apply()
{
    m_settings->fileSet(Settings::AutoSearch, m_autoSearch->isChecked());
    m_settings->fileSet(Settings::AutoSearchSkip, m_autoSearchSkipScript->text());
    m_settings->fileSet(Settings::SkipRemaining, m_skipRemaining->isChecked());
    m_settings->fileSet(Settings::SkipExternal, m_skipExternal->isChecked());
    m_settings->fileSet(Settings::TitleField, m_titleParam->text());
    m_settings->fileSet(Settings::ArtistField, m_artistParam->text());
    m_settings->fileSet(Settings::AlbumField, m_albumParam->text());
    m_settings->fileSet(Settings::MatchThreshold, m_matchThreshold->value());
    m_settings->set(Settings::EditorFollowPlayback, m_followPlayback->isChecked());
    m_settings->set(Settings::EditorEditingColour, m_editingColour->isChecked() ? m_editingColour->colour() : QColor{});
    m_settings->set(Settings::EditorPlaybackColour,
                    m_playbackColour->isChecked() ? m_playbackColour->colour() : QColor{});
}

void LyricsGeneralPageWidget::reset()
{
    m_settings->fileRemove(Settings::AutoSearch);
    m_settings->fileRemove(Settings::AutoSearchSkip);
    m_settings->fileRemove(Settings::SkipRemaining);
    m_settings->fileRemove(Settings::SkipExternal);
    m_settings->fileRemove(Settings::TitleField);
    m_settings->fileRemove(Settings::ArtistField);
    m_settings->fileRemove(Settings::AlbumField);
    m_settings->fileRemove(Settings::MatchThreshold);
    m_settings->reset(Settings::EditorFollowPlayback);
    m_settings->reset(Settings::EditorEditingColour);
    m_settings->reset(Settings::EditorPlaybackColour);
    load();
}

LyricsGeneralPage::LyricsGeneralPage(SettingsManager* settings, QObject* parent)
    : SettingsPage{settings->settingsDialog(), parent}
{
    setId(Constants::Page::LyricsGeneral);
    setName(tr("General"));
    setCategory({tr("Lyrics")});
    setRelativePosition(SettingsPageRelativePosition::After, ::Fooyin::Constants::Page::PlaylistGeneral);
    setWidgetCreator([settings] { return new LyricsGeneralPageWidget(settings); });
}
} // namespace Fooyin::Lyrics

#include "lyricsgeneralpage.moc"
#include "moc_lyricsgeneralpage.cpp"
