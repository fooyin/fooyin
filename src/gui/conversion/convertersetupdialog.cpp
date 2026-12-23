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

#include "convertersetupdialog.h"

#include "convertersettingsstore.h"
#include "dsp/dspsettingsregistry.h"
#include "encoderprofiledialog.h"
#include "encoderprofiletablemodel.h"
#include "settings/playback/dspdelegate.h"
#include "settings/playback/dspmodel.h"

#include <core/engine/audioencoderregistry.h>
#include <core/engine/conversion/conversionpathresolver.h>
#include <core/engine/dsp/dspchainstore.h>
#include <gui/guiconstants.h>
#include <gui/iconloader.h>
#include <gui/plugins/conversionactionplugin.h>
#include <gui/widgets/elidedlabel.h>
#include <gui/widgets/extendabletableview.h>
#include <utils/settings/settingsmanager.h>

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTabBar>
#include <QTabWidget>
#include <QTableView>
#include <QUuid>
#include <QVBoxLayout>

#include <ranges>
#include <set>

using namespace Qt::StringLiterals;

namespace Fooyin {
ConverterSetupDialog::ConverterSetupDialog(AudioEncoderRegistry* registry, DspChainStore* dspChainStore,
                                           SettingsManager* settings, TrackList tracks,
                                           const std::vector<ConversionAction>& actions, QWidget* parent,
                                           DspSettingsRegistry* dspSettingsRegistry)
    : QDialog{parent}
    , m_registry{registry}
    , m_dspChainStore{dspChainStore}
    , m_dspSettingsRegistry{dspSettingsRegistry}
    , m_settings{settings}
    , m_tracks{std::move(tracks)}
    , m_pages{new QTabWidget(this)}
    , m_presetList{new QListWidget(this)}
    , m_loadPreset{new QPushButton(tr("Load"), this)}
    , m_savePreset{new QPushButton(tr("Save"), this)}
    , m_removePreset{new QPushButton(tr("Remove"), this)}
    , m_importPresets{new QPushButton(tr("Import"), this)}
    , m_exportPreset{new QPushButton(tr("Export"), this)}
    , m_profileTable{new ExtendableTableView(this)}
    , m_profileModel{new EncoderProfileTableModel(&m_profiles, &m_runtimeEncoders, this)}
    , m_editProfile{new QPushButton(tr("Edit"), this)}
    , m_sampleFormatLabel{new QLabel(tr("Output sample format") + ":"_L1, this)}
    , m_sampleFormat{new QComboBox(this)}
    , m_ditherLabel{new QLabel(tr("Dither") + ":"_L1, this)}
    , m_dither{new QComboBox(this)}
    , m_destinationMode{new QComboBox(this)}
    , m_folder{new QLineEdit(this)}
    , m_browse{new QPushButton(tr("Browse…"), this)}
    , m_filenamePattern{new QLineEdit(u"%filename%"_s, this)}
    , m_existingFileMode{new QComboBox(this)}
    , m_outputStyle{new QComboBox(this)}
    , m_writeCueSheet{new QCheckBox(tr("Write CUE file"), this)}
    , m_embedCueSheet{new QCheckBox(tr("Embed CUE sheet"), this)}
    , m_preview{new QListWidget(this)}
    , m_transferMetadata{new QCheckBox(tr("Transfer metadata (tags)"), this)}
    , m_transferReplayGain{new QCheckBox(tr("Transfer ReplayGain information"), this)}
    , m_transferRating{new QCheckBox(tr("Transfer rating"), this)}
    , m_transferPlaycount{new QCheckBox(tr("Transfer play count"), this)}
    , m_transferPictures{new QCheckBox(tr("Transfer attached pictures"), this)}
    , m_replayGainMode{new QComboBox(this)}
    , m_replayGainPreventClipping{new QCheckBox(tr("Prevent clipping"), this)}
    , m_replayGainPreamp{new QDoubleSpinBox(this)}
    , m_replayGainWithoutInfoPreamp{new QDoubleSpinBox(this)}
    , m_preserveDspState{new QCheckBox(tr("Don’t reset DSP between tracks"), this)}
    , m_activeDsps{new QTableView(this)}
    , m_availableDspList{new QListView(this)}
    , m_activeDspModel{new DspModel(this)}
    , m_availableDspModel{new DspModel(this)}
    , m_activeDspDelegate{new DspDelegate(m_activeDsps, this)}
    , m_availableDspDelegate{new DspDelegate(m_availableDspList, this, DspDelegate::Mode::Available)}
    , m_generatePreview{new QCheckBox(tr("Generate short previews instead of converting entire tracks"), this)}
    , m_previewPercentage{new QSpinBox(this)}
    , m_maxParallelConversions{new QSpinBox(this)}
    , m_showReport{new QCheckBox(tr("Show full status report"), this)}
    , m_showOutputFiles{new QCheckBox(tr("Show converted files when finished"), this)}
    , m_copyFilesPattern{new QLineEdit(this)}
    , m_verifyOutput{new QCheckBox(tr("Verify converted output"), this)}
    , m_outputSummary{new ElidedLabel(this)}
    , m_destinationSummary{new ElidedLabel(this)}
    , m_processingSummary{new ElidedLabel(this)}
    , m_otherSummary{new ElidedLabel(this)}
    , m_convert{nullptr}
{
    setWindowTitle(tr("Converter Setup"));
    resize(900, 600);

    auto* presetsSidebar = createPresetsSidebar();
    m_pages->addTab(createOutputPage(), tr("Output"));
    m_pages->addTab(createDestinationPage(), tr("Destination"));
    m_pages->addTab(createProcessingPage(), tr("Processing"));
    m_pages->addTab(createOtherPage(actions), tr("Other"));
    m_pages->tabBar()->setExpanding(false);
    m_pages->setCurrentIndex(0);

    auto* contentLayout = new QHBoxLayout();
    contentLayout->addWidget(m_pages, 1);
    contentLayout->addWidget(presetsSidebar);

    auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_convert       = buttonBox->addButton(tr("Convert"), QDialogButtonBox::AcceptRole);
    QObject::connect(buttonBox, &QDialogButtonBox::accepted, this, &ConverterSetupDialog::accept);
    QObject::connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(contentLayout, 1);
    layout->addWidget(createSummaryBar());
    layout->addWidget(buttonBox);

    populateProfiles();
    populatePresets();

    applyDefaultPreset();
    if(const auto current = ConverterSettings::currentConversionPreset()) {
        m_presetList->setCurrentRow(-1);
        applyPreset(*current);
    }

    QObject::connect(this, &QDialog::finished, this, [this] {
        ConverterSettings::setMaxParallelConversions(m_maxParallelConversions->value());
        ConverterSettings::setCurrentConversionPreset({
            .name               = u"[current]"_s,
            .preset             = job().preset,
            .showReport         = showReport(),
            .showOutputFiles    = showOutputFiles(),
            .writeCueSheet      = writeCueSheet(),
            .embedCueSheet      = embedCueSheet(),
            .transferReplayGain = transferReplayGain(),
            .actions            = conversionActions(),
        });
    });
}

ConversionJob ConverterSetupDialog::job() const
{
    ConversionJob result;
    result.tracks = m_tracks;

    if(const AudioEncoderInfo* encoder = selectedEncoder()) {
        result.preset.encoder.profile = encoder->profile;
    }

    result.preset.encoder.outputSampleFormat = m_sampleFormat->isEnabled()
                                                 ? static_cast<SampleFormat>(m_sampleFormat->currentData().toInt())
                                                 : SampleFormat::Unknown;
    result.preset.encoder.ditherMode
        = m_dither->isEnabled() ? static_cast<DitherMode>(m_dither->currentData().toInt()) : DitherMode::Never;
    result.preset.destination.mode            = destinationMode();
    result.preset.destination.fixedFolder     = m_folder->text().trimmed();
    result.preset.destination.filenamePattern = m_filenamePattern->text().trimmed();
    result.preset.destination.existingFileMode
        = static_cast<ExistingFileMode>(m_existingFileMode->currentData().toInt());
    result.preset.destination.outputStyle      = static_cast<OutputStyle>(m_outputStyle->currentData().toInt());
    result.preset.processing.transferMetadata  = m_transferMetadata->isChecked();
    result.preset.processing.transferRating    = m_transferRating->isChecked();
    result.preset.processing.transferPlaycount = m_transferPlaycount->isChecked();
    result.preset.processing.transferPictures  = m_transferPictures->isChecked() && m_transferPictures->isEnabled();
    result.preset.processing.replayGainMode
        = static_cast<ConversionReplayGainMode>(m_replayGainMode->currentData().toInt());
    result.preset.processing.replayGainPreventClipping     = m_replayGainPreventClipping->isChecked();
    result.preset.processing.replayGainPreampDb            = m_replayGainPreamp->value();
    result.preset.processing.replayGainWithoutInfoPreampDb = m_replayGainWithoutInfoPreamp->value();
    result.preset.processing.dspChain                      = m_dspChain;
    result.preset.processing.preserveDspStateBetweenTracks = m_preserveDspState->isChecked();
    result.preset.preview.enabled                          = m_generatePreview->isChecked();
    result.preset.preview.lengthPercentage                 = m_previewPercentage->value();
    result.preset.other.copyFilesPattern                   = m_copyFilesPattern->text().trimmed();
    result.preset.other.verifyOutput                       = m_verifyOutput->isChecked();

    return result;
}

QString ConverterSetupDialog::askFolder() const
{
    return m_askFolder;
}

bool ConverterSetupDialog::showReport() const
{
    return m_showReport->isChecked();
}

bool ConverterSetupDialog::showOutputFiles() const
{
    return m_showOutputFiles->isChecked();
}

bool ConverterSetupDialog::transferReplayGain() const
{
    return m_transferReplayGain->isChecked();
}

bool ConverterSetupDialog::writeCueSheet() const
{
    return m_writeCueSheet->isChecked();
}

bool ConverterSetupDialog::embedCueSheet() const
{
    return m_embedCueSheet->isChecked();
}

QJsonObject ConverterSetupDialog::conversionActions() const
{
    QJsonObject result{m_unavailableActions};
    for(const auto& row : m_actionRows) {
        if(row.enabled->isChecked()) {
            QJsonObject values;
            for(const auto& [id, combo] : row.options) {
                values.insert(id, combo->currentData().toString());
            }
            result.insert(row.id, values);
        }
    }
    return result;
}

void ConverterSetupDialog::applySuggestedFilenamePattern(const QString& pattern)
{
    const QString trimmedPattern = pattern.trimmed();
    if(!trimmedPattern.isEmpty() && m_filenamePattern->text().trimmed() == u"%filename%"_s) {
        m_filenamePattern->setText(trimmedPattern);
    }
}

void ConverterSetupDialog::accept()
{
    if(!selectedEncoder()) {
        QMessageBox::warning(this, tr("Converter Setup"), tr("No output encoder is available."));
        return;
    }

    if(destinationMode() == DestinationMode::Ask) {
        m_askFolder = QFileDialog::getExistingDirectory(this, tr("Choose destination"), QDir::homePath(),
                                                        QFileDialog::DontResolveSymlinks);
        if(m_askFolder.isEmpty()) {
            return;
        }
    }

    QDialog::accept();
}

QWidget* ConverterSetupDialog::createPresetsSidebar()
{
    auto* page = new QWidget(this);
    page->setFixedWidth(210);

    auto* presetButtons = new QGridLayout();

    int row{0};
    presetButtons->addWidget(m_loadPreset, row, 0);
    presetButtons->addWidget(m_savePreset, row++, 1);
    presetButtons->addWidget(m_removePreset, row++, 0, 1, 2);
    presetButtons->addWidget(m_importPresets, row, 0);
    presetButtons->addWidget(m_exportPreset, row++, 1);

    auto* presetsLayout = new QVBoxLayout(page);
    presetsLayout->addWidget(new QLabel(tr("Saved presets"), page));
    presetsLayout->addWidget(m_presetList, 1);
    presetsLayout->addLayout(presetButtons);

    QObject::connect(m_loadPreset, &QAbstractButton::clicked, this, &ConverterSetupDialog::loadPreset);
    QObject::connect(m_savePreset, &QAbstractButton::clicked, this, &ConverterSetupDialog::savePreset);
    QObject::connect(m_removePreset, &QAbstractButton::clicked, this, &ConverterSetupDialog::removePreset);
    QObject::connect(m_importPresets, &QAbstractButton::clicked, this, &ConverterSetupDialog::importPresets);
    QObject::connect(m_exportPreset, &QAbstractButton::clicked, this, &ConverterSetupDialog::exportPreset);
    QObject::connect(m_presetList, &QListWidget::itemDoubleClicked, this, &ConverterSetupDialog::loadPreset);
    QObject::connect(m_presetList, &QListWidget::currentRowChanged, this, [this](int currentRow) {
        m_loadPreset->setEnabled(currentRow >= 0);
        m_removePreset->setEnabled(currentRow > 0);
        m_exportPreset->setEnabled(currentRow > 0);
    });

    return page;
}

QWidget* ConverterSetupDialog::createSummaryBar()
{
    auto* summaryBox = new QGroupBox(tr("Current settings"), this);
    auto* grid       = new QGridLayout(summaryBox);

    const auto addSummary = [grid, summaryBox](int row, int column, const QString& title, QLabel* value) {
        auto* label = new QLabel(title + ":"_L1, summaryBox);
        QFont font  = label->font();
        font.setBold(true);
        label->setFont(font);
        value->setTextFormat(Qt::PlainText);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        grid->addWidget(label, row, column);
        grid->addWidget(value, row, column + 1);
    };

    addSummary(0, 0, tr("Output"), m_outputSummary);
    addSummary(0, 2, tr("Destination"), m_destinationSummary);
    addSummary(1, 0, tr("Processing"), m_processingSummary);
    addSummary(1, 2, tr("Other"), m_otherSummary);
    grid->setColumnStretch(1, 1);
    grid->setColumnStretch(3, 1);

    return summaryBox;
}

QWidget* ConverterSetupDialog::createOutputPage()
{
    m_profileTable->setExtendableModel(m_profileModel);
    m_profileTable->setExtendableColumn(0);
    m_profileTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_profileTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_profileTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_profileTable->verticalHeader()->hide();
    m_profileTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_profileTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_profileTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);

