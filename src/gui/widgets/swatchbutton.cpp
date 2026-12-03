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

#include "swatchbutton.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QJsonDocument>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QStyle>
#include <QStyleOptionFocusRect>
#include <QStyleOptionToolButton>

using namespace Qt::StringLiterals;

constexpr auto BrushMimeType = "application/x-fooyin-brush"_L1;

namespace Fooyin {
namespace {
std::optional<BrushSource> readClipboardSource(const QMimeData* data)
{
    if(!data) {
        return {};
    }

    if(data->hasFormat(BrushMimeType)) {
        const auto json = QJsonDocument::fromJson(data->data(BrushMimeType));
        if(json.isObject()) {
            if(const auto brush = readBrushSource(json.object(), QString{})) {
                return *brush;
            }
        }
        return {};
    }

    if(data->hasColor()) {
        const auto colour = data->colorData().value<QColor>();
        if(colour.isValid()) {
            return colour;
        }
    }

    const auto text = data->text().trimmed();
    if(text.startsWith(u'#') && (text.size() == 7 || text.size() == 9)) {
        const QColor colour{text};
        if(colour.isValid()) {
            return colour;
        }
    }

    const auto json = QJsonDocument::fromJson(text.toUtf8());
    if(json.isObject()) {
        if(const auto brush = readBrushSource(json.object(), QString{})) {
            return *brush;
        }
    }
    return {};
}
} // namespace

void paintBrushSwatch(QPainter& painter, const BrushSource& brush, const QPalette& palette, QPalette::ColorGroup group,
                      const QRectF& bounds)
{
    painter.save();
    painter.setClipRect(bounds);

    for(int y{0}; y < bounds.height(); y += 8) {
        for(int x{0}; x < bounds.width(); x += 8) {
            painter.fillRect(QRectF{bounds.left() + x, bounds.top() + y, 8, 8},
                             ((x + y) / 8) % 2 ? QColor{160, 160, 160} : QColor{220, 220, 220});
        }
    }

    painter.fillRect(bounds, resolveBrush(brush, palette, group, bounds));
    painter.setPen(palette.color(group, QPalette::Mid));
    painter.drawRect(bounds.adjusted(0.5, 0.5, -0.5, -0.5));
    painter.restore();
}

QIcon brushSourceIcon(const BrushSource& brush, const QPalette& palette, QPalette::ColorGroup group, qreal ratio,
                      const QSize& size)
{
    QPixmap pixmap{size * ratio};
    pixmap.setDevicePixelRatio(ratio);
    pixmap.fill(Qt::transparent);

    QPainter painter{&pixmap};
    paintBrushSwatch(painter, brush, palette, group, QRectF{QPointF{}, size});

    QIcon icon;
    for(const auto mode : {QIcon::Normal, QIcon::Disabled, QIcon::Active, QIcon::Selected}) {
        icon.addPixmap(pixmap, mode, QIcon::Off);
        icon.addPixmap(pixmap, mode, QIcon::On);
    }
    return icon;
}

SwatchButton::SwatchButton(QWidget* parent)
    : QAbstractButton{parent}
    , m_clipboardMode{ClipboardMode::Colour}
    , m_source{QColor{}}
    , m_copyAction{new QAction(tr("Copy"), this)}
    , m_pasteAction{new QAction(tr("Paste"), this)}
{
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

    m_copyAction->setShortcut(QKeySequence::Copy);
    m_copyAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    m_pasteAction->setShortcut(QKeySequence::Paste);
    m_pasteAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);

    auto* owner = parent ? parent : this;
    owner->addActions({m_copyAction, m_pasteAction});
    owner->setContextMenuPolicy(Qt::CustomContextMenu);

    QObject::connect(owner, &QWidget::customContextMenuRequested, this,
                     [this, owner](const QPoint& pos) { showContextMenu(owner->mapToGlobal(pos)); });
    QObject::connect(m_copyAction, &QAction::triggered, this, &SwatchButton::copySource);
    QObject::connect(m_pasteAction, &QAction::triggered, this, &SwatchButton::pasteSource);
    QObject::connect(QApplication::clipboard(), &QClipboard::dataChanged, this, &SwatchButton::updateClipboardActions);

