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

#include "expansionconfigwidget.h"

#include "expansion/filterexpansionwidget.h"
#include "trackgenerator.h"

#include <gui/guiutils.h>
#include <gui/widgets/backgroundconfigwidget.h>
#include <gui/widgets/brushsourcebutton.h>
#include <gui/widgets/fontbutton.h>
#include <gui/widgets/hintlabel.h>
#include <gui/widgets/scriptlineedit.h>

#include <QCheckBox>
#include <QComboBox>
#include <QEvent>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimerEvent>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Fooyin::Filters {
ExpansionConfigWidget::ExpansionConfigWidget(FilterWidget* filterWidget, QWidget* parent)
    : QWidget{parent}
    , m_filterWidget{filterWidget}
    , m_headerScript{new ScriptTextEdit(this)}
    , m_trackScript{new ScriptTextEdit(this)}
    , m_footerScript{new ScriptTextEdit(this)}
    , m_groupByScript{new ScriptTextEdit(this)}
    , m_subheaderScript{new ScriptTextEdit(this)}
    , m_preview{new FilterExpansionWidget(nullptr, nullptr, nullptr, this)}
    , m_previewTracks{std::make_shared<const TrackList>(TrackGenerator::generateTracks({.albumCount = 1}))}
    , m_previewSubscription{nullptr}
    , m_previewGeneration{0}
    , m_expansionBackground{new BackgroundConfigWidget(Qt::Horizontal, this)}
    , m_expansionBackgroundColour{new BrushSourceButton(tr("Background") + u":"_s, true, this, true)}
    , m_expansionPlayingRowFont{new FontButton(tr("Font") + u":"_s, true, this)}
    , m_expansionPlayingRowBrush{new BrushSourceButton(tr("Background") + u":"_s, true, this, true)}
    , m_expandGroups{new QCheckBox(tr("Expand selected group"), this)}
    , m_expansionPosition{new QComboBox(this)}
    , m_expansionAnimated{new QCheckBox(tr("Enable animations"), this)}
    , m_expansionAnimationDuration{new QSpinBox(this)}
    , m_expansionAlternatingRows{new QCheckBox(tr("Alternating row colours"), this)}
    , m_expansionMatchGridMargins{new QCheckBox(tr("Match grid margins"), this)}
    , m_expandedArtwork{new QCheckBox(tr("Show artwork in expanded groups"), this)}
    , m_expansionCloseButton{new QCheckBox(tr("Show close button"), this)}
    , m_expansionArtworkReflection{new QCheckBox(tr("Show artwork reflection"), this)}
    , m_expansionArtworkReflectionHeight{new QSpinBox(this)}
    , m_expansionArtworkReflectionOpacity{new QSpinBox(this)}
    , m_expansionArtworkReflectionGap{new QSpinBox(this)}
    , m_expansionArtworkAutoMargins{new QCheckBox(tr("Remove margins when artwork fills the height"), this)}
    , m_expansionArtworkLeftMargin{new QSpinBox(this)}
    , m_expansionArtworkTopMargin{new QSpinBox(this)}
    , m_expansionArtworkRightMargin{new QSpinBox(this)}
    , m_expansionArtworkBottomMargin{new QSpinBox(this)}
    , m_expansionArtworkPosition{new QComboBox(this)}
    , m_expansionArtworkSize{new QSpinBox(this)}
    , m_expansionMinimumRows{new QSpinBox(this)}
    , m_expansionMaximumColumns{new QSpinBox(this)}
    , m_expansionColumnSizing{new QComboBox(this)}
    , m_expansionMinimumColumnWidth{new QSpinBox(this)}
{
    m_expansionPlayingRowBrush->setSwatchOnly(true);
    m_expansionBackground->setOptions({});
    m_expansionBackgroundColour->setSwatchOnly(true);

    auto* expansionTabs  = new QTabWidget(this);
    auto* generalPage    = new QWidget(expansionTabs);
    auto* artworkPage    = new QWidget(expansionTabs);
    auto* appearancePage = new QWidget(expansionTabs);
    auto* scriptsPage    = new QWidget(expansionTabs);

    auto* colourGroup  = new QGroupBox(tr("Colour"), this);
    auto* colourLayout = new QHBoxLayout(colourGroup);
    colourLayout->addWidget(m_expansionBackgroundColour, 1);
    colourLayout->addStretch(2);

    auto* backgroundPage   = new QWidget(expansionTabs);
    auto* backgroundLayout = new QGridLayout(backgroundPage);
    backgroundLayout->addWidget(colourGroup, 0, 0);
    backgroundLayout->addWidget(m_expansionBackground, 1, 0);
    backgroundLayout->setRowStretch(1, 1);

    expansionTabs->addTab(generalPage, tr("General"));
    expansionTabs->addTab(artworkPage, tr("Artwork"));
    expansionTabs->addTab(appearancePage, tr("Appearance"));
    expansionTabs->addTab(scriptsPage, tr("Scripts"));
    expansionTabs->addTab(backgroundPage, tr("Background"));

    auto* scriptEditors = new QTabWidget(scriptsPage);
    auto* scriptLayout  = new QVBoxLayout(scriptsPage);
    scriptLayout->addWidget(scriptEditors, 1);

    m_groupByScript->setPlaceholderText(tr("Use display script when empty"));
    m_subheaderScript->setPlaceholderText(tr("Leave empty to disable subheaders"));

    auto* subheaderTab    = new QWidget(scriptEditors);
    auto* subheaderLayout = new QGridLayout(subheaderTab);

    int row{0};
    subheaderLayout->addWidget(new QLabel(tr("Grouping script") + u":"_s, subheaderTab), row, 0);
    subheaderLayout->addWidget(new QLabel(tr("Display script") + u":"_s, subheaderTab), row++, 1);
    subheaderLayout->addWidget(m_groupByScript, row, 0);
    subheaderLayout->addWidget(m_subheaderScript, row, 1);
    subheaderLayout->setColumnStretch(0, 1);
    subheaderLayout->setColumnStretch(1, 1);
    subheaderLayout->setRowStretch(row, 1);

    scriptEditors->addTab(m_headerScript, tr("Header"));
    scriptEditors->addTab(subheaderTab, tr("Subheader"));
    scriptEditors->addTab(m_trackScript, tr("Track"));
    scriptEditors->addTab(m_footerScript, tr("Footer"));

    m_footerScript->setPlaceholderText(tr("Leave empty to hide the footer"));

    const auto artwork = TrackGenerator::generateArtwork();
    m_preview->setPreviewArtwork(artwork, m_expandedArtwork->isChecked());
    QObject::connect(m_expandedArtwork, &QCheckBox::toggled, m_preview,
                     [this, artwork](bool show) { m_preview->setPreviewArtwork(artwork, show); });

    m_preview->setPreviewMode();

    auto* syntaxHint = new HintLabel(tr("Use <b>&lt;left&gt;</b> and <b>&lt;right&gt;</b> for alignment, "
                                        "and <b>&lt;hr/&gt;</b> for rules."),
                                     scriptsPage);
    syntaxHint->setWordWrap(true);
    auto* columnsHint = new HintLabel(
        tr("Use <b>%filter_columns%</b> for all column values, <b>%filter_column_count%</b> for their count, "
           "or <b>$filter_column(1)</b> for an individual column in displayed order."),
        scriptsPage);
    columnsHint->setWordWrap(true);

    scriptLayout->addWidget(syntaxHint);
    scriptLayout->addWidget(columnsHint);

    m_expansionArtworkPosition->addItem(tr("Left"), true);
    m_expansionArtworkPosition->addItem(tr("Right"), false);

    m_expansionArtworkSize->setRange(50, 200);
    m_expansionArtworkSize->setSingleStep(10);
    m_expansionArtworkSize->setValue(100);
    m_expansionArtworkSize->setSuffix(u" %"_s);
    m_expansionArtworkSize->setToolTip(
        tr("Artwork shrinks to leave room for track text and is hidden when space is too limited."));

    m_expansionArtworkAutoMargins->setToolTip(
        tr("Use the configured margins only when the track content is taller than the artwork."));

    m_expansionMatchGridMargins->setToolTip(
        tr("Align the expanded panel’s left and right edges with the artwork grid."));

    for(auto* margin : {m_expansionArtworkLeftMargin, m_expansionArtworkTopMargin, m_expansionArtworkRightMargin,
                        m_expansionArtworkBottomMargin}) {
        margin->setRange(0, 999);
        margin->setValue(10);
        margin->setSuffix(u" px"_s);
    }

    m_expansionArtworkReflection->setToolTip(tr("Hidden when there isn’t enough space below the artwork"));
    m_expansionArtworkReflectionHeight->setRange(1, 100);
    m_expansionArtworkReflectionHeight->setSuffix(u" %"_s);
    m_expansionArtworkReflectionHeight->setToolTip(tr("Reflection height as a percentage of the artwork height"));
    m_expansionArtworkReflectionOpacity->setRange(0, 100);
    m_expansionArtworkReflectionOpacity->setSuffix(u" %"_s);
    m_expansionArtworkReflectionOpacity->setToolTip(tr("Opacity at the top of the reflection, fading to transparent"));
    m_expansionArtworkReflectionGap->setRange(0, 100);
    m_expansionArtworkReflectionGap->setSuffix(u" px"_s);
    m_expansionArtworkReflectionGap->setToolTip(tr("Space between the artwork and its reflection"));

    auto* artworkSizeLabel = new QLabel(tr("Artwork size") + u":"_s, artworkPage);
    artworkSizeLabel->setBuddy(m_expansionArtworkSize);

    const auto addGroup = [](QGridLayout* page, const QString& title, int column) {
        auto* group = new QGroupBox(title, page->parentWidget());
        page->addWidget(group, 0, column);
        page->setColumnStretch(column, 1);
        return new QGridLayout(group);
    };

    auto* artworkLayout = new QGridLayout(artworkPage);
    artworkLayout->setContentsMargins({});

    auto* display = addGroup(artworkLayout, tr("Display"), 0);
    row           = 0;
    display->addWidget(m_expandedArtwork, row++, 0, 1, -1);
    display->addWidget(new QLabel(tr("Artwork position") + u":"_s, artworkPage), row, 0);
    display->addWidget(m_expansionArtworkPosition, row++, 1);
    display->addWidget(artworkSizeLabel, row, 0);
    display->addWidget(m_expansionArtworkSize, row++, 1);
    display->setRowStretch(row, 1);

    auto* margins = addGroup(artworkLayout, tr("Margins"), 1);
    row           = 0;
    margins->addWidget(new QLabel(tr("Left") + u":"_s, artworkPage), row, 0);
    margins->addWidget(m_expansionArtworkLeftMargin, row, 1);
    margins->addWidget(new QLabel(tr("Right") + u":"_s, artworkPage), row, 2);
    margins->addWidget(m_expansionArtworkRightMargin, row++, 3);
    margins->addWidget(new QLabel(tr("Top") + u":"_s, artworkPage), row, 0);
    margins->addWidget(m_expansionArtworkTopMargin, row, 1);
    margins->addWidget(new QLabel(tr("Bottom") + u":"_s, artworkPage), row, 2);
    margins->addWidget(m_expansionArtworkBottomMargin, row++, 3);
    margins->addWidget(m_expansionArtworkAutoMargins, row++, 0, 1, -1);
    margins->setColumnStretch(1, 1);
    margins->setColumnStretch(3, 1);
    margins->setRowStretch(row, 1);

    auto* reflection = addGroup(artworkLayout, tr("Reflection"), 2);
    row              = 0;
    reflection->addWidget(m_expansionArtworkReflection, row++, 0, 1, -1);
    reflection->addWidget(new QLabel(tr("Height") + u":"_s, artworkPage), row, 0);
    reflection->addWidget(m_expansionArtworkReflectionHeight, row++, 1);
    reflection->addWidget(new QLabel(tr("Opacity") + u":"_s, artworkPage), row, 0);
    reflection->addWidget(m_expansionArtworkReflectionOpacity, row++, 1);
    reflection->addWidget(new QLabel(tr("Gap below artwork") + u":"_s, artworkPage), row, 0);
    reflection->addWidget(m_expansionArtworkReflectionGap, row++, 1);
    reflection->setRowStretch(row, 1);

    auto* appearanceLayout = new QGridLayout(appearancePage);
    appearanceLayout->setContentsMargins({});

    auto* animation = addGroup(appearanceLayout, tr("Animation"), 0);
    row             = 0;
    animation->addWidget(m_expansionAnimated, row++, 0, 1, -1);
    animation->addWidget(new QLabel(tr("Duration") + u":"_s, appearancePage), row, 0);
    animation->addWidget(m_expansionAnimationDuration, row++, 1);
    animation->setColumnStretch(1, 1);
    animation->setRowStretch(row, 1);

    auto* trackRows = addGroup(appearanceLayout, tr("Track rows"), 1);
    row             = 0;
    trackRows->addWidget(m_expansionAlternatingRows, row++, 0, 1, -1);
    trackRows->setRowStretch(row, 1);

    auto* playingTrack = addGroup(appearanceLayout, tr("Playing track"), 2);
    row                = 0;
    playingTrack->addWidget(m_expansionPlayingRowBrush, row++, 0, 1, -1);
    playingTrack->addWidget(m_expansionPlayingRowFont, row++, 0, 1, -1);
    playingTrack->setRowStretch(row, 1);

    m_expansionMaximumColumns->setRange(0, 999);
    m_expansionMaximumColumns->setSpecialValueText(tr("Unlimited"));
    m_expansionMaximumColumns->setToolTip(tr("Set to 0 for unlimited columns."));

    m_expansionMinimumRows->setRange(1, 999);
    m_expansionMinimumRows->setValue(4);
    m_expansionMinimumRows->setToolTip(tr("The final column may contain fewer rows."));

    m_expansionColumnSizing->addItem(tr("Fit content"), false);
    m_expansionColumnSizing->addItem(tr("Fill available space"), true);

    m_expansionMinimumColumnWidth->setRange(25, 300);
    m_expansionMinimumColumnWidth->setSingleStep(10);
    m_expansionMinimumColumnWidth->setSuffix(u" %"_s);
    m_expansionMinimumColumnWidth->setToolTip(
        tr("The minimum column width is relative to the default width at the current font size.\n"
           "Longer content can exceed this minimum."));

    m_expansionPlayingRowBrush->setToolTip(tr("Use a custom background for the currently playing row."));
    m_expansionPlayingRowFont->setToolTip(tr("Use a custom font for the currently playing row"));

    m_expansionPosition->addItem(tr("Automatic"), static_cast<int>(ExpandedTreeView::ExpansionPosition::Automatic));
    m_expansionPosition->addItem(tr("Above"), static_cast<int>(ExpandedTreeView::ExpansionPosition::Above));
    m_expansionPosition->addItem(tr("Below"), static_cast<int>(ExpandedTreeView::ExpansionPosition::Below));

    m_expansionAnimationDuration->setRange(50, 2000);
    m_expansionAnimationDuration->setSingleStep(50);
    m_expansionAnimationDuration->setSuffix(u" ms"_s);

    auto* generalPageLayout = new QGridLayout(generalPage);
    generalPageLayout->setContentsMargins({});

    auto* expansion = addGroup(generalPageLayout, tr("Expansion"), 0);
    row             = 0;
    expansion->addWidget(m_expandGroups, row++, 0, 1, -1);
    expansion->addWidget(new QLabel(tr("Position") + u":"_s, generalPage), row, 0);
    expansion->addWidget(m_expansionPosition, row++, 1);
    expansion->addWidget(m_expansionCloseButton, row++, 0, 1, -1);
    expansion->addWidget(m_expansionMatchGridMargins, row++, 0, 1, -1);
    expansion->setColumnStretch(1, 1);
    expansion->setRowStretch(row, 1);

    auto* columns = addGroup(generalPageLayout, tr("Columns"), 1);
    row           = 0;
    columns->addWidget(new QLabel(tr("Maximum number of columns") + u":"_s, generalPage), row, 0);
    columns->addWidget(m_expansionMaximumColumns, row++, 1);
    columns->addWidget(new QLabel(tr("Minimum rows per column") + u":"_s, generalPage), row, 0);
    columns->addWidget(m_expansionMinimumRows, row++, 1);
    columns->addWidget(new QLabel(tr("Column sizing") + u":"_s, generalPage), row, 0);
    columns->addWidget(m_expansionColumnSizing, row++, 1);
    columns->addWidget(new QLabel(tr("Minimum column width") + u":"_s, generalPage), row, 0);
    columns->addWidget(m_expansionMinimumColumnWidth, row++, 1);
    columns->setRowStretch(row, 1);

    auto* previewGroup  = new QGroupBox(tr("Preview"), this);
    auto* previewScroll = new QScrollArea(previewGroup);
    previewScroll->setFrameShape(QFrame::NoFrame);
    previewScroll->setWidgetResizable(true);
    previewScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    previewScroll->setMinimumHeight(fontMetrics().height() * 15);
    previewScroll->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    previewScroll->setWidget(m_preview);
    previewScroll->viewport()->setAutoFillBackground(false);
    m_preview->setAutoFillBackground(false);
    m_preview->hide();

    auto* previewGroupLayout = new QVBoxLayout(previewGroup);
    previewGroupLayout->addWidget(previewScroll);

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->addWidget(expansionTabs);
    mainLayout->addWidget(previewGroup, 1);

    setupConnections();
    setConfig(m_filterWidget->currentConfig());
    updatePreview(true);
}

