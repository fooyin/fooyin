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

#include "filterexpansionwidget.h"

#include "filterexpansionmodel.h"
#include "filterexpansionpopulator.h"
#include "filterexpansiontrackview.h"

#include <gui/coverprovider.h>
#include <gui/guiconstants.h>
#include <gui/iconloader.h>
#include <gui/trackselectioncontroller.h>
#include <gui/widgets/backgroundimagesource.h>
#include <gui/widgets/expandedtreeview.h>
#include <gui/widgets/widgetbackground.h>
#include <utils/actions/widgetcontext.h>
#include <utils/utils.h>

#include <QApplication>
#include <QDynamicPropertyChangeEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStyleOptionViewItem>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <cmath>
#include <ranges>
#include <set>

using namespace Qt::StringLiterals;

constexpr auto PointerHeight              = 8;
constexpr auto ContentMargin              = 10;
constexpr auto ColumnWidthReferenceGlyph  = u'M';
constexpr auto DefaultColumnWidthInGlyphs = 45.0;
constexpr auto FullPercentage             = 100.0;

namespace Fooyin::Filters {
namespace {
QColor expansionBackground(const QPalette& palette, QPalette::ColorGroup group)
{
    const QColor base            = palette.color(group, QPalette::Base);
    const QColor highlight       = palette.color(group, QPalette::Highlight);
    static constexpr double Tint = 0.2;
    return QColor::fromRgbF((base.redF() * (1.0 - Tint)) + (highlight.redF() * Tint),
                            (base.greenF() * (1.0 - Tint)) + (highlight.greenF() * Tint),
                            (base.blueF() * (1.0 - Tint)) + (highlight.blueF() * Tint));
}
} // namespace

class ExpansionFooterWidget : public QWidget
{
public:
    using QWidget::QWidget;

    void setContent(const RichTextLayout& layout)
    {
        m_layout = layout;

        QStringList description;
        for(const auto& line : layout.lines) {
            description.push_back(line.left.joinedText() + u" "_s + line.right.joinedText());
        }
        setFixedHeight(layout.height);
        setVisible(layout.height > 0);
        updateGeometry();
        update();
    }

    [[nodiscard]] QSize sizeHint() const override
    {
        return {0, m_layout.height};
    }

    void setContentWidth(int width)
    {
        if(std::exchange(m_contentWidth, width) != width) {
            update();
        }
    }

protected:
    void paintEvent(QPaintEvent* /*event*/) override
    {
        QPainter painter{this};
        QStyleOptionViewItem option;
        option.initFrom(this);
        option.font = font();

        const QRect contentRect{0, 0, std::min(width(), m_contentWidth), height()};
        const QRect visualRect = QStyle::visualRect(layoutDirection(), rect(), contentRect);
        drawRichTextLayout(&painter, option, visualRect.adjusted(4, 0, -4, 0), m_layout);
    }

private:
    RichTextLayout m_layout;
    int m_contentWidth{QWIDGETSIZE_MAX};
};

FilterExpansionWidget::FilterExpansionWidget(TrackSelectionController* selection, CoverRepository* coverRepo,
                                             MusicLibrary* library, QWidget* parent)
    : QWidget{parent}
    , m_selection{selection}
    , m_library{library}
    , m_coverProvider{coverRepo ? new CoverProvider(coverRepo, this) : nullptr}
    , m_backgroundSource{new BackgroundImageSource(coverRepo ? new CoverProvider(coverRepo, this) : nullptr, this)}
    , m_background{new WidgetBackground(this)}
    , m_context{new WidgetContext(this, Context{Constants::Context::TrackSelection}, this)}
    , m_runningGeneration{0}
    , m_workerBusy{false}
    , m_model{new ExpansionTrackModel(this)}
    , m_tracks{new ExpansionTrackView(this)}
    , m_footer{new ExpansionFooterWidget(this)}
    , m_close{new QToolButton(this)}
    , m_coverType{Track::Cover::Front}
    , m_showArtwork{true}
    , m_artworkOnLeft{true}
    , m_artworkAutoMargins{false}
    , m_showCloseButton{true}
    , m_previewMode{false}
    , m_layoutPending{false}
    , m_scrollAnchorY{0}
    , m_scrollAnchorScroll{0}
    , m_minimumColumnRows{4}
    , m_maximumColumns{0}
    , m_stretchColumns{false}
    , m_minimumColumnWidth{100}
    , m_artworkSize{100}
    , m_artworkMargins{10, 10, 10, 10}
    , m_effectiveArtworkMargins{10, 10, 10, 10}
    , m_scaledArtworkKey{0}
    , m_coverRequest{0}
{
    m_populator.moveToThread(&m_populatorThread);

    setFocusProxy(m_tracks);
    auto policy{sizePolicy()};
    policy.setHeightForWidth(true);
    setSizePolicy(policy);

    m_tracks->setModel(m_model);
    m_model->setInlineEditorSelection(m_library, m_tracks->selectionModel(), {});
    m_tracks->viewport()->installEventFilter(this);

    m_close->setAutoRaise(true);
    Gui::setThemeIcon(m_close, Constants::Icons::Close);
    m_close->setToolTip(tr("Collapse group"));

    m_footer->setContent({});

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_tracks, 1);
    layout->addWidget(m_footer);

