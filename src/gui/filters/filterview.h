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

#include <gui/widgets/expandedtreeview.h>

#include <QBasicTimer>
#include <QPersistentModelIndex>

namespace Fooyin {
class WidgetBackground;
struct BackgroundConfig;

namespace Filters {
class FilterView : public ExpandedTreeView
{
    Q_OBJECT

public:
    explicit FilterView(QWidget* parent);

    using QAbstractItemView::scheduleDelayedItemsLayout;

    void cancelPendingCollapse();

    void setCollapseDelayEnabled(bool enabled);
    void setBackgroundConfig(const BackgroundConfig& config);
    void setBackgroundPixmap(const QPixmap& pixmap);

Q_SIGNALS:
    void displayChanged();
    void collapseRequested();

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void timerEvent(QTimerEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    WidgetBackground* m_background;
    bool m_delayCollapse;
    QBasicTimer m_collapseTimer;
    QPersistentModelIndex m_collapseIndex;
};
} // namespace Filters
} // namespace Fooyin