void ExpansionConfigWidget::updateConfig(FilterWidget::ConfigData& config) const
{
    auto expansionBackground{m_expansionBackground->config()};
    expansionBackground.fadeDuration = 0;

    config.expandGroups = m_expandGroups->isChecked();
    config.expansionPosition
        = static_cast<ExpandedTreeView::ExpansionPosition>(m_expansionPosition->currentData().toInt());
    config.expansionAnimated                 = m_expansionAnimated->isChecked();
    config.expansionAnimationDuration        = m_expansionAnimationDuration->value();
    config.expansionAlternatingRows          = m_expansionAlternatingRows->isChecked();
    config.expansionMatchGridMargins         = m_expansionMatchGridMargins->isChecked();
    config.expandedArtwork                   = m_expandedArtwork->isChecked();
    config.expansionMinimumRows              = m_expansionMinimumRows->value();
    config.expansionMaximumColumns           = m_expansionMaximumColumns->value();
    config.expansionStretchColumns           = m_expansionColumnSizing->currentData().toBool();
    config.expansionMinimumColumnWidth       = m_expansionMinimumColumnWidth->value();
    config.expansionArtworkOnLeft            = m_expansionArtworkPosition->currentData().toBool();
    config.expansionArtworkSize              = m_expansionArtworkSize->value();
    config.expansionShowCloseButton          = m_expansionCloseButton->isChecked();
    config.expansionArtworkReflection        = m_expansionArtworkReflection->isChecked();
    config.expansionArtworkReflectionHeight  = m_expansionArtworkReflectionHeight->value();
    config.expansionArtworkReflectionOpacity = m_expansionArtworkReflectionOpacity->value();
    config.expansionArtworkReflectionGap     = m_expansionArtworkReflectionGap->value();
    config.expansionArtworkAutoMargins       = m_expansionArtworkAutoMargins->isChecked();
    config.expansionArtworkMargins = {m_expansionArtworkLeftMargin->value(), m_expansionArtworkTopMargin->value(),
                                      m_expansionArtworkRightMargin->value(), m_expansionArtworkBottomMargin->value()};
    config.expansionScripts        = scripts();
    config.expansionBackground     = std::move(expansionBackground);
    config.expansionBackgroundBrush
        = m_expansionBackgroundColour->isChecked() ? std::optional{m_expansionBackgroundColour->value()} : std::nullopt;
    config.expansionPlayingRowFont
        = m_expansionPlayingRowFont->isChecked() ? m_expansionPlayingRowFont->buttonFont().toString() : QString{};
    config.expansionPlayingRowBrush
        = m_expansionPlayingRowBrush->isChecked() ? std::optional{m_expansionPlayingRowBrush->value()} : std::nullopt;
}