    QObject::connect(&m_populator, &FilterExpansionPopulator::ready, this, &FilterExpansionWidget::populated);
    QObject::connect(&m_populator, &Worker::finished, this, [this]() {
        m_workerBusy = false;
        if(m_pending) {
            auto request = std::move(*m_pending);
            m_pending.reset();
            submit(std::move(request));
        }
    });
    QObject::connect(m_model, &QAbstractItemModel::dataChanged, this,
                     [this](const QModelIndex&, const QModelIndex&, const QList<int>& roles) {
                         if(roles.empty() || roles.contains(Qt::SizeHintRole)) {
                             rememberScrollAnchor();
                             scheduleLayoutUpdate();
                         }
                     });
    QObject::connect(m_tracks, &ExpandedTreeView::contentSizeChanged, this,
                     &FilterExpansionWidget::scheduleLayoutUpdate);
    QObject::connect(
        m_tracks, &ExpansionTrackView::editorClicked, this,
        [this](const QModelIndex& index, const InlineTrackEditorHit& hit, const QPoint& pos) {
            const auto editors = index.data(ExpansionTrackModel::InlineEditorsRole).value<InlineTrackEditors>();
            const auto value   = inlineTrackEditorValue(hit, pos, editors);
            const auto changed
                = m_model->editTrackStat(index, m_tracks->selectionModel()->selectedIndexes(), value, hit.type);
            if(!changed.empty()) {
                Q_EMIT trackStatsChanged(changed, hit.type == InlineTrackEditor::Love ? Track::Stat::Loved
                                                                                      : Track::Stat::Rating);
            }
        });
    QObject::connect(m_close, &QToolButton::clicked, this, &FilterExpansionWidget::closeRequested);
    QObject::connect(m_tracks, &ExpansionTrackView::closeRequested, this, &FilterExpansionWidget::closeRequested);
    QObject::connect(m_tracks, &ExpansionTrackView::trackActivated, this, [this](const QModelIndex& index) {
        if(m_model->firstTrack(index) >= 0) {
            updateSelection();
            Q_EMIT doubleClicked(index);
        }
    });
    QObject::connect(m_tracks, &ExpansionTrackView::trackMiddleClicked, this, &FilterExpansionWidget::middleClicked);
    QObject::connect(m_tracks, &ExpansionTrackView::selectionUpdated, this, &FilterExpansionWidget::updateSelection);
    QObject::connect(m_tracks, &ExpansionTrackView::trackFocused, this, [this](QRect rect) {
        rect.moveTopLeft(m_tracks->viewport()->mapTo(this, rect.topLeft()));
        Q_EMIT trackFocused(rect);
    });
    QObject::connect(
        m_tracks, &ExpansionTrackView::requestContextMenu, this,
        [this](const QPoint& pos, bool hasSelection) { Q_EMIT requestContextMenu(pos, m_context, hasSelection); });

    QObject::connect(m_backgroundSource, &BackgroundImageSource::pixmapChanged, m_background,
                     &WidgetBackground::setPixmap);

    if(m_coverProvider) {
        QObject::connect(m_coverProvider, &CoverProvider::coverAdded, this, [this](const Track& track) {
            if(track.sameIdentityAs(m_coverTrack)) {
                updateArtwork();
            }
        });
        QObject::connect(m_coverProvider, &CoverProvider::placeholderChanged, this,
                         &FilterExpansionWidget::updateArtwork);
    }

    updatePalette();
    updateLayout();
}

FilterExpansionWidget::~FilterExpansionWidget()
{
    m_populator.closeThread();
    m_populatorThread.quit();
    m_populatorThread.wait();
}

