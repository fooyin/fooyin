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

#include "filterconfigwidget.h"

#include "coverflowconfigwidget.h"
#include "expansionconfigwidget.h"
#include "filtercolumneditordialog.h"
#include "filterconstants.h"
#include "widgets/browsingconfigwidget.h"

#include <gui/guiutils.h>
#include <gui/trackselectioncontroller.h>
#include <gui/widgets/backgroundconfigwidget.h>
#include <gui/widgets/colourbutton.h>
#include <gui/widgets/hintlabel.h>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Fooyin::Filters {
struct FilterConfigDialog::LibraryControls
{
    QRadioButton* columnsMode{new QRadioButton(tr("Columns"))};
    QRadioButton* coverFlowMode{new QRadioButton(tr("Cover flow"))};
    QRadioButton* artworkBottomMode{new QRadioButton(tr("Artwork (bottom labels)"))};
    QRadioButton* artworkRightMode{new QRadioButton(tr("Artwork (right labels)"))};
    QRadioButton* artworkOverlayMode{new QRadioButton(tr("Artwork (overlay labels)"))};
    QRadioButton* artworkNoLabelsMode{new QRadioButton(tr("Artwork (no labels)"))};
    QCheckBox* showSummary{new QCheckBox(tr("Show summary item"))};
    QCheckBox* overrideRowHeight{new QCheckBox(tr("Override row height") + u":"_s)};
    QSpinBox* rowHeight{new QSpinBox()};

    void updateConfig(FilterWidget::ConfigData& result) const
    {
        result.showSummary = showSummary->isChecked();
        result.rowHeight   = overrideRowHeight->isChecked() ? rowHeight->value() : 0;
    }

    void setConfig(const FilterWidget::ConfigData& config) const
    {
        if(config.viewMode == ExpandedTreeView::ViewMode::Tree) {
            columnsMode->setChecked(true);
        }
        else if(config.viewMode == ExpandedTreeView::ViewMode::CoverFlow) {
            coverFlowMode->setChecked(true);
        }
        else if(config.captionDisplay == ExpandedTreeView::CaptionDisplay::Right) {
            artworkRightMode->setChecked(true);
        }
        else if(config.captionDisplay == ExpandedTreeView::CaptionDisplay::Overlay) {
            artworkOverlayMode->setChecked(true);
        }
        else if(config.captionDisplay == ExpandedTreeView::CaptionDisplay::None) {
            artworkNoLabelsMode->setChecked(true);
        }
        else {
            artworkBottomMode->setChecked(true);
        }
        showSummary->setChecked(config.showSummary);
        overrideRowHeight->setChecked(config.rowHeight > 0);
        rowHeight->setValue(config.rowHeight > 0 ? config.rowHeight : 1);
        rowHeight->setEnabled(overrideRowHeight->isChecked());
    }
};

struct FilterConfigDialog::MarginControls
{
    QCheckBox* enabled{new QCheckBox()};
    QSpinBox* left{new QSpinBox()};
    QSpinBox* top{new QSpinBox()};
    QSpinBox* right{new QSpinBox()};
    QSpinBox* bottom{new QSpinBox()};

    QWidget* createGroup(const QString& title, const QString& label)
    {
        auto* group  = new QGroupBox(title);
        auto* layout = new QGridLayout(group);
        enabled->setText(label);
        layout->addWidget(enabled, 0, 0, 1, 5);
        layout->addWidget(new QLabel(tr("Left") + u":"_s, group), 1, 0);
        layout->addWidget(left, 1, 1);
        layout->addWidget(new QLabel(tr("Right") + u":"_s, group), 1, 2);
        layout->addWidget(right, 1, 3);
        layout->addWidget(new QLabel(tr("Top") + u":"_s, group), 2, 0);
        layout->addWidget(top, 2, 1);
        layout->addWidget(new QLabel(tr("Bottom") + u":"_s, group), 2, 2);
        layout->addWidget(bottom, 2, 3);
        layout->setColumnStretch(4, 1);
        layout->setRowStretch(3, 1);
        for(auto* margin : {left, top, right, bottom}) {
            margin->setRange(0, 999);
            margin->setSuffix(u" px"_s);
        }
        return group;
    }

    void setAvailable(bool available)
    {
        enabled->setEnabled(available);
        for(auto* margin : {left, top, right, bottom}) {
            margin->setEnabled(available && enabled->isChecked());
        }
    }

    [[nodiscard]] QMargins margins() const
    {
        return {left->value(), top->value(), right->value(), bottom->value()};
    }

    void setMargins(bool custom, const QMargins& margins) const
    {
        enabled->setChecked(custom);
        left->setValue(margins.left());
        top->setValue(margins.top());
        right->setValue(margins.right());
        bottom->setValue(margins.bottom());
    }
};

struct FilterConfigDialog::GridControls
{
    QCheckBox* overlayCaptionsOnInteraction{new QCheckBox(tr("Show overlay labels on hover or selection"))};
    QCheckBox* alternatingRows{new QCheckBox(tr("Alternating row colours"))};
    QCheckBox* autoFitArtwork{new QCheckBox(tr("Fit artwork to available width"))};
    QComboBox* artworkScaling{new QComboBox()};
    QSpinBox* iconHorizontalGap{new QSpinBox()};
    QSpinBox* iconVerticalGap{new QSpinBox()};
    MarginControls gridMargins;
    QCheckBox* highlightHoveredCaptions{new QCheckBox()};
    QCheckBox* highlightSelectedCaptions{new QCheckBox()};
    MarginControls artworkMargins;

    QWidget* createGridMarginsGroup()
    {
        gridMargins.enabled->setToolTip(tr("Set the space around the entire artwork grid."));
        return gridMargins.createGroup(tr("Grid margins"), tr("Custom grid margins"));
    }

    QWidget* createArtworkMarginsGroup()
    {
        return artworkMargins.createGroup(tr("Artwork margins"), tr("Custom margins"));
    }

