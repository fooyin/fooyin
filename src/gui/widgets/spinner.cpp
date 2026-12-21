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

#include <gui/widgets/spinner.h>

#include <QPainter>
#include <QTimerEvent>

namespace Fooyin {
Spinner::Spinner(QWidget* parent)
    : QLabel{parent}
    , m_angle{0}
{
    setAlignment(Qt::AlignCenter);
    setFixedSize(fontMetrics().height(), fontMetrics().height());
}

void Spinner::start()
{
    clear();
    m_angle = 0;
    m_timer.start(75, this);
    update();
}

void Spinner::stop()
{
    m_timer.stop();
    update();
}

void Spinner::paintEvent(QPaintEvent* event)
{
    if(!m_timer.isActive()) {
        QLabel::paintEvent(event);
        return;
    }

    const int side = std::min(width(), height());
    QRect bounds{0, 0, side, side};
    bounds.moveCenter(rect().center());

    QPainter painter{this};
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen{palette().color(QPalette::Highlight), 2, Qt::SolidLine, Qt::RoundCap});
    painter.drawArc(bounds.adjusted(2, 2, -2, -2), m_angle * 16, 260 * 16);
}

void Spinner::timerEvent(QTimerEvent* event)
{
    if(event->timerId() != m_timer.timerId()) {
        QLabel::timerEvent(event);
        return;
    }

    m_angle = (m_angle + 330) % 360;
    update();
}
} // namespace Fooyin
