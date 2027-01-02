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

#include <gui/widgets/messagebanner.h>

#include <QEvent>
#include <QGridLayout>
#include <QLabel>
#include <QPaintEvent>
#include <QPainter>
#include <QPen>
#include <QScopedValueRollback>
#include <QSizePolicy>
#include <QStyle>
#include <QToolButton>

constexpr auto BannerMargin  = 8;
constexpr auto MaxWidthRatio = 0.9;

namespace {
QColor blend(const QColor& first, const QColor& second, const double firstWeight)
{
    const double weight = std::clamp(firstWeight, 0.0, 1.0);
    return QColor::fromRgbF((first.redF() * weight) + (second.redF() * (1.0 - weight)),
                            (first.greenF() * weight) + (second.greenF() * (1.0 - weight)),
                            (first.blueF() * weight) + (second.blueF() * (1.0 - weight)));
}
} // namespace

namespace Fooyin {
class MessageBannerPrivate
{
public:
    explicit MessageBannerPrivate(MessageBanner* self)
        : m_self{self}
        , m_layout{new QGridLayout(self)}
        , m_label{new QLabel(self)}
        , m_closeButton{new QToolButton(self)}
    { }

    void updatePosition()
    {
        const auto* parent = m_self->parentWidget();
        if(!parent || !m_self->isVisible() || m_updatingPosition) {
            return;
        }

        const QScopedValueRollback updating{m_updatingPosition, true};

        const auto margins    = m_layout->contentsMargins();
        const int textWidth   = m_label->fontMetrics().size(0, m_label->text()).width();
        const int buttonWidth = m_closeButton->isHidden() ? 0 : m_closeButton->sizeHint().width();
        const int headerWidth
            = margins.left() + textWidth + m_layout->horizontalSpacing() + buttonWidth + margins.right();
        const auto maxWidth      = static_cast<int>(parent->width() * MaxWidthRatio);
        const int preferredWidth = std::max(headerWidth, m_self->sizeHint().width());
        const int width          = std::max(m_self->minimumSizeHint().width(), std::min(preferredWidth, maxWidth));
        const int height         = m_layout->totalHeightForWidth(width);
        const int y              = m_position == MessageBanner::Position::Top
                                     ? BannerMargin
                                     : std::max(BannerMargin, parent->height() - height - BannerMargin);
        m_self->setGeometry((parent->width() - width) / 2, y, width, height);
        m_self->raise();
    }

    MessageBanner* m_self;
    QGridLayout* m_layout;
    QLabel* m_label;
    QToolButton* m_closeButton;
    MessageBanner::Position m_position{MessageBanner::Position::Bottom};
    bool m_updatingPosition{false};
};

MessageBanner::MessageBanner(QWidget* parent)
    : QWidget{parent}
    , p{std::make_unique<MessageBannerPrivate>(this)}
{
    setAttribute(Qt::WA_TranslucentBackground);
    setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Minimum);

    p->m_label->setWordWrap(true);
    p->m_label->setTextFormat(Qt::PlainText);
    p->m_label->setAlignment(Qt::AlignCenter);
    p->m_label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Minimum);

    p->m_closeButton->setAutoRaise(true);
    p->m_closeButton->setCursor(Qt::PointingHandCursor);
    p->m_closeButton->setIcon(style()->standardIcon(QStyle::SP_DialogCloseButton));
    p->m_closeButton->setToolTip(tr("Dismiss"));

    QObject::connect(p->m_closeButton, &QToolButton::clicked, this, [this] {
        hide();
        Q_EMIT closed();
    });

    p->m_layout->setContentsMargins(12, 8, 8, 8);
    p->m_layout->addWidget(p->m_label, 0, 0);
    p->m_layout->addWidget(p->m_closeButton, 0, 1, Qt::AlignTop);
    p->m_layout->setColumnStretch(0, 1);

    if(parent) {
        parent->installEventFilter(this);
    }

    hide();
}

MessageBanner::~MessageBanner() = default;

void MessageBanner::setPosition(Position position)
{
    p->m_position = position;
    p->updatePosition();
}

void MessageBanner::setDismissible(bool dismissible)
{
    p->m_closeButton->setVisible(dismissible);
    p->m_layout->setContentsMargins(12, 8, dismissible ? 8 : 12, 8);
    p->updatePosition();
}

void MessageBanner::addWidget(QWidget* widget)
{
    p->m_layout->addWidget(widget, p->m_layout->rowCount(), 0, 1, 2, Qt::AlignHCenter);
}

void MessageBanner::setText(const QString& text)
{
    p->m_label->setText(text);
    setVisible(!text.isEmpty());
    p->updatePosition();
}

void MessageBanner::clear()
{
    setText({});
}

QString MessageBanner::text() const
{
    return p->m_label->text();
}

bool MessageBanner::eventFilter(QObject* watched, QEvent* event)
{
    if(watched == parent() && event->type() == QEvent::Resize) {
        p->updatePosition();
    }
    return QWidget::eventFilter(watched, event);
}

bool MessageBanner::event(QEvent* event)
{
    const bool handled = QWidget::event(event);
    if(event->type() == QEvent::Show || event->type() == QEvent::Move || event->type() == QEvent::LayoutRequest) {
        p->updatePosition();
    }
    return handled;
}

void MessageBanner::paintEvent(QPaintEvent* event)
{
    QWidget::paintEvent(event);

    QPainter painter{this};
    painter.setRenderHint(QPainter::Antialiasing);

    const QColor base = palette().color(QPalette::Base);
    const QColor text = palette().color(QPalette::Text);

    QColor background = blend(base, text, base.lightnessF() < 0.5 ? 0.78 : 0.9);
    background.setAlpha(246);

    QColor border = palette().color(QPalette::Highlight);
    border.setAlpha(190);

    painter.setPen(QPen{border, 1});
    painter.setBrush(background);
    painter.drawRoundedRect(QRectF{rect()}.adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
}
} // namespace Fooyin

#include "gui/widgets/moc_messagebanner.cpp"