    void updateConfig(FilterWidget::ConfigData& result) const
    {
        result.overlayCaptionsOnInteraction = overlayCaptionsOnInteraction->isChecked();
        result.alternatingRows              = alternatingRows->isChecked();
        result.autoFitArtwork               = autoFitArtwork->isChecked();
        result.artworkScaling               = artworkScalingFromInt(artworkScaling->currentData().toInt());
        result.iconHorizontalGap            = iconHorizontalGap->value();
        result.iconVerticalGap              = iconVerticalGap->value();
        result.overrideGridMargins          = gridMargins.enabled->isChecked();
        result.gridMargins                  = gridMargins.margins();
        result.highlightHoveredCaptions     = highlightHoveredCaptions->isChecked();
        result.highlightSelectedCaptions    = highlightSelectedCaptions->isChecked();
        result.overrideArtworkMargins       = artworkMargins.enabled->isChecked();
        result.artworkMargins               = artworkMargins.margins();
    }

    void setConfig(const FilterWidget::ConfigData& config) const
    {
        overlayCaptionsOnInteraction->setChecked(config.overlayCaptionsOnInteraction);
        alternatingRows->setChecked(config.alternatingRows);
        autoFitArtwork->setChecked(config.autoFitArtwork);
        artworkScaling->setCurrentIndex(artworkScaling->findData(static_cast<int>(config.artworkScaling)));
        iconHorizontalGap->setValue(config.iconHorizontalGap);
        iconVerticalGap->setValue(config.iconVerticalGap);
        gridMargins.setMargins(config.overrideGridMargins, config.gridMargins);
        highlightHoveredCaptions->setChecked(config.highlightHoveredCaptions);
        highlightSelectedCaptions->setChecked(config.highlightSelectedCaptions);
        artworkMargins.setMargins(config.overrideArtworkMargins, config.artworkMargins);
    }
};

FilterConfigDialog::FilterConfigDialog(FilterWidget* filterWidget, FilterColumnRegistry* columnRegistry,
                                       QWidget* parent)
    : WidgetConfigDialog{filterWidget, {}, parent}
    , m_filterWidget{filterWidget}
    , m_expansionConfig{nullptr}
    , m_coverFlowConfig{nullptr}
    , m_columnRegistry{columnRegistry}
    , m_source{new QComboBox(this)}
    , m_middleClick{new QComboBox(this)}
    , m_doubleClick{new QComboBox(this)}
    , m_expansionMiddleClick{nullptr}
    , m_expansionDoubleClick{nullptr}
    , m_playbackOnSend{new QCheckBox(this)}
    , m_playlistEnabled{new QCheckBox(this)}
    , m_autoSwitch{new QCheckBox(this)}
    , m_preservePlaybackPlaylist{new QCheckBox(this)}
    , m_playlistName{new QLineEdit(this)}
    , m_restoreState{new QCheckBox(tr("Restore state on startup"), this)}
    , m_captionPosition{nullptr}
    , m_coverType{new QComboBox(this)}
    , m_coverSource{new QComboBox(this)}
    , m_showHeader{new QCheckBox(tr("Show header"), this)}
    , m_showScrollbar{new QCheckBox(tr("Show scrollbar"), this)}
    , m_iconWidth{new QSpinBox(this)}
    , m_iconHeight{new QSpinBox(this)}
    , m_artworkCornerRadius{new QSpinBox(this)}
    , m_artworkFrames{new QGroupBox(tr("Highlighting"), this)}
    , m_artworkHoverFrame{new QCheckBox(this)}
    , m_artworkHoverFrameWidth{new QSpinBox(this)}
    , m_artworkHoverFrameColour{new ColourButton(tr("Custom colour"), true, this)}
    , m_artworkSelectionFrame{new QCheckBox(this)}
    , m_artworkSelectionFrameWidth{new QSpinBox(this)}
    , m_artworkSelectionFrameColour{new ColourButton(tr("Custom colour"), true, this)}
    , m_background{nullptr}
    , m_manageColumns{new QPushButton(tr("Manage columns…"), this)}
{
    m_coverType->addItem(tr("Front cover"), static_cast<int>(Track::Cover::Front));
    m_coverType->addItem(tr("Back cover"), static_cast<int>(Track::Cover::Back));
    m_coverType->addItem(tr("Artist"), static_cast<int>(Track::Cover::Artist));

    m_coverSource->addItem(tr("Default"), -1);
    m_coverSource->addItem(tr("Embedded covers"), static_cast<int>(ArtworkSourcePreference::PreferEmbedded));
    m_coverSource->addItem(tr("Directory covers"), static_cast<int>(ArtworkSourcePreference::PreferDirectory));

    m_iconWidth->setSuffix(u" px"_s);
    m_iconHeight->setSuffix(u" px"_s);
    m_iconWidth->setMaximum(2048);
    m_iconHeight->setMaximum(2048);
    m_iconWidth->setSingleStep(20);
    m_iconHeight->setSingleStep(20);
    m_artworkCornerRadius->setRange(0, 100);
    m_artworkCornerRadius->setSingleStep(5);
    m_artworkCornerRadius->setSuffix(u" %"_s);
    m_artworkCornerRadius->setSpecialValueText(tr("Square"));

    auto* tabs = new QTabWidget(this);

    switch(filterWidget->widgetType()) {
        case FilterWidgetType::LibraryFilter:
            setWindowTitle(tr("Filter Settings"));
            setupLibraryFilter(tabs);
            break;
        case FilterWidgetType::AlbumGrid:
            setWindowTitle(tr("Album Grid Settings"));
            setupAlbumGrid(tabs);
            break;
        case FilterWidgetType::CoverFlow:
            setWindowTitle(tr("Cover Flow Settings"));
            setupCoverFlow(tabs);
            break;
    }

    auto* mainLayout{contentLayout()};
    mainLayout->addWidget(tabs, 0, 0);
    mainLayout->setColumnStretch(0, 1);
    mainLayout->setRowStretch(0, 1);

    setupConnections();
    loadCurrentConfig();
}

FilterConfigDialog::~FilterConfigDialog() = default;