void FilterExpansionWidget::submit(ExpansionRequest request)
{
    request.context.freeze();

    if(m_workerBusy) {
        if(request.generation != m_runningGeneration) {
            m_populator.stopThread();
        }

        if(m_pending && m_pending->generation == request.generation) {
            const bool allRows = ((m_pending->sections & ExpansionTracks) && m_pending->rows.empty())
                              || ((request.sections & ExpansionTracks) && request.rows.empty());
            request.sections |= m_pending->sections;

            if(allRows) {
                request.rows.clear();
            }
            else {
                std::set<int> rows{request.rows.cbegin(), request.rows.cend()};
                rows.insert(m_pending->rows.cbegin(), m_pending->rows.cend());
                request.rows.assign(rows.cbegin(), rows.cend());
            }

            request.rebuild |= m_pending->rebuild;
        }

        m_pending = std::move(request);
        return;
    }

    if(!m_populatorThread.isRunning()) {
        m_populatorThread.start();
    }

    m_workerBusy        = true;
    m_runningGeneration = request.generation;

    QMetaObject::invokeMethod(
        &m_populator,
        [worker = &m_populator, request = std::move(request), stop = m_populator.prepareWork()]() mutable {
            worker->run(std::move(request), stop);
        },
        Qt::QueuedConnection);
}

void FilterExpansionWidget::cancel()
{
    m_pending.reset();
    m_populator.stopThread();
    if(m_populatorThread.isRunning()) {
        QMetaObject::invokeMethod(&m_populator, &FilterExpansionPopulator::clearGroups, Qt::QueuedConnection);
    }
}

void FilterExpansionWidget::setContent(const ExpansionResult& content, bool preserveSelection)
{
    if(preserveSelection) {
        rememberScrollAnchor();
    }
    else {
        m_scrollAnchorKey.clear();
    }

    updateTracks(content, true, preserveSelection);
    m_footer->setContent(content.footer);
    scheduleLayoutUpdate();
    Q_EMIT contentChanged();
}

void FilterExpansionWidget::updateContent(const ExpansionResult& content)
{
    rememberScrollAnchor();

    const int oldHeight    = sizeHint().height();
    const bool rowsResized = updateTracks(content, false);

    if(content.sections & ExpansionFooter) {
        m_footer->setContent(content.footer);
    }
    if(rowsResized || oldHeight != sizeHint().height()) {
        scheduleLayoutUpdate();
        Q_EMIT contentChanged();
    }
    if(!m_layoutPending) {
        m_scrollAnchorKey.clear();
    }
}

void FilterExpansionWidget::startPlayback(const QModelIndex& index)
{
    const int currentTrack = m_model->firstTrack(index);
    if(!m_selection || m_previewMode || currentTrack < 0) {
        return;
    }

    const auto selectedTracks = m_model->selectedTracks(m_tracks->selectionModel()->selectedIndexes());
    if(selectedTracks.size() > 1) {
        TrackList tracks;
        tracks.reserve(selectedTracks.size());
        for(const int track : selectedTracks) {
            tracks.push_back(m_model->tracks().at(track));
        }
        m_selection->startPlayback(tracks);
    }
    else {
        m_selection->startPlayback(m_model->tracks(), currentTrack);
    }
}

void FilterExpansionWidget::setPreviewMode()
{
    m_previewMode = true;
    m_showArtwork = false;
    m_close->setVisible(m_showCloseButton);
    m_tracks->setPreviewMode();
    updateLayout();
}

void FilterExpansionWidget::setPreviewArtwork(const QPixmap& artwork, bool show)
{
    m_artwork     = artwork;
    m_showArtwork = show;
    updateLayout();
    scheduleLayoutUpdate();
}

void FilterExpansionWidget::setBackground(const BackgroundConfig& config, const std::optional<BrushSource>& brush)
{
    m_backgroundBrush = brush;

    auto background{config};
    background.fadeDuration = 0;
    m_background->setConfig(background);
    m_backgroundSource->setConfig(background);
    if(m_previewMode && background.usesTrackArtwork()) {
        m_background->setPixmap(m_artwork);
    }

    updatePalette();
}

void FilterExpansionWidget::setAlternatingRowColors(bool enabled)
{
    m_tracks->setAlternatingRowColors(enabled);
}