void ExpansionConfigWidget::setConfig(const FilterWidget::ConfigData& config)
{
    m_expansionBackground->setConfig(config.expansionBackground);

    m_expansionBackgroundColour->setChecked(config.expansionBackgroundBrush.has_value());
    const BrushSource defaultBackground{m_preview->defaultBackgroundColour()};
    m_expansionBackgroundColour->setValue(config.expansionBackgroundBrush ? *config.expansionBackgroundBrush
                                                                          : defaultBackground,
                                          m_preview->palette(), m_preview->palette().currentColorGroup());

    m_expansionPlayingRowFont->setChecked(!config.expansionPlayingRowFont.isEmpty());
    if(config.expansionPlayingRowFont.isEmpty()) {
        m_expansionPlayingRowFont->setButtonFont(m_preview->font());
    }
    else {
        m_expansionPlayingRowFont->setButtonFont(config.expansionPlayingRowFont);
    }

    m_expansionPlayingRowBrush->setChecked(config.expansionPlayingRowBrush.has_value());
    const BrushSource defaultPlayingBrush{Gui::defaultPlayingRowColour()};
    m_expansionPlayingRowBrush->setValue(config.expansionPlayingRowBrush ? *config.expansionPlayingRowBrush
                                                                         : defaultPlayingBrush,
                                         m_preview->palette(), m_preview->palette().currentColorGroup());

    m_expandGroups->setChecked(config.expandGroups);
    m_expansionPosition->setCurrentIndex(m_expansionPosition->findData(static_cast<int>(config.expansionPosition)));
    m_expansionAnimated->setChecked(config.expansionAnimated);
    m_expansionAnimationDuration->setValue(config.expansionAnimationDuration);
    m_expansionAlternatingRows->setChecked(config.expansionAlternatingRows);
    m_expansionMatchGridMargins->setChecked(config.expansionMatchGridMargins);
    m_expansionArtworkAutoMargins->setChecked(config.expansionArtworkAutoMargins);
    m_expansionArtworkLeftMargin->setValue(config.expansionArtworkMargins.left());
    m_expansionArtworkTopMargin->setValue(config.expansionArtworkMargins.top());
    m_expansionArtworkRightMargin->setValue(config.expansionArtworkMargins.right());
    m_expansionArtworkBottomMargin->setValue(config.expansionArtworkMargins.bottom());
    m_expansionArtworkReflection->setChecked(config.expansionArtworkReflection);
    m_expansionArtworkReflectionHeight->setValue(config.expansionArtworkReflectionHeight);
    m_expansionArtworkReflectionOpacity->setValue(config.expansionArtworkReflectionOpacity);
    m_expansionArtworkReflectionGap->setValue(config.expansionArtworkReflectionGap);
    m_expansionCloseButton->setChecked(config.expansionShowCloseButton);
    m_preview->setCloseButtonVisible(config.expansionShowCloseButton);
    m_expandedArtwork->setChecked(config.expandedArtwork);
    m_expansionArtworkPosition->setCurrentIndex(config.expansionArtworkOnLeft ? 0 : 1);
    m_expansionArtworkSize->setValue(config.expansionArtworkSize);
    m_expansionMinimumRows->setValue(config.expansionMinimumRows);
    m_expansionMaximumColumns->setValue(config.expansionMaximumColumns);
    m_expansionColumnSizing->setCurrentIndex(m_expansionColumnSizing->findData(config.expansionStretchColumns));
    m_expansionMinimumColumnWidth->setValue(config.expansionMinimumColumnWidth);
    m_headerScript->setText(config.expansionScripts.header);
    m_trackScript->setText(config.expansionScripts.track);
    m_footerScript->setText(config.expansionScripts.footer);
    m_groupByScript->setText(config.expansionScripts.groupBy);
    m_subheaderScript->setText(config.expansionScripts.subheader);

    updateExpansionControls();
    updatePreviewBackground();
}

