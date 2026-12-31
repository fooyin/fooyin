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

#include "radioguideview.h"

#include <gui/iconloader.h>
#include <gui/widgets/messagebanner.h>
#include <gui/widgets/widgetbackground.h>

#include <QApplication>
#include <QPaintEvent>
#include <QPainter>
#include <QStyle>
#include <QStyledItemDelegate>

constexpr auto BannerPaddingX = 12;
constexpr auto BannerPaddingY = 8;

namespace {
class RadioGuideDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        QStyleOptionViewItem opt{option};
        initStyleOption(&opt, index);
        Fooyin::WidgetBackground::clearDelegateBackground(opt);

        const QIcon icon     = opt.icon;
        const QStyle* style  = opt.widget ? opt.widget->style() : QApplication::style();
        const QRect iconRect = style->subElementRect(QStyle::SE_ItemViewItemDecoration, &opt, opt.widget);

        opt.icon = {};
        style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, opt.widget);

        Fooyin::Gui::drawItemViewIcon(painter, opt, icon, iconRect, opt.decorationAlignment);
    }
};

QRect textBoundingRect(const QFontMetrics& metrics, const QString& text, int maxWidth)
{
    maxWidth = std::max(1, maxWidth);
    return metrics.boundingRect(QRect{0, 0, maxWidth, 0}, Qt::AlignCenter | Qt::TextWordWrap, text);
}
} // namespace

namespace Fooyin::RadioBrowser {
RadioGuideView::RadioGuideView(QWidget* parent)
    : QTreeView{parent}
    , m_background{new WidgetBackground(viewport(), this)}
{
    viewport()->setAutoFillBackground(false);
    setItemDelegate(new RadioGuideDelegate(this));
}

void RadioGuideView::setBackgroundConfig(const BackgroundConfig& config)
{
    m_background->setConfig(config);
}

void RadioGuideView::setBackgroundPixmap(const QPixmap& pixmap)
{
    m_background->setPixmap(pixmap);
}

void RadioGuideView::restoreScrollPosition()
{
    m_restoredEntry = currentIndex();
    positionRestoredEntry();
}

void RadioGuideView::setStatusText(const QString& text)
{
    if(std::exchange(m_statusText, text) != text) {
        viewport()->update();
    }
}

void RadioGuideView::clearStatusText()
{
    setStatusText({});
}

void RadioGuideView::setErrorText(const QString& text)
{
    if(text.isEmpty()) {
        if(m_errorBanner) {
            m_errorBanner->deleteLater();
        }
        return;
    }

    ensureErrorBanner()->setText(text);
}

void RadioGuideView::clearErrorText()
{
    setErrorText({});
}

void RadioGuideView::showEvent(QShowEvent* event)
{
    QTreeView::showEvent(event);
    positionRestoredEntry();
}

void RadioGuideView::resizeEvent(QResizeEvent* event)
{
    QTreeView::resizeEvent(event);
    positionRestoredEntry();
}

void RadioGuideView::initViewItemOption(QStyleOptionViewItem* option) const
{
    QTreeView::initViewItemOption(option);
    if(m_background->hasImage()) {
        WidgetBackground::makeRowPaletteTransparent(option->palette);
    }
}

void RadioGuideView::paintEvent(QPaintEvent* event)
{
    {
        QPainter painter{viewport()};
        painter.fillRect(viewport()->rect(), palette().brush(QPalette::Base));
        m_background->draw(painter);
    }

    QTreeView::paintEvent(event);

    if(m_statusText.isEmpty()) {
        return;
    }

    QPainter painter{viewport()};
    painter.setRenderHint(QPainter::Antialiasing);

    const QRect viewportRect = viewport()->rect();

    if(!m_statusText.isEmpty()) {
        const int maxTextWidth = std::max(120, (viewportRect.width() * 4) / 5);
        QRect textRect         = textBoundingRect(painter.fontMetrics(), m_statusText, maxTextWidth);
        textRect.moveCenter(viewportRect.center());
        textRect.adjust(-BannerPaddingX, -BannerPaddingY, BannerPaddingX, BannerPaddingY);

        painter.setPen(Qt::NoPen);

        QColor background = palette().color(QPalette::Base);
        background.setAlpha(220);
        painter.setBrush(background);

        painter.drawRoundedRect(textRect, 4, 4);

        painter.setPen(palette().color(QPalette::Text));
        painter.drawText(textRect.adjusted(BannerPaddingX, BannerPaddingY, -BannerPaddingX, -BannerPaddingY),
                         Qt::AlignCenter | Qt::TextWordWrap, m_statusText);
    }

    if(m_errorBanner) {
        m_errorBanner->raise();
    }
}
MessageBanner* RadioGuideView::ensureErrorBanner()
{
    if(!m_errorBanner) {
        m_errorBanner = new MessageBanner(viewport());
        QObject::connect(m_errorBanner, &MessageBanner::closed, m_errorBanner, &QObject::deleteLater);
    }

    return m_errorBanner;
}

void RadioGuideView::positionRestoredEntry()
{
    if(!m_restoredEntry.isValid() || !isVisible()) {
        return;
    }

    const int height = rowHeight(m_restoredEntry);
    if(height <= 0 || viewport()->height() < 2 * height) {
        return;
    }

    const QModelIndex index = std::exchange(m_restoredEntry, QModelIndex{});
    if(index == currentIndex()) {
        scrollToTop();
        scrollTo(index, EnsureVisible);
    }
}
} // namespace Fooyin::RadioBrowser

#include "moc_radioguideview.cpp"
