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

#include "recordingsdelegate.h"

#include "recordingsmodel.h"

#include <gui/guiconstants.h>
#include <gui/guiutils.h>
#include <gui/iconloader.h>
#include <gui/widgets/widgetbackground.h>

#include <QAbstractItemView>
#include <QApplication>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>

#include <algorithm>

namespace Fooyin {
namespace {
QRect buttonRect(const QStyleOptionViewItem& opt)
{
    const int side = std::min(opt.rect.height(), opt.fontMetrics.height() + 12);
    return QStyle::alignedRect(opt.direction, Qt::AlignRight | Qt::AlignVCenter, {side, side}, opt.rect);
}

bool canSave(const QModelIndex& index)
{
    return !index.data(RecordingsModel::Saved).toBool() && !index.data(RecordingsModel::Pending).toBool();
}
} // namespace

RecordingsDelegate::RecordingsDelegate(QAbstractItemView* view)
    : QStyledItemDelegate{view}
    , m_view{view}
{ }

void RecordingsDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const
{
    QStyleOptionViewItem opt{option};
    initStyleOption(&opt, index);

    auto title          = opt.text.split(QChar::LineSeparator);
    const auto duration = index.data(RecordingsModel::Duration).toString();

    opt.text.clear();

    WidgetBackground::clearDelegateBackground(opt);

    const QStyle* style = opt.widget ? opt.widget->style() : QApplication::style();
    style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, opt.widget);

    const QRect button = buttonRect(opt);
    const bool saved   = index.data(RecordingsModel::Saved).toBool();
    const bool enabled = canSave(index);
    const bool hovered = enabled && m_hovered == index && opt.state.testFlag(QStyle::State_MouseOver);
    const auto icon    = Gui::iconFromTheme(saved ? Constants::Icons::Apply : Constants::Icons::Save, opt.palette);
    const int size     = style->pixelMetric(QStyle::PM_SmallIconSize, &opt, opt.widget);

    if(hovered) {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(opt.palette.color(QPalette::ButtonText));
        painter->setBrush(opt.palette.color(QPalette::Button));
        painter->drawRoundedRect(button.adjusted(0, 0, -1, -1), 3, 3);
        painter->restore();
    }

    QStyleOptionViewItem iconOption{opt};
    if(!enabled) {
        iconOption.state &= ~QStyle::State_Enabled;
    }

    const QRect iconRect = QStyle::alignedRect(opt.direction, Qt::AlignCenter, {size, size}, button);
    Gui::drawItemViewIcon(painter, iconOption, icon, iconRect, Qt::AlignCenter,
                          hovered ? QPalette::ButtonText : QPalette::NoRole);

    const auto& fm   = opt.fontMetrics;
    const int margin = Gui::itemViewTextMargin(opt.widget, &opt);

    QRect text = QStyle::visualRect(opt.direction, opt.rect, Gui::itemViewTextRect(opt));
    text.setTop(opt.rect.top());
    text.setBottom(opt.rect.bottom());
    text.adjust(0, 0, -button.width(), 0);

    if(text.isEmpty()) {
        return;
    }

    const bool active  = index.data(RecordingsModel::Active).toBool();
    const int dotWidth = active ? fm.horizontalAdvance(QStringLiteral("● ")) : 0;
    auto measure{duration};
    if(active) {
        std::ranges::replace_if(measure, [](QChar ch) { return ch.isDigit(); }, QChar{u'8'});
    }
    const int width = std::min(text.width(), dotWidth + fm.size(0, measure).width() + 1);

    const QRect titleRect = text.adjusted(0, 0, -width - margin, 0);
    QRect durationRect    = text.adjusted(text.width() - width, 0, 0, 0);

    const auto role = opt.state.testFlag(QStyle::State_Selected) ? Gui::itemViewSelectionTextRole(opt) : QPalette::Text;

    painter->save();
    painter->setFont(opt.font);
    painter->setPen(opt.palette.color(role));

    if(titleRect.isValid()) {
        for(auto& line : title) {
            line = fm.elidedText(line, Qt::ElideRight, titleRect.width());
        }
        painter->drawText(QStyle::visualRect(opt.direction, opt.rect, titleRect),
                          QStyle::visualAlignment(opt.direction, Qt::AlignLeft) | Qt::AlignVCenter, title.join(u'\n'));
    }
    if(active) {
        painter->setPen(Qt::red);
        painter->drawText(QStyle::visualRect(opt.direction, opt.rect, durationRect),
                          QStyle::visualAlignment(opt.direction, Qt::AlignLeft) | Qt::AlignVCenter,
                          QStringLiteral("●"));
        durationRect.adjust(dotWidth, 0, 0, 0);
        painter->setPen(opt.palette.color(role));
    }

    painter->drawText(QStyle::visualRect(opt.direction, opt.rect, durationRect),
                      QStyle::visualAlignment(opt.direction, Qt::AlignRight) | Qt::AlignVCenter, duration);
    painter->restore();
}

QSize RecordingsDelegate::sizeHint(const QStyleOptionViewItem& option, const QModelIndex& /*index*/) const
{
    const auto& fm = option.fontMetrics;
    return Gui::itemViewTextSizeHint(option, {0, fm.height() + fm.lineSpacing()});
}

bool RecordingsDelegate::helpEvent(QHelpEvent* event, QAbstractItemView* view, const QStyleOptionViewItem& option,
                                   const QModelIndex& index)
{
    const QRect rect = buttonRect(option);
    if(rect.contains(event->pos())) {
        const QString tip = index.data(RecordingsModel::Saved).toBool()   ? tr("Saved")
                          : index.data(RecordingsModel::Pending).toBool() ? tr("Will save when finished")
                          : index.data(RecordingsModel::Active).toBool()  ? tr("Save when finished")
                                                                          : tr("Save");
        QToolTip::showText(event->globalPos(), tip, view->viewport(), rect);
        return true;
    }
    return QStyledItemDelegate::helpEvent(event, view, option, index);
}

bool RecordingsDelegate::editorEvent(QEvent* event, QAbstractItemModel* /*model*/, const QStyleOptionViewItem& option,
                                     const QModelIndex& index)
{
    const auto type = event->type();
    if(type != QEvent::MouseMove && type != QEvent::MouseButtonPress && type != QEvent::MouseButtonRelease) {
        return false;
    }

    const auto* mouse = static_cast<QMouseEvent*>(event);
    const bool over   = buttonRect(option).contains(mouse->position().toPoint()) && canSave(index);
    if(type == QEvent::MouseMove) {
        const QModelIndex hovered = over ? index : QModelIndex{};
        if(m_hovered != hovered) {
            m_view->update(m_hovered);
            m_hovered = hovered;
            m_view->update(m_hovered);
        }
        return false;
    }

    if(mouse->button() != Qt::LeftButton) {
        return false;
    }

    if(type == QEvent::MouseButtonPress) {
        m_pressed = over ? index : QModelIndex{};
        return over;
    }

    const bool clicked = over && m_pressed == index;
    m_pressed          = QModelIndex{};
    if(clicked) {
        Q_EMIT saveRequested(index.data(RecordingsModel::RecordingId).toULongLong());
    }
    return clicked;
}
} // namespace Fooyin