void ExpansionConfigWidget::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);

    switch(event->type()) {
        case QEvent::PaletteChange:
        case QEvent::ActivationChange:
            m_expansionBackgroundColour->setValue(m_expansionBackgroundColour->isChecked()
                                                      ? m_expansionBackgroundColour->value()
                                                      : BrushSource{m_preview->defaultBackgroundColour()},
                                                  m_preview->palette(), m_preview->palette().currentColorGroup());
            m_expansionPlayingRowBrush->setValue(m_expansionPlayingRowBrush->isChecked()
                                                     ? m_expansionPlayingRowBrush->value()
                                                     : BrushSource{Gui::defaultPlayingRowColour()},
                                                 m_preview->palette(), m_preview->palette().currentColorGroup());
            break;
        default:
            break;
    }
}

void ExpansionConfigWidget::timerEvent(QTimerEvent* event)
{
    if(event->timerId() == m_previewTimer.timerId()) {
        m_previewTimer.stop();
        if(isVisible()) {
            updatePreview();
        }
        return;
    }
    QWidget::timerEvent(event);
}

void ExpansionConfigWidget::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    updatePreviewVisibility();
}

void ExpansionConfigWidget::hideEvent(QHideEvent* event)
{
    QWidget::hideEvent(event);
    updatePreviewVisibility();
}