void FilterConfigDialog::setupLibraryFilter(QTabWidget* tabs)
{
    m_library = std::make_unique<LibraryControls>();
    m_grid    = std::make_unique<GridControls>();

    auto [general, actions, results] = createGeneralTab(tabs);
    general->addWidget(actions, 1, 0);
    general->addWidget(results, 2, 0);

    auto* appearanceTab = new QWidget(tabs);
    tabs->addTab(appearanceTab, tr("Display"));

    auto* displayModeGroup = new QButtonGroup(this);
    for(auto* button : {m_library->columnsMode, m_library->coverFlowMode, m_library->artworkBottomMode,
                        m_library->artworkRightMode, m_library->artworkOverlayMode, m_library->artworkNoLabelsMode}) {
        displayModeGroup->addButton(button);
    }

    QObject::connect(displayModeGroup, &QButtonGroup::buttonToggled, this, &FilterConfigDialog::updateArtworkControls);

    auto* overlayOptions = new QHBoxLayout();
    overlayOptions->addSpacing(20);
    overlayOptions->addWidget(m_grid->overlayCaptionsOnInteraction);

    auto* viewMode          = new QGroupBox(tr("View mode"), appearanceTab);
    auto* displayModeLayout = new QVBoxLayout(viewMode);
    displayModeLayout->addWidget(m_library->columnsMode);
    displayModeLayout->addWidget(m_library->artworkBottomMode);
    displayModeLayout->addWidget(m_library->artworkRightMode);
    displayModeLayout->addWidget(m_library->artworkOverlayMode);
    displayModeLayout->addWidget(m_library->artworkNoLabelsMode);
    displayModeLayout->addLayout(overlayOptions);
    displayModeLayout->addWidget(m_library->coverFlowMode);
    displayModeLayout->addStretch();

    auto* appearanceLayout = new QGridLayout(appearanceTab);
    appearanceLayout->addWidget(viewMode, 0, 0);
    appearanceLayout->addWidget(createDisplayOptions(), 1, 0);
    appearanceLayout->setRowStretch(2, 1);

    auto* artworkTab = new QWidget(tabs);
    tabs->addTab(artworkTab, tr("Artwork"));

    auto* layout = new QGridLayout(artworkTab);

    auto* spacingLayout = new QVBoxLayout();
    spacingLayout->addWidget(createGapsGroup());
    spacingLayout->addWidget(m_grid->createArtworkMarginsGroup());
    spacingLayout->addWidget(m_grid->createGridMarginsGroup());

    layout->addWidget(createImageGroup(), 0, 0);
    layout->addLayout(spacingLayout, 0, 1);
    layout->addWidget(createHighlightingGroup(), 1, 0, 1, 2);
    layout->setColumnStretch(0, 1);
    layout->setColumnStretch(1, 1);
    layout->setRowStretch(2, 1);

    tabs->addTab(createBackgroundTab(Qt::Vertical), tr("Background"));
    addExpansionTab(tabs);

    m_coverFlowConfig = new CoverFlowConfigWidget(this);
    tabs->addTab(m_coverFlowConfig, tr("Cover flow"));
}

void FilterConfigDialog::setupAlbumGrid(QTabWidget* tabs)
{
    m_grid = std::make_unique<GridControls>();

    auto [general, actions, results] = createGeneralTab(tabs);
    general->addWidget(createDisplayOptions(), 0, 1);
    general->addWidget(actions, 1, 0, 1, 2);
    general->addWidget(results, 2, 0, 1, 2);
    general->setColumnStretch(0, 1);
    general->setColumnStretch(1, 1);

    auto* artworkTab = new QWidget(tabs);
    tabs->addTab(artworkTab, tr("Appearance"));
    auto* layout = new QGridLayout(artworkTab);

    auto* sizeGroup = new QGroupBox(tr("Artwork size"), artworkTab);
    auto* sizing    = new QVBoxLayout(sizeGroup);
    sizing->addLayout(createSizeLayout());
    sizing->addStretch();

    layout->addWidget(createImageGroup(), 0, 0);
    layout->addWidget(sizeGroup, 0, 1);
    layout->addWidget(createCaptionsGroup(), 1, 0);
    layout->addWidget(createGapsGroup(), 1, 1);
    layout->addWidget(m_grid->createArtworkMarginsGroup(), 2, 0);
    layout->addWidget(m_grid->createGridMarginsGroup(), 2, 1);
    layout->setColumnStretch(0, 1);
    layout->setColumnStretch(1, 1);
    layout->setRowStretch(3, 1);

    tabs->addTab(createBackgroundTab(Qt::Horizontal), tr("Background && Highlighting"));
    addExpansionTab(tabs);
}

void FilterConfigDialog::setupCoverFlow(QTabWidget* tabs)
{
    auto* scrollingGroup = new QGroupBox(tr("Scrolling"), this);
    auto* scrolling      = new QGridLayout(scrollingGroup);
    scrolling->setColumnStretch(2, 1);

    auto [general, actions, results] = createGeneralTab(tabs);
    general->addWidget(actions, 0, 1);
    general->addWidget(createDisplayOptions(), 1, 0);
    general->addWidget(scrollingGroup, 1, 1);
    general->addWidget(results, 2, 0, 1, 2);
    general->setColumnStretch(0, 1);
    general->setColumnStretch(1, 1);

    auto* artworkTab    = new QWidget(tabs);
    auto* appearanceTab = new QWidget(tabs);

    tabs->addTab(artworkTab, tr("Layout"));
    tabs->addTab(appearanceTab, tr("Appearance"));
    tabs->addTab(createBackgroundTab(Qt::Horizontal), tr("Background && Highlighting"));

    auto* layoutPage     = new QVBoxLayout(artworkTab);
    auto* appearancePage = new QVBoxLayout(appearanceTab);

    const auto controls = [](QVBoxLayout* page) {
        auto* panel   = new QWidget(page->parentWidget());
        auto* columns = new QHBoxLayout(panel);
        columns->setContentsMargins({});
        page->addWidget(panel);
        return columns;
    };

    auto* arrangement = controls(layoutPage);
    auto* appearance  = controls(appearancePage);
    m_coverFlowConfig = new CoverFlowConfigWidget(artworkTab, {.arrangement = arrangement,
                                                               .appearance  = appearance,
                                                               .scrolling   = scrolling,
                                                               .width       = m_iconWidth,
                                                               .height      = m_iconHeight,
                                                               .type        = m_coverType,
                                                               .source      = m_coverSource,
                                                               .radius      = m_artworkCornerRadius});

    const int height = std::max(arrangement->sizeHint().height(), appearance->sizeHint().height());
    arrangement->parentWidget()->setMinimumHeight(height);
    appearance->parentWidget()->setMinimumHeight(height);
    layoutPage->addWidget(m_coverFlowConfig, 1);
    QObject::connect(tabs, &QTabWidget::currentChanged, this, [this, tabs, layoutPage, appearancePage](int) {
        for(auto* page : {layoutPage, appearancePage}) {
            if(tabs->currentWidget() == page->parentWidget() && page->indexOf(m_coverFlowConfig) < 0) {
                page->addWidget(m_coverFlowConfig, 1);
                m_coverFlowConfig->show();
            }
        }
    });
}

