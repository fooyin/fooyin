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

#pragma once

#include <QDialog>

#include <memory>
#include <vector>

class QCheckBox;
class QGridLayout;

namespace Fooyin {
class PlayerController;

namespace Gme {
class GmeChannelNotifier;
struct GmeChannels;

class GmeChannelsDialog : public QDialog
{
    Q_OBJECT

public:
    GmeChannelsDialog(PlayerController* player, GmeChannelNotifier* notifier, QWidget* parent);

protected:
    void showEvent(QShowEvent* event) override;

private:
    [[nodiscard]] std::shared_ptr<GmeChannels> currentChannels() const;
    void refresh();
    void setChannelCount(int count);

    PlayerController* m_player;
    GmeChannelNotifier* m_notifier;
    QGridLayout* m_layout;
    std::vector<QCheckBox*> m_checkboxes;
    std::vector<std::weak_ptr<GmeChannels>> m_decoders;
    std::weak_ptr<GmeChannels> m_current;
};
} // namespace Gme
} // namespace Fooyin