    m_profileTable->addCustomTool(m_editProfile);

    m_sampleFormat->setToolTip(tr("Automatic preserves source precision where the selected encoder supports it."));

    m_dither->addItem(tr("Automatic (when reducing bit depth)"), static_cast<int>(DitherMode::Automatic));
    m_dither->addItem(tr("Never"), static_cast<int>(DitherMode::Never));
    m_dither->addItem(tr("Lossy sources only"), static_cast<int>(DitherMode::LossySourceOnly));
    m_dither->addItem(tr("Always"), static_cast<int>(DitherMode::Always));

    auto* page    = new QWidget(this);
    auto* options = new QGridLayout();

    int row{0};
    options->addWidget(m_sampleFormatLabel, row, 0);
    options->addWidget(m_sampleFormat, row++, 1);
    options->addWidget(m_ditherLabel, row, 0);
    options->addWidget(m_dither, row++, 1);
    options->setColumnStretch(1, 1);

    auto* layout = new QVBoxLayout(page);
    layout->addWidget(m_profileTable, 1);
    layout->addLayout(options);

    QObject::connect(m_profileTable->selectionModel(), &QItemSelectionModel::selectionChanged, this,
                     &ConverterSetupDialog::updateState);
    QObject::connect(m_profileTable, &QAbstractItemView::doubleClicked, this, &ConverterSetupDialog::editProfile);
    QObject::connect(m_profileModel, &EncoderProfileTableModel::addProfileRequested, this,
                     &ConverterSetupDialog::addProfile);
    QObject::connect(m_profileModel, &EncoderProfileTableModel::profilesChanged, this,
                     &ConverterSetupDialog::saveProfiles);
    QObject::connect(m_profileModel, &EncoderProfileTableModel::profilesChanged, this,
                     &ConverterSetupDialog::updateState);
    QObject::connect(m_editProfile, &QAbstractButton::clicked, this, &ConverterSetupDialog::editProfile);
    QObject::connect(m_sampleFormat, &QComboBox::currentIndexChanged, this, [this] {
        m_requestedSampleFormat = static_cast<SampleFormat>(m_sampleFormat->currentData().toInt());
        updateState();
    });
    QObject::connect(m_dither, &QComboBox::currentIndexChanged, this, [this] {
        m_requestedDitherMode = static_cast<DitherMode>(m_dither->currentData().toInt());
        updateOverview();
    });

