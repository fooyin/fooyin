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

#include "coverflowconfigwidget.h"

#include "filterdelegate.h"
#include "trackgenerator.h"

#include <gui/widgets/expandedtreeview.h>

#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QScopedValueRollback>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTabWidget>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Fooyin::Filters {
struct CoverFlowConfigWidget::ControlGroup
{
    CoverFlowConfigWidget* owner;
    QGridLayout* layout;
    int row{0};

    void addField(const QString& title, QWidget* editor)
    {
        layout->addWidget(new QLabel(title + u":"_s, layout->parentWidget()), row, 0);
        layout->addWidget(editor, row++, 1);
    }

    QSpinBox* addSpinBox(const QString& label, int CoverFlowSettings::* member, int minimum, int maximum,
                         const QString& suffix, const QString& tooltip)
    {
        auto* editor = new QSpinBox(layout->parentWidget());
        editor->setRange(minimum, maximum);
        editor->setSuffix(suffix);
        editor->setToolTip(tooltip);

        addField(label, editor);
        owner->m_integerControls.emplace_back(member, editor);
        QObject::connect(editor, &QSpinBox::valueChanged, owner, &CoverFlowConfigWidget::updateControls);
        return editor;
    }

    QCheckBox* addCheckBox(const QString& label, bool CoverFlowSettings::* member, const QString& tooltip)
    {
        auto* editor = new QCheckBox(label, layout->parentWidget());
        editor->setToolTip(tooltip);
        layout->addWidget(editor, row++, 0, 1, 3);

        owner->m_booleanControls.emplace_back(member, editor);
        QObject::connect(editor, &QCheckBox::toggled, owner, &CoverFlowConfigWidget::updateControls);
        return editor;
    }
};

CoverFlowConfigWidget::CoverFlowConfigWidget(QWidget* parent, Pages pages)
    : QWidget{parent}
    , m_previewOnly{pages.arrangement != nullptr}
    , m_preview{new ExpandedTreeView(this)}
    , m_style{new QComboBox(this)}
    , m_labelPosition{new QComboBox(this)}
    , m_animationDuration{nullptr}
    , m_labelSpacing{nullptr}
    , m_overlayLabels{nullptr}
    , m_reflectionFields{}
    , m_updating{false}
{
    auto* mainLayout = new QVBoxLayout(this);
    if(m_previewOnly) {
        mainLayout->setContentsMargins({});
    }
    else {
        auto* tabs = new QTabWidget(this);

        const auto addPage = [tabs](const QString& title) {
            auto* controls = new QWidget(tabs);
            tabs->addTab(controls, title);
            auto* layout = new QHBoxLayout(controls);
            layout->setContentsMargins({});
            return layout;
        };
        pages.arrangement = addPage(tr("Layout"));
        pages.appearance  = addPage(tr("Appearance"));

        mainLayout->addWidget(tabs, 1);
    }

    setupControls(pages);

    auto* previewGroup  = new QGroupBox(tr("Preview"), this);
    auto* previewLayout = new QVBoxLayout(previewGroup);
    previewLayout->addWidget(m_preview);

    mainLayout->addWidget(previewGroup, 1);

    setupPreview();
    setSettings({});
}

CoverFlowSettings CoverFlowConfigWidget::settings() const
{
    auto result  = m_preview->coverFlowSettings();
    result.style = coverStyleFromInt(m_style->currentData().toInt());

    for(const auto& control : m_integerControls) {
        result.*control.member = control.editor->value();
    }
    for(const auto& control : m_booleanControls) {
        result.*control.member = control.editor->isChecked();
    }
    result.labelsAboveArtwork = m_labelPosition->currentIndex() == 1;
    result.labelsOnArtwork    = m_labelPosition->currentIndex() == 2;

    return result;
}