FilterConfigDialog::GeneralTab FilterConfigDialog::createGeneralTab(QTabWidget* tabs)
{
    auto* generalTab = new QWidget(tabs);
    tabs->addTab(generalTab, tr("General"));

    if(m_filterWidget->supportsExpansion()) {
        m_expansionDoubleClick = new QComboBox(generalTab);
        m_expansionMiddleClick = new QComboBox(generalTab);
    }

    for(auto* box : {m_doubleClick, m_middleClick, m_expansionDoubleClick, m_expansionMiddleClick}) {
        if(!box) {
            continue;
        }
        if(box == m_expansionDoubleClick || box == m_expansionMiddleClick) {
            box->addItem(tr("Use filter action"), -1);
        }
        TrackSelectionController::addAction(box, tr("None"), TrackAction::None);
        TrackSelectionController::addAction(box, tr("Play now"), TrackAction::Play);
        TrackSelectionController::addStandardActions(box);
        BrowsingActionConfigWidget::addResultsActions(box);
    }

    auto* clickBehaviour = new BrowsingActionConfigWidget({.doubleClick         = m_doubleClick,
                                                           .middleClick         = m_middleClick,
                                                           .startPlayback       = m_playbackOnSend,
                                                           .resultsEnabled      = m_playlistEnabled,
                                                           .resultsShow         = m_autoSwitch,
                                                           .expandedDoubleClick = m_expansionDoubleClick,
                                                           .expandedMiddleClick = m_expansionMiddleClick},
                                                          generalTab);
    auto* selectionPlaylist
        = new ResultsPlaylistConfigWidget(m_playlistEnabled, m_autoSwitch, m_preservePlaybackPlaylist, m_playlistName,
                                          {.doubleClick         = m_doubleClick,
                                           .middleClick         = m_middleClick,
                                           .startPlayback       = m_playbackOnSend,
                                           .resultsEnabled      = m_playlistEnabled,
                                           .expandedDoubleClick = m_expansionDoubleClick,
                                           .expandedMiddleClick = m_expansionMiddleClick},
                                          generalTab);

    const auto updateSourceMode = [this, selectionPlaylist, clickBehaviour]() {
        const bool playlistSource = m_source->currentData().toInt() == static_cast<int>(FilterSource::CurrentPlaylist);
        selectionPlaylist->setEnabled(!playlistSource);
        clickBehaviour->setResultsAvailable(!playlistSource);

        if(playlistSource) {
            for(auto* combo : {m_doubleClick, m_middleClick, m_expansionDoubleClick, m_expansionMiddleClick}) {
                if(!combo) {
                    continue;
                }
                const auto action = static_cast<TrackAction>(combo->currentData().toInt());
                if(action == TrackAction::PlayResultsPlaylist || action == TrackAction::ReplaceResultsPlaylist) {
                    TrackSelectionController::setCurrentAction(combo, static_cast<int>(TrackAction::Play));
                }
            }
        }
    };
    QObject::connect(m_source, &QComboBox::currentIndexChanged, selectionPlaylist, updateSourceMode);
    updateSourceMode();

    auto* playlistSourceHint
        = new HintLabel(tr("Current playlist mode uses the displayed playlist as its source and selects the matching "
                           "tracks in that playlist."),
                        this);

    auto* generalGroup       = new QGroupBox(tr("General"), generalTab);
    auto* generalGroupLayout = new QGridLayout(generalGroup);

    m_source->addItem(tr("Library"), static_cast<int>(FilterSource::Library));
    m_source->addItem(tr("Current playlist"), static_cast<int>(FilterSource::CurrentPlaylist));

    int row{0};
    generalGroupLayout->addWidget(new QLabel(tr("Source") + u":"_s, this), row, 0);
    generalGroupLayout->addWidget(m_source, row++, 1);
    generalGroupLayout->addWidget(playlistSourceHint, row++, 0, 1, 3);
    generalGroupLayout->addWidget(m_restoreState, row++, 0, 1, 3);
    generalGroupLayout->addWidget(m_manageColumns, row++, 0, 1, 3);
    generalGroupLayout->setColumnStretch(2, 1);

    auto* generalLayout = new QGridLayout(generalTab);
    generalLayout->addWidget(generalGroup, 0, 0);
    generalLayout->setRowStretch(3, 1);
    return {.layout = generalLayout, .actions = clickBehaviour, .results = selectionPlaylist};
}

void FilterConfigDialog::addExpansionTab(QTabWidget* tabs)
{
    m_expansionConfig = new ExpansionConfigWidget(m_filterWidget, tabs);
    tabs->addTab(m_expansionConfig, tr("Expansion"));
}

QWidget* FilterConfigDialog::createBackgroundTab(Qt::Orientation orientation)
{
    auto* tab    = new QWidget(this);
    auto* layout = new QVBoxLayout(tab);

    m_background = new BackgroundConfigWidget(orientation, tab);
    layout->addWidget(m_background);

    if(!m_library) {
        m_background->layout()->setContentsMargins({});
        layout->addWidget(createHighlightingGroup());
    }
    layout->addStretch();
    return tab;
}

QWidget* FilterConfigDialog::createDisplayOptions()
{
    auto* displayOptions       = new QGroupBox(tr("Display options"), this);
    auto* displayOptionsLayout = new QGridLayout(displayOptions);

    int row{0};

    if(m_library) {
        displayOptionsLayout->addWidget(m_library->showSummary, row++, 0, 1, 3);
    }
    displayOptionsLayout->addWidget(m_showHeader, row++, 0, 1, 3);
    displayOptionsLayout->addWidget(m_showScrollbar, row++, 0, 1, 3);
    if(m_grid) {
        displayOptionsLayout->addWidget(m_grid->alternatingRows, row++, 0, 1, 3);
    }
    if(m_library) {
        displayOptionsLayout->addWidget(m_library->overrideRowHeight, row, 0, 1, 2);
        displayOptionsLayout->addWidget(m_library->rowHeight, row++, 2);
    }
    displayOptionsLayout->setColumnStretch(3, 1);
    displayOptionsLayout->setRowStretch(row, 1);

    return displayOptions;
}