    return page;
}

QWidget* ConverterSetupDialog::createDestinationPage()
{
    m_destinationMode->addItem(tr("Ask when conversion starts"), static_cast<int>(DestinationMode::Ask));
    m_destinationMode->addItem(tr("Source track folder"), static_cast<int>(DestinationMode::SourceFolder));
    m_destinationMode->addItem(tr("Specified folder"), static_cast<int>(DestinationMode::FixedFolder));
    m_existingFileMode->addItem(tr("Ask"), static_cast<int>(ExistingFileMode::Ask));
    m_existingFileMode->addItem(tr("Skip"), static_cast<int>(ExistingFileMode::Skip));
    m_existingFileMode->addItem(tr("Overwrite"), static_cast<int>(ExistingFileMode::Overwrite));
    m_outputStyle->addItem(tr("Convert each track to an individual file"),
                           static_cast<int>(OutputStyle::IndividualFiles));
    m_outputStyle->addItem(tr("Generate one multi-track file per name group"),
                           static_cast<int>(OutputStyle::MultiTrackFiles));
    m_outputStyle->addItem(tr("Merge all tracks into one output file"), static_cast<int>(OutputStyle::MergeTracks));
    m_writeCueSheet->setToolTip(tr("Write a CUE sheet beside each joined output file. DSP and preview "
                                   "processing must be disabled."));
    m_writeCueSheet->setChecked(true);
    m_embedCueSheet->setToolTip(
        tr("Store the CUE sheet in the joined FLAC file’s CUESHEET tag. DSP and preview processing must be disabled."));

    auto* folderLayout = new QHBoxLayout();
    folderLayout->addWidget(m_folder, 1);
    folderLayout->addWidget(m_browse);

    auto* page = new QWidget(this);
    auto* form = new QGridLayout();

    int row{0};
    form->addWidget(new QLabel(tr("Output path") + ":"_L1, page), row, 0);
    form->addWidget(m_destinationMode, row++, 1);
    form->addWidget(new QLabel(tr("Folder") + ":"_L1, page), row, 0);
    form->addLayout(folderLayout, row++, 1);
    form->addWidget(new QLabel(tr("Output style") + ":"_L1, page), row, 0);
    form->addWidget(m_outputStyle, row++, 1);
    form->addWidget(m_writeCueSheet, row++, 1);
    form->addWidget(m_embedCueSheet, row++, 1);
    form->addWidget(new QLabel(tr("Name format") + ":"_L1, page), row, 0);
    form->addWidget(m_filenamePattern, row++, 1);
    form->addWidget(new QLabel(tr("If file already exists") + ":"_L1, page), row, 0);
    form->addWidget(m_existingFileMode, row++, 1);
    form->setColumnStretch(1, 1);

    auto* layout = new QVBoxLayout(page);
    layout->addLayout(form);
    layout->addWidget(new QLabel(tr("Preview") + ":"_L1, page));
    layout->addWidget(m_preview, 1);

    QObject::connect(m_browse, &QAbstractButton::clicked, this, &ConverterSetupDialog::browseForFolder);
    QObject::connect(m_destinationMode, &QComboBox::currentIndexChanged, this, &ConverterSetupDialog::updateState);
    QObject::connect(m_existingFileMode, &QComboBox::currentIndexChanged, this, &ConverterSetupDialog::updateOverview);
    QObject::connect(m_outputStyle, &QComboBox::currentIndexChanged, this, &ConverterSetupDialog::updateState);
    QObject::connect(m_writeCueSheet, &QCheckBox::toggled, this, &ConverterSetupDialog::updateOverview);
    QObject::connect(m_embedCueSheet, &QCheckBox::toggled, this, &ConverterSetupDialog::updateOverview);
    QObject::connect(m_folder, &QLineEdit::textChanged, this, &ConverterSetupDialog::updateState);
    QObject::connect(m_filenamePattern, &QLineEdit::textChanged, this, &ConverterSetupDialog::updateState);
    return page;
}

