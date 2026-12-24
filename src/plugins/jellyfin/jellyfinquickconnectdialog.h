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

#pragma once

#include "jellyfinclient.h"

#include <QBasicTimer>
#include <QDialog>

class QLabel;

namespace Fooyin::Jellyfin {
class JellyfinQuickConnectDialog : public QDialog
{
    Q_OBJECT

public:
    JellyfinQuickConnectDialog(std::shared_ptr<NetworkAccessManager> network, const QJsonObject& config,
                               QWidget* parent);

    [[nodiscard]] QJsonObject session() const;

protected:
    void timerEvent(QTimerEvent* event) override;

private:
    void generateCode();
    void showError(const QString& message);

    JellyfinClient m_client;
    QLabel* m_instructions;
    QLabel* m_code;
    QLabel* m_status;
    QPushButton* m_retry;
    QBasicTimer m_poll;
    QString m_secret;
    QJsonObject m_session;
};
} // namespace Fooyin::Jellyfin
