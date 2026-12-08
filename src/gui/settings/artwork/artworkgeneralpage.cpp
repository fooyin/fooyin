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

#include "artworkgeneralpage.h"

#include "internalguisettings.h"
#include "theme/artworkpalettecontroller.h"

#include <gui/coverrepository.h>
#include <gui/guiconstants.h>
#include <gui/guipaths.h>
#include <gui/guisettings.h>
#include <gui/guiutils.h>
#include <gui/widgets/hintlabel.h>
#include <gui/widgets/scriptlineedit.h>
#include <utils/fileutils.h>
#include <utils/settings/settingsmanager.h>
#include <utils/stringutils.h>

#include <QButtonGroup>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Fooyin {
class ArtworkPageWidget : public SettingsPageWidget
{
    Q_OBJECT

public:
    explicit ArtworkPageWidget(SettingsManager* settings, CoverRepository* coverRepository);

    void load() override;
    void apply() override;
    void reset() override;

private:
    void updateArtworkColourOptions();
    void updateCacheSize();

    SettingsManager* m_settings;
    CoverRepository* m_coverRepository;

    QRadioButton* m_preferDirectory;
    QRadioButton* m_preferEmbedded;

    QButtonGroup* m_artworkColourModes;
    QLabel* m_artworkColourHint;
    QLabel* m_artworkStyleHint;

    ScriptLineEdit* m_thumbnailGroupScript;
    QSpinBox* m_artworkCache;
    QSpinBox* m_coverFlowCache;
    QLabel* m_cacheSizeLabel;
};