QWidget* ConverterSetupDialog::createProcessingPage()
{
    m_transferMetadata->setChecked(true);
    m_transferReplayGain->setChecked(true);
    m_transferRating->setChecked(true);
    m_transferPlaycount->setChecked(false);
    m_transferPictures->setChecked(true);
    m_replayGainMode->addItem(tr("None"), static_cast<int>(ConversionReplayGainMode::None));
    m_replayGainMode->addItem(tr("Track gain"), static_cast<int>(ConversionReplayGainMode::Track));
    m_replayGainMode->addItem(tr("Album gain"), static_cast<int>(ConversionReplayGainMode::Album));
    m_replayGainPreventClipping->setChecked(true);

    for(QDoubleSpinBox* preamp : {m_replayGainPreamp, m_replayGainWithoutInfoPreamp}) {
        preamp->setRange(-20.0, 20.0);
        preamp->setDecimals(1);
        preamp->setSingleStep(0.5);
        preamp->setSuffix(tr(" dB"));
    }

    auto* replayGainBox  = new QGroupBox(tr("ReplayGain processing"), this);
    auto* replayGainForm = new QGridLayout(replayGainBox);
    int row{0};
    replayGainForm->addWidget(new QLabel(tr("Mode") + ":"_L1, replayGainBox), row, 0);
    replayGainForm->addWidget(m_replayGainMode, row++, 1);
    replayGainForm->addWidget(m_replayGainPreventClipping, row++, 1);
    replayGainForm->addWidget(new QLabel(tr("Preamp") + ":"_L1, replayGainBox), row, 0);
    replayGainForm->addWidget(m_replayGainPreamp, row++, 1);
    replayGainForm->addWidget(new QLabel(tr("Without ReplayGain info") + ":"_L1, replayGainBox), row, 0);
    replayGainForm->addWidget(m_replayGainWithoutInfoPreamp, row++, 1);
    auto* replayGainWarning
        = new QLabel(tr("ReplayGain is applied permanently to the converted audio."), replayGainBox);
    replayGainWarning->setWordWrap(true);
    replayGainForm->addWidget(replayGainWarning, row++, 0, 1, 2);
    replayGainForm->setColumnStretch(1, 1);

    m_availableDspModel->setAllowInternalMoves(false);
    m_availableDspModel->setCheckable(false);

    m_activeDsps->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_activeDsps->setDragDropOverwriteMode(false);
    m_activeDsps->horizontalHeader()->hide();
    m_activeDsps->horizontalHeader()->setStretchLastSection(true);
    m_activeDsps->setMouseTracking(true);
    m_activeDsps->setModel(m_activeDspModel);
    m_activeDsps->setItemDelegate(m_activeDspDelegate);

    m_availableDspList->setMouseTracking(true);
    m_availableDspList->setModel(m_availableDspModel);
    m_availableDspList->setItemDelegate(m_availableDspDelegate);

    const auto setupList = [](QAbstractItemView* list, bool acceptDrops) {
        list->setSelectionMode(QAbstractItemView::SingleSelection);
        list->setDragEnabled(true);
        list->setAcceptDrops(acceptDrops);
        list->setDropIndicatorShown(acceptDrops);
        list->setDragDropMode(acceptDrops ? QAbstractItemView::DragDrop : QAbstractItemView::DragOnly);
        list->setDefaultDropAction(acceptDrops ? Qt::MoveAction : Qt::CopyAction);
    };
    setupList(m_activeDsps, true);
    setupList(m_availableDspList, false);

    auto* dspBox       = new QGroupBox(tr("DSP chain"), this);
    auto* activeLayout = new QVBoxLayout();
    activeLayout->addWidget(new QLabel(tr("Active DSPs"), this));
    activeLayout->addWidget(m_activeDsps);
    auto* availableLayout = new QVBoxLayout();
    availableLayout->addWidget(new QLabel(tr("Available DSPs"), this));
    availableLayout->addWidget(m_availableDspList);
    auto* dspListLayout = new QHBoxLayout();
    dspListLayout->addLayout(activeLayout, 1);
    dspListLayout->addLayout(availableLayout, 1);
    auto* dspLayout = new QVBoxLayout(dspBox);
    dspLayout->addLayout(dspListLayout, 1);
    dspLayout->addWidget(m_preserveDspState);

    m_transferReplayGain->setToolTip(tr("Copy ReplayGain information when conversion preserves the original audio"));

    auto* metadataBox    = new QGroupBox(tr("Metadata"), this);
    auto* metadataLayout = new QGridLayout(metadataBox);

    row = 0;
    metadataLayout->addWidget(m_transferMetadata, row, 0);
    metadataLayout->addWidget(m_transferRating, row++, 1);
    metadataLayout->addWidget(m_transferReplayGain, row, 0);
    metadataLayout->addWidget(m_transferPlaycount, row++, 1);
    metadataLayout->addWidget(m_transferPictures, row, 0);
    metadataLayout->setColumnStretch(0, 1);
    metadataLayout->setColumnStretch(1, 1);

    auto* page   = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(replayGainBox);
    layout->addWidget(dspBox, 1);
    layout->addWidget(metadataBox);

    QObject::connect(m_transferMetadata, &QCheckBox::toggled, this, &ConverterSetupDialog::updateOverview);
    QObject::connect(m_transferReplayGain, &QCheckBox::toggled, this, &ConverterSetupDialog::updateOverview);
    QObject::connect(m_transferRating, &QCheckBox::toggled, this, &ConverterSetupDialog::updateOverview);
    QObject::connect(m_transferPlaycount, &QCheckBox::toggled, this, &ConverterSetupDialog::updateOverview);
    QObject::connect(m_transferPictures, &QCheckBox::toggled, this, &ConverterSetupDialog::updateOverview);
    QObject::connect(m_replayGainMode, &QComboBox::currentIndexChanged, this, &ConverterSetupDialog::updateState);
    QObject::connect(m_replayGainPreventClipping, &QCheckBox::toggled, this, &ConverterSetupDialog::updateOverview);
    QObject::connect(m_replayGainPreamp, &QDoubleSpinBox::valueChanged, this, &ConverterSetupDialog::updateOverview);
    QObject::connect(m_replayGainWithoutInfoPreamp, &QDoubleSpinBox::valueChanged, this,
                     &ConverterSetupDialog::updateOverview);
    QObject::connect(m_preserveDspState, &QCheckBox::toggled, this, &ConverterSetupDialog::updateOverview);

    m_availableDsps = m_dspChainStore ? m_dspChainStore->availableDsps() : Engine::DspChain{};
    for(auto& dsp : m_availableDsps) {
        dsp.enabled    = true;
        dsp.instanceId = 0;
    }
    std::ranges::sort(m_availableDsps,
                      [](const auto& lhs, const auto& rhs) { return lhs.name.localeAwareCompare(rhs.name) < 0; });
    refreshDspModels();

    QObject::connect(m_activeDspDelegate, &DspDelegate::removeClicked, this, &ConverterSetupDialog::removeDsp);
    QObject::connect(m_activeDspDelegate, &DspDelegate::configureClicked, this, &ConverterSetupDialog::configureDsp);
    QObject::connect(m_availableDspDelegate, &DspDelegate::addClicked, this, &ConverterSetupDialog::addDsp);
    QObject::connect(m_availableDspList, &QListView::doubleClicked, this, &ConverterSetupDialog::addDsp);
    QObject::connect(m_activeDsps, &QTableView::doubleClicked, this, &ConverterSetupDialog::configureDsp);
    QObject::connect(m_activeDspModel, &QAbstractItemModel::dataChanged, this, [this] { syncDspChainFromModel(); });
    QObject::connect(m_activeDspModel, &QAbstractItemModel::rowsInserted, this, [this] { syncDspChainFromModel(); });
    QObject::connect(m_activeDspModel, &QAbstractItemModel::rowsRemoved, this, [this] { syncDspChainFromModel(); });
    QObject::connect(m_activeDspModel, &QAbstractItemModel::modelReset, this, [this] { syncDspChainFromModel(); });
    return page;
}

QWidget* ConverterSetupDialog::createOtherPage(const std::vector<ConversionAction>& actions)
{
    m_copyFilesPattern->setPlaceholderText(u"*.jpg; *.png"_s);
    m_previewPercentage->setRange(1, 100);
    m_previewPercentage->setValue(20);
    m_previewPercentage->setSuffix(u" %"_s);
    m_showReport->setChecked(true);

    auto* previewBox    = new QGroupBox(tr("Preview generation"), this);
    auto* previewLayout = new QGridLayout(previewBox);

    int row{0};
    previewLayout->addWidget(m_generatePreview, row++, 0, 1, 2);
    previewLayout->addWidget(new QLabel(tr("Length") + ":"_L1, previewBox), row, 0);
    previewLayout->addWidget(m_previewPercentage, row++, 1);
    previewLayout->setColumnStretch(1, 1);

    m_maxParallelConversions->setRange(0, 32);
    m_maxParallelConversions->setSpecialValueText(tr("Automatic"));
    m_maxParallelConversions->setValue(ConverterSettings::maxParallelConversions());
    m_maxParallelConversions->setToolTip(tr("Maximum number of files to convert at the same time.\n"
                                            "Automatic uses the available processor threads."));

    auto* performanceBox    = new QGroupBox(tr("Performance"), this);
    auto* performanceLayout = new QGridLayout(performanceBox);

    row = 0;
    performanceLayout->addWidget(new QLabel(tr("Maximum simultaneous conversions") + ":"_L1, performanceBox), row, 0);
    performanceLayout->addWidget(m_maxParallelConversions, row++, 1);
    performanceLayout->setColumnStretch(1, 1);

    auto* whenDoneBox    = new QGroupBox(tr("When done"), this);
    auto* whenDoneLayout = new QVBoxLayout(whenDoneBox);

    const auto addRow = [&](QCheckBox* enabled) {
        auto* layout = new QHBoxLayout();
        layout->addWidget(enabled);
        whenDoneLayout->addLayout(layout);
        QObject::connect(enabled, &QCheckBox::toggled, this, &ConverterSetupDialog::updateOverview);
        return layout;
    };

    addRow(m_showReport);
    addRow(m_showOutputFiles);
    addRow(m_verifyOutput);

    for(const auto& action : actions) {
        auto* enabled = new QCheckBox(action.options.empty() ? action.name : action.name + ":"_L1, whenDoneBox);
        enabled->setToolTip(action.toolTip);
        auto* layout = addRow(enabled);

        ActionRow actionRow{.id = action.id, .name = action.name, .enabled = enabled, .options = {}};
        for(const auto& option : action.options) {
            auto* combo = new QComboBox(whenDoneBox);
            combo->setToolTip(option.name);
            for(const auto& choice : option.choices) {
                combo->addItem(choice.name, choice.id);
            }
            combo->setEnabled(false);
            layout->addWidget(combo);

            QObject::connect(enabled, &QCheckBox::toggled, combo, &QComboBox::setEnabled);
            QObject::connect(combo, &QComboBox::currentIndexChanged, this, &ConverterSetupDialog::updateOverview);
            actionRow.options.emplace_back(option.id, combo);
        }

        layout->addStretch();
        m_actionRows.push_back(std::move(actionRow));
    }

    auto* copyFilesBox    = new QGroupBox(tr("Copy other files to the destination folder"), this);
    auto* copyFilesLayout = new QVBoxLayout(copyFilesBox);
    copyFilesLayout->addWidget(m_copyFilesPattern);

    auto* page   = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(previewBox);
    layout->addWidget(performanceBox);
    layout->addWidget(whenDoneBox);
    layout->addWidget(copyFilesBox);
    layout->addStretch();

    QObject::connect(m_generatePreview, &QCheckBox::toggled, this, &ConverterSetupDialog::updateState);
    QObject::connect(m_previewPercentage, &QSpinBox::valueChanged, this, &ConverterSetupDialog::updateOverview);
    QObject::connect(m_copyFilesPattern, &QLineEdit::textChanged, this, &ConverterSetupDialog::updateOverview);

    return page;
}

