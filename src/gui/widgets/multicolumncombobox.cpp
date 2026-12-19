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

#include <gui/widgets/multicolumncombobox.h>

#include <QLayout>
#include <QListView>
#include <QScreen>
#include <QScrollBar>

using namespace Qt::StringLiterals;

namespace Fooyin {
class MultiColumnComboBoxPrivate
{
public:
    int m_maximumColumnCount{3};
    int m_preferredRowCount{16};
};

MultiColumnComboBox::MultiColumnComboBox(QWidget* parent)
    : QComboBox{parent}
    , p{std::make_unique<MultiColumnComboBoxPrivate>()}
{
    auto* list = new QListView(this);
    list->setFlow(QListView::TopToBottom);
    list->setWrapping(true);
    list->setResizeMode(QListView::Adjust);
    list->setUniformItemSizes(true);
    setView(list);

    list->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    list->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
}

MultiColumnComboBox::~MultiColumnComboBox() = default;

int MultiColumnComboBox::maximumColumnCount() const
{
    return p->m_maximumColumnCount;
}

void MultiColumnComboBox::setMaximumColumnCount(int count)
{
    p->m_maximumColumnCount = std::max(1, count);
}

int MultiColumnComboBox::preferredRowCount() const
{
    return p->m_preferredRowCount;
}

void MultiColumnComboBox::setPreferredRowCount(int count)
{
    p->m_preferredRowCount = std::max(1, count);
}

void MultiColumnComboBox::showPopup()
{
    auto* list = qobject_cast<QListView*>(view());
    if(!list || count() == 0) {
        QComboBox::showPopup();
        return;
    }

    list->ensurePolished();

    QSize cell;
    for(int row{0}; row < count(); ++row) {
        cell = cell.expandedTo(list->sizeHintForIndex(model()->index(row, modelColumn(), rootModelIndex())));
    }
    cell.rwidth() += fontMetrics().horizontalAdvance(u"  "_s);
    cell = cell.expandedTo(QSize{1, 1});

    const auto available    = screen()->availableGeometry().size();
    const int maxPopupWidth = std::max(1, available.width() - 16);
    cell.setWidth(std::min(cell.width(), maxPopupWidth));

    const int maxColumns   = std::clamp(maxPopupWidth / cell.width(), 1, p->m_maximumColumnCount);
    const int columns      = std::clamp(1 + ((count() - 1) / p->m_preferredRowCount), 1, maxColumns);
    const int maxRows      = std::max(1, available.height() / 2 / cell.height());
    const int rows         = std::min(1 + ((count() - 1) / columns), maxRows);
    const int scrollHeight = count() > rows * columns ? list->horizontalScrollBar()->sizeHint().height() : 0;

    const auto margins = list->window()->contentsMargins();
    const int popupWidth
        = std::clamp(width() - margins.left() - margins.right(), columns * cell.width(), maxPopupWidth);
    cell.setWidth(popupWidth / columns);

    list->setHorizontalScrollBarPolicy(scrollHeight > 0 ? Qt::ScrollBarAlwaysOn : Qt::ScrollBarAlwaysOff);
    list->setGridSize(cell);
    list->setFixedSize(popupWidth, (rows * cell.height()) + scrollHeight + 2);
    list->doItemsLayout();

    list->window()->layout()->activate();
    list->window()->setFixedSize(list->window()->sizeHint());

    QComboBox::showPopup();
}
} // namespace Fooyin

#include "gui/widgets/moc_multicolumncombobox.cpp"