void FilterExpansionWidget::setMinimumColumnRows(int rows)
{
    rows = std::max(1, rows);
    if(m_minimumColumnRows == rows) {
        return;
    }

    m_minimumColumnRows = rows;
    rememberScrollAnchor();
    m_tracks->setFlowMinimumRows(rows);
    scheduleLayoutUpdate();
}

void FilterExpansionWidget::setMaximumColumns(int columns)
{
    columns = std::max(0, columns);
    if(m_maximumColumns == columns) {
        return;
    }

    m_maximumColumns = columns;
    rememberScrollAnchor();
    m_tracks->setFlowMaximumColumns(columns);
    scheduleLayoutUpdate();
}

void FilterExpansionWidget::setStretchColumns(bool stretch)
{
    if(m_stretchColumns == stretch) {
        return;
    }

    rememberScrollAnchor();
    m_stretchColumns = stretch;
    m_tracks->setFlowStretchColumns(stretch);
    scheduleLayoutUpdate();
}

void FilterExpansionWidget::setMinimumColumnWidth(int percent)
{
    percent = std::clamp(percent, 25, 300);
    if(m_minimumColumnWidth == percent) {
        return;
    }

    rememberScrollAnchor();
    m_minimumColumnWidth = percent;
    updateLayout();
    scheduleLayoutUpdate();
}

void FilterExpansionWidget::setArtworkOnLeft(bool left)
{
    if(m_artworkOnLeft == left) {
        return;
    }

    rememberScrollAnchor();
    m_artworkOnLeft = left;
    updateLayout();
    scheduleLayoutUpdate();
}

void FilterExpansionWidget::setArtworkSize(int size)
{
    size = std::clamp(size, 50, 200);
    if(m_artworkSize == size) {
        return;
    }

    rememberScrollAnchor();
    m_artworkSize = size;
    updateLayout();
    scheduleLayoutUpdate();
}

void FilterExpansionWidget::setArtworkMargins(const QMargins& margins)
{
    const QMargins clamped{std::clamp(margins.left(), 0, 999), std::clamp(margins.top(), 0, 999),
                           std::clamp(margins.right(), 0, 999), std::clamp(margins.bottom(), 0, 999)};
    if(m_artworkMargins == clamped) {
        return;
    }

    rememberScrollAnchor();
    m_artworkMargins = clamped;
    updateLayout();
    scheduleLayoutUpdate();
}

void FilterExpansionWidget::setArtworkAutoMargins(bool enabled)
{
    if(m_artworkAutoMargins == enabled) {
        return;
    }

    rememberScrollAnchor();
    m_artworkAutoMargins = enabled;
    updateLayout();
    scheduleLayoutUpdate();
}

void FilterExpansionWidget::setArtworkReflection(const Gui::ArtworkReflectionOptions& options)
{
    if(std::exchange(m_artworkReflection, options) != options) {
        update();
    }
}

void FilterExpansionWidget::setCloseButtonVisible(bool visible)
{
    if(std::exchange(m_showCloseButton, visible) == visible) {
        return;
    }

    rememberScrollAnchor();
    m_close->setVisible(visible);
    updateLayout();
    scheduleLayoutUpdate();
}

void FilterExpansionWidget::setArtwork(const Track& track, Track::Cover type,
                                       std::optional<ArtworkSourcePreference> source, bool show, const QPixmap& preview)
{
    const bool changed = !m_coverTrack.sameIdentityAs(track) || m_coverType != type || m_coverSource != source;

    m_backgroundSource->setTrack(track);
    m_coverTrack  = track;
    m_coverType   = type;
    m_coverSource = source;
    m_showArtwork = show;
    m_coverProvider->setSourcePreference(source);

    if(changed || m_artwork.isNull()) {
        m_artwork = preview;
        updateArtwork();
    }
    updateLayout();
}

void FilterExpansionWidget::clear()
{
    cancel();
    ++m_coverRequest;
    m_coverTrack = {};
    m_backgroundSource->setTrack({});
    m_artwork       = {};
    m_scaledArtwork = {};
    m_model->setContent({});
    m_footer->setContent({});
    updateSelection();
}

const TrackList& FilterExpansionWidget::tracks() const
{
    return m_model->tracks();
}

QColor FilterExpansionWidget::defaultBackgroundColour() const
{
    const auto group = !isEnabled() ? QPalette::Disabled : isActiveWindow() ? QPalette::Active : QPalette::Inactive;
    return expansionBackground(QApplication::palette(this), group);
}

QSize FilterExpansionWidget::sizeHint() const
{
    return {320, heightForWidth(width())};
}

