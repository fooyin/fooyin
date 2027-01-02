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

#include "systemtrayicon.h"

#include <core/playback/streamrecorder.h>
#include <gui/guiconstants.h>
#include <gui/iconloader.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>

#include <QMenu>
#include <QPainter>

namespace Fooyin {
SystemTrayIcon::SystemTrayIcon(ActionManager* actionManager, StreamRecorder* recorder, QObject* parent)
    : QSystemTrayIcon{parent}
    , m_recording{recorder->recording()}
    , m_menu{std::make_unique<QMenu>()}
{
    refreshIcon();
    QObject::connect(recorder, &StreamRecorder::changed, this, [this, recorder] {
        if(m_recording != recorder->recording()) {
            m_recording = recorder->recording();
            refreshIcon();
        }
    });

    auto* stop      = actionManager->command(Constants::Actions::Stop)->action();
    auto* prev      = actionManager->command(Constants::Actions::Previous)->action();
    auto* playPause = actionManager->command(Constants::Actions::PlayPause)->action();
    auto* next      = actionManager->command(Constants::Actions::Next)->action();
    auto* mute      = actionManager->command(Constants::Actions::Mute)->action();
    auto* quit      = actionManager->command(Constants::Actions::Exit)->action();

    m_menu->addAction(stop);
    m_menu->addAction(prev);
    m_menu->addAction(playPause);
    m_menu->addAction(next);
    m_menu->addSeparator();
    m_menu->addAction(mute);
    m_menu->addSeparator();
    m_menu->addAction(quit);

    setContextMenu(m_menu.get());

    QObject::connect(this, &QSystemTrayIcon::activated, this, [this, playPause](const auto reason) {
        switch(reason) {
            case DoubleClick:
            case Trigger:
                Q_EMIT toggleVisibility();
                break;
            case MiddleClick:
                playPause->trigger();
                break;
            default:
                break;
        }
    });
}

void SystemTrayIcon::refreshIcon()
{
    const auto icon = Gui::applicationIcon();
    if(!m_recording) {
        setIcon(icon);
        return;
    }

    QIcon badged;
    for(const int size : {16, 22, 24, 32, 48, 64, 128}) {
        QPixmap pixmap{size, size};
        pixmap.fill(Qt::transparent);
        QPainter painter{&pixmap};
        icon.paint(&painter, pixmap.rect());
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen{Qt::white, size / 20.0});
        painter.setBrush(Qt::red);
        painter.drawEllipse(QPointF{size * 0.75, size * 0.75}, size * 0.21, size * 0.21);
        painter.end();
        badged.addPixmap(pixmap);
    }
    setIcon(badged);
}
} // namespace Fooyin