QWidget* FilterConfigDialog::createHighlightingGroup()
{
    auto* framesLayout = new QGridLayout(m_artworkFrames);
    framesLayout->setHorizontalSpacing(16);

    if(m_grid) {
        m_grid->highlightHoveredCaptions->setToolTip(tr("Apply hover highlighting to captions in artwork views"));
        m_grid->highlightSelectedCaptions->setToolTip(
            tr("Apply selection colours to caption backgrounds and text in artwork views"));

        framesLayout->addWidget(new QLabel(tr("Captions"), m_artworkFrames), 0, 1, Qt::AlignHCenter);
        framesLayout->addWidget(m_grid->highlightHoveredCaptions, 1, 1, Qt::AlignHCenter);
        framesLayout->addWidget(m_grid->highlightSelectedCaptions, 2, 1, Qt::AlignHCenter);
    }

    framesLayout->addWidget(new QLabel(tr("Frame"), m_artworkFrames), 0, 2, Qt::AlignHCenter);
    framesLayout->addWidget(new QLabel(tr("Width"), m_artworkFrames), 0, 3, Qt::AlignHCenter);
    framesLayout->addWidget(new QLabel(tr("Colour"), m_artworkFrames), 0, 4, Qt::AlignLeft);
    framesLayout->addWidget(new QLabel(tr("Hover"), m_artworkFrames), 1, 0, Qt::AlignHCenter);
    framesLayout->addWidget(m_artworkHoverFrame, 1, 2, Qt::AlignHCenter);
    framesLayout->addWidget(m_artworkHoverFrameWidth, 1, 3);
    framesLayout->addWidget(m_artworkHoverFrameColour, 1, 4);
    framesLayout->addWidget(new QLabel(tr("Selection"), m_artworkFrames), 2, 0, Qt::AlignHCenter);
    framesLayout->addWidget(m_artworkSelectionFrame, 2, 2, Qt::AlignHCenter);
    framesLayout->addWidget(m_artworkSelectionFrameWidth, 2, 3);
    framesLayout->addWidget(m_artworkSelectionFrameColour, 2, 4);
    framesLayout->setColumnStretch(4, 1);

    for(auto* width : {m_artworkHoverFrameWidth, m_artworkSelectionFrameWidth}) {
        width->setRange(1, 20);
        width->setSuffix(u" px"_s);
    }
    for(auto* colour : {m_artworkHoverFrameColour, m_artworkSelectionFrameColour}) {
        colour->setToolTip(tr("Use a custom frame colour instead of the theme’s highlight colour."));
    }

    return m_artworkFrames;
}

QWidget* FilterConfigDialog::createGapsGroup()
{
    m_grid->iconHorizontalGap->setRange(-1, 256);
    m_grid->iconHorizontalGap->setSpecialValueText(tr("Auto"));
    m_grid->iconHorizontalGap->setSuffix(u" px"_s);
    m_grid->iconVerticalGap->setRange(0, 256);
    m_grid->iconVerticalGap->setSuffix(u" px"_s);

    auto* gapsGroup  = new QGroupBox(tr("Gaps"), this);
    auto* gapsLayout = new QGridLayout(gapsGroup);

    int row{0};
    gapsLayout->addWidget(new QLabel(tr("Horizontal") + u":"_s, gapsGroup), row, 0);
    gapsLayout->addWidget(m_grid->iconHorizontalGap, row++, 1);
    gapsLayout->addWidget(new QLabel(tr("Vertical") + u":"_s, gapsGroup), row, 0);
    gapsLayout->addWidget(m_grid->iconVerticalGap, row++, 1);
    gapsLayout->setColumnStretch(2, 1);
    gapsLayout->setRowStretch(row, 1);

    return gapsGroup;
}

QWidget* FilterConfigDialog::createCaptionsGroup()
{
    auto* captions       = new QGroupBox(tr("Captions"), this);
    auto* captionLayout  = new QVBoxLayout(captions);
    auto* positionLayout = new QHBoxLayout();
    m_captionPosition    = new QComboBox(captions);

    using Caption = ExpandedTreeView::CaptionDisplay;

    m_captionPosition->addItem(tr("Below artwork"), static_cast<int>(Caption::Bottom));
    m_captionPosition->addItem(tr("Right of artwork"), static_cast<int>(Caption::Right));
    m_captionPosition->addItem(tr("Overlay"), static_cast<int>(Caption::Overlay));
    m_captionPosition->addItem(tr("None"), static_cast<int>(Caption::None));

    positionLayout->addWidget(new QLabel(tr("Position") + u":"_s, captions));
    positionLayout->addWidget(m_captionPosition, 1);

    captionLayout->addLayout(positionLayout);
    captionLayout->addWidget(m_grid->overlayCaptionsOnInteraction);
    captionLayout->addStretch();

    return captions;
}

QVBoxLayout* FilterConfigDialog::createSizeLayout()
{
    auto* sizeLayout = new QGridLayout();
    int row{0};
    sizeLayout->addWidget(new QLabel(tr("Width") + u":"_s, this), row, 0);
    sizeLayout->addWidget(m_iconWidth, row, 1);
    sizeLayout->addWidget(new QLabel(tr("Height") + u":"_s, this), row, 2);
    sizeLayout->addWidget(m_iconHeight, row++, 3);
    sizeLayout->setColumnStretch(4, 1);

    auto* iconSizeHint = new HintLabel(tr("Use <b>Ctrl+Scroll</b> in the widget to resize artwork. "
                                          "When fitting to the available width, it changes the number of columns."),
                                       this);

    m_grid->autoFitArtwork->setToolTip(tr("Resize artwork to fill the available width.\n"
                                          "Ctrl+Scroll changes the number of columns."));

    auto* sizing = new QVBoxLayout();
    sizing->addWidget(m_grid->autoFitArtwork);
    sizing->addLayout(sizeLayout);
    sizing->addWidget(iconSizeHint);
    return sizing;
}

