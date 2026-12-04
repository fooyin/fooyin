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

#include "lyricsview.h"

#include "lyricsdelegate.h"
#include "lyricsmodel.h"

#include <gui/scripting/richtextutils.h>
#include <gui/widgets/tooltip.h>
#include <gui/widgets/widgetbackground.h>
#include <utils/stringutils.h>

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QContextMenuEvent>
#include <QImage>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QScrollBar>
#include <QWheelEvent>

using namespace Qt::StringLiterals;

namespace {
QString alignmentToCss(const Qt::Alignment alignment)
{
    switch(alignment & Qt::AlignHorizontal_Mask) {
        case Qt::AlignRight:
            return u"right"_s;
        case Qt::AlignLeft:
            return u"left"_s;
        case Qt::AlignCenter:
        default:
            return u"center"_s;
    }
}
} // namespace

namespace Fooyin::Lyrics {
LyricsView::LyricsView(QWidget* parent)
    : QListView{parent}
    , m_background{new WidgetBackground(viewport())}
    , m_displayAlignment{Qt::AlignCenter}
    , m_edgeFadeEnabled{false}
    , m_edgeFadeSizePercent{10}
    , m_leftButtonDown{false}
    , m_dragSeeking{false}
    , m_suppressContextMenu{false}
    , m_suppressNextLeftRelease{false}
{
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setSelectionMode(QAbstractItemView::NoSelection);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setFocusPolicy(Qt::NoFocus);
    setUniformItemSizes(false);
    setResizeMode(QListView::Adjust);
    setWrapping(false);
    setFlow(QListView::TopToBottom);
    setFrameShape(QFrame::NoFrame);
    viewport()->setAutoFillBackground(false);

    m_displayDocument.setDocumentMargin(0);
    m_displayDocument.setUndoRedoEnabled(false);
    updateDisplayDocumentWidth();
    updateScrollSingleStep();
}

void LyricsView::setBackgroundConfig(const BackgroundConfig& config)
{
    m_background->setConfig(config);
}

void LyricsView::setBackgroundPixmap(const QPixmap& pixmap)
{
    m_background->setPixmap(pixmap);
}

void LyricsView::setDisplayAlignment(Qt::Alignment alignment)
{
    if(std::exchange(m_displayAlignment, alignment) == alignment) {
        return;
    }

    updateDisplayDocument();
    viewport()->update();
}

void LyricsView::setEdgeFadeEnabled(bool enabled)
{
    if(std::exchange(m_edgeFadeEnabled, enabled) == enabled) {
        return;
    }

    viewport()->update();
}

void LyricsView::setEdgeFadeSizePercent(int percent)
{
    percent = std::clamp(percent, 1, 50);
    if(std::exchange(m_edgeFadeSizePercent, percent) == percent) {
        return;
    }

    if(m_edgeFadeEnabled) {
        viewport()->update();
    }
}

void LyricsView::setDisplayMargins(const QMargins& margins)
{
    if(std::exchange(m_displayMargins, margins) == margins) {
        return;
    }

    updateDisplayDocumentWidth();
    viewport()->update();
}

void LyricsView::setDisplayString(const RichText& string)
{
    if(std::exchange(m_displayString, string) == string) {
        return;
    }

    updateDisplayDocument();
    viewport()->update();
}

bool LyricsView::isDragSeeking() const
{
    return m_dragSeeking;
}

void LyricsView::contextMenuEvent(QContextMenuEvent* event)
{
    if(m_suppressContextMenu) {
        m_suppressContextMenu = false;
        event->accept();
        return;
    }

    QListView::contextMenuEvent(event);
}

void LyricsView::paintEvent(QPaintEvent* event)
{
    QPainter painter{viewport()};
    painter.fillRect(event->rect(), backgroundBrush());
    m_background->draw(painter);

    if(!m_displayString.empty()) {
        const QRect textRect = viewport()->rect().adjusted(m_displayMargins.left(), m_displayMargins.top(),
                                                           -m_displayMargins.right(), -m_displayMargins.bottom());
        if(textRect.isEmpty()) {
            return;
        }

        const qreal docHeight = m_displayDocument.size().height();
        qreal textTop         = textRect.top();
        if(docHeight < textRect.height()) {
            textTop += (textRect.height() - docHeight) / 2.0;
        }

        painter.save();
        painter.setClipRect(textRect);
        painter.translate(textRect.left(), textTop);

        const QAbstractTextDocumentLayout::PaintContext context;
        m_displayDocument.documentLayout()->draw(&painter, context);

        painter.restore();
        return;
    }

    if(m_edgeFadeEnabled) {
        const qreal dpr = viewport()->devicePixelRatioF();
        QImage content{viewport()->size() * dpr, QImage::Format_ARGB32_Premultiplied};
        content.setDevicePixelRatio(dpr);
        content.fill(Qt::transparent);

        QPainter contentPainter{&content};
        contentPainter.setClipRect(event->rect());
        paintItems(contentPainter, event);
        paintEdgeFade(contentPainter);
        contentPainter.end();

        painter.drawImage(QPoint{}, content);
    }
    else {
        paintItems(painter, event);
    }

    const auto paintSeekLine = [this, &painter]() {
        // TODO: Make configurable
        QPen pen{palette().color(QPalette::Text)};
        pen.setStyle(Qt::DotLine);
        pen.setDashPattern({2.0, 4.0});
        pen.setCosmetic(true);
        pen.setWidth(1);

        painter.setOpacity(0.6);
        painter.setPen(pen);

        const int guideY = seekPosition(m_dragPos).y();
        painter.drawLine(0, guideY, viewport()->width(), guideY);
    };

    if(m_dragSeeking && isSeekableIndex(m_dragIndex)) {
        paintSeekLine();
    }
}

void LyricsView::mousePressEvent(QMouseEvent* event)
{
    if(event->button() == Qt::RightButton && m_dragSeeking) {
        clearDragPreview();
        m_leftButtonDown          = false;
        m_suppressContextMenu     = true;
        m_suppressNextLeftRelease = true;
        event->accept();
        return;
    }

    QListView::mousePressEvent(event);

    if(event->button() != Qt::LeftButton || !m_displayString.empty()) {
        event->ignore();
        return;
    }

    const QModelIndex index = seekableIndexAt(event->position().toPoint());
    if(!isSeekableIndex(index)) {
        return;
    }

    m_leftButtonDown = true;
    m_dragSeeking    = false;
    m_pressPos       = event->position().toPoint();
    m_dragPos        = m_pressPos;
    m_dragIndex      = index;
}

void LyricsView::mouseMoveEvent(QMouseEvent* event)
{
    QListView::mouseMoveEvent(event);

    if(!m_leftButtonDown || !(event->buttons() & Qt::LeftButton) || !m_displayString.empty()) {
        return;
    }

    const QPoint pos = event->position().toPoint();
    if(!m_dragSeeking && (m_pressPos - pos).manhattanLength() < QApplication::startDragDistance()) {
        return;
    }

    if(!m_dragSeeking) {
        m_dragSeeking = true;
        Q_EMIT dragSeekingChanged(true);
    }

    Q_EMIT userScrolling();
    updateDragPreview(pos);
}

void LyricsView::mouseReleaseEvent(QMouseEvent* event)
{
    if(event->button() == Qt::LeftButton && m_suppressNextLeftRelease) {
        m_suppressNextLeftRelease = false;
        event->accept();
        return;
    }

    QListView::mouseReleaseEvent(event);

    if(event->button() != Qt::LeftButton) {
        return;
    }

    const QPoint pos = seekPosition(event->position().toPoint());
    if(m_dragSeeking) {
        updateDragPreview(pos);
        Q_EMIT lineDragSeekRequested(m_dragIndex, pos);
        clearDragPreview();
        m_leftButtonDown = false;
        return;
    }

    const QModelIndex index = seekableIndexAt(pos);
    Q_EMIT lineClicked(index, pos);

    m_leftButtonDown = false;
    m_dragIndex      = QPersistentModelIndex{};
}

void LyricsView::resizeEvent(QResizeEvent* event)
{
    QListView::resizeEvent(event);
    updateDisplayDocumentWidth();
    Q_EMIT viewportResized();
}

void LyricsView::scrollContentsBy(const int dx, const int dy)
{
    QListView::scrollContentsBy(dx, dy);

    if((m_edgeFadeEnabled || m_background->hasImage() || backgroundBrush().gradient()) && (dx != 0 || dy != 0)) {
        viewport()->update();
    }
}

void LyricsView::updateGeometries()
{
    QListView::updateGeometries();
    updateScrollSingleStep();
}

void LyricsView::wheelEvent(QWheelEvent* event)
{
    Q_EMIT userScrolling();
    QListView::wheelEvent(event);
}

QPoint LyricsView::seekPosition(const QPoint& pos) const
{
    QPoint seekPos{pos};
    const QRect viewportRect = viewport()->rect();
    if(viewportRect.isEmpty()) {
        return seekPos;
    }

    seekPos.setX(std::clamp(seekPos.x(), viewportRect.left(), viewportRect.right()));
    seekPos.setY(std::clamp(seekPos.y(), viewportRect.top(), viewportRect.bottom()));
    return seekPos;
}

QModelIndex LyricsView::seekableIndexAt(const QPoint& pos) const
{
    const auto* model = this->model();
    if(!model || model->rowCount() <= 2) {
        return {};
    }

    const QPoint seekPos    = seekPosition(pos);
    const QModelIndex index = indexAt(seekPos);
    if(isSeekableIndex(index)) {
        return index;
    }

    if(index.isValid() && index.data(LyricsModel::IsPaddingRole).toBool()) {
        if(index.row() == 0) {
            return model->index(1, 0);
        }
        if(index.row() == model->rowCount({}) - 1) {
            return model->index(model->rowCount({}) - 2, 0);
        }
    }

    if(seekPos.y() < viewport()->rect().center().y()) {
        return model->index(1, 0);
    }

    return model->index(model->rowCount() - 2, 0);
}

bool LyricsView::isSeekableIndex(const QModelIndex& index) const
{
    return index.isValid() && !index.data(LyricsModel::IsPaddingRole).toBool();
}

QString LyricsView::seekText(const QModelIndex& index, const QPoint& pos) const
{
    if(!isSeekableIndex(index)) {
        return {};
    }

    auto timestamp = index.data(LyricsModel::TimestampRole).value<uint64_t>();

    const auto lyricsType = static_cast<Lyrics::Type>(index.data(LyricsModel::LyricsTypeRole).toInt());
    if(lyricsType == Lyrics::Type::SyncedWords) {
        if(const auto* delegate = qobject_cast<const LyricsDelegate*>(itemDelegate())) {
            const int wordIndex = delegate->wordIndexAt(index, pos, visualRect(index));
            if(wordIndex >= 0) {
                const auto words = index.data(LyricsModel::WordsRole).value<std::vector<ParsedWord>>();
                if(static_cast<size_t>(wordIndex) < words.size()) {
                    timestamp = words.at(static_cast<size_t>(wordIndex)).timestamp;
                }
            }
        }
    }

    return Utils::msToString(timestamp);
}

QBrush LyricsView::backgroundBrush() const
{
    if(const auto* lyricsModel = qobject_cast<const LyricsModel*>(model())) {
        return resolveBrush(lyricsModel->backgroundBrush(), palette(), palette().currentColorGroup(),
                            viewport()->rect());
    }

    return palette().color(QPalette::Base);
}

int LyricsView::edgeFadeHeight() const
{
    const int viewportHeight = viewport()->height();
    if(viewportHeight <= 1) {
        return 0;
    }

    return std::clamp((viewportHeight * m_edgeFadeSizePercent) / 100, 1, viewportHeight / 2);
}

int LyricsView::visiblePaddingHeight(const bool top) const
{
    if(!model() || model()->rowCount({}) <= 1) {
        return 0;
    }

    const int row                  = top ? 0 : model()->rowCount({}) - 1;
    const QModelIndex paddingIndex = model()->index(row, 0);
    if(!paddingIndex.isValid() || !paddingIndex.data(LyricsModel::IsPaddingRole).toBool()) {
        return 0;
    }

    const QRect visibleRect = visualRect(paddingIndex).intersected(viewport()->rect());
    return std::max(0, visibleRect.height());
}

void LyricsView::updateScrollSingleStep()
{
    int singleStep = std::max(1, fontMetrics().height());

    if(model()) {
        if(model()->rowCount({}) > 2) {
            const int firstRowHeight = sizeHintForIndex(model()->index(1, 0)).height();
            if(firstRowHeight > 0) {
                singleStep = firstRowHeight;
            }
        }
    }

    // QAbstractItemView derives the scrollbar step from item sizes in ScrollPerPixel mode.
    // The lyrics model's row 0 is synthetic padding for centering, so anchor manual scrolling
    // to the first real lyrics row instead of the padding height
    verticalScrollBar()->setSingleStep(singleStep);
}

void LyricsView::updateDisplayDocument()
{
    m_displayDocument.setHtml(u"<html><body style=\"margin:0;text-align:%1;\">%2</body></html>"_s.arg(
        alignmentToCss(m_displayAlignment), richTextToHtml(m_displayString, {}, m_displayAlignment)));
}

void LyricsView::updateDisplayDocumentWidth()
{
    const int width = std::max(0, viewport()->width() - m_displayMargins.left() - m_displayMargins.right());
    if(m_displayDocument.textWidth() != width) {
        m_displayDocument.setTextWidth(width);
    }
}

void LyricsView::paintItems(QPainter& painter, const QPaintEvent* event) const
{
    if(!model() || !itemDelegate()) {
        return;
    }

    QStyleOptionViewItem option;
    initViewItemOption(&option);
    option.widget = this;

    const QRect exposedRect = event->rect();
    for(int row{0}; row < model()->rowCount({}); ++row) {
        const QModelIndex index = model()->index(row, 0);
        const QRect itemRect    = visualRect(index);
        if(!itemRect.intersects(exposedRect)) {
            continue;
        }

        option.rect = itemRect;
        if(const QVariant font = index.data(Qt::FontRole); font.canConvert<QFont>()) {
            option.font = font.value<QFont>();
        }
        itemDelegateForIndex(index)->paint(&painter, option, index);
    }
}

void LyricsView::paintEdgeFade(QPainter& painter) const
{
    if(!model() || model()->rowCount({}) <= 0) {
        return;
    }

    const int fadeHeight = edgeFadeHeight();
    if(fadeHeight <= 0) {
        return;
    }

    const QRect viewportRect = viewport()->rect();
    if(viewportRect.height() <= fadeHeight) {
        return;
    }

    if(!verticalScrollBar()) {
        return;
    }

    int topFadeHeight{0};
    const int topPadding = visiblePaddingHeight(true);
    if(topPadding > 0) {
        topFadeHeight = std::min(fadeHeight, topPadding);
    }
    else {
        topFadeHeight = std::min(fadeHeight, verticalScrollBar()->value());
    }

    const QColor edgeColour{Qt::transparent};
    const QColor centreColour{Qt::black};
    painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);