ArtworkPageWidget::ArtworkPageWidget(SettingsManager* settings, CoverRepository* coverRepository)
    : m_settings{settings}
    , m_coverRepository{coverRepository}
    , m_preferDirectory{new QRadioButton(tr("Prefer directory artwork"), this)}
    , m_preferEmbedded{new QRadioButton(tr("Prefer embedded artwork"), this)}
    , m_artworkColourModes{new QButtonGroup(this)}
    , m_artworkColourHint{new HintLabel(this)}
    , m_artworkStyleHint{new HintLabel(
          tr("Some styles may not fully support artwork colours. Select fooyin or Fusion in Interface → Theme "
             "for more consistent results."),
          this)}
    , m_thumbnailGroupScript{new ScriptLineEdit(this)}
    , m_artworkCache{new QSpinBox(this)}
    , m_coverFlowCache{new QSpinBox(this)}
    , m_cacheSizeLabel{new QLabel(this)}
{
    auto* sourceGroupBox = new QGroupBox(tr("Local Source"), this);
    auto* sourceGroup    = new QButtonGroup(this);
    auto* sourceLayout   = new QVBoxLayout(sourceGroupBox);

    sourceGroup->addButton(m_preferDirectory);
    sourceGroup->addButton(m_preferEmbedded);

    sourceLayout->addWidget(m_preferDirectory);
    sourceLayout->addWidget(m_preferEmbedded);

    auto* artworkColoursGroupBox = new QGroupBox(tr("Artwork colours"), this);
    auto* artworkColoursLayout   = new QVBoxLayout(artworkColoursGroupBox);

    auto* offMode      = new QRadioButton(tr("&Off"), artworkColoursGroupBox);
    auto* accentMode   = new QRadioButton(tr("&Accent"), artworkColoursGroupBox);
    auto* tonalMode    = new QRadioButton(tr("&Tonal"), artworkColoursGroupBox);
    auto* adaptiveMode = new QRadioButton(tr("A&daptive"), artworkColoursGroupBox);

    m_artworkColourModes->addButton(offMode, static_cast<int>(ArtworkColourMode::Off));
    m_artworkColourModes->addButton(accentMode, static_cast<int>(ArtworkColourMode::Accent));
    m_artworkColourModes->addButton(tonalMode, static_cast<int>(ArtworkColourMode::Tonal));
    m_artworkColourModes->addButton(adaptiveMode, static_cast<int>(ArtworkColourMode::Adaptive));

    offMode->setChecked(true);
    offMode->setToolTip(tr("Off uses the selected theme’s colours."));
    accentMode->setToolTip(tr("Accent changes highlights and links."));
    tonalMode->setToolTip(tr("Tonal changes highlights and links, and tints backgrounds."));
    adaptiveMode->setToolTip(tr("Adaptive changes highlights and links, and adjusts background colour and lightness "
                                "to suit the artwork."));
    m_artworkColourHint->setWordWrap(true);

    artworkColoursLayout->addWidget(offMode);
    artworkColoursLayout->addWidget(accentMode);
    artworkColoursLayout->addWidget(tonalMode);
    artworkColoursLayout->addWidget(adaptiveMode);
    artworkColoursLayout->addWidget(m_artworkColourHint);
    artworkColoursLayout->addWidget(m_artworkStyleHint);

    m_settings->subscribe<Settings::Gui::Style>(this, &ArtworkPageWidget::updateArtworkColourOptions);
    QObject::connect(m_artworkColourModes, &QButtonGroup::idToggled, this,
                     &ArtworkPageWidget::updateArtworkColourOptions);

    auto* thumbnailsGroupBox = new QGroupBox(tr("Thumbnails"), this);
    auto* thumbnailsLayout   = new QGridLayout(thumbnailsGroupBox);

    auto* thumbnailGroupLabel        = new QLabel(tr("Grouping script") + u":"_s, this);
    const auto thumbnailGroupTooltip = tr("Groups artwork thumbnails that should share the same cached image");
    thumbnailGroupLabel->setToolTip(thumbnailGroupTooltip);
    m_thumbnailGroupScript->setToolTip(thumbnailGroupTooltip);

    thumbnailsLayout->addWidget(thumbnailGroupLabel, 0, 0);
    thumbnailsLayout->addWidget(m_thumbnailGroupScript, 0, 1);
    thumbnailsLayout->setColumnStretch(1, 1);

    auto* cacheGroupBox = new QGroupBox(tr("Cache"), this);
    auto* cacheLayout   = new QGridLayout(cacheGroupBox);

    const auto artworkCacheTooltip
        = tr("Memory limit for cached covers and artwork thumbnails shared across the application");
    auto* artworkCacheLabel = new QLabel(tr("Artwork cache size") + u":"_s, this);
    artworkCacheLabel->setToolTip(artworkCacheTooltip);

    m_artworkCache->setToolTip(artworkCacheTooltip);
    m_artworkCache->setRange(10, 1000);
    m_artworkCache->setSuffix(u" MiB"_s);

    const auto coverFlowCacheTooltip
        = tr("Maximum memory used for scaled artwork and reflections in each cover flow widget");

    auto* coverFlowCacheLabel = new QLabel(tr("Cover flow cache size") + u":"_s, this);
    coverFlowCacheLabel->setToolTip(coverFlowCacheTooltip);

    m_coverFlowCache->setToolTip(coverFlowCacheTooltip);
    m_coverFlowCache->setRange(1, 1024);
    m_coverFlowCache->setSuffix(u" MiB"_s);

    auto* clearCacheButton = new QPushButton(tr("Clear Cache"), this);
    QObject::connect(clearCacheButton, &QPushButton::clicked, this, [this]() {
        m_coverRepository->clearCache();
        updateCacheSize();
    });

    int row{0};
    cacheLayout->addWidget(artworkCacheLabel, row, 0);
    cacheLayout->addWidget(m_artworkCache, row++, 1);
    cacheLayout->addWidget(coverFlowCacheLabel, row, 0);
    cacheLayout->addWidget(m_coverFlowCache, row++, 1);
    cacheLayout->addWidget(m_cacheSizeLabel, row, 0);
    cacheLayout->addWidget(clearCacheButton, row++, 1);
    cacheLayout->setColumnStretch(cacheLayout->columnCount(), 1);

    auto* layout = new QGridLayout(this);
    row          = 0;
    layout->addWidget(sourceGroupBox, row++, 0);
    layout->addWidget(artworkColoursGroupBox, row++, 0);
    layout->addWidget(thumbnailsGroupBox, row++, 0);
    layout->addWidget(cacheGroupBox, row++, 0);
    layout->setRowStretch(layout->rowCount(), 1);
    updateArtworkColourOptions();
}