QWidget* FilterConfigDialog::createImageGroup()
{
    auto* artworkGroup = new QGroupBox(tr("Image"), this);

    m_grid->artworkScaling->addItem(tr("Fit"), static_cast<int>(ArtworkScaling::Fit));
    m_grid->artworkScaling->addItem(tr("Fill (crop)"), static_cast<int>(ArtworkScaling::Fill));
    m_grid->artworkScaling->addItem(tr("Stretch"), static_cast<int>(ArtworkScaling::Stretch));
    m_grid->artworkScaling->setToolTip(
        tr("Fit shows the whole image and preserves its aspect ratio.\n"
           "Fill crops the image to fill the artwork area and preserves its aspect ratio.\n"
           "Stretch fills the artwork area by changing the image’s aspect ratio."));

    auto* artworkLayout = new QGridLayout(artworkGroup);

    int row{0};
    artworkLayout->addWidget(new QLabel(tr("Artwork type") + u":"_s, artworkGroup), row, 0);
    artworkLayout->addWidget(m_coverType, row++, 1, 1, 3);
    artworkLayout->addWidget(new QLabel(tr("Artwork source") + u":"_s, artworkGroup), row, 0);
    artworkLayout->addWidget(m_coverSource, row++, 1, 1, 3);
    artworkLayout->addWidget(new QLabel(tr("Artwork scaling") + u":"_s, artworkGroup), row, 0);
    artworkLayout->addWidget(m_grid->artworkScaling, row++, 1, 1, 3);
    artworkLayout->addWidget(new QLabel(tr("Corner radius") + u":"_s, artworkGroup), row, 0);
    artworkLayout->addWidget(m_artworkCornerRadius, row++, 1);

    if(m_library) {
        artworkLayout->addWidget(Gui::createSectionHeader(tr("Size"), artworkGroup), row++, 0, 1, 5);
        artworkLayout->addLayout(createSizeLayout(), row++, 0, 1, 5);
    }

    artworkLayout->setColumnStretch(4, 1);
    artworkLayout->setRowStretch(row, 1);

    return artworkGroup;
}

FilterWidget::ConfigData FilterConfigDialog::config() const
{
    const int coverSource = m_coverSource->currentData().toInt();

    auto result{m_loadedConfig};

    result.doubleClickAction        = m_doubleClick->currentData().toInt();
    result.middleClickAction        = m_middleClick->currentData().toInt();
    result.sendPlayback             = m_playbackOnSend->isChecked();
    result.source                   = static_cast<FilterSource>(m_source->currentData().toInt());
    result.playlistEnabled          = m_playlistEnabled->isChecked();
    result.autoSwitch               = m_autoSwitch->isChecked();
    result.preservePlaybackPlaylist = m_preservePlaybackPlaylist->isChecked();
    result.playlistName             = m_playlistName->text();
    result.restoreState             = m_restoreState->isChecked();
    result.viewMode                 = viewMode();

    if(m_library) {
        m_library->updateConfig(result);
    }
    if(m_grid) {
        result.captionDisplay = captionDisplay();
        m_grid->updateConfig(result);
    }

    result.coverType = static_cast<Track::Cover>(m_coverType->currentData().toInt());
    result.coverSource
        = coverSource < 0 ? std::nullopt : std::optional{static_cast<ArtworkSourcePreference>(coverSource)};
    result.showHeader          = m_showHeader->isChecked();
    result.showScrollbar       = m_showScrollbar->isChecked();
    result.iconSize            = {m_iconWidth->value(), m_iconHeight->value()};
    result.artworkCornerRadius = m_artworkCornerRadius->value();
    result.artworkHoverFrame
        = {.enabled = m_artworkHoverFrame->isChecked(),
           .width   = m_artworkHoverFrameWidth->value(),
           .colour  = m_artworkHoverFrameColour->isChecked() ? m_artworkHoverFrameColour->colour() : QColor{}};
    result.artworkSelectionFrame
        = {.enabled = m_artworkSelectionFrame->isChecked(),
           .width   = m_artworkSelectionFrameWidth->value(),
           .colour  = m_artworkSelectionFrameColour->isChecked() ? m_artworkSelectionFrameColour->colour() : QColor{}};

    if(m_coverFlowConfig) {
        result.coverFlow = m_coverFlowConfig->settings();
    }
    result.background = m_background->config();

    if(m_expansionConfig) {
        result.expansionDoubleClickAction = m_expansionDoubleClick->currentData().toInt();
        result.expansionMiddleClickAction = m_expansionMiddleClick->currentData().toInt();
        m_expansionConfig->updateConfig(result);
    }

    return result;
}

void FilterConfigDialog::setConfig(const FilterWidget::ConfigData& config)
{
    m_loadedConfig = config;
    TrackSelectionController::setCurrentAction(m_doubleClick, config.doubleClickAction);
    TrackSelectionController::setCurrentAction(m_middleClick, config.middleClickAction);

    m_playbackOnSend->setChecked(config.sendPlayback);
    m_source->setCurrentIndex(m_source->findData(static_cast<int>(config.source)));
    m_playlistEnabled->setChecked(config.playlistEnabled);
    m_autoSwitch->setChecked(config.autoSwitch);
    m_preservePlaybackPlaylist->setChecked(config.preservePlaybackPlaylist);
    m_playlistName->setText(config.playlistName);
    m_restoreState->setChecked(config.restoreState);

    if(m_library) {
        m_library->setConfig(config);
    }
    if(m_grid) {
        m_grid->setConfig(config);
    }
    if(m_captionPosition) {
        m_captionPosition->setCurrentIndex(m_captionPosition->findData(static_cast<int>(config.captionDisplay)));
    }

    m_coverType->setCurrentIndex(m_coverType->findData(static_cast<int>(config.coverType)));
    m_coverSource->setCurrentIndex(
        m_coverSource->findData(config.coverSource ? static_cast<int>(*config.coverSource) : -1));
    m_showHeader->setChecked(config.showHeader);
    m_showScrollbar->setChecked(config.showScrollbar);
    m_iconWidth->setValue(config.iconSize.width());
    m_iconHeight->setValue(config.iconSize.height());
    m_artworkCornerRadius->setValue(config.artworkCornerRadius);
    m_artworkHoverFrame->setChecked(config.artworkHoverFrame.enabled);
    m_artworkHoverFrameWidth->setValue(config.artworkHoverFrame.width);
    m_artworkHoverFrameWidth->setEnabled(config.artworkHoverFrame.enabled);
    m_artworkHoverFrameColour->setChecked(config.artworkHoverFrame.colour.isValid());
    m_artworkHoverFrameColour->setColour(config.artworkHoverFrame.colour.isValid()
                                             ? config.artworkHoverFrame.colour
                                             : palette().color(QPalette::Highlight));
    m_artworkHoverFrameColour->setEnabled(config.artworkHoverFrame.enabled);
    m_artworkSelectionFrame->setChecked(config.artworkSelectionFrame.enabled);
    m_artworkSelectionFrameWidth->setValue(config.artworkSelectionFrame.width);
    m_artworkSelectionFrameWidth->setEnabled(config.artworkSelectionFrame.enabled);
    m_artworkSelectionFrameColour->setChecked(config.artworkSelectionFrame.colour.isValid());
    m_artworkSelectionFrameColour->setColour(config.artworkSelectionFrame.colour.isValid()
                                                 ? config.artworkSelectionFrame.colour
                                                 : palette().color(QPalette::Highlight));
    m_artworkSelectionFrameColour->setEnabled(config.artworkSelectionFrame.enabled);

    if(m_coverFlowConfig) {
        m_coverFlowConfig->setSettings(config.coverFlow);
        m_coverFlowConfig->setArtworkSettings(config.iconSize, config.artworkCornerRadius);
        m_coverFlowConfig->setArtworkFrames(config.artworkHoverFrame, config.artworkSelectionFrame);
    }

    m_background->setConfig(config.background);

    if(m_expansionConfig) {
        TrackSelectionController::setCurrentAction(m_expansionDoubleClick, config.expansionDoubleClickAction);
        TrackSelectionController::setCurrentAction(m_expansionMiddleClick, config.expansionMiddleClickAction);
        m_expansionDoubleClick->setEnabled(config.expandGroups);
        m_expansionMiddleClick->setEnabled(config.expandGroups);
        m_expansionConfig->setConfig(config);
    }

    updateArtworkControls();
}