void ExpansionConfigWidget::setupConnections()
{
    for(const auto* editor : {m_headerScript, m_trackScript, m_footerScript, m_groupByScript, m_subheaderScript}) {
        QObject::connect(editor, &QPlainTextEdit::textChanged, this, &ExpansionConfigWidget::schedulePreview);
    }

    QObject::connect(m_expandGroups, &QCheckBox::toggled, this, &ExpansionConfigWidget::updateExpansionControls);
    QObject::connect(m_expansionAnimated, &QCheckBox::toggled, this, &ExpansionConfigWidget::updateExpansionControls);
    QObject::connect(m_expandedArtwork, &QCheckBox::toggled, this, &ExpansionConfigWidget::updateExpansionControls);
    QObject::connect(m_expansionMaximumColumns, &QSpinBox::valueChanged, this,
                     &ExpansionConfigWidget::updateExpansionControls);

    QObject::connect(m_expansionMinimumRows, &QSpinBox::valueChanged, m_preview,
                     &FilterExpansionWidget::setMinimumColumnRows);
    QObject::connect(m_expansionMaximumColumns, &QSpinBox::valueChanged, m_preview,
                     &FilterExpansionWidget::setMaximumColumns);
    QObject::connect(m_expansionColumnSizing, &QComboBox::currentIndexChanged, this,
                     [this]() { m_preview->setStretchColumns(m_expansionColumnSizing->currentData().toBool()); });
    QObject::connect(m_expansionMinimumColumnWidth, &QSpinBox::valueChanged, m_preview,
                     &FilterExpansionWidget::setMinimumColumnWidth);
    QObject::connect(m_expansionCloseButton, &QCheckBox::toggled, m_preview,
                     &FilterExpansionWidget::setCloseButtonVisible);
    QObject::connect(m_expansionAlternatingRows, &QCheckBox::toggled, m_preview,
                     &FilterExpansionWidget::setAlternatingRowColors);
    QObject::connect(m_expansionArtworkReflection, &QCheckBox::toggled, this,
                     &ExpansionConfigWidget::updateExpansionControls);
    QObject::connect(m_expansionArtworkReflection, &QCheckBox::toggled, this,
                     &ExpansionConfigWidget::updatePreviewArtworkReflection);

    for(const auto* spin :
        {m_expansionArtworkReflectionHeight, m_expansionArtworkReflectionOpacity, m_expansionArtworkReflectionGap}) {
        QObject::connect(spin, &QSpinBox::valueChanged, this, &ExpansionConfigWidget::updatePreviewArtworkReflection);
    }

    QObject::connect(m_expansionArtworkSize, &QSpinBox::valueChanged, m_preview,
                     &FilterExpansionWidget::setArtworkSize);
    QObject::connect(m_expansionArtworkAutoMargins, &QCheckBox::toggled, m_preview,
                     &FilterExpansionWidget::setArtworkAutoMargins);
    QObject::connect(m_expansionArtworkPosition, &QComboBox::currentIndexChanged, this,
                     [this]() { m_preview->setArtworkOnLeft(m_expansionArtworkPosition->currentData().toBool()); });

    for(const auto* margin : {m_expansionArtworkLeftMargin, m_expansionArtworkTopMargin, m_expansionArtworkRightMargin,
                              m_expansionArtworkBottomMargin}) {
        QObject::connect(margin, &QSpinBox::valueChanged, this, &ExpansionConfigWidget::updatePreviewArtworkMargins);
    }

    QObject::connect(m_expansionBackground, &BackgroundConfigWidget::configChanged, this,
                     &ExpansionConfigWidget::updatePreviewBackground);
    QObject::connect(m_expansionBackgroundColour, &BrushSourceButton::valueChanged, this,
                     &ExpansionConfigWidget::updatePreviewBackground);
    QObject::connect(m_expansionBackgroundColour, &BrushSourceButton::toggled, this,
                     &ExpansionConfigWidget::updatePreviewBackground);
    QObject::connect(m_expansionBackgroundColour, &BrushSourceButton::editingFinished, this,
                     &ExpansionConfigWidget::updatePreviewBackground);

    QObject::connect(m_expansionPlayingRowFont, &FontButton::fontUpdated, this,
                     &ExpansionConfigWidget::schedulePreview);
    QObject::connect(m_expansionPlayingRowFont, &FontButton::toggled, this, &ExpansionConfigWidget::schedulePreview);
    QObject::connect(m_expansionPlayingRowBrush, &BrushSourceButton::valueChanged, this,
                     &ExpansionConfigWidget::schedulePreview);
    QObject::connect(m_expansionPlayingRowBrush, &BrushSourceButton::toggled, this,
                     &ExpansionConfigWidget::schedulePreview);
    QObject::connect(m_expansionPlayingRowBrush, &BrushSourceButton::editingFinished, this,
                     &ExpansionConfigWidget::schedulePreview);

    QObject::connect(m_preview, &FilterExpansionWidget::populated, this, &ExpansionConfigWidget::applyPreview);
    QObject::connect(m_filterWidget, &FilterWidget::filterUpdated, this, &ExpansionConfigWidget::schedulePreview);
    QObject::connect(m_expandGroups, &QCheckBox::toggled, this, &ExpansionConfigWidget::expansionEnabledChanged);
}