bool FilterExpansionWidget::hasHeightForWidth() const
{
    return true;
}

int FilterExpansionWidget::heightForWidth(int width) const
{
    return layoutMetrics(width).height;
}

bool FilterExpansionWidget::eventFilter(QObject* watched, QEvent* event)
{
    if(watched == m_tracks->viewport()) {
        if(event->type() == QEvent::Resize) {
            scheduleLayoutUpdate();
        }
        if(event->type() == QEvent::Wheel) {
            const auto* wheel      = static_cast<QWheelEvent*>(event);
            const QPointF position = QPointF{m_tracks->viewport()->mapTo(parentWidget(), QPoint{})} + wheel->position();
            QWheelEvent forwarded{position,         wheel->globalPosition(), wheel->pixelDelta(), wheel->angleDelta(),
                                  wheel->buttons(), wheel->modifiers(),      wheel->phase(),      wheel->inverted(),
                                  wheel->source(),  wheel->pointingDevice()};
            forwarded.setTimestamp(wheel->timestamp());
            QApplication::sendEvent(parentWidget(), &forwarded);
            event->accept();
            return true;
        }
    }

    return QWidget::eventFilter(watched, event);
}

bool FilterExpansionWidget::event(QEvent* event)
{
    if(event->type() == QEvent::DynamicPropertyChange
       && static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName() == "expansionAbove") {
        updateLayout();
    }
    return QWidget::event(event);
}

void FilterExpansionWidget::mousePressEvent(QMouseEvent* event)
{
    // Prevent closing on artwork click
    event->accept();
}

void FilterExpansionWidget::paintEvent(QPaintEvent* /*event*/)
{
    QPainter painter{this};

    const auto group = !isEnabled() ? QPalette::Disabled : isActiveWindow() ? QPalette::Active : QPalette::Inactive;
    const auto background = m_backgroundBrush ? resolveBrush(*m_backgroundBrush, palette(), group, rect())
                                              : QBrush{defaultBackgroundColour()};

    QPainterPath shape;
    const bool above        = property("expansionAbove").toBool();
    const int pointerHeight = m_previewMode ? 0 : PointerHeight;
    shape.addRect(rect().adjusted(0, above ? 0 : pointerHeight, 0, above ? -pointerHeight : 0));

    if(!m_previewMode) {
        const int anchor = std::clamp(property("expansionAnchor").toInt(), PointerHeight,
                                      std::max(PointerHeight, width() - PointerHeight));
        const int edge   = above ? height() - PointerHeight : PointerHeight;
        const int tip    = above ? height() : 0;
        shape.addPolygon(QPolygonF{{static_cast<qreal>(anchor - PointerHeight), static_cast<qreal>(edge)},
                                   {static_cast<qreal>(anchor), static_cast<qreal>(tip)},
                                   {static_cast<qreal>(anchor + PointerHeight), static_cast<qreal>(edge)}});
    }

    painter.save();
    painter.setClipPath(shape);
    painter.fillRect(rect(), background);
    m_background->draw(painter);
    painter.restore();

    if(m_artworkRect.isValid() && !m_artwork.isNull()) {
        const qreal dpr = devicePixelRatioF();
        if(m_scaledArtwork.isNull() || m_scaledArtworkKey != m_artwork.cacheKey()
           || m_scaledArtworkSize != m_artworkRect.size() || m_scaledArtwork.devicePixelRatio() != dpr) {
            m_scaledArtwork     = Utils::scalePixmap(m_artwork, m_artworkRect.size(), dpr, true);
            m_scaledArtworkSize = m_artworkRect.size();
            m_scaledArtworkKey  = m_artwork.cacheKey();
        }

        QRect target{QPoint{}, m_scaledArtwork.deviceIndependentSize().toSize()};
        target.moveCenter(m_artworkRect.center());

        painter.drawPixmap(target.topLeft(), m_scaledArtwork);

        if(m_artworkReflection.enabled) {
            const qreal reflectionHeight
                = std::ceil(Gui::artworkReflectionHeight(target.height(), m_artworkReflection) * dpr) / dpr;
            const qreal bottom = target.bottom() + 1 + m_artworkReflection.gap + reflectionHeight;

            if(bottom <= height() - (above ? pointerHeight : 0)) {
                Gui::drawArtworkReflection(painter, m_artwork, m_scaledArtwork, target, 0, m_artworkReflection);
            }
        }
    }
}