void ConverterSetupDialog::setActions(const QJsonObject& actions)
{
    m_unavailableActions = actions;

    for(const auto& row : m_actionRows) {
        const auto saved  = actions.value(row.id);
        const auto values = saved.toObject();

        bool enabled{saved.isObject()};
        for(const auto& [id, combo] : row.options) {
            const int index = values.contains(id) ? combo->findData(values.value(id).toString()) : 0;
            combo->setCurrentIndex(std::max(0, index));
            enabled = enabled && index >= 0;
        }
        row.enabled->setChecked(enabled);
        if(enabled) {
            m_unavailableActions.remove(row.id);
        }
    }
}

void ConverterSetupDialog::populateProfiles()
{
    m_runtimeEncoders = m_registry->availableEncoders();
    m_profiles.clear();

    const auto preferredEncoders = m_registry->preferredEncoders();
    for(const AudioEncoderInfo& info : preferredEncoders) {
        m_profiles.push_back({.info = info, .storageId = u"builtin:%1"_s.arg(info.id), .builtIn = true});
    }

    for(const StoredEncoderProfile& stored : ConverterSettings::encoderProfiles()) {
        const auto exact = std::ranges::find_if(
            m_runtimeEncoders, [&stored](const AudioEncoderInfo& info) { return info.id == stored.baseEncoderId; });
        const std::optional<AudioEncoderInfo> runtime
            = exact != m_runtimeEncoders.cend() ? std::optional{*exact} : m_registry->encoderInfo(stored.baseEncoderId);
        if(!runtime) {
            continue;
        }

        AudioEncoderInfo info{*runtime};
        info.profile = ConverterSettings::applyStoredEncoderProfile(std::move(info.profile), stored);
        info.name    = info.profile.name;
        if(const QString description = EncoderProfileTableModel::profileDescription(info.profile);
           !description.isEmpty()) {
            info.description = description;
        }

        if(stored.overridesBuiltIn) {
            const auto builtIn = std::ranges::find_if(m_profiles, [&info](const EncoderProfileEntry& entry) {
                return entry.info.profile.formatId == info.profile.formatId;
            });
            if(builtIn != m_profiles.end()) {
                builtIn->info      = std::move(info);
                builtIn->storageId = stored.storageId;
                builtIn->persisted = true;
            }
        }
        else {
            m_profiles.push_back(
                {.info = std::move(info), .storageId = stored.storageId, .builtIn = false, .persisted = true});
        }
    }

    refreshProfileTable(0);
}

void ConverterSetupDialog::refreshProfileTable(int selectedRow)
{
    if(selectedRow < 0) {
        selectedRow = m_profileTable->currentIndex().row();
    }

    m_profileModel->resetProfiles();

    if(!m_profiles.empty()) {
        m_profileTable->selectRow(std::clamp(selectedRow, 0, static_cast<int>(m_profiles.size()) - 1));
    }
}

void ConverterSetupDialog::addProfile()
{
    if(m_runtimeEncoders.empty()) {
        return;
    }

    const AudioEncoderInfo initial = selectedEncoder() ? *selectedEncoder() : m_runtimeEncoders.front();
    m_profileModel->insertPendingProfile(initial);

    auto* dialog = new EncoderProfileDialog(m_runtimeEncoders, initial, true, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);

    QObject::connect(dialog, &QDialog::finished, this, [this, dialog](int result) {
        if(result == QDialog::Accepted) {
            m_profileModel->commitPendingProfile(dialog->encoderInfo());
        }
        else {
            m_profileModel->removePendingRow();
        }
    });

    dialog->open();
}

void ConverterSetupDialog::editProfile()
{
    const int row = m_profileTable->currentIndex().row();
    if(row < 0 || std::cmp_greater_equal(row, m_profiles.size())) {
        return;
    }

    auto* dialog = new EncoderProfileDialog(m_runtimeEncoders, m_profiles.at(row).info, false, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);

    QObject::connect(dialog, &QDialog::accepted, this, [this, dialog, row] {
        if(row < 0 || std::cmp_greater_equal(row, m_profiles.size())) {
            return;
        }

        EncoderProfileEntry& entry = m_profiles[row];
        entry.info                 = dialog->encoderInfo();

        if(const QString description = EncoderProfileTableModel::profileDescription(entry.info.profile);
           !description.isEmpty()) {
            entry.info.description = description;
        }

        entry.persisted = true;
        saveProfiles();
        m_profileModel->refreshRow(row);
        updateState();
    });

    dialog->open();
}

void ConverterSetupDialog::saveProfiles() const
{
    std::vector<StoredEncoderProfile> storedProfiles;
    for(const EncoderProfileEntry& entry : m_profiles) {
        if(entry.persisted) {
            storedProfiles.emplace_back(entry.storageId, entry.info.id, entry.info.profile, entry.builtIn);
        }
    }
    ConverterSettings::setEncoderProfiles(storedProfiles);
}

void ConverterSetupDialog::refreshDspModels()
{
    const auto resolveSettingsSupport = [this](Engine::DspChain& dsps) {
        for(auto& dsp : dsps) {
            dsp.hasSettings = m_dspSettingsRegistry && m_dspSettingsRegistry->hasProvider(dsp.id);
        }
    };

    resolveSettingsSupport(m_dspChain);
    resolveSettingsSupport(m_availableDsps);

    m_activeDspModel->setup(m_dspChain);
    m_availableDspModel->setup(m_availableDsps);
}

void ConverterSetupDialog::addDsp(const QModelIndex& index)
{
    if(!index.isValid()) {
        return;
    }

    auto dsp = index.data(DspModel::Dsp).value<Engine::DspDefinition>();
    if(dsp.id.isEmpty()) {
        return;
    }

    dsp.enabled = true;
    auto dsps   = m_activeDspModel->dsps();
    dsps.push_back(std::move(dsp));
    m_activeDspModel->setup(dsps);
}

void ConverterSetupDialog::configureDsp(const QModelIndex& index)
{
    if(!index.isValid()) {
        return;
    }

    auto dsps = m_activeDspModel->dsps();
    if(index.row() < 0 || std::cmp_greater_equal(index.row(), dsps.size())) {
        return;
    }

    auto& dsp      = dsps[static_cast<size_t>(index.row())];
    auto* provider = m_dspSettingsRegistry->providerFor(dsp.id);
    if(!provider) {
        QMessageBox::information(this, tr("DSP Settings"), tr("This DSP has no configurable settings."));
        return;
    }

    auto settingsDialog = std::unique_ptr<DspSettingsDialog>{provider->createSettingsWidget(this)};
    if(!settingsDialog) {
        QMessageBox::warning(this, tr("DSP Settings"),
                             tr("Unable to open settings for DSP ‘%1’.").arg(dsp.name.isEmpty() ? dsp.id : dsp.name));
        return;
    }

    settingsDialog->setWindowTitle(dsp.name.isEmpty() ? dsp.id : dsp.name);
    settingsDialog->loadSettings(dsp.settings);
    if(settingsDialog->exec() != QDialog::Accepted) {
        return;
    }

    dsp.settings = settingsDialog->saveSettings();
    m_activeDspModel->setup(dsps);
}

void ConverterSetupDialog::removeDsp(const QModelIndex& index)
{
    if(!index.isValid()) {
        return;
    }
    m_activeDspModel->removeRow(index.row());
}