void ExpansionConfigWidget::updateExpansionControls()
{
    const bool enabled = m_expandGroups->isChecked();
    m_expansionPosition->setEnabled(enabled);
    m_expansionAnimated->setEnabled(enabled);
    m_expansionAnimationDuration->setEnabled(enabled && m_expansionAnimated->isChecked());
    m_expansionAlternatingRows->setEnabled(enabled);
    m_expansionMatchGridMargins->setEnabled(enabled);
    m_expansionBackground->setEnabled(enabled);
    m_expansionBackgroundColour->setEnabled(enabled);
    m_expansionPlayingRowFont->setEnabled(enabled);
    m_expansionPlayingRowBrush->setEnabled(enabled);
    m_expansionCloseButton->setEnabled(enabled);
    m_expandedArtwork->setEnabled(enabled);
    m_expansionMaximumColumns->setEnabled(enabled);
    m_expansionColumnSizing->setEnabled(enabled);
    m_expansionMinimumColumnWidth->setEnabled(enabled);
    m_expansionMinimumRows->setEnabled(enabled && m_expansionMaximumColumns->value() != 1);

    const bool artworkEnabled = enabled && m_expandedArtwork->isChecked();
    m_expansionArtworkPosition->setEnabled(artworkEnabled);
    m_expansionArtworkSize->setEnabled(artworkEnabled);
    m_expansionArtworkReflection->setEnabled(artworkEnabled);

    const bool reflectionEnabled = artworkEnabled && m_expansionArtworkReflection->isChecked();
    m_expansionArtworkReflectionHeight->setEnabled(reflectionEnabled);
    m_expansionArtworkReflectionOpacity->setEnabled(reflectionEnabled);
    m_expansionArtworkReflectionGap->setEnabled(reflectionEnabled);

    m_expansionArtworkAutoMargins->setEnabled(artworkEnabled);

    for(auto* margin : {m_expansionArtworkLeftMargin, m_expansionArtworkTopMargin, m_expansionArtworkRightMargin,
                        m_expansionArtworkBottomMargin}) {
        margin->setEnabled(artworkEnabled);
    }
}

