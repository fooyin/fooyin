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

#include <QTabBar>
#include <QWidget>

#include <memory>

class QStyleOptionTab;

namespace Fooyin {
class FyTabBarPrivate;

/**
 * Multi-row tab bar based on QTabBar.
 * The size hint describes a single row. Use heightForWidth() to reserve space for all rows at the available width.
 * Qt styles that cast their widget argument to QTabBar may omit decoration or animations.
 */
class FyTabBar : public QWidget
{
    Q_OBJECT

public:
    explicit FyTabBar(QWidget* parent = nullptr);
    ~FyTabBar() override;

    using Shape             = QTabBar::Shape;
    using ButtonPosition    = QTabBar::ButtonPosition;
    using SelectionBehavior = QTabBar::SelectionBehavior;

    using enum QTabBar::Shape;
    using enum QTabBar::ButtonPosition;
    using enum QTabBar::SelectionBehavior;

    [[nodiscard]] Shape shape() const;
    void setShape(Shape shape);

    int addTab(const QString& text);
    int addTab(const QIcon& icon, const QString& text);

    int insertTab(int index, const QString& text);
    int insertTab(int index, const QIcon& icon, const QString& text);

    void removeTab(int index);
    void moveTab(int from, int to);

    [[nodiscard]] bool isTabEnabled(int index) const;
    void setTabEnabled(int index, bool enabled);

    [[nodiscard]] bool isTabVisible(int index) const;
    void setTabVisible(int index, bool visible);

    [[nodiscard]] QString tabText(int index) const;
    void setTabText(int index, const QString& text);

    [[nodiscard]] QColor tabTextColor(int index) const;
    void setTabTextColor(int index, const QColor& colour);

    [[nodiscard]] QIcon tabIcon(int index) const;
    void setTabIcon(int index, const QIcon& icon);

    [[nodiscard]] QString tabToolTip(int index) const;
    void setTabToolTip(int index, const QString& tip);

    [[nodiscard]] Qt::TextElideMode elideMode() const;
    void setElideMode(Qt::TextElideMode mode);

    [[nodiscard]] QVariant tabData(int index) const;
    void setTabData(int index, const QVariant& value);

    [[nodiscard]] QRect tabRect(int index) const;
    [[nodiscard]] int tabAt(const QPoint& position) const;

    [[nodiscard]] int currentIndex() const;
    [[nodiscard]] int count() const;

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;
    [[nodiscard]] bool hasHeightForWidth() const override;
    [[nodiscard]] int heightForWidth(int width) const override;

    [[nodiscard]] bool drawBase() const;
    void setDrawBase(bool drawBase);

    [[nodiscard]] QSize iconSize() const;
    void setIconSize(const QSize& size);

    [[nodiscard]] bool tabsClosable() const;
    void setTabsClosable(bool closable);

    [[nodiscard]] QWidget* tabButton(int index, ButtonPosition position) const;
    void setTabButton(int index, ButtonPosition position, QWidget* widget);

    [[nodiscard]] SelectionBehavior selectionBehaviorOnRemove() const;
    void setSelectionBehaviorOnRemove(SelectionBehavior behavior);

    [[nodiscard]] bool expanding() const;
    void setExpanding(bool enabled);

    [[nodiscard]] bool isMovable() const;
    void setMovable(bool movable);

    [[nodiscard]] bool documentMode() const;
    void setDocumentMode(bool enabled);

    [[nodiscard]] bool autoHide() const;
    void setAutoHide(bool hide);

    [[nodiscard]] bool changeCurrentOnDrag() const;
    void setChangeCurrentOnDrag(bool change);
    void clearHoverState();

Q_SIGNALS:
    void currentChanged(int index);
    void tabCloseRequested(int index);
    void tabMoved(int from, int to);
    void tabBarClicked(int index);
    void tabBarDoubleClicked(int index);

public Q_SLOTS:
    void setCurrentIndex(int index);

protected:
    [[nodiscard]] virtual QSize tabSizeHint(int index) const;
    [[nodiscard]] virtual QSize minimumTabSizeHint(int index) const;
    virtual void tabInserted(int index);
    virtual void tabRemoved(int index);
    virtual void tabLayoutChange();

    bool event(QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void changeEvent(QEvent* event) override;
    void timerEvent(QTimerEvent* event) override;
    virtual void initStyleOption(QStyleOptionTab* option, int tabIndex) const;

private:
    friend class FyTabBarPrivate;

    std::unique_ptr<FyTabBarPrivate> p;
};
} // namespace Fooyin