void FilterConfigDialog::mergeExternalConfig(const FilterWidget::ConfigData& previous,
                                             const FilterWidget::ConfigData& current)
{
    mergeExternalFields(
        previous, current, &FilterWidget::ConfigData::doubleClickAction, &FilterWidget::ConfigData::middleClickAction,
        &FilterWidget::ConfigData::expansionDoubleClickAction, &FilterWidget::ConfigData::expansionMiddleClickAction,
        &FilterWidget::ConfigData::sendPlayback, &FilterWidget::ConfigData::source,
        &FilterWidget::ConfigData::playlistEnabled, &FilterWidget::ConfigData::autoSwitch,
        &FilterWidget::ConfigData::preservePlaybackPlaylist, &FilterWidget::ConfigData::playlistName,
        &FilterWidget::ConfigData::restoreState, &FilterWidget::ConfigData::viewMode,
        &FilterWidget::ConfigData::captionDisplay, &FilterWidget::ConfigData::coverType,
        &FilterWidget::ConfigData::coverSource, &FilterWidget::ConfigData::showSummary,
        &FilterWidget::ConfigData::showHeader, &FilterWidget::ConfigData::showScrollbar,
        &FilterWidget::ConfigData::alternatingRows, &FilterWidget::ConfigData::rowHeight,
        &FilterWidget::ConfigData::iconSize, &FilterWidget::ConfigData::iconHorizontalGap,
        &FilterWidget::ConfigData::autoFitArtwork, &FilterWidget::ConfigData::artworkScaling,
        &FilterWidget::ConfigData::iconVerticalGap, &FilterWidget::ConfigData::overrideGridMargins,
        &FilterWidget::ConfigData::gridMargins, &FilterWidget::ConfigData::artworkCornerRadius,
        &FilterWidget::ConfigData::artworkHoverFrame, &FilterWidget::ConfigData::artworkSelectionFrame,
        &FilterWidget::ConfigData::highlightHoveredCaptions, &FilterWidget::ConfigData::highlightSelectedCaptions,
        &FilterWidget::ConfigData::overrideArtworkMargins, &FilterWidget::ConfigData::artworkMargins,
        &FilterWidget::ConfigData::coverFlow, &FilterWidget::ConfigData::expandGroups,
        &FilterWidget::ConfigData::expansionPosition, &FilterWidget::ConfigData::expansionAnimated,
        &FilterWidget::ConfigData::expansionAnimationDuration, &FilterWidget::ConfigData::expansionAlternatingRows,
        &FilterWidget::ConfigData::expansionMatchGridMargins, &FilterWidget::ConfigData::expandedArtwork,
        &FilterWidget::ConfigData::expansionMinimumRows, &FilterWidget::ConfigData::expansionMaximumColumns,
        &FilterWidget::ConfigData::expansionArtworkOnLeft, &FilterWidget::ConfigData::expansionStretchColumns,
        &FilterWidget::ConfigData::expansionMinimumColumnWidth, &FilterWidget::ConfigData::expansionArtworkSize,
        &FilterWidget::ConfigData::expansionShowCloseButton, &FilterWidget::ConfigData::expansionArtworkReflection,
        &FilterWidget::ConfigData::expansionArtworkReflectionHeight,
        &FilterWidget::ConfigData::expansionArtworkReflectionOpacity,
        &FilterWidget::ConfigData::expansionArtworkReflectionGap,
        &FilterWidget::ConfigData::expansionArtworkAutoMargins, &FilterWidget::ConfigData::expansionArtworkMargins,
        &FilterWidget::ConfigData::expansionScripts, &FilterWidget::ConfigData::background,
        &FilterWidget::ConfigData::expansionBackground, &FilterWidget::ConfigData::expansionBackgroundBrush,
        &FilterWidget::ConfigData::expansionPlayingRowFont, &FilterWidget::ConfigData::expansionPlayingRowBrush,
        &FilterWidget::ConfigData::overlayCaptionsOnInteraction);
}

ExpandedTreeView::ViewMode FilterConfigDialog::viewMode() const
{
    if(!m_library) {
        return m_filterWidget->defaultViewMode();
    }
    return m_library->columnsMode->isChecked()   ? ExpandedTreeView::ViewMode::Tree
         : m_library->coverFlowMode->isChecked() ? ExpandedTreeView::ViewMode::CoverFlow
                                                 : ExpandedTreeView::ViewMode::Icon;
}
ExpandedTreeView::CaptionDisplay FilterConfigDialog::captionDisplay() const
{
    using Caption = ExpandedTreeView::CaptionDisplay;

    if(m_captionPosition) {
        return static_cast<Caption>(m_captionPosition->currentData().toInt());
    }
    if(!m_library) {
        return Caption::Bottom;
    }
    return m_library->artworkRightMode->isChecked()    ? Caption::Right
         : m_library->artworkOverlayMode->isChecked()  ? Caption::Overlay
         : m_library->artworkNoLabelsMode->isChecked() ? Caption::None
                                                       : Caption::Bottom;
}

