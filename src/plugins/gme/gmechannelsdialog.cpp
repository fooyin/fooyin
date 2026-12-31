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

#include "gmechannelsdialog.h"

#include "gmedefs.h"
#include "gmeinput.h"

#include <core/player/playercontroller.h>

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <utility>

namespace Fooyin::Gme {
GmeChannelsDialog::GmeChannelsDialog(PlayerController* player, GmeChannelNotifier* notifier, QWidget* parent)
    : QDialog{parent}
    , m_player{player}
    , m_notifier{notifier}
    , m_layout{new QGridLayout(this)}
{
    setWindowTitle(tr("GME Channels"));
    m_layout->setSizeConstraint(QLayout::SetFixedSize);

    QObject::connect(
        notifier, &GmeChannelNotifier::channelsChanged, this,
        [this](const std::weak_ptr<GmeChannels>& channels) {
            std::erase_if(m_decoders, [](const auto& decoder) { return decoder.expired(); });
            if(!channels.expired()) {
                m_decoders.push_back(channels);
            }
            refresh();
        },
        Qt::QueuedConnection);
    QObject::connect(player, &PlayerController::currentTrackChanged, this, &GmeChannelsDialog::refresh);
    QObject::connect(player, &PlayerController::playStateChanged, this, &GmeChannelsDialog::refresh);
}

void GmeChannelsDialog::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    refresh();
}

std::shared_ptr<GmeChannels> GmeChannelsDialog::currentChannels() const
{
    if(m_player->playState() == Player::PlayState::Stopped) {
        return {};
    }

    const auto track = m_player->currentTrack();
    for(const auto& decoder : m_decoders) {
        auto channels = decoder.lock();
        if(channels && channels->matches(track)) {
            return channels;
        }
    }
    return {};
}

void GmeChannelsDialog::refresh()
{
    const auto current = currentChannels();
    m_notifier->activeChannels.store(current);
    if(isHidden() || (current && current == m_current.lock())) {
        return;
    }

    m_current = current;
    if(!current && !m_checkboxes.empty() && m_player->playState() != Player::PlayState::Stopped
       && m_player->decoder() == InputName) {
        return;
    }

    const int count = current ? static_cast<int>(current->names.size()) : 0;
    if(!m_layout->count() || std::cmp_not_equal(count, m_checkboxes.size())) {
        setChannelCount(count);
    }

    if(!current) {
        return;
    }

    const unsigned muted = current->muted.load(std::memory_order_relaxed);
    for(size_t i{0}; i < m_checkboxes.size(); ++i) {
        auto* channel = m_checkboxes[i];
        const QSignalBlocker blocker{channel};
        const auto& name = current->names[i];
        channel->setText(name.isEmpty() ? tr("Channel %1").arg(i + 1) : name);
        channel->setChecked(!(muted & (1U << i)));
    }
}

void GmeChannelsDialog::setChannelCount(int count)
{
    m_checkboxes.clear();
    while(const auto* item = m_layout->takeAt(0)) {
        delete item->widget();
        delete item;
    }

    if(count == 0) {
        m_layout->addWidget(new QLabel(tr("No GME channels available"), this), 0, 0);
        return;
    }

    auto* buttons     = new QDialogButtonBox(QDialogButtonBox::Close, this);
    const auto* reset = buttons->addButton(tr("Unmute all"), QDialogButtonBox::ResetRole);
    QObject::connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    static constexpr int MaxRows = 8;

    const int columns = (count + MaxRows - 1) / MaxRows;
    const int rows    = (count + columns - 1) / columns;

    for(int i{0}; i < count; ++i) {
        const unsigned bit = 1U << i;

        auto* channel = new QCheckBox(this);
        m_checkboxes.push_back(channel);

        QObject::connect(channel, &QCheckBox::toggled, this, [this, bit](bool enabled) {
            if(const auto channels = m_current.lock()) {
                if(enabled) {
                    channels->muted.fetch_and(~bit, std::memory_order_relaxed);
                }
                else {
                    channels->muted.fetch_or(bit, std::memory_order_relaxed);
                }
            }
        });
        QObject::connect(reset, &QPushButton::clicked, channel, [channel] { channel->setChecked(true); });

        m_layout->addWidget(channel, i % rows, i / rows);
    }

    m_layout->addWidget(buttons, rows, 0, 1, -1);
}
} // namespace Fooyin::Gme

#include "moc_gmechannelsdialog.cpp"