void ConverterSetupDialog::syncDspChainFromModel()
{
    auto dsps = m_activeDspModel->dsps();
    uint64_t nextInstanceId{1};
    for(const auto& dsp : dsps) {
        nextInstanceId = std::max(nextInstanceId, dsp.instanceId + 1);
    }

    std::set<uint64_t> instanceIds;
    bool normalised{false};
    for(auto& dsp : dsps) {
        if(dsp.instanceId == 0 || instanceIds.contains(dsp.instanceId)) {
            dsp.instanceId = nextInstanceId++;
            normalised     = true;
        }
        instanceIds.emplace(dsp.instanceId);
    }

    m_dspChain = dsps;
    if(normalised) {
        m_activeDspModel->setup(dsps);
        return;
    }

    updateOverview();
}

void ConverterSetupDialog::populatePresets()
{
    m_presets = ConverterSettings::conversionPresets();
    m_presetList->clear();
    m_presetList->addItem(tr("Default settings"));
    for(const StoredConversionPreset& stored : m_presets) {
        m_presetList->addItem(stored.name);
    }
    m_presetList->setCurrentRow(0);
}

void ConverterSetupDialog::loadPreset()
{
    const int row = m_presetList->currentRow();
    if(row < 0) {
        return;
    }
    if(row == 0) {
        applyDefaultPreset();
    }
    else if(static_cast<size_t>(row - 1) < m_presets.size()) {
        applyPreset(m_presets.at(static_cast<size_t>(row - 1)));
    }
}

void ConverterSetupDialog::savePreset()
{
    QString initialName;
    if(m_presetList->currentRow() > 0) {
        initialName = m_presetList->currentItem()->text();
    }

    bool accepted{false};
    const QString name = QInputDialog::getText(this, tr("Save Converter Preset"), tr("Name") + ":"_L1,
                                               QLineEdit::Normal, initialName, &accepted)
                             .trimmed();
    if(!accepted || name.isEmpty()) {
        return;
    }

    StoredConversionPreset stored;
    QString presetId;

    auto existing = std::ranges::find(m_presets, name, &StoredConversionPreset::name);
    if(existing != m_presets.end()) {
        stored   = *existing;
        presetId = existing->preset.id;
    }
    else {
        presetId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    }

    stored.name               = name;
    stored.preset             = job().preset;
    stored.preset.id          = presetId;
    stored.preset.name        = name;
    stored.showReport         = m_showReport->isChecked();
    stored.showOutputFiles    = m_showOutputFiles->isChecked();
    stored.writeCueSheet      = writeCueSheet();
    stored.embedCueSheet      = embedCueSheet();
    stored.transferReplayGain = transferReplayGain();
    stored.actions            = conversionActions();

    if(existing != m_presets.end()) {
        *existing = std::move(stored);
    }
    else {
        m_presets.push_back(std::move(stored));
    }

    savePresets();
    populatePresets();

    for(int row{1}; row < m_presetList->count(); ++row) {
        if(m_presetList->item(row)->text() == name) {
            m_presetList->setCurrentRow(row);
            break;
        }
    }
}

void ConverterSetupDialog::removePreset()
{
    const int row = m_presetList->currentRow();
    if(row <= 0 || static_cast<size_t>(row - 1) >= m_presets.size()) {
        return;
    }

    m_presets.erase(m_presets.begin() + (row - 1));
    savePresets();
    populatePresets();
}

void ConverterSetupDialog::importPresets()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Import Converter Presets"), {},
                                                      tr("fooyin Converter Presets (*.fycp)"), nullptr,
                                                      QFileDialog::DontResolveSymlinks);
    if(path.isEmpty()) {
        return;
    }

    QFile file{path};
    if(!file.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, tr("Import Converter Presets"), tr("The preset file could not be opened."));
        return;
    }

    auto imported = ConverterSettings::deserialiseConversionPresets(file.readAll());
    if(imported.empty()) {
        QMessageBox::warning(this, tr("Import Converter Presets"), tr("The preset file is invalid or empty."));
        return;
    }

    for(const StoredConversionPreset& stored : imported) {
        if(!m_registry->encoderInfo(stored.preset.encoder.profile.id)) {
            QMessageBox::warning(this, tr("Import Converter Presets"),
                                 tr("Encoder is unavailable for preset: %1").arg(stored.name));
            return;
        }
    }

    QString selectedId;

    for(StoredConversionPreset& stored : imported) {
        if(stored.preset.id.isEmpty()) {
            stored.preset.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        }

        stored.preset.name = stored.name;
        selectedId         = stored.preset.id;

        auto existing = std::ranges::find_if(m_presets, [&stored](const StoredConversionPreset& candidate) {
            return candidate.preset.id == stored.preset.id || candidate.name == stored.name;
        });
        if(existing != m_presets.end()) {
            *existing = std::move(stored);
        }
        else {
            m_presets.push_back(std::move(stored));
        }
    }

    savePresets();
    populatePresets();

    for(int row{1}; row < m_presetList->count(); ++row) {
        if(m_presets.at(row - 1).preset.id == selectedId) {
            m_presetList->setCurrentRow(row);
            break;
        }
    }
}

void ConverterSetupDialog::exportPreset()
{
    const int row = m_presetList->currentRow();
    if(row <= 0 || std::cmp_greater_equal(row - 1, m_presets.size())) {
        return;
    }

    const StoredConversionPreset& preset = m_presets.at(static_cast<size_t>(row - 1));
    const QString suggested              = QDir::home().filePath(preset.name + u".fycp"_s);
    const QString path = QFileDialog::getSaveFileName(this, tr("Export Converter Preset"), suggested,
                                                      tr("fooyin Converter Presets (*.fycp)"), nullptr,
                                                      QFileDialog::DontResolveSymlinks);
    if(path.isEmpty()) {
        return;
    }

    QSaveFile file{path};
    const QByteArray presetData = ConverterSettings::serialiseConversionPresets({preset});
    if(!file.open(QIODevice::WriteOnly) || file.write(presetData) != presetData.size() || !file.commit()) {
        QMessageBox::warning(this, tr("Export Converter Preset"), tr("The preset file could not be written."));
    }
}