void FilterConfigDialog::updateArtworkControls()
{
    using Caption = ExpandedTreeView::CaptionDisplay;

    const auto viewMode  = this->viewMode();
    const bool coverFlow = viewMode == ExpandedTreeView::ViewMode::CoverFlow;
    const bool iconMode  = viewMode == ExpandedTreeView::ViewMode::Icon;
    const auto captions  = captionDisplay();
    const bool contextualOverlay
        = m_grid && captions == Caption::None && m_grid->overlayCaptionsOnInteraction->isChecked();
    const bool gridArtwork  = iconMode && captions != Caption::Right;
    const bool manualSizing = coverFlow ? !m_coverFlowConfig->settings().autoFitArtwork
                                        : !gridArtwork || !m_grid->autoFitArtwork->isChecked();
    const int minIconSize   = Constants::minimumIconSize(viewMode, contextualOverlay ? Caption::Overlay : captions);

    m_iconWidth->setMinimum(minIconSize);
    m_iconHeight->setMinimum(minIconSize);
    m_iconWidth->setMaximum(Constants::maximumIconSize(viewMode));
    m_iconHeight->setMaximum(Constants::maximumIconSize(viewMode));

    m_iconWidth->setEnabled(manualSizing);
    m_iconHeight->setEnabled(manualSizing);
    m_artworkFrames->setEnabled(viewMode != ExpandedTreeView::ViewMode::Tree);

    if(!m_grid) {
        return;
    }

    m_grid->autoFitArtwork->setEnabled(gridArtwork);
    m_grid->iconHorizontalGap->setEnabled(gridArtwork);
    m_grid->iconVerticalGap->setEnabled(gridArtwork);
    m_grid->artworkScaling->setEnabled(iconMode);

    const bool hasCaptions = iconMode && (captions != Caption::None || contextualOverlay);
    m_grid->highlightHoveredCaptions->setEnabled(hasCaptions);
    m_grid->highlightSelectedCaptions->setEnabled(hasCaptions);
    m_grid->overlayCaptionsOnInteraction->setEnabled(iconMode && captions == Caption::None);
    m_grid->gridMargins.setAvailable(iconMode);
    m_grid->artworkMargins.setAvailable(!coverFlow);
}

void FilterConfigDialog::setupConnections()
{
    if(m_captionPosition) {
        QObject::connect(m_captionPosition, &QComboBox::currentIndexChanged, this,
                         &FilterConfigDialog::updateArtworkControls);
    }
    if(m_library) {
        QObject::connect(m_library->overrideRowHeight, &QCheckBox::toggled, m_library->rowHeight, &QWidget::setEnabled);
    }
    if(m_grid) {
        QObject::connect(m_grid->overlayCaptionsOnInteraction, &QCheckBox::toggled, this,
                         &FilterConfigDialog::updateArtworkControls);
        QObject::connect(m_grid->autoFitArtwork, &QCheckBox::toggled, this, &FilterConfigDialog::updateArtworkControls);
        QObject::connect(m_grid->gridMargins.enabled, &QCheckBox::toggled, this,
                         &FilterConfigDialog::updateArtworkControls);
        QObject::connect(m_grid->artworkMargins.enabled, &QCheckBox::toggled, this,
                         &FilterConfigDialog::updateArtworkControls);
    }

    if(m_coverFlowConfig) {
        QObject::connect(m_coverFlowConfig, &CoverFlowConfigWidget::settingsChanged, this,
                         &FilterConfigDialog::updateArtworkControls);
        const auto updateCoverFlowArtwork = [this]() {
            m_coverFlowConfig->setArtworkSettings({m_iconWidth->value(), m_iconHeight->value()},
                                                  m_artworkCornerRadius->value());
        };
        for(const auto* editor : {m_iconWidth, m_iconHeight, m_artworkCornerRadius}) {
            QObject::connect(editor, &QSpinBox::valueChanged, this, updateCoverFlowArtwork);
        }

        const auto updateArtworkFrames = [this]() {
            const auto current{config()};
            m_coverFlowConfig->setArtworkFrames(current.artworkHoverFrame, current.artworkSelectionFrame);
        };
        for(const auto* enabled : {m_artworkHoverFrame, m_artworkSelectionFrame}) {
            QObject::connect(enabled, &QCheckBox::toggled, this, updateArtworkFrames);
        }
        for(const auto* width : {m_artworkHoverFrameWidth, m_artworkSelectionFrameWidth}) {
            QObject::connect(width, &QSpinBox::valueChanged, this, updateArtworkFrames);
        }
        for(const auto* colour : {m_artworkHoverFrameColour, m_artworkSelectionFrameColour}) {
            QObject::connect(colour, &ColourButton::colourUpdated, this, updateArtworkFrames);
            QObject::connect(colour, &ColourButton::toggled, this, updateArtworkFrames);
        }
    }

    QObject::connect(m_artworkHoverFrame, &QCheckBox::toggled, m_artworkHoverFrameWidth, &QWidget::setEnabled);
    QObject::connect(m_artworkHoverFrame, &QCheckBox::toggled, m_artworkHoverFrameColour, &QWidget::setEnabled);
    QObject::connect(m_artworkSelectionFrame, &QCheckBox::toggled, m_artworkSelectionFrameWidth, &QWidget::setEnabled);
    QObject::connect(m_artworkSelectionFrame, &QCheckBox::toggled, m_artworkSelectionFrameColour, &QWidget::setEnabled);

    QObject::connect(m_manageColumns, &QPushButton::clicked, this, [this]() {
        auto* dialog = new FilterColumnEditorDialog(m_columnRegistry, this);
        dialog->open();
    });

    if(m_expansionConfig) {
        QObject::connect(m_expansionConfig, &ExpansionConfigWidget::expansionEnabledChanged, m_expansionDoubleClick,
                         &QWidget::setEnabled);
        QObject::connect(m_expansionConfig, &ExpansionConfigWidget::expansionEnabledChanged, m_expansionMiddleClick,
                         &QWidget::setEnabled);
    }

    QObject::connect(m_filterWidget, &FilterWidget::configChanged, this, &FilterConfigDialog::syncCurrentConfig);
    QObject::connect(m_filterWidget, &FilterWidget::expansionLayoutChanged, this,
                     &FilterConfigDialog::syncCurrentConfig);
}

} // namespace Fooyin::Filters