void ExpansionConfigWidget::updatePreviewVisibility()
{
    if(isVisible()) {
        schedulePreview();
    }
    else {
        m_previewTimer.stop();
        ++m_previewGeneration;
        m_preview->cancel();

        if(m_previewSubscription) {
            m_previewSubscription->setDependencies({.unclassified = false});
        }
    }
}

void ExpansionConfigWidget::updatePreviewArtworkMargins()
{
    m_preview->setArtworkMargins({m_expansionArtworkLeftMargin->value(), m_expansionArtworkTopMargin->value(),
                                  m_expansionArtworkRightMargin->value(), m_expansionArtworkBottomMargin->value()});
}

void ExpansionConfigWidget::updatePreviewArtworkReflection()
{
    m_preview->setArtworkReflection({.enabled = m_expansionArtworkReflection->isChecked(),
                                     .height  = m_expansionArtworkReflectionHeight->value(),
                                     .opacity = m_expansionArtworkReflectionOpacity->value(),
                                     .gap     = m_expansionArtworkReflectionGap->value()});
}

void ExpansionConfigWidget::updatePreviewBackground()
{
    m_preview->setBackground(m_expansionBackground->config(), m_expansionBackgroundColour->isChecked()
                                                                  ? std::optional{m_expansionBackgroundColour->value()}
                                                                  : std::nullopt);
}