void CoverFlowConfigWidget::setSettings(const CoverFlowSettings& settings)
{
    auto validated = settings;
    validated.normalise();

    {
        const QScopedValueRollback guard{m_updating, true};

        for(const auto& control : m_integerControls) {
            control.editor->setValue(validated.*control.member);
        }
        for(const auto& control : m_booleanControls) {
            control.editor->setChecked(validated.*control.member);
        }
        m_labelPosition->setCurrentIndex(validated.labelsOnArtwork ? 2 : validated.labelsAboveArtwork ? 1 : 0);
        m_style->setCurrentIndex(m_style->findData(static_cast<int>(validated.style)));
    }

    m_preview->setCoverFlowSettings(validated);
    updateControls();
}

void CoverFlowConfigWidget::setArtworkSettings(const QSize& size, int cornerRadius)
{
    m_preview->changeIconSize(size);
    m_preview->setIconItemCornerRadius(cornerRadius);
}

void CoverFlowConfigWidget::setArtworkFrames(const ArtworkFrame& hover, const ArtworkFrame& selection)
{
    auto* delegate = qobject_cast<FilterDelegate*>(m_preview->itemDelegate());
    delegate->setArtworkFrames(hover, selection);
    auto settings       = m_preview->coverFlowSettings();
    settings.frameWidth = std::max(hover.enabled ? hover.width : 0, selection.enabled ? selection.width : 0);
    m_preview->setCoverFlowSettings(settings);
    m_preview->viewport()->update();
}

QSize CoverFlowConfigWidget::sizeHint() const
{
    return m_previewOnly ? QWidget::sizeHint() : QWidget::sizeHint().expandedTo({640, 480});
}

QSize CoverFlowConfigWidget::minimumSizeHint() const
{
    return m_previewOnly ? QWidget::minimumSizeHint() : QWidget::minimumSizeHint().expandedTo({520, 400});
}

void CoverFlowConfigWidget::setupControls(const Pages& pages)
{
    std::vector<QGridLayout*> groups;
    const auto addGroup = [this, &groups](QHBoxLayout* page, const QString& title) {
        auto* group  = new QGroupBox(title, page->parentWidget());
        auto* layout = new QGridLayout(group);
        layout->setColumnStretch(2, 1);
        page->addWidget(group, 1);
        groups.push_back(layout);
        return ControlGroup{this, layout};
    };

    auto size = addGroup(pages.arrangement, m_previewOnly ? tr("Artwork size") : tr("Artwork arrangement"));
    size.addCheckBox(tr("Fit artwork to available space"), &CoverFlowSettings::autoFitArtwork,
                     tr("Automatically size artwork to fit the widget."));
    if(m_previewOnly) {
        size.addField(tr("Width"), pages.width);
        size.addField(tr("Height"), pages.height);

        auto arrangement = addGroup(pages.arrangement, tr("Arrangement"));
        setupArrangement(arrangement);
    }
    else {
        setupArrangement(size);
    }

    auto depth = addGroup(pages.arrangement, tr("Depth effects"));
    setupDepthEffects(depth);

    auto scrolling = m_previewOnly ? ControlGroup{this, pages.scrolling} : addGroup(pages.arrangement, tr("Scrolling"));
    setupScrolling(scrolling);

    auto artwork = addGroup(pages.appearance, tr("Artwork"));
    setupArtwork(artwork, pages);

    auto labels = addGroup(pages.appearance, tr("Labels"));
    setupLabels(labels);

    auto reflection = addGroup(pages.appearance, m_previewOnly ? tr("Reflection") : tr("Artwork reflection"));
    setupReflection(reflection);

    for(auto* grid : groups) {
        grid->setRowStretch(grid->rowCount(), 1);
    }
    if(m_previewOnly) {
        pages.scrolling->setRowStretch(scrolling.row, 1);
        alignGroups(pages, groups);
    }
}