    if(topFadeHeight > 0) {
        const QRect topRect{viewportRect.left(), viewportRect.top(), viewportRect.width(), topFadeHeight};
        QLinearGradient topGradient{topRect.topLeft(), topRect.bottomLeft()};
        topGradient.setColorAt(0.0, edgeColour);
        topGradient.setColorAt(1.0, centreColour);
        painter.fillRect(topRect, topGradient);
    }

    int bottomFadeHeight{0};
    const int bottomPadding = visiblePaddingHeight(false);
    if(bottomPadding > 0) {
        bottomFadeHeight = std::min(fadeHeight, bottomPadding);
    }
    else {
        bottomFadeHeight = std::min(fadeHeight, verticalScrollBar()->maximum() - verticalScrollBar()->value());
    }

    if(bottomFadeHeight > 0) {
        const QRect bottomRect{viewportRect.left(), viewportRect.bottom() - bottomFadeHeight + 1, viewportRect.width(),
                               bottomFadeHeight};
        QLinearGradient bottomGradient{bottomRect.topLeft(), bottomRect.bottomLeft()};
        bottomGradient.setColorAt(0.0, centreColour);
        bottomGradient.setColorAt(1.0, edgeColour);
        painter.fillRect(bottomRect, bottomGradient);
    }
}