void ConverterSetupDialog::applyPreset(const StoredConversionPreset& stored)
{
    const EncoderProfile& profile = stored.preset.encoder.profile;

    int profileRow{-1};
    for(int row{0}; row < m_profiles.size(); ++row) {
        const EncoderProfile& candidate = m_profiles.at(row).info.profile;
        if(candidate.id == profile.id && candidate.name == profile.name && candidate.mode == profile.mode
           && candidate.bitrateKbps == profile.bitrateKbps && candidate.quality == profile.quality
           && candidate.compressionLevel == profile.compressionLevel) {
            profileRow = row;
            break;
        }
    }

    if(profileRow < 0) {
        const auto exact = std::ranges::find_if(
            m_runtimeEncoders, [&profile](const AudioEncoderInfo& info) { return info.id == profile.id; });
        const std::optional<AudioEncoderInfo> runtime
            = exact != m_runtimeEncoders.end() ? std::optional{*exact} : m_registry->encoderInfo(profile.id);
        if(runtime) {
            AudioEncoderInfo info         = *runtime;
            info.name                     = profile.name;
            info.profile.name             = profile.name;
            info.profile.mode             = profile.mode;
            info.profile.bitrateKbps      = profile.bitrateKbps;
            info.profile.quality          = profile.quality;
            info.profile.compressionLevel = profile.compressionLevel;

            if(const QString description = EncoderProfileTableModel::profileDescription(info.profile);
               !description.isEmpty()) {
                info.description = description;
            }

            m_profiles.emplace_back(std::move(info), QString{}, false, false);
            profileRow = static_cast<int>(m_profiles.size()) - 1;
            refreshProfileTable(profileRow);
        }
    }
    else {
        m_profileTable->selectRow(profileRow);
    }

    const auto setComboValue = [](QComboBox* combo, int value) {
        const int index = combo->findData(value);
        if(index >= 0) {
            combo->setCurrentIndex(index);
        }
    };

    m_requestedSampleFormat = stored.preset.encoder.outputSampleFormat;
    m_requestedDitherMode   = stored.preset.encoder.ditherMode;
    setComboValue(m_destinationMode, static_cast<int>(stored.preset.destination.mode));
    setComboValue(m_existingFileMode, static_cast<int>(stored.preset.destination.existingFileMode));
    setComboValue(m_outputStyle, static_cast<int>(stored.preset.destination.outputStyle));
    setComboValue(m_replayGainMode, static_cast<int>(stored.preset.processing.replayGainMode));

    m_folder->setText(stored.preset.destination.fixedFolder);
    m_filenamePattern->setText(stored.preset.destination.filenamePattern);
    m_transferMetadata->setChecked(stored.preset.processing.transferMetadata);
    m_transferReplayGain->setChecked(stored.transferReplayGain);
    m_transferRating->setChecked(stored.preset.processing.transferRating);
    m_transferPlaycount->setChecked(stored.preset.processing.transferPlaycount);
    m_transferPictures->setChecked(stored.preset.processing.transferPictures);
    m_replayGainPreventClipping->setChecked(stored.preset.processing.replayGainPreventClipping);
    m_replayGainPreamp->setValue(stored.preset.processing.replayGainPreampDb);
    m_replayGainWithoutInfoPreamp->setValue(stored.preset.processing.replayGainWithoutInfoPreampDb);
    m_dspChain = stored.preset.processing.dspChain;
    m_preserveDspState->setChecked(stored.preset.processing.preserveDspStateBetweenTracks);
    refreshDspModels();
    m_generatePreview->setChecked(stored.preset.preview.enabled);
    m_previewPercentage->setValue(stored.preset.preview.lengthPercentage);
    m_copyFilesPattern->setText(stored.preset.other.copyFilesPattern);
    m_verifyOutput->setChecked(stored.preset.other.verifyOutput);
    setActions(stored.actions);
    m_showReport->setChecked(stored.showReport);
    m_showOutputFiles->setChecked(stored.showOutputFiles);
    m_writeCueSheet->setChecked(stored.writeCueSheet);
    m_embedCueSheet->setChecked(stored.embedCueSheet);

    updateState();
}

void ConverterSetupDialog::applyDefaultPreset()
{
    const auto& profiles      = std::as_const(m_profiles);
    const auto defaultProfile = ConverterSettings::findDefaultEncoderProfile(
        profiles, [](const EncoderProfileEntry& entry) { return entry.info.id; });
    if(defaultProfile != profiles.cend()) {
        m_profileTable->selectRow(static_cast<int>(std::ranges::distance(profiles.cbegin(), defaultProfile)));
    }
    else {
        m_profileTable->setCurrentIndex({});
    }

    m_requestedSampleFormat = SampleFormat::Unknown;
    m_requestedDitherMode   = DitherMode::Automatic;
    m_destinationMode->setCurrentIndex(m_destinationMode->findData(static_cast<int>(DestinationMode::Ask)));
    m_existingFileMode->setCurrentIndex(m_existingFileMode->findData(static_cast<int>(ExistingFileMode::Ask)));
    m_outputStyle->setCurrentIndex(m_outputStyle->findData(static_cast<int>(OutputStyle::IndividualFiles)));
    m_folder->clear();
    m_filenamePattern->setText(u"%filename%"_s);
    m_transferMetadata->setChecked(true);
    m_transferReplayGain->setChecked(true);
    m_transferRating->setChecked(true);
    m_transferPlaycount->setChecked(false);
    m_transferPictures->setChecked(true);
    m_replayGainMode->setCurrentIndex(m_replayGainMode->findData(static_cast<int>(ConversionReplayGainMode::None)));
    m_replayGainPreventClipping->setChecked(true);
    m_replayGainPreamp->setValue(0.0);
    m_replayGainWithoutInfoPreamp->setValue(0.0);
    m_preserveDspState->setChecked(false);
    m_dspChain.clear();
    refreshDspModels();
    m_generatePreview->setChecked(false);
    m_previewPercentage->setValue(20);
    m_copyFilesPattern->clear();
    setActions({});
    m_verifyOutput->setChecked(false);
    m_showReport->setChecked(true);
    m_showOutputFiles->setChecked(false);
    m_writeCueSheet->setChecked(true);
    m_embedCueSheet->setChecked(false);
    updateState();
}

void ConverterSetupDialog::savePresets() const
{
    ConverterSettings::setConversionPresets(m_presets);
}

void ConverterSetupDialog::browseForFolder()
{
    const QString start  = m_folder->text().isEmpty() ? QDir::homePath() : m_folder->text();
    const QString folder = QFileDialog::getExistingDirectory(this, tr("Choose destination"), start);
    if(!folder.isEmpty()) {
        m_folder->setText(folder);
    }
}

void ConverterSetupDialog::updateSampleFormats()
{
    const QSignalBlocker formatBlocker{m_sampleFormat};
    const QSignalBlocker ditherBlocker{m_dither};

    const AudioEncoderInfo* encoder = selectedEncoder();
    const bool configurable         = encoder && !encoder->capabilities.sampleFormats.empty();

    m_sampleFormat->clear();
    m_sampleFormat->addItem(tr("Automatic"), static_cast<int>(SampleFormat::Unknown));

    const auto addFormat = [&](SampleFormat format, const QString& name) {
        if(configurable
           && std::ranges::find(encoder->capabilities.sampleFormats, format)
                  != encoder->capabilities.sampleFormats.cend()) {
            m_sampleFormat->addItem(name, static_cast<int>(format));
        }
    };

    addFormat(SampleFormat::U8, tr("8-bit integer"));
    addFormat(SampleFormat::S16, tr("16-bit integer"));
    addFormat(SampleFormat::S24In32, tr("24-bit integer"));
    addFormat(SampleFormat::S32, tr("32-bit integer"));
    addFormat(SampleFormat::F32, tr("32-bit floating point"));
    addFormat(SampleFormat::F64, tr("64-bit floating point"));

    m_sampleFormat->setCurrentIndex(std::max(0, m_sampleFormat->findData(static_cast<int>(m_requestedSampleFormat))));
    m_sampleFormatLabel->setEnabled(configurable);
    m_sampleFormat->setEnabled(configurable);

    const auto format    = static_cast<SampleFormat>(m_sampleFormat->currentData().toInt());
    const bool canDither = configurable && format != SampleFormat::F32 && format != SampleFormat::F64;
    m_ditherLabel->setEnabled(canDither);
    m_dither->setEnabled(canDither);
    m_dither->setCurrentIndex(
        m_dither->findData(static_cast<int>(canDither ? m_requestedDitherMode : DitherMode::Automatic)));
}

void ConverterSetupDialog::updateState()
{
    updateSampleFormats();

    const bool fixedFolder = destinationMode() == DestinationMode::FixedFolder;
    m_folder->setEnabled(fixedFolder);
    m_browse->setEnabled(fixedFolder);

    const AudioEncoderInfo* encoder = selectedEncoder();

    const bool individualOutput
        = static_cast<OutputStyle>(m_outputStyle->currentData().toInt()) == OutputStyle::IndividualFiles;
    m_transferReplayGain->setEnabled(individualOutput);
    m_transferRating->setEnabled(individualOutput);
    m_transferPlaycount->setEnabled(individualOutput);

    const bool supportsPictures = encoder && encoder->supportsPictures;
    m_transferPictures->setEnabled(supportsPictures);

    const bool applyReplayGain = static_cast<ConversionReplayGainMode>(m_replayGainMode->currentData().toInt())
                              != ConversionReplayGainMode::None;
    m_replayGainPreventClipping->setEnabled(applyReplayGain);
    m_replayGainPreamp->setEnabled(applyReplayGain);
    m_replayGainWithoutInfoPreamp->setEnabled(applyReplayGain);

    m_previewPercentage->setEnabled(m_generatePreview->isChecked());
    const QString extension = encoder ? encoder->profile.extension.toLower() : QString{};
    m_writeCueSheet->setEnabled(!individualOutput && encoder);
    m_embedCueSheet->setEnabled(!individualOutput && extension == "flac"_L1);
    m_editProfile->setEnabled(encoder);
    m_profileTable->addRowAction()->setEnabled(!m_runtimeEncoders.empty());

    const int profileRow       = m_profileTable->currentIndex().row();
    const bool validProfileRow = profileRow >= 0 && std::cmp_less(profileRow, m_profiles.size());
    const bool selectedBuiltIn = validProfileRow && m_profiles.at(profileRow).builtIn;
    const bool canResetBuiltIn = selectedBuiltIn && m_profiles.at(profileRow).persisted;
    m_profileTable->removeRowAction()->setText(selectedBuiltIn ? tr("Reset") : tr("Remove"));
    m_profileTable->removeRowAction()->setEnabled(validProfileRow && (!selectedBuiltIn || canResetBuiltIn));

    const bool validDestination = !fixedFolder || !m_folder->text().trimmed().isEmpty();
    m_convert->setEnabled(encoder && validDestination && !m_filenamePattern->text().trimmed().isEmpty()
                          && !m_tracks.empty());

    updatePreview();
    updateOverview();
}