void CoverFlowConfigWidget::setupArrangement(ControlGroup& group)
{
    group.addSpinBox(tr("Side artwork tilt"), &CoverFlowSettings::sideArtworkTilt, -85, 85, u"°"_s,
                     tr("Tilt the artwork on either side of the current item.\n"
                        "Negative values reverse the tilt; 0° keeps artwork flat."));
    group.addSpinBox(tr("Centre spacing"), &CoverFlowSettings::centreSpacing, 20, 200, u" %"_s,
                     tr("Distance between the centres of the current artwork and its nearest neighbour, "
                        "as a percentage of the current artwork’s width"));
    group.addSpinBox(
        tr("Side spacing"), &CoverFlowSettings::sideSpacing, 0, 100, u" %"_s,
        tr("Distance between successive images on each side, as a percentage of the current artwork’s width"));
    auto* itemsPerSide
        = group.addSpinBox(tr("Items on each side"), &CoverFlowSettings::itemsPerSide, 0, 20, {},
                           tr("Set the number of items on each side. ‘Auto’ fills the available width."));
    itemsPerSide->setSpecialValueText(tr("Auto"));
}

void CoverFlowConfigWidget::setupDepthEffects(ControlGroup& group)
{
    group.addSpinBox(tr("Size progression"), &CoverFlowSettings::sizeProgression, 20, 100, u" %"_s,
                     tr("Set each image’s size relative to the previous image, moving away from the centre.\n"
                        "At 100%, all artwork stays the same size."));
    group.addSpinBox(tr("Minimum artwork size"), &CoverFlowSettings::minArtworkSize, 0, 100, u" %"_s,
                     tr("Smallest side artwork size as a percentage of the current artwork size"));
    group.addSpinBox(
        tr("Perspective"), &CoverFlowSettings::perspective, 0, 200, u" %"_s,
        tr("Adjust the depth effect of tilted artwork. At 0%, tilted artwork has no perspective distortion."));
    group.addSpinBox(tr("Side artwork fading"), &CoverFlowSettings::backgroundBlending, 0, 100, u" %"_s,
                     tr("Artwork fades progressively with distance from the centre.\n"
                        "Higher values make side artwork fainter."));
}

void CoverFlowConfigWidget::setupScrolling(ControlGroup& group)
{
    group.addCheckBox(tr("Animate scrolling"), &CoverFlowSettings::animateScrolling,
                      tr("Animate scrolling when selecting artwork or using the mouse wheel, touchpad or keyboard."));
    m_animationDuration = group.addSpinBox(tr("Animation duration"), &CoverFlowSettings::animationDuration, 0, 500,
                                           u" ms"_s, tr("Duration of the scrolling animation"));
    group.addSpinBox(tr("Scroll sensitivity"), &CoverFlowSettings::scrollSensitivity, 10, 500, u" %"_s,
                     tr("Distance moved by the mouse wheel or touchpad, relative to the default scrolling distance"));
}

void CoverFlowConfigWidget::setupArtwork(ControlGroup& group, const Pages& pages)
{
    m_style->addItem(tr("Cover"), static_cast<int>(CoverStyle::Cover));
    m_style->addItem(tr("Disc"), static_cast<int>(CoverStyle::Disc));
    m_style->addItem(tr("Vinyl"), static_cast<int>(CoverStyle::Vinyl));

    group.addField(tr("Style"), m_style);
    QObject::connect(m_style, &QComboBox::currentIndexChanged, this, &CoverFlowConfigWidget::updateControls);
    if(m_previewOnly) {
        group.addField(tr("Type"), pages.type);
        group.addField(tr("Source"), pages.source);
        group.addField(tr("Corner radius"), pages.radius);
    }
}

void CoverFlowConfigWidget::setupLabels(ControlGroup& group)
{
    m_labelPosition->addItems({tr("Below artwork"), tr("Above artwork"), tr("On artwork")});
    m_labelPosition->setToolTip(tr("Position of the current item’s labels relative to its artwork"));

    group.addCheckBox(tr("Show labels"), &CoverFlowSettings::showLabels,
                      tr("Show text from the displayed filter columns for the current item"));
    group.addField(tr("Position"), m_labelPosition);
    QObject::connect(m_labelPosition, &QComboBox::currentIndexChanged, this, &CoverFlowConfigWidget::updateControls);
    m_labelSpacing = group.addSpinBox(tr("Spacing"), &CoverFlowSettings::labelSpacing, 0, 100, u" px"_s,
                                      tr("Space between the artwork area and its labels"));
    m_overlayLabels
        = group.addCheckBox(tr("Overlay labels on reflections"), &CoverFlowSettings::overlayLabelsOnReflections,
                            tr("Draw labels in the reflection area when positioned below the artwork."));
}