    updateClipboardActions();
}

void SwatchButton::setClipboardSource(const BrushSource& source, ClipboardMode mode)
{
    m_clipboardMode = mode;
    m_source        = source;
    updateClipboardActions();
}

QSize SwatchButton::sizeHint() const
{
    return {120, fontMetrics().height() + 8};
}

QSize SwatchButton::minimumSizeHint() const
{
    return {20, fontMetrics().height() + 8};
}

bool SwatchButton::event(QEvent* event)
{
    if(event->type() == QEvent::ContextMenu && (!parentWidget() || parentWidget()->isEnabled())) {
        showContextMenu(static_cast<QContextMenuEvent*>(event)->globalPos());
        event->accept();
        return true;
    }
    return QAbstractButton::event(event);
}

void SwatchButton::paintBackground(QPainter& painter) const
{
    QStyleOptionToolButton option;
    option.initFrom(this);

    option.state |= QStyle::State_AutoRaise;
    if(isDown()) {
        option.state |= QStyle::State_Sunken;
    }
    style()->drawPrimitive(QStyle::PE_PanelButtonTool, &option, &painter, this);
}

void SwatchButton::paintFocus(QPainter& painter) const
{
    if(hasFocus()) {
        QStyleOptionFocusRect focus;
        focus.initFrom(this);

        focus.rect = rect().adjusted(1, 1, -1, -1);
        style()->drawPrimitive(QStyle::PE_FrameFocusRect, &focus, &painter, this);
    }
}

void SwatchButton::paintEvent(QPaintEvent* /*event*/)
{
    QPainter painter{this};
    paintBackground(painter);

    const QRect swatch = rect().adjusted(4, 2, -4, -2);
    icon().paint(&painter, swatch);

    if(!isEnabled()) {
        QColor overlay = palette().color(QPalette::Disabled, QPalette::Window);
        overlay.setAlpha(160);
        painter.fillRect(swatch, overlay);
        painter.setPen(palette().color(QPalette::Disabled, QPalette::Mid));
        painter.drawRect(swatch.adjusted(0, 0, -1, -1));
    }

    paintFocus(painter);
}

std::optional<BrushSource> SwatchButton::clipboardSource() const
{
    auto source = readClipboardSource(QApplication::clipboard()->mimeData());
    if(!source) {
        return {};
    }
    if(m_clipboardMode == ClipboardMode::Colour && !std::holds_alternative<QColor>(*source)) {
        return {};
    }
    if(m_clipboardMode == ClipboardMode::Palette && std::holds_alternative<LinearGradientSource>(*source)) {
        return {};
    }
    return source;
}

void SwatchButton::updateClipboardActions()
{
    const auto* colour = std::get_if<QColor>(&m_source);
    m_copyAction->setEnabled(!colour || colour->isValid());
    m_pasteAction->setEnabled(clipboardSource().has_value());
}

void SwatchButton::showContextMenu(const QPoint& globalPos)
{
    updateClipboardActions();

    auto* menu = new QMenu(parentWidget() ? parentWidget() : this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->addActions({m_copyAction, m_pasteAction});
    menu->popup(globalPos);
}

void SwatchButton::copySource()
{
    const auto* colour = std::get_if<QColor>(&m_source);
    if(colour && !colour->isValid()) {
        return;
    }

    const auto json = QJsonDocument{brushSourceToJson(m_source)}.toJson(QJsonDocument::Compact);

    auto* mimeData = new QMimeData();
    mimeData->setData(BrushMimeType, json);
    if(colour) {
        mimeData->setColorData(*colour);
        mimeData->setText(colour->name(QColor::HexArgb));
    }
    else {
        mimeData->setText(QString::fromUtf8(json));
    }
    QApplication::clipboard()->setMimeData(mimeData);
}

void SwatchButton::pasteSource()
{
    if(const auto source = clipboardSource()) {
        Q_EMIT pasteRequested(*source);
    }
}
} // namespace Fooyin

#include "moc_swatchbutton.cpp"