void ConverterSetupDialog::updatePreview()
{
    m_preview->clear();

    const AudioEncoderInfo* encoder = selectedEncoder();
    if(!encoder) {
        return;
    }

    ConversionPathResolver::Request request;
    request.tracks                       = m_tracks;
    request.extension                    = encoder->profile.extension;
    request.destination.mode             = destinationMode();
    request.destination.fixedFolder      = m_folder->text().trimmed();
    request.destination.filenamePattern  = m_filenamePattern->text().trimmed();
    request.destination.existingFileMode = ExistingFileMode::Overwrite;
    request.destination.outputStyle      = static_cast<OutputStyle>(m_outputStyle->currentData().toInt());
    request.askFolder                    = QDir::homePath();

    const auto paths   = ConversionPathResolver::resolve(request);
    const size_t count = std::min<size_t>(paths.size(), 20);
    for(size_t i{0}; i < count; ++i) {
        const ConversionPathResult& path = paths.at(i);
        if(path.outputPath.isEmpty()) {
            m_preview->addItem(path.error);
            continue;
        }

        QString destinationFolder;
        switch(request.destination.mode) {
            case DestinationMode::Ask:
                destinationFolder = request.askFolder;
                break;
            case DestinationMode::SourceFolder:
                destinationFolder = QFileInfo{path.track.filepath()}.absolutePath();
                break;
            case DestinationMode::FixedFolder:
                destinationFolder = request.destination.fixedFolder;
                break;
        }

        const QString relativePath = QDir{destinationFolder}.relativeFilePath(path.outputPath);
        m_preview->addItem(QDir::toNativeSeparators(relativePath));
    }
}

void ConverterSetupDialog::updateOverview()
{
    const AudioEncoderInfo* encoder = selectedEncoder();

    m_outputSummary->setText(
        encoder ? encoder->name + (encoder->description.isEmpty() ? QString{} : u", "_s + encoder->description)
                : tr("No encoder available"));

    QStringList destinationParts;

    switch(destinationMode()) {
        case DestinationMode::Ask:
            destinationParts.push_back(tr("Ask when conversion starts"));
            break;
        case DestinationMode::SourceFolder:
            destinationParts.push_back(tr("Source track folder"));
            break;
        case DestinationMode::FixedFolder: {
            const QString folder = m_folder->text().trimmed();
            destinationParts.push_back(folder.isEmpty() ? tr("No folder specified") : folder);
            break;
        }
    }
    switch(static_cast<OutputStyle>(m_outputStyle->currentData().toInt())) {
        case OutputStyle::IndividualFiles:
            break;
        case OutputStyle::MultiTrackFiles:
            destinationParts.push_back(tr("group tracks by output name"));
            break;
        case OutputStyle::MergeTracks:
            destinationParts.push_back(tr("merge tracks"));
            break;
    }
    const QString filenamePattern = m_filenamePattern->text().trimmed();
    if(m_writeCueSheet->isEnabled() && m_writeCueSheet->isChecked()) {
        destinationParts.push_back(tr("write CUE file"));
    }
    if(m_embedCueSheet->isEnabled() && m_embedCueSheet->isChecked()) {
        destinationParts.push_back(tr("embed CUE sheet"));
    }
    destinationParts.push_back(filenamePattern.isEmpty() ? tr("No name format") : filenamePattern);

    m_destinationSummary->setText(destinationParts.join(u", "_s));

    QStringList processing;

    if(m_transferMetadata->isChecked()) {
        processing.push_back(tr("metadata"));
    }
    if(transferReplayGain() && m_transferReplayGain->isEnabled()) {
        processing.push_back(tr("ReplayGain tags"));
    }
    if(m_transferRating->isChecked() && m_transferRating->isEnabled()) {
        processing.push_back(tr("rating"));
    }
    if(m_transferPlaycount->isChecked() && m_transferPlaycount->isEnabled()) {
        processing.push_back(tr("play count"));
    }
    if(m_transferPictures->isChecked() && m_transferPictures->isEnabled()) {
        processing.push_back(tr("attached pictures"));
    }

    switch(static_cast<ConversionReplayGainMode>(m_replayGainMode->currentData().toInt())) {
        case ConversionReplayGainMode::Track:
            processing.push_back(tr("ReplayGain (track)"));
            break;
        case ConversionReplayGainMode::Album:
            processing.push_back(tr("ReplayGain (album)"));
            break;
        case ConversionReplayGainMode::None:
            break;
    }

    if(!m_dspChain.empty()) {
        processing.push_back(tr("%Ln DSP(s)", nullptr, static_cast<int>(m_dspChain.size())));
        if(m_preserveDspState->isChecked()) {
            processing.push_back(tr("continuous DSP"));
        }
    }

    m_processingSummary->setText(processing.isEmpty() ? tr("None") : processing.join(u", "_s));

    for(auto* summary : {m_outputSummary, m_destinationSummary, m_processingSummary}) {
        summary->setToolTip(summary->text());
    }

    QStringList other;
    QStringList details;
    if(m_generatePreview->isChecked()) {
        const auto preview = tr("%1% previews").arg(m_previewPercentage->value());
        other.push_back(preview);
        details.push_back(preview);
    }
    if(m_showReport->isChecked()) {
        other.push_back(tr("Status report"));
        details.push_back(m_showReport->text());
    }
    if(m_showOutputFiles->isChecked()) {
        other.push_back(tr("Show files"));
        details.push_back(m_showOutputFiles->text());
    }
    if(const auto pattern = m_copyFilesPattern->text().trimmed(); !pattern.isEmpty()) {
        other.push_back(tr("Copy matching files"));
        details.push_back(tr("Copy matching files") + ": "_L1 + pattern);
    }
    if(m_verifyOutput->isChecked()) {
        other.push_back(tr("Verify"));
        details.push_back(m_verifyOutput->text());
    }

    for(const auto& row : m_actionRows) {
        if(row.enabled->isChecked()) {
            other.push_back(row.name);
            QStringList choices;
            for(const auto& combo : row.options | std::views::values) {
                choices.push_back(combo->currentText());
            }
            details.push_back(choices.empty() ? row.name : row.name + ": "_L1 + choices.join(u", "_s));
        }
    }

    m_otherSummary->setText(other.isEmpty() ? tr("None") : other.join(u", "_s));
    m_otherSummary->setToolTip(details.join(u'\n'));
}

const AudioEncoderInfo* ConverterSetupDialog::selectedEncoder() const
{
    const int row = m_profileTable->currentIndex().row();
    return row >= 0 && std::cmp_less(row, m_profiles.size()) ? &m_profiles.at(row).info : nullptr;
}

DestinationMode ConverterSetupDialog::destinationMode() const
{
    return static_cast<DestinationMode>(m_destinationMode->currentData().toInt());
}
} // namespace Fooyin

#include "moc_convertersetupdialog.cpp"
