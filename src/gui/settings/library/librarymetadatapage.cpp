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

#include "librarymetadatapage.h"

#include "core/internalcoresettings.h"
#include "trackstatisticsdialog.h"

#include <core/coresettings.h>
#include <core/engine/input/ratingtagpolicy.h>
#include <core/metadataoverrides.h>
#include <core/playlist/cuedocument.h>
#include <gui/guiconstants.h>
#include <utils/settings/settingsmanager.h>

#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>

using namespace Qt::StringLiterals;

namespace Fooyin {
class LibraryMetadataPageWidget : public SettingsPageWidget
{
    Q_OBJECT

public:
    explicit LibraryMetadataPageWidget(MusicLibrary* library, SettingsManager* settings);

    void load() override;
    void apply() override;
    void reset() override;

private:
    SettingsManager* m_settings;

    QComboBox* m_metadataDestination;
    QComboBox* m_cuePriority;
    QComboBox* m_cueEditDestination;
    QCheckBox* m_writeDuringPlayback;
    QCheckBox* m_useVariousCompilations;
    QCheckBox* m_saveRatings;
    QCheckBox* m_savePlaycounts;
    QCheckBox* m_overwriteRatingsOnReload;
    QCheckBox* m_overwritePlaycountsOnReload;
};

LibraryMetadataPageWidget::LibraryMetadataPageWidget(MusicLibrary* library, SettingsManager* settings)
    : m_settings{settings}
    , m_metadataDestination{new QComboBox(this)}
    , m_cuePriority{new QComboBox(this)}
    , m_cueEditDestination{new QComboBox(this)}
    , m_writeDuringPlayback{new QCheckBox(tr("Allow metadata writes during playback"), this)}
    , m_useVariousCompilations{new QCheckBox(tr("Use ‘Various Artists’ for compilations"), this)}
    , m_saveRatings{new QCheckBox(tr("Save ratings to file tags when possible"), this)}
    , m_savePlaycounts{new QCheckBox(tr("Save playcounts to file tags when possible"), this)}
    , m_overwriteRatingsOnReload{new QCheckBox(tr("Overwrite rating in database when songs are re-read"), this)}
    , m_overwritePlaycountsOnReload{new QCheckBox(tr("Overwrite playcount in database when files are re-read"), this)}
{
    auto* metadataGroup  = new QGroupBox(tr("Metadata"), this);
    auto* metadataLayout = new QGridLayout(metadataGroup);

    m_metadataDestination->addItem(tr("Files when possible, otherwise fooyin"), false);
    m_metadataDestination->addItem(tr("fooyin only"), true);
    m_metadataDestination->setToolTip(
        tr("Tracks with local overrides keep their changes in fooyin until the original values are restored.\n"
           "This setting does not affect track statistics or artwork."));

    m_writeDuringPlayback->setToolTip(
        tr("When enabled, fooyin can write metadata and artwork to the playing file if the decoder supports it.\n"
           "Otherwise, fooyin waits until playback stops or moves to another file."));

    int row{0};
    metadataLayout->addWidget(new QLabel(tr("Save metadata changes to") + u":"_s, metadataGroup), row, 0);
    metadataLayout->addWidget(m_metadataDestination, row++, 1);
    metadataLayout->addWidget(m_writeDuringPlayback, row++, 0, 1, 3);
    metadataLayout->addWidget(m_useVariousCompilations, row++, 0, 1, 3);
    metadataLayout->setColumnStretch(2, 1);

    auto* playbackStatsGroup  = new QGroupBox(tr("Track Statistics"), this);
    auto* playbackStatsLayout = new QGridLayout(playbackStatsGroup);

    m_overwriteRatingsOnReload->setToolTip(tr(
        "When enabled, a rating found in file tags replaces the database rating.\n"
        "When disabled, the database rating is kept and file tags are only used when the database rating is empty."));
    m_overwritePlaycountsOnReload->setToolTip(
        tr("When enabled, playcount and played timestamps found in file tags replace the database values.\n"
           "Missing values still fall back to the database.\n"
           "When disabled, playcount uses the higher value, first played uses the earlier non-empty value,\n"
           "and last played uses the later value."));

    auto* rebuild = new QPushButton(tr("Configure statistics grouping…"), this);

    row = 0;
    playbackStatsLayout->addWidget(rebuild, row++, 0);
    playbackStatsLayout->addWidget(m_savePlaycounts, row++, 0);
    playbackStatsLayout->addWidget(m_saveRatings, row++, 0);
    playbackStatsLayout->addWidget(m_overwritePlaycountsOnReload, row++, 0);
    playbackStatsLayout->addWidget(m_overwriteRatingsOnReload, row++, 0);

    for(auto* combo : {m_cuePriority, m_cueEditDestination}) {
        combo->addItem(tr("Automatic"), 0);
        combo->addItem(tr("Audio files"), 1);
        combo->addItem(tr("CUE sheet"), 2);
    }

    m_cuePriority->setToolTip(
        tr("Automatic prefers file tags for individual files and CUE metadata for shared audio "
           "files.\nMissing fields use the other source. Reload tracks to apply a changed priority."));
    m_cueEditDestination->setToolTip(
        tr("Automatic saves edits to individual audio files or to CUE metadata for shared "
           "audio files.\nValues from a higher-priority source can override saved edits."));

    auto* cueGroup  = new QGroupBox(tr("CUE Sheets"), this);
    auto* cueLayout = new QGridLayout(cueGroup);

    row = 0;
    cueLayout->addWidget(new QLabel(tr("Prefer metadata from") + u":"_s, cueGroup), row, 0);
    cueLayout->addWidget(m_cuePriority, row++, 1);
    cueLayout->addWidget(new QLabel(tr("Save metadata changes to") + u":"_s, cueGroup), row, 0);
    cueLayout->addWidget(m_cueEditDestination, row++, 1);
    cueLayout->setColumnStretch(2, 1);

    auto* mainLayout = new QGridLayout(this);

    row = 0;
    mainLayout->addWidget(metadataGroup, row++, 0);
    mainLayout->addWidget(cueGroup, row++, 0);
    mainLayout->addWidget(playbackStatsGroup, row++, 0);
    mainLayout->setRowStretch(row, 1);

    QObject::connect(m_metadataDestination, &QComboBox::currentIndexChanged, this,
                     [this] { m_cueEditDestination->setDisabled(m_metadataDestination->currentData().toBool()); });
    QObject::connect(rebuild, &QPushButton::clicked, this,
                     [library, this] { TrackStatisticsDialog::openRebuild(library, m_settings, this); });
}

void LibraryMetadataPageWidget::load()
{
    m_metadataDestination->setCurrentIndex(
        m_metadataDestination->findData(m_settings->value(MetadataOverrides::DatabaseOnlyKey).toBool()));
    m_writeDuringPlayback->setChecked(m_settings->value<Settings::Core::Internal::WriteDuringPlayback>());
    m_useVariousCompilations->setChecked(m_settings->value<Settings::Core::UseVariousForCompilations>());
    m_cuePriority->setCurrentIndex(
        m_cuePriority->findData(m_settings->value(QString::fromLatin1(CueMetadataPriorityKey)).toInt()));
    m_cueEditDestination->setCurrentIndex(
        m_cueEditDestination->findData(m_settings->value(QString::fromLatin1(CueEditDestinationKey)).toInt()));
    m_saveRatings->setEnabled(managedRatingsEnabled());
    m_overwriteRatingsOnReload->setEnabled(managedRatingsEnabled());
    m_saveRatings->setChecked(m_settings->value<Settings::Core::SaveRatingToMetadata>());
    m_savePlaycounts->setChecked(m_settings->value<Settings::Core::SavePlaycountToMetadata>());
    m_overwriteRatingsOnReload->setChecked(m_settings->value<Settings::Core::OverwriteRatingOnReload>());
    m_overwritePlaycountsOnReload->setChecked(m_settings->value<Settings::Core::OverwritePlaycountOnReload>());
}

void LibraryMetadataPageWidget::apply()
{
    m_settings->set(MetadataOverrides::DatabaseOnlyKey, m_metadataDestination->currentData());
    m_settings->set<Settings::Core::Internal::WriteDuringPlayback>(m_writeDuringPlayback->isChecked());
    m_settings->set<Settings::Core::UseVariousForCompilations>(m_useVariousCompilations->isChecked());
    m_settings->set(QString::fromLatin1(CueMetadataPriorityKey), m_cuePriority->currentData());
    m_settings->set(QString::fromLatin1(CueEditDestinationKey), m_cueEditDestination->currentData());
    m_settings->set<Settings::Core::SaveRatingToMetadata>(m_saveRatings->isChecked());
    m_settings->set<Settings::Core::SavePlaycountToMetadata>(m_savePlaycounts->isChecked());
    m_settings->set<Settings::Core::OverwriteRatingOnReload>(m_overwriteRatingsOnReload->isChecked());
    m_settings->set<Settings::Core::OverwritePlaycountOnReload>(m_overwritePlaycountsOnReload->isChecked());
}

void LibraryMetadataPageWidget::reset()
{
    m_settings->reset(MetadataOverrides::DatabaseOnlyKey);
    m_settings->reset<Settings::Core::Internal::WriteDuringPlayback>();
    m_settings->reset<Settings::Core::UseVariousForCompilations>();
    m_settings->reset(QString::fromLatin1(CueMetadataPriorityKey));
    m_settings->reset(QString::fromLatin1(CueEditDestinationKey));
    m_settings->reset<Settings::Core::SaveRatingToMetadata>();
    m_settings->reset<Settings::Core::SavePlaycountToMetadata>();
    m_settings->reset<Settings::Core::OverwriteRatingOnReload>();
    m_settings->reset<Settings::Core::OverwritePlaycountOnReload>();
}

LibraryMetadataPage::LibraryMetadataPage(MusicLibrary* library, SettingsManager* settings, QObject* parent)
    : SettingsPage{settings->settingsDialog(), parent}
{
    setId(Constants::Page::LibraryMetadata);
    setName(tr("General"));
    setCategory({tr("Library"), tr("Metadata")});
    setWidgetCreator([library, settings] { return new LibraryMetadataPageWidget(library, settings); });
}
} // namespace Fooyin

#include "librarymetadatapage.moc"
#include "moc_librarymetadatapage.cpp"