void FilterExpansionWidget::resizeEvent(QResizeEvent* event)
{
    if(event->size().width() != event->oldSize().width()) {
        rememberScrollAnchor();
    }

    QWidget::resizeEvent(event);

    updateLayout();
    if(event->size().width() != event->oldSize().width()) {
        scheduleLayoutUpdate();
    }
}

void FilterExpansionWidget::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);

    if(event->type() == QEvent::PaletteChange) {
        updatePalette();
    }
    if(event->type() == QEvent::FontChange || event->type() == QEvent::LayoutDirectionChange) {
        updateLayout();
        scheduleLayoutUpdate();
        Q_EMIT contentChanged();
    }
}

bool FilterExpansionWidget::updateTracks(const ExpansionResult& content, bool rebuild, bool preserveSelection)
{
    const bool sameTracks = !rebuild
                         || (preserveSelection && content.tracks
                             && std::ranges::equal(m_model->tracks(), *content.tracks, &Track::sameIdentityAs));
    if(sameTracks && !m_model->changesStructure(content)) {
        const bool resized = m_model->updateContent(content);
        if(rebuild) {
            updateSelection();
        }
        return resized;
    }

    std::set<QString> selectedKeys;
    std::vector<int> selectedTracks;
    QString currentKey;
    int currentTrack{-1};

    if(preserveSelection) {
        const auto selectedIndexes = m_tracks->selectionModel()->selectedIndexes();
        for(const auto& index : selectedIndexes) {
            const int track = m_model->trackIndex(index);
            if(track >= 0) {
                selectedTracks.push_back(track);
                if(rebuild) {
                    selectedKeys.emplace(m_model->tracks().at(track).identityKey());
                }
            }
        }

        currentTrack = m_model->firstTrack(m_tracks->currentIndex());
        if(rebuild && currentTrack >= 0) {
            currentKey = m_model->tracks().at(currentTrack).identityKey();
        }
    }

    const QSignalBlocker blocker{m_tracks->selectionModel()};
    if(rebuild) {
        m_model->setContent(content);
    }
    else {
        m_model->updateContent(content);
    }

    QItemSelection selection;
    if(rebuild && preserveSelection) {
        for(int row{0}; const Track& track : m_model->tracks()) {
            const auto index = m_model->indexForTrack(row++);
            const auto key   = track.identityKey();

            if(selectedKeys.contains(key)) {
                selection.select(index, index);
            }
            if(key == currentKey) {
                m_tracks->setCurrentIndex(index);
            }
        }
    }
    else if(!rebuild) {
        for(const int track : selectedTracks) {
            const auto index = m_model->indexForTrack(track);
            selection.select(index, index);
        }
        m_tracks->setCurrentIndex(m_model->indexForTrack(currentTrack));
    }

    m_tracks->selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect);
    updateSelection();
    return true;
}

void FilterExpansionWidget::updateSelection()
{
    if(!m_selection) {
        return;
    }

    const auto& tracks = m_model->tracks();

    TrackSelection selection;
    const auto selectedTracks = m_model->selectedTracks(m_tracks->selectionModel()->selectedIndexes());
    for(const int track : selectedTracks) {
        selection.tracks.push_back(tracks.at(track));
    }

    m_model->setInlineEditorSelection(m_library, m_tracks->selectionModel(), selection.tracks);

    if(!selectedTracks.empty()) {
        const int primaryTrack = *selectedTracks.begin();
        selection.playbackViewTracks.reserve(tracks.size());
        selection.playbackViewCurrentIndex = primaryTrack;

        for(const auto& track : tracks) {
            selection.playbackViewTracks.emplace_back(track);
        }

        const auto groupTracks = m_model->selectedTracks({m_model->indexForTrack(primaryTrack).parent()});
        selection.playbackGroupTracks.reserve(groupTracks.size());

        for(const int track : groupTracks) {
            if(track == primaryTrack) {
                selection.playbackGroupCurrentIndex = static_cast<int>(selection.playbackGroupTracks.size());
            }
            selection.playbackGroupTracks.push_back(selection.playbackViewTracks.at(track));
        }
    }

    m_selection->changeSelectedTracks(m_context, selection);
}

