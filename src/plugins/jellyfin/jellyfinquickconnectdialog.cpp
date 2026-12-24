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

#include "jellyfinquickconnectdialog.h"

#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QTimerEvent>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Fooyin::Jellyfin {
JellyfinQuickConnectDialog::JellyfinQuickConnectDialog(std::shared_ptr<NetworkAccessManager> network,
                                                       const QJsonObject& config, QWidget* parent)
    : QDialog{parent}
    , m_client{std::move(network), config, {}}
    , m_instructions{new QLabel(
          tr("On a device already signed in to Jellyfin, go to Settings → Quick Connect and enter the following code."),
          this)}
    , m_code{new QLabel(this)}
    , m_status{new QLabel(this)}
    , m_retry{new QPushButton(this)}
{
    setWindowTitle(tr("Jellyfin Quick Connect"));

    m_instructions->setWordWrap(true);
    m_code->setTextFormat(Qt::PlainText);
    m_code->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    m_code->setAlignment(Qt::AlignCenter);

    auto font{m_code->font()};
    font.setPixelSize(fontMetrics().height() * 2);
    font.setBold(true);
    font.setLetterSpacing(QFont::PercentageSpacing, 130);
    m_code->setFont(font);

    m_status->setTextFormat(Qt::PlainText);
    m_status->setWordWrap(true);
    m_status->setAlignment(Qt::AlignCenter);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    buttons->addButton(m_retry, QDialogButtonBox::ActionRole);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_instructions);
    layout->addWidget(m_code, 1);
    layout->addWidget(m_status);
    layout->addWidget(buttons);

    setMinimumWidth(fontMetrics().averageCharWidth() * 50);

    QObject::connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    QObject::connect(m_retry, &QPushButton::clicked, this, &JellyfinQuickConnectDialog::generateCode);
    QObject::connect(this, &QDialog::finished, this, [this] {
        m_poll.stop();
        m_secret.clear();
        m_client.shutdown();
    });

    generateCode();
}

QJsonObject JellyfinQuickConnectDialog::session() const
{
    return m_session;
}

void JellyfinQuickConnectDialog::timerEvent(QTimerEvent* event)
{
    if(event->timerId() != m_poll.timerId()) {
        QDialog::timerEvent(event);
        return;
    }

    m_poll.stop();

    m_client.checkQuickConnect(m_secret).then(this, [this](const Response& state) {
        if(!state || !state->value("Authenticated"_L1).isBool()) {
            showError(state ? tr("Invalid Jellyfin response.") : state.error());
            return;
        }
        if(!state->value("Authenticated"_L1).toBool()) {
            m_poll.start(3000, this);
            return;
        }

        m_status->setText(tr("Signing in…"));

        m_client.authenticateQuickConnect(std::exchange(m_secret, {})).then(this, [this](const Response& result) {
            if(!result) {
                showError(result.error());
                return;
            }
            m_session = *result;
            accept();
        });
    });
}

void JellyfinQuickConnectDialog::generateCode()
{
    m_retry->hide();
    m_instructions->show();
    m_code->show();

    m_status->setText(tr("Requesting a code…"));

    m_client.startQuickConnect().then(this, [this](const Response& result) {
        if(!result) {
            showError(result.error());
            return;
        }

        const auto code = result->value("Code"_L1).toString();
        m_secret        = result->value("Secret"_L1).toString();
        if(code.size() != 6 || m_secret.isEmpty()) {
            showError(tr("Invalid Jellyfin response."));
            return;
        }

        m_code->setText(code);
        m_status->setText(tr("Waiting for authorisation…"));
        m_poll.start(3000, this);
    });
}

void JellyfinQuickConnectDialog::showError(const QString& message)
{
    m_retry->setText(m_code->text().isEmpty() ? tr("Try Again") : tr("Generate New Code"));

    m_secret.clear();
    m_instructions->hide();
    m_code->hide();
    m_code->clear();
    m_status->setText(message);
    m_retry->show();
}
} // namespace Fooyin::Jellyfin