void ExpansionConfigWidget::applyPreview(const ExpansionResult& result)
{
    if(result.generation != m_previewGeneration) {
        return;
    }

    m_headerScript->setError(result.errorSections & ExpansionHeader);
    m_trackScript->setError(result.errorSections & ExpansionTracks);
    m_footerScript->setError(result.errorSections & ExpansionFooter);
    m_groupByScript->setError(result.errorSections & ExpansionGrouping);
    m_subheaderScript->setError(result.errorSections & ExpansionSubheaders);

    if(m_previewSubscription) {
        m_previewSubscription->setDependencies(isVisible() ? result.dependencies.combined()
                                                           : ScriptDependencies{.unclassified = false});
    }

    if(!result.errors.empty()) {
        return;
    }

    m_preview->show();
    m_preview->setContent(result, false);

    if(const auto* context = m_filterWidget->expansionScriptContext();
       context && !context->isCurrent(result.context, result.dependencies.combined(), *result.tracks)
       && !m_previewTimer.isActive()) {
        m_previewTimer.start(150, this);
    }
}

void ExpansionConfigWidget::schedulePreview()
{
    ++m_previewGeneration;
    m_previewTimer.start(150, this);
}

void ExpansionConfigWidget::updatePreview(bool synchronous)
{
    m_previewTimer.stop();
    if(!m_previewSubscription) {
        if(auto* context = m_filterWidget->expansionScriptContext()) {
            m_previewSubscription = context->subscribe(this);
            m_previewSubscription->setDependencies({.unclassified = false});

            QObject::connect(m_previewSubscription, &ScriptSubscription::changed, this, [this]() {
                if(isVisible() && !m_previewTimer.isActive()) {
                    m_previewTimer.start(150, this);
                }
            });
        }
    }

    auto request           = m_filterWidget->expansionPreviewRequest(scripts(), m_previewTracks);
    request.generation     = m_previewGeneration;
    request.playingRowFont = m_expansionPlayingRowFont->isChecked()
                               ? std::optional{m_expansionPlayingRowFont->buttonFont()}
                               : std::nullopt;
    request.playingRowBrush
        = m_expansionPlayingRowBrush->isChecked() ? std::optional{m_expansionPlayingRowBrush->value()} : std::nullopt;

    if(!request.tracks->empty()) {
        request.context.playback.track     = request.tracks->front();
        request.context.playback.playState = Player::PlayState::Playing;
    }

    if(synchronous) {
        FilterExpansionPopulator populator;
        QObject::connect(&populator, &FilterExpansionPopulator::ready, this, &ExpansionConfigWidget::applyPreview);
        populator.run(std::move(request), populator.prepareWork());
    }
    else {
        m_preview->submit(std::move(request));
    }
}

ExpansionScripts ExpansionConfigWidget::scripts() const
{
    return {.header    = m_headerScript->text(),
            .groupBy   = m_groupByScript->text(),
            .subheader = m_subheaderScript->text(),
            .track     = m_trackScript->text(),
            .footer    = m_footerScript->text()};
}
} // namespace Fooyin::Filters