void LyricsView::updateSeekToolTip()
{
    const QString text       = seekText(m_dragIndex, m_dragPos);
    const QRect viewportRect = viewport()->rect();
    if(text.isEmpty() || viewportRect.isEmpty()) {
        if(m_seekTip) {
            m_seekTip->deleteLater();
        }
        return;
    }

    if(!m_seekTip) {
        m_seekTip = new ToolTip(window());
        m_seekTip->raise();
        m_seekTip->show();
    }

    m_seekTip->setText(text);
    m_seekTip->setSubtext({});

    static constexpr int Spacing = 6;
    static constexpr int Margin  = 4;

    QPoint tipPos{m_dragPos};

    if(tipPos.y() - Spacing - m_seekTip->height() >= viewportRect.top() + Margin) {
        tipPos.setX(tipPos.x() - (m_seekTip->width() / 2));
        tipPos.setY(tipPos.y() - Spacing);
    }
    else {
        if(tipPos.x() > viewportRect.center().x()) {
            tipPos.rx() -= m_seekTip->width() + Spacing;
        }
        else {
            tipPos.rx() += Spacing;
        }
        tipPos.setY(std::min(viewportRect.bottom() - Margin, tipPos.y() + Spacing + m_seekTip->height()));
    }

    tipPos.setX(std::clamp(tipPos.x(), viewportRect.left() + Margin,
                           std::max(viewportRect.left() + Margin, viewportRect.right() - Margin - m_seekTip->width())));

    m_seekTip->setPosition(viewport()->mapTo(window(), tipPos));
}

void LyricsView::updateDragPreview(const QPoint& pos)
{
    const QPoint seekPos    = seekPosition(pos);
    const QModelIndex index = seekableIndexAt(seekPos);
    if(!isSeekableIndex(index)) {
        return;
    }

    m_dragPos   = seekPos;
    m_dragIndex = index;

    updateSeekToolTip();
    viewport()->update();
}

void LyricsView::clearDragPreview()
{
    const bool wasDragSeeking = std::exchange(m_dragSeeking, false);

    m_dragIndex = QPersistentModelIndex{};
    m_dragPos   = {};

    if(m_seekTip) {
        m_seekTip->deleteLater();
    }

    viewport()->update();

    if(wasDragSeeking) {
        Q_EMIT dragSeekingChanged(false);
    }
}
} // namespace Fooyin::Lyrics