void ArtworkPageWidget::load()
{
    const int artworkMode = m_settings->value<Settings::Gui::Internal::ArtworkColours>();
    auto* mode            = m_artworkColourModes->button(artworkMode);
    if(!mode) {
        mode = m_artworkColourModes->button(static_cast<int>(ArtworkColourMode::Off));
    }
    mode->setChecked(true);
    updateArtworkColourOptions();

    const auto sourcePref = static_cast<ArtworkSourcePreference>(
        m_settings->value<Settings::Gui::Internal::TrackCoverSourcePreference>());
    if(sourcePref == ArtworkSourcePreference::PreferEmbedded) {
        m_preferEmbedded->setChecked(true);
    }
    else {
        m_preferDirectory->setChecked(true);
    }

    m_artworkCache->setValue(m_settings->value<Settings::Gui::Internal::ArtworkCacheSize>());
    m_coverFlowCache->setValue(m_settings->value<Settings::Gui::Internal::CoverFlowCacheSize>());
    m_thumbnailGroupScript->setScript(m_settings->value<Settings::Gui::Internal::TrackCoverThumbnailGroupScript>());
    updateCacheSize();
}

void ArtworkPageWidget::apply()
{
    m_settings->set<Settings::Gui::Internal::ArtworkColours>(m_artworkColourModes->checkedId());

    const ArtworkSourcePreference sourcePref = m_preferEmbedded->isChecked() ? ArtworkSourcePreference::PreferEmbedded
                                                                             : ArtworkSourcePreference::PreferDirectory;

    m_settings->set<Settings::Gui::Internal::TrackCoverSourcePreference>(static_cast<int>(sourcePref));
    m_settings->set<Settings::Gui::Internal::TrackCoverThumbnailGroupScript>(m_thumbnailGroupScript->text());
    m_settings->set<Settings::Gui::Internal::ArtworkCacheSize>(m_artworkCache->value());
    m_settings->set<Settings::Gui::Internal::CoverFlowCacheSize>(m_coverFlowCache->value());
}

void ArtworkPageWidget::reset()
{
    m_settings->reset<Settings::Gui::Internal::ArtworkColours>();
    m_settings->reset<Settings::Gui::Internal::TrackCoverSourcePreference>();
    m_settings->reset<Settings::Gui::Internal::TrackCoverThumbnailGroupScript>();
    m_settings->reset<Settings::Gui::Internal::ArtworkCacheSize>();
    m_settings->reset<Settings::Gui::Internal::CoverFlowCacheSize>();
}

void ArtworkPageWidget::updateArtworkColourOptions()
{
    QString styleName = m_settings->value<Settings::Gui::Style>();
    if(styleName.isEmpty()) {
        styleName = m_settings->value<Settings::Gui::Internal::SystemStyle>();
    }

    const bool supported = Gui::styleSupportsCustomPalette(styleName);
    const auto buttons   = m_artworkColourModes->buttons();
    for(auto* button : buttons) {
        button->setEnabled(supported);
    }

    m_artworkColourHint->setText(
        supported ? tr("The selected theme supplies the base appearance and is restored when playback stops or "
                       "artwork is missing.")
                  : tr("Artwork colours are unavailable with this style. Select fooyin or Fusion in "
                       "Interface → Theme."));
    const bool fullColourSupport = styleName.compare("fooyin"_L1, Qt::CaseInsensitive) == 0
                                || styleName.compare("Fusion"_L1, Qt::CaseInsensitive) == 0;
    m_artworkStyleHint->setVisible(supported
                                   && m_artworkColourModes->checkedId() == static_cast<int>(ArtworkColourMode::Adaptive)
                                   && !fullColourSupport);
}

void ArtworkPageWidget::updateCacheSize()
{
    const QString cacheSize = Utils::formatFileSize(Utils::File::directorySize(Gui::coverPath()));
    m_cacheSizeLabel->setText(tr("Disk cache usage") + u": %1"_s.arg(cacheSize));
}

ArtworkGeneralPage::ArtworkGeneralPage(SettingsManager* settings, CoverRepository* coverRepository, QObject* parent)
    : SettingsPage{settings->settingsDialog(), parent}
{
    setId(Constants::Page::ArtworkGeneral);
    setName(tr("General"));
    setCategory({tr("Interface"), tr("Artwork")});
    setWidgetCreator([settings, coverRepository] { return new ArtworkPageWidget(settings, coverRepository); });
}
} // namespace Fooyin

#include "artworkgeneralpage.moc"
#include "moc_artworkgeneralpage.cpp"