void FilterExpansionWidget::updateArtwork()
{
    const auto request = ++m_coverRequest;

    if(m_artwork.isNull()) {
        m_artwork = m_coverProvider->placeholderCover(m_coverType);
    }

    update();

    if(!m_coverTrack.isValid()) {
        return;
    }

    m_coverProvider->trackCoverFull(m_coverTrack, m_coverType).then(this, [this, request](const QPixmap& cover) {
        if(request == m_coverRequest) {
            m_artwork = cover.isNull() ? m_coverProvider->placeholderCover(m_coverType) : cover;
            update();
        }
    });
}

void FilterExpansionWidget::updateLayout()
{
    const double defaultColumnWidth
        = fontMetrics().horizontalAdvance(ColumnWidthReferenceGlyph) * DefaultColumnWidthInGlyphs;
    const double scaledColumnWidth = defaultColumnWidth * m_minimumColumnWidth / FullPercentage;
    m_tracks->setFlowMinimumColumnWidth(static_cast<int>(std::llround(scaledColumnWidth)));

    const auto metrics        = layoutMetrics(width());
    const int pointerHeight   = m_previewMode ? 0 : PointerHeight;
    const bool above          = property("expansionAbove").toBool();
    const int topPointer      = above ? 0 : pointerHeight;
    const int bottomPointer   = above ? pointerHeight : 0;
    const int extent          = metrics.artworkExtent;
    const bool artwork        = extent > 0;
    m_effectiveArtworkMargins = metrics.artworkMargins;

    const int artworkX
        = m_artworkOnLeft ? m_effectiveArtworkMargins.left() : width() - extent - m_effectiveArtworkMargins.right();
    m_artworkRect = artwork ? QRect{artworkX, topPointer + m_effectiveArtworkMargins.top(), extent, extent} : QRect{};

    const int artworkMargin
        = artwork ? extent + m_effectiveArtworkMargins.left() + m_effectiveArtworkMargins.right() : ContentMargin;
    const int controlsMargin = metrics.controlsMargin;

    layout()->setContentsMargins(m_artworkOnLeft ? artworkMargin : controlsMargin, topPointer + ContentMargin,
                                 m_artworkOnLeft ? controlsMargin : artworkMargin, bottomPointer + ContentMargin);

    const QSize closeSize = m_close->sizeHint();
    const int closeX      = m_artworkOnLeft ? width() - closeSize.width() - 2 : 2;
    m_close->setGeometry({closeX, topPointer + 2, closeSize.width(), closeSize.height()});

    update();
}

void FilterExpansionWidget::scheduleLayoutUpdate()
{
    if(std::exchange(m_layoutPending, true)) {
        return;
    }

    QMetaObject::invokeMethod(
        this,
        [this]() {
            const int availableWidth = m_tracks->viewport()->width();
            int footerWidth{availableWidth};
            if(!m_stretchColumns) {
                QRect trackBounds;
                for(int track{0}; std::cmp_less(track, m_model->tracks().size()); ++track) {
                    trackBounds |= m_tracks->visualRect(m_model->indexForTrack(track));
                }
                if(trackBounds.isValid()) {
                    footerWidth = std::clamp(trackBounds.width(), 0, availableWidth);
                }
            }
            m_footer->setContentWidth(footerWidth);

            if(m_previewMode) {
                // QWidgetItem otherwise derives the height from the inner text layout
                setFixedHeight(heightForWidth(width()));
            }
            updateGeometry();
            Q_EMIT contentChanged();

            const auto* outer
                = parentWidget() ? qobject_cast<QAbstractItemView*>(parentWidget()->parentWidget()) : nullptr;
            if(!m_scrollAnchorKey.isEmpty() && outer && outer->verticalScrollBar()->value() == m_scrollAnchorScroll) {
                for(int track{0}; std::cmp_less(track, m_model->tracks().size()); ++track) {
                    if(m_model->tracks()[track].identityKey() == m_scrollAnchorKey) {
                        const auto index = m_model->indexForTrack(track);
                        const QRect rect = m_tracks->visualRect(index);
                        if(rect.isValid()) {
                            const int y = m_tracks->viewport()->mapTo(parentWidget(), rect.topLeft()).y();
                            Q_EMIT scrollAdjustmentRequested(y - m_scrollAnchorY);
                        }
                        break;
                    }
                }
            }
            m_scrollAnchorKey.clear();
            m_layoutPending = false;
        },
        Qt::QueuedConnection);
}