void CoverFlowConfigWidget::setupReflection(ControlGroup& group)
{
    group.addCheckBox(m_previewOnly ? tr("Show reflection") : tr("Show artwork reflection"),
                      &CoverFlowSettings::showReflection, tr("Draw a fading reflection below the artwork"));
    m_reflectionFields = {
        group.addSpinBox(tr("Height"), &CoverFlowSettings::reflectionHeight, 0, 100, u" %"_s,
                         tr("Reflection height as a percentage of the artwork height")),
        group.addSpinBox(tr("Opacity"), &CoverFlowSettings::reflectionOpacity, 0, 100, u" %"_s,
                         tr("Opacity at the top of the reflection, fading to transparent")),
        group.addSpinBox(tr("Gap below artwork"), &CoverFlowSettings::reflectionGap, 0, 100, u" px"_s,
                         tr("Space between the artwork and its reflection")),
    };
}

void CoverFlowConfigWidget::alignGroups(const Pages& pages, const std::vector<QGridLayout*>& groups) const
{
    const int fieldHeight = std::max(m_style->sizeHint().height(), pages.width->sizeHint().height());
    int columnWidth{0};
    for(auto* column : groups) {
        for(int i{0}; i < column->rowCount() - 1; ++i) {
            column->setRowMinimumHeight(i, fieldHeight);
        }
        columnWidth = std::max(columnWidth, column->parentWidget()->minimumSizeHint().width());
    }
    for(const auto* page : {pages.arrangement, pages.appearance}) {
        page->parentWidget()->setMinimumWidth((columnWidth * page->count()) + page->spacing() * (page->count() - 1));
    }
}

void CoverFlowConfigWidget::setupPreview()
{
    m_preview->setMinimumHeight(160);
    m_preview->setHeaderHidden(true);
    m_preview->setViewMode(ExpandedTreeView::ViewMode::CoverFlow);
    m_preview->setCaptionDisplay(ExpandedTreeView::CaptionDisplay::Bottom);
    m_preview->setItemDelegate(new FilterDelegate(m_preview));
    m_preview->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_preview->setSelectionMode(QAbstractItemView::SingleSelection);
    m_preview->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_preview->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    auto* model = new QStandardItemModel(m_preview);

    const auto tracks = TrackGenerator::generateTracks({.albumCount = 41, .discsPerAlbum = 1, .tracksPerDisc = 1});
    for(size_t i{0}; const auto& track : tracks) {
        auto* item = new QStandardItem(track.album() + u"\n"_s + track.albumArtists().join(u", "_s));
        item->setData(TrackGenerator::generateArtwork(static_cast<uint32_t>(i++)), Qt::DecorationRole);
        model->appendRow(item);
    }

    m_preview->setModel(model);

    const auto centre = model->index(model->rowCount() / 2, 0);
    m_preview->setCurrentIndex(centre);
    m_preview->scrollTo(centre, QAbstractItemView::PositionAtCenter);
}
void CoverFlowConfigWidget::updateControls()
{
    if(m_updating) {
        return;
    }

    const auto settings = this->settings();

    m_labelPosition->setEnabled(settings.showLabels);
    m_animationDuration->setEnabled(settings.animateScrolling);
    m_labelSpacing->setEnabled(settings.showLabels && !settings.labelsOnArtwork);
    m_overlayLabels->setEnabled(settings.showLabels && !settings.labelsAboveArtwork && !settings.labelsOnArtwork
                                && settings.showReflection && settings.reflectionHeight > 0);
    for(auto* editor : m_reflectionFields) {
        editor->setEnabled(settings.showReflection);
    }

    m_preview->setCoverFlowSettings(settings);
    Q_EMIT settingsChanged();
}
} // namespace Fooyin::Filters