void FilterExpansionWidget::rememberScrollAnchor()
{
    if(m_previewMode || !parentWidget() || !m_scrollAnchorKey.isEmpty()) {
        return;
    }

    const QRect visible{m_tracks->viewport()->mapFrom(parentWidget(), QPoint{}), parentWidget()->size()};
    auto anchor = m_tracks->currentIndex();
    if(m_model->trackIndex(anchor) < 0 || !m_tracks->visualRect(anchor).intersects(visible)) {
        anchor                    = {};
        const auto visibleIndexes = m_tracks->visibleIndexes();
        for(const auto& index : visibleIndexes) {
            if(m_model->trackIndex(index) >= 0 && m_tracks->visualRect(index).intersects(visible)) {
                anchor = index;
                break;
            }
        }
    }

    const int track = m_model->trackIndex(anchor);
    if(track >= 0) {
        if(const auto* outer = qobject_cast<QAbstractItemView*>(parentWidget()->parentWidget())) {
            m_scrollAnchorScroll = outer->verticalScrollBar()->value();
        }
        m_scrollAnchorKey = m_model->tracks()[track].identityKey();
        m_scrollAnchorY   = m_tracks->viewport()->mapTo(parentWidget(), m_tracks->visualRect(anchor).topLeft()).y();
    }
}

FilterExpansionWidget::LayoutMetrics FilterExpansionWidget::layoutMetrics(int width) const
{
    const int pointerHeight = m_previewMode ? 0 : PointerHeight;
    LayoutMetrics metrics;
    metrics.artworkMargins = m_artworkMargins;
    metrics.controlsMargin = m_showCloseButton ? m_close->sizeHint().width() + ContentMargin : ContentMargin;

    const auto contentHeight = [&](int artworkWidth) {
        const int contentWidth = std::max(1, width - metrics.controlsMargin - artworkWidth);
        int height = pointerHeight + (2 * ContentMargin) + m_tracks->contentSizeForWidth(contentWidth).height();
        if(!m_footer->isHidden()) {
            height += m_footer->sizeHint().height() + layout()->spacing();
        }
        return height;
    };

    const int fontHeight       = fontMetrics().height();
    const int preferredExtent  = static_cast<int>(std::llround(fontHeight * 14.0 * m_artworkSize / 100.0));
    const int minimumExtent    = fontHeight * 6;
    const int minimumTextWidth = fontMetrics().horizontalAdvance(u"M"_s) * 25;

    if(m_artworkAutoMargins) {
        if(m_artworkOnLeft) {
            metrics.artworkMargins.setRight(std::max(ContentMargin, metrics.artworkMargins.right()));
        }
        else {
            metrics.artworkMargins.setLeft(std::max(ContentMargin, metrics.artworkMargins.left()));
        }
    }

    const int availableExtent = width - metrics.controlsMargin - minimumTextWidth;
    int extent
        = std::min(preferredExtent, availableExtent - metrics.artworkMargins.left() - metrics.artworkMargins.right());
    if(m_showArtwork && m_artworkAutoMargins) {
        // Measure the margin-free artwork before deciding whether it fills the height
        const int autoExtent = std::min(preferredExtent, availableExtent - ContentMargin);
        if(autoExtent >= minimumExtent && contentHeight(autoExtent + ContentMargin) <= pointerHeight + autoExtent) {
            extent = autoExtent;
            metrics.artworkMargins
                = m_artworkOnLeft ? QMargins{0, 0, ContentMargin, 0} : QMargins{ContentMargin, 0, 0, 0};
        }
    }
    if(m_showArtwork && extent >= minimumExtent) {
        metrics.artworkExtent = extent;
    }

    const int artworkWidth = metrics.artworkExtent > 0
                               ? metrics.artworkExtent + metrics.artworkMargins.left() + metrics.artworkMargins.right()
                               : ContentMargin;
    metrics.height         = contentHeight(artworkWidth);
    if(metrics.artworkExtent > 0) {
        metrics.height = std::max(metrics.height, pointerHeight + metrics.artworkExtent + metrics.artworkMargins.top()
                                                      + metrics.artworkMargins.bottom());
    }

    return metrics;
}

void FilterExpansionWidget::updatePalette()
{
    QPalette colours{QApplication::palette(this)};
    for(const auto group : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
        colours.setBrush(group, QPalette::Base, Qt::NoBrush);
        colours.setBrush(group, QPalette::AlternateBase, Qt::NoBrush);
        colours.setBrush(group, QPalette::Window, Qt::NoBrush);
    }
    m_tracks->setPalette(colours);
    m_footer->setPalette(colours);

    update();
}
} // namespace Fooyin::Filters

#include "moc_filterexpansionwidget.cpp"
