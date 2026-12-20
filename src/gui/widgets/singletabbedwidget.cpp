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

#include <gui/widgets/singletabbedwidget.h>

#include "splitters/fytabbar.h"

#include <gui/widgets/editabletabbar.h>

#include <QApplication>
#include <QIcon>
#include <QKeyEvent>
#include <QPointer>
#include <QScreen>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStyleOption>
#include <QStylePainter>
#include <QVBoxLayout>

namespace {
QSize basicSize(const QSize& lc, const QSize& rc, const QSize& widgetSize, const QSize& tabSize)
{
    return {std::max(widgetSize.width(), tabSize.width() + rc.width() + lc.width()),
            widgetSize.height() + (std::max(rc.height(), std::max(lc.height(), tabSize.height())))};
}

void initStyleBaseOption(QStyleOptionTabBarBase* optTabBase, auto* tabBar, QSize size)
{
    QStyleOptionTab tabOverlap;

    tabOverlap.shape  = tabBar->shape();
    const int overlap = tabBar->style()->pixelMetric(QStyle::PM_TabBarBaseOverlap, &tabOverlap, tabBar);
    QWidget* parent   = tabBar->parentWidget();

    optTabBase->initFrom(tabBar);
    optTabBase->shape        = tabBar->shape();
    optTabBase->documentMode = tabBar->documentMode();

    if(parent && overlap > 0) {
        QRect rect;
        switch(tabOverlap.shape) {
            case QTabBar::RoundedNorth:
            case QTabBar::TriangularNorth:
                rect.setRect(0, size.height() - overlap, size.width(), overlap);
                break;
            case QTabBar::RoundedSouth:
            case QTabBar::TriangularSouth:
                rect.setRect(0, 0, size.width(), overlap);
                break;
            default:
                break;
        }
        optTabBase->rect = rect;
    }
}
} // namespace

namespace Fooyin {
class SingleTabbedWidgetPrivate
{
public:
    using TabShape    = SingleTabbedWidget::TabShape;
    using TabPosition = SingleTabbedWidget::TabPosition;

    explicit SingleTabbedWidgetPrivate(SingleTabbedWidget* self);

    [[nodiscard]] bool isAutoHidden() const;

    void initBasicStyleOption(QStyleOptionTabWidgetFrame* option) const;
    void initStyleOption(QStyleOptionTabWidgetFrame* option, int width = -1) const;

    void setupLayout(bool onlyCheck = false);

    [[nodiscard]] QWidget* barWidget() const
    {
        return m_multiRowBar ? static_cast<QWidget*>(m_multiRowBar) : m_tabBar;
    }

    auto withBar(auto fn) const
    {
        if(m_multiRowBar) {
            return fn(m_multiRowBar.data());
        }
        return fn(m_tabBar);
    }

    template <typename Bar>
    void connectBar(Bar* bar)
    {
        QObject::connect(bar, &Bar::currentChanged, m_self, &SingleTabbedWidget::currentChanged);
        QObject::connect(bar, &Bar::tabMoved, m_self, &SingleTabbedWidget::tabMoved);
        QObject::connect(bar, &Bar::tabBarClicked, m_self, &SingleTabbedWidget::tabBarClicked);
        QObject::connect(bar, &Bar::tabBarDoubleClicked, m_self, &SingleTabbedWidget::tabBarDoubleClicked);
        QObject::connect(bar, &Bar::tabCloseRequested, m_self, &SingleTabbedWidget::tabCloseRequested);
    }

    SingleTabbedWidget* m_self;
    EditableTabBar* m_tabBar;
    QPointer<FyTabBar> m_multiRowBar;
    TabShape m_shape{TabShape::Rounded};
    TabPosition m_position{TabPosition::Top};
    QRect m_panelRect;
    QPointer<QWidget> m_widget;
    QWidget* m_leftCornerWidget{nullptr};
    QWidget* m_rightCornerWidget{nullptr};
    bool m_dirty{false};
};

SingleTabbedWidgetPrivate::SingleTabbedWidgetPrivate(SingleTabbedWidget* self)
    : m_self{self}
    , m_tabBar{new EditableTabBar(self)}
{
    m_tabBar->setDrawBase(false);
}

bool SingleTabbedWidgetPrivate::isAutoHidden() const
{
    return m_self->tabBarAutoHide() && m_self->count() <= 1;
}

void SingleTabbedWidgetPrivate::initBasicStyleOption(QStyleOptionTabWidgetFrame* option) const
{
    option->initFrom(m_self);

    if(m_self->documentMode()) {
        option->lineWidth = 0;
    }
    else {
        option->lineWidth = m_self->style()->pixelMetric(QStyle::PM_DefaultFrameWidth, nullptr, m_self);
    }

    if(m_position == TabPosition::Top) {
        option->shape = m_shape == TabShape::Rounded ? QTabBar::RoundedNorth : QTabBar::TriangularNorth;
    }
    else {
        option->shape = m_shape == TabShape::Rounded ? QTabBar::RoundedSouth : QTabBar::TriangularSouth;
    }

    option->tabBarRect = barWidget()->geometry();
}

void SingleTabbedWidgetPrivate::initStyleOption(QStyleOptionTabWidgetFrame* option, int width) const
{
    if(!option) {
        return;
    }

    initBasicStyleOption(option);
    if(width >= 0) {
        option->rect.setWidth(width);
    }

    const int baseHeight = m_self->style()->pixelMetric(QStyle::PM_TabBarBaseHeight, nullptr, m_self);
    QSize tabsSize{0, m_widget ? m_widget->width() : 0};

    if(barWidget()->isVisibleTo(m_self)) {
        tabsSize = barWidget()->sizeHint();
        if(m_self->documentMode()) {
            tabsSize.setWidth(option->rect.width());
        }
    }

    if(m_rightCornerWidget) {
        const QSize rightCornerSizeHint = m_rightCornerWidget->sizeHint();
        const QSize bounds(rightCornerSizeHint.width(), tabsSize.height() - baseHeight);
        option->rightCornerWidgetSize = rightCornerSizeHint.boundedTo(bounds);
    }
    else {
        option->rightCornerWidgetSize = {0, 0};
    }

    if(m_leftCornerWidget) {
        const QSize leftCornerSizeHint = m_leftCornerWidget->sizeHint();
        const QSize bounds(leftCornerSizeHint.width(), tabsSize.height() - baseHeight);
        option->leftCornerWidgetSize = leftCornerSizeHint.boundedTo(bounds);
    }
    else {
        option->leftCornerWidgetSize = {0, 0};
    }

    option->tabBarSize = tabsSize;
    if(m_multiRowBar && !tabsSize.isEmpty()) {
        // The style reserves space for corner widgets before placing the bar
        const auto barRect = m_self->style()->subElementRect(QStyle::SE_TabWidgetTabBar, option, m_self);
        option->tabBarSize.setHeight(m_multiRowBar->heightForWidth(barRect.width()));
    }

    QRect selectedTabRect = withBar([](auto* bar) { return bar->tabRect(bar->currentIndex()); });
    selectedTabRect.moveTopLeft(selectedTabRect.topLeft() + option->tabBarRect.topLeft());
    option->selectedTabRect = selectedTabRect;
}

void SingleTabbedWidgetPrivate::setupLayout(bool onlyCheck)
{
    if(onlyCheck && !m_dirty) {
        return;
    }

    if(!m_self->isVisible()) {
        QStyleOptionTabWidgetFrame basicOption;
        initBasicStyleOption(&basicOption);
        m_dirty = true;
        return;
    }

    QStyleOptionTabWidgetFrame option;
    initStyleOption(&option);

    auto* style              = m_self->style();
    m_panelRect              = style->subElementRect(QStyle::SE_TabWidgetTabPane, &option, m_self);
    const QRect tabRect      = style->subElementRect(QStyle::SE_TabWidgetTabBar, &option, m_self);
    const QRect contentsRect = style->subElementRect(QStyle::SE_TabWidgetTabContents, &option, m_self);

    const auto cornerRect = [&](QStyle::SubElement element) {
        auto rect = style->subElementRect(element, &option, m_self);
        if(m_multiRowBar && rect.height() > m_multiRowBar->sizeHint().height()) {
            const int height = m_multiRowBar->sizeHint().height();
            if(m_position == TabPosition::Top) {
                rect.setTop(rect.bottom() - height + 1);
            }
            else {
                rect.setHeight(height);
            }
        }
        return rect;
    };

    barWidget()->setGeometry(tabRect);
    if(m_widget) {
        if(m_position == TabPosition::Top) {
            m_widget->setGeometry(m_panelRect.x(), contentsRect.y(), m_panelRect.width(),
                                  m_panelRect.bottom() - contentsRect.y() + 1);
        }
        else {
            m_widget->setGeometry(m_panelRect.x(), m_panelRect.y(), m_panelRect.width(),
                                  contentsRect.bottom() - m_panelRect.y() + 1);
        }
    }
    if(m_leftCornerWidget) {
        m_leftCornerWidget->setGeometry(cornerRect(QStyle::SE_TabWidgetLeftCorner));
    }
    if(m_rightCornerWidget) {
        m_rightCornerWidget->setGeometry(cornerRect(QStyle::SE_TabWidgetRightCorner));
    }

    if(!onlyCheck) {
        m_self->update();
    }

    m_self->updateGeometry();
}

SingleTabbedWidget::SingleTabbedWidget(QWidget* parent)
    : QWidget{parent}
    , p{std::make_unique<SingleTabbedWidgetPrivate>(this)}
{
    setFocusProxy(p->m_tabBar);

    setSizePolicy({QSizePolicy::Expanding, QSizePolicy::Expanding, QSizePolicy::TabWidget});

    p->connectBar(p->m_tabBar);
    p->setupLayout();
}

SingleTabbedWidget::~SingleTabbedWidget() = default;

void SingleTabbedWidget::setWidget(QWidget* widget)
{
    if(p->m_widget && p->m_widget != widget) {
        p->m_widget->deleteLater();
    }

    p->m_widget = widget;

    if(p->m_widget) {
        p->m_widget->setParent(this);
        p->m_widget->setAttribute(Qt::WA_LaidOut);
        if(isVisible()) {
            QMetaObject::invokeMethod(p->m_widget, "_q_showIfNotHidden", Qt::QueuedConnection); // show later
        }
    }

    p->setupLayout();
}

QWidget* SingleTabbedWidget::takeWidget()
{
    auto* widget = p->m_widget.data();
    p->m_widget  = nullptr;
    if(widget) {
        widget->hide();
        widget->setParent(nullptr);
    }
    p->setupLayout();
    return widget;
}

int SingleTabbedWidget::addTab(const QString& label)
{
    return insertTab(-1, label);
}

int SingleTabbedWidget::addTab(const QIcon& icon, const QString& label)
{
    return insertTab(-1, icon, label);
}

int SingleTabbedWidget::insertTab(int index, const QString& label)
{
    return insertTab(index, {}, label);
}

int SingleTabbedWidget::insertTab(int index, const QIcon& icon, const QString& label)
{
    index = p->withBar([&](auto* bar) { return bar->insertTab(index, icon, label); });
    p->setupLayout();
    return index;
}

void SingleTabbedWidget::removeTab(int index)
{
    p->withBar([&](auto* bar) { bar->removeTab(index); });
    p->setupLayout();
}

void SingleTabbedWidget::moveTab(int from, int to)
{
    p->withBar([from, to](auto* bar) { bar->moveTab(from, to); });
}

int SingleTabbedWidget::tabAt(const QPoint& pos) const
{
    return p->withBar([&pos](auto* bar) { return bar->tabAt(pos); });
}

QRect SingleTabbedWidget::tabRect(int index) const
{
    return p->withBar([index](auto* bar) { return bar->tabRect(index); });
}

bool SingleTabbedWidget::isTabEnabled(int index) const
{
    return p->withBar([&](auto* bar) { return bar->isTabEnabled(index); });
}

void SingleTabbedWidget::setTabEnabled(int index, bool enabled)
{
    p->withBar([&](auto* bar) { bar->setTabEnabled(index, enabled); });
}

bool SingleTabbedWidget::isTabVisible(int index) const
{
    return p->withBar([&](auto* bar) { return bar->isTabVisible(index); });
}

void SingleTabbedWidget::setTabVisible(int index, bool visible)
{
    const bool currentIsVisible = isTabVisible(currentIndex());
    p->withBar([&](auto* bar) { bar->setTabVisible(index, visible); });

    if(visible && !currentIsVisible) {
        setCurrentIndex(index);
    }

    p->setupLayout();
}

QString SingleTabbedWidget::tabText(int index) const
{
    return p->withBar([&](auto* bar) { return bar->tabText(index); });
}

void SingleTabbedWidget::setTabText(int index, const QString& text)
{
    p->withBar([&](auto* bar) { bar->setTabText(index, text); });
    p->setupLayout();
}

QIcon SingleTabbedWidget::tabIcon(int index) const
{
    return p->withBar([&](auto* bar) { return bar->tabIcon(index); });
}

void SingleTabbedWidget::setTabIcon(int index, const QIcon& icon)
{
    p->withBar([&](auto* bar) { bar->setTabIcon(index, icon); });
    p->setupLayout();
}

QVariant SingleTabbedWidget::tabData(int index) const
{
    return p->withBar([index](auto* bar) { return bar->tabData(index); });
}

void SingleTabbedWidget::setTabData(int index, const QVariant& value)
{
    p->withBar([index, &value](auto* bar) { bar->setTabData(index, value); });
}

int SingleTabbedWidget::currentIndex() const
{
    return p->withBar([](auto* bar) { return bar->currentIndex(); });
}

QWidget* SingleTabbedWidget::currentWidget() const
{
    return p->m_widget;
}

int SingleTabbedWidget::count() const
{
    return p->withBar([](auto* bar) { return bar->count(); });
}

bool SingleTabbedWidget::tabsClosable() const
{
    return p->withBar([](auto* bar) { return bar->tabsClosable(); });
}

void SingleTabbedWidget::setTabsClosable(bool closeable)
{
    if(tabsClosable() == closeable) {
        return;
    }

    p->withBar([&](auto* bar) { bar->setTabsClosable(closeable); });

    p->setupLayout();
}

bool SingleTabbedWidget::isMovable() const
{
    return p->withBar([](auto* bar) { return bar->isMovable(); });
}

void SingleTabbedWidget::setMovable(bool movable)
{
    p->withBar([&](auto* bar) { bar->setMovable(movable); });
}

SingleTabbedWidget::TabShape SingleTabbedWidget::tabShape() const
{
    return p->m_shape;
}

void SingleTabbedWidget::setTabShape(TabShape shape)
{
    if(std::exchange(p->m_shape, shape) != shape) {
        const bool top = p->m_position == TabPosition::Top;
        p->withBar([&](auto* bar) {
            bar->setShape(shape == TabShape::Rounded ? (top ? QTabBar::RoundedNorth : QTabBar::RoundedSouth)
                                                     : (top ? QTabBar::TriangularNorth : QTabBar::TriangularSouth));
        });
        p->setupLayout();
    }
}

SingleTabbedWidget::TabPosition SingleTabbedWidget::tabPosition() const
{
    return p->m_position;
}

void SingleTabbedWidget::setTabPosition(TabPosition position)
{
    if(std::exchange(p->m_position, position) != position) {
        const bool rounded = p->m_shape == TabShape::Rounded;
        p->withBar([&](auto* bar) {
            bar->setShape(position == TabPosition::Top ? (rounded ? QTabBar::RoundedNorth : QTabBar::TriangularNorth)
                                                       : (rounded ? QTabBar::RoundedSouth : QTabBar::TriangularSouth));
        });
        p->setupLayout();
    }
}

QSize SingleTabbedWidget::sizeHint() const
{
    QSize lc{0, 0};
    QSize rc{0, 0};
    QStyleOptionTabWidgetFrame opt;
    p->initStyleOption(&opt);
    opt.state = QStyle::State_None;

    if(p->m_leftCornerWidget) {
        lc = p->m_leftCornerWidget->sizeHint();
    }
    if(p->m_rightCornerWidget) {
        rc = p->m_rightCornerWidget->sizeHint();
    }
    if(!p->m_dirty) {
        p->setupLayout(true);
    }

    QSize widgetSize;
    if(p->m_widget) {
        widgetSize = p->m_widget->sizeHint();
    }

    QSize tabSize;
    if(!p->isAutoHidden()) {
        tabSize = p->barWidget()->sizeHint();
        if(p->m_multiRowBar || usesScrollButtons()) {
            tabSize = tabSize.boundedTo({200, 200});
        }
        else {
            tabSize = tabSize.boundedTo(QApplication::primaryScreen()->virtualGeometry().size());
        }
    }

    const QSize size = basicSize(lc, rc, widgetSize, tabSize);

    return style()->sizeFromContents(QStyle::CT_TabWidget, &opt, size, this);
}

QSize SingleTabbedWidget::minimumSizeHint() const
{
    QSize lc{0, 0};
    QSize rc{0, 0};

    if(p->m_leftCornerWidget) {
        lc = p->m_leftCornerWidget->minimumSizeHint();
    }
    if(p->m_rightCornerWidget) {
        rc = p->m_rightCornerWidget->minimumSizeHint();
    }
    if(!p->m_dirty) {
        p->setupLayout(true);
    }

    QSize widgetSize;
    if(p->m_widget) {
        widgetSize = p->m_widget->minimumSizeHint();
    }

    QSize tabSize;
    if(!p->isAutoHidden()) {
        tabSize = p->barWidget()->minimumSizeHint();
    }

    const QSize size = basicSize(lc, rc, widgetSize, tabSize);

    QStyleOptionTabWidgetFrame opt;
    p->initStyleOption(&opt);
    opt.palette = palette();
    opt.state   = QStyle::State_None;
    return style()->sizeFromContents(QStyle::CT_TabWidget, &opt, size, this);
}

int SingleTabbedWidget::heightForWidth(int width) const
{
    QStyleOptionTabWidgetFrame opt;
    p->initStyleOption(&opt, width);
    opt.state = QStyle::State_None;

    const QSize zero{0, 0};
    const QSize padding = style()->sizeFromContents(QStyle::CT_TabWidget, &opt, zero, this);

    QSize lc{0, 0};
    QSize rc{0, 0};
    if(p->m_leftCornerWidget) {
        lc = p->m_leftCornerWidget->sizeHint();
    }
    if(p->m_rightCornerWidget) {
        rc = p->m_rightCornerWidget->sizeHint();
    }
    if(!p->m_dirty) {
        p->setupLayout(true);
    }

    QSize tabSize;
    if(!p->isAutoHidden()) {
        tabSize = p->barWidget()->sizeHint();
        if(p->m_multiRowBar) {
            tabSize = opt.tabBarSize;
        }
        else if(usesScrollButtons()) {
            tabSize = tabSize.boundedTo({200, 200});
        }
        else {
            tabSize = tabSize.boundedTo(QGuiApplication::primaryScreen()->virtualSize());
        }
    }

    const int contentsWidth = width - padding.width();
    const int widgetWidth   = contentsWidth;
    int widgetHeight        = p->m_widget ? p->m_widget->heightForWidth(widgetWidth) : 0;
    if(p->m_multiRowBar && p->m_widget && widgetHeight < 0) {
        widgetHeight = p->m_widget->sizeHint().height();
    }
    const QSize size{widgetWidth, widgetHeight};
    const QSize contentSize = basicSize(lc, rc, size, tabSize);

    return (contentSize + padding).height();
}

bool SingleTabbedWidget::hasHeightForWidth() const
{
    if(p->m_multiRowBar) {
        return true;
    }
    if(p->m_widget) {
        return p->m_widget->hasHeightForWidth();
    }
    return true;
}

QWidget* SingleTabbedWidget::cornerWidget(Qt::Corner corner) const
{
    if(corner & Qt::TopRightCorner) {
        return p->m_rightCornerWidget;
    }
    return p->m_leftCornerWidget;
}

void SingleTabbedWidget::setCornerWidget(QWidget* widget, Qt::Corner corner)
{
    if(widget && widget->parentWidget() != this) {
        widget->setParent(this);
        widget->show();
    }

    if(corner & Qt::TopRightCorner) {
        if(p->m_rightCornerWidget) {
            delete p->m_rightCornerWidget;
            p->m_rightCornerWidget = nullptr;
        }
        p->m_rightCornerWidget = widget;
    }
    else {
        if(p->m_leftCornerWidget) {
            delete p->m_leftCornerWidget;
            p->m_leftCornerWidget = nullptr;
        }
        p->m_leftCornerWidget = widget;
    }

    p->setupLayout();
}

Qt::TextElideMode SingleTabbedWidget::elideMode() const
{
    return p->withBar([](auto* bar) { return bar->elideMode(); });
}

void SingleTabbedWidget::setElideMode(Qt::TextElideMode mode)
{
    p->withBar([&](auto* bar) { bar->setElideMode(mode); });
}

QSize SingleTabbedWidget::iconSize() const
{
    return p->withBar([](auto* bar) { return bar->iconSize(); });
}

void SingleTabbedWidget::setIconSize(const QSize& size)
{
    p->withBar([&](auto* bar) { bar->setIconSize(size); });
}

bool SingleTabbedWidget::multiRow() const
{
    return p->m_multiRowBar != nullptr;
}

void SingleTabbedWidget::setMultiRow(bool enabled)
{
    if(enabled == multiRow()) {
        return;
    }

    const bool hadFocus = activeTabBar()->hasFocus();

    const auto transfer = [](auto* from, auto* to) {
        const QSignalBlocker sourceBlocker{from};
        const QSignalBlocker targetBlocker{to};
        const bool autoHide = from->autoHide();
        if(autoHide) {
            // Removing tabs can otherwise show the outgoing bar again
            from->setAutoHide(false);
        }
        from->hide();

        to->setShape(from->shape());
        to->setDocumentMode(from->documentMode());
        to->setDrawBase(from->drawBase());
        to->setMovable(from->isMovable());
        to->setExpanding(from->expanding());
        to->setTabsClosable(from->tabsClosable());
        if(to->iconSize() != from->iconSize()) {
            to->setIconSize(from->iconSize());
        }
        if(to->elideMode() != from->elideMode()) {
            to->setElideMode(from->elideMode());
        }
        to->setSelectionBehaviorOnRemove(from->selectionBehaviorOnRemove());
        to->setChangeCurrentOnDrag(from->changeCurrentOnDrag());

        for(int i{0}; i < from->count(); ++i) {
            to->addTab(from->tabIcon(i), from->tabText(i));
            to->setTabData(i, from->tabData(i));
            to->setTabToolTip(i, from->tabToolTip(i));
            if(const auto colour = from->tabTextColor(i); colour.isValid()) {
                to->setTabTextColor(i, colour);
            }
            to->setTabEnabled(i, from->isTabEnabled(i));
            to->setTabVisible(i, from->isTabVisible(i));
        }
        to->setCurrentIndex(from->currentIndex());
        to->setAutoHide(autoHide);

        while(from->count() > 0) {
            from->removeTab(from->count() - 1);
        }
    };

    if(enabled) {
        p->m_tabBar->closeEditor();
        auto* bar = new FyTabBar(this);
        transfer(p->m_tabBar, bar);
        p->m_multiRowBar = bar;
        p->connectBar(bar);
    }
    else {
        transfer(p->m_multiRowBar.data(), p->m_tabBar);
        p->m_multiRowBar->deleteLater();
        p->m_multiRowBar.clear();
    }

    setFocusProxy(activeTabBar());
    activeTabBar()->setVisible(!p->isAutoHidden());
    if(hadFocus) {
        activeTabBar()->setFocus();
    }
    p->setupLayout();
}

bool SingleTabbedWidget::expanding() const
{
    return p->withBar([](auto* bar) { return bar->expanding(); });
}

void SingleTabbedWidget::setExpanding(bool enabled)
{
    p->withBar([enabled](auto* bar) { bar->setExpanding(enabled); });
}

bool SingleTabbedWidget::usesScrollButtons() const
{
    return !p->m_multiRowBar && p->m_tabBar->usesScrollButtons();
}

void SingleTabbedWidget::setUsesScrollButtons(bool useButtons)
{
    p->m_tabBar->setUsesScrollButtons(useButtons);
}

bool SingleTabbedWidget::documentMode() const
{
    return p->withBar([](auto* bar) { return bar->documentMode(); });
}

void SingleTabbedWidget::setDocumentMode(bool enabled)
{
    p->withBar([&](auto* bar) { bar->setDocumentMode(enabled); });
    p->withBar([&](auto* bar) { bar->setDrawBase(enabled); });
    p->setupLayout();
}

bool SingleTabbedWidget::tabBarAutoHide() const
{
    return p->withBar([](auto* bar) { return bar->autoHide(); });
}

void SingleTabbedWidget::setTabBarAutoHide(bool enabled)
{
    p->withBar([&](auto* bar) { bar->setAutoHide(enabled); });
}

void SingleTabbedWidget::clear()
{
    while(count()) {
        removeTab(0);
    }
}

void SingleTabbedWidget::clearHoverState()
{
    p->withBar([](auto* bar) { bar->clearHoverState(); });
}

EditableTabBar* SingleTabbedWidget::tabBar() const
{
    return p->m_tabBar;
}

QWidget* SingleTabbedWidget::activeTabBar() const
{
    return p->barWidget();
}

void SingleTabbedWidget::setCurrentIndex(int index)
{
    p->withBar([&](auto* bar) { bar->setCurrentIndex(index); });
}

void SingleTabbedWidget::showEvent(QShowEvent* /*event*/)
{
    p->setupLayout();
}

void SingleTabbedWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    p->setupLayout();
}

void SingleTabbedWidget::keyPressEvent(QKeyEvent* event)
{
    if(((event->key() == Qt::Key_Tab || event->key() == Qt::Key_Backtab) && count() > 1
        && event->modifiers() & Qt::ControlModifier)) {
        const int tabCount = count();
        const int dx       = (event->key() == Qt::Key_Backtab || event->modifiers() & Qt::ShiftModifier) ? -1 : 1;
        int tab            = currentIndex();
        for(int pass{0}; pass < tabCount; ++pass) {
            tab += dx;
            if(tab < 0) {
                tab = tabCount - 1;
            }
            else if(tab >= tabCount) {
                tab = 0;
            }
            if(isTabEnabled(tab) && isTabVisible(tab)) {
                setCurrentIndex(tab);
                break;
            }
        }
        if(!QApplication::focusWidget()) {
            p->barWidget()->setFocus();
        }
    }
    else {
        event->ignore();
    }
}

void SingleTabbedWidget::paintEvent(QPaintEvent* /*event*/)
{
    if(documentMode()) {
        QStylePainter painter{this};
        if(auto* w = cornerWidget(Qt::TopLeftCorner)) {
            QStyleOptionTabBarBase opt;
            p->withBar([&](auto* bar) { initStyleBaseOption(&opt, bar, w->size()); });
            opt.rect.moveLeft(w->x() + opt.rect.x());
            opt.rect.moveTop(w->y() + opt.rect.y());
            painter.drawPrimitive(QStyle::PE_FrameTabBarBase, opt);
        }
        if(auto* w = cornerWidget(Qt::TopRightCorner)) {
            QStyleOptionTabBarBase opt;
            p->withBar([&](auto* bar) { initStyleBaseOption(&opt, bar, w->size()); });
            opt.rect.moveLeft(w->x() + opt.rect.x());
            opt.rect.moveTop(w->y() + opt.rect.y());
            painter.drawPrimitive(QStyle::PE_FrameTabBarBase, opt);
        }
        return;
    }

    QStylePainter painter{this};
    QStyleOptionTabWidgetFrame opt;
    p->initStyleOption(&opt);
    opt.rect = p->m_panelRect;
    painter.drawPrimitive(QStyle::PE_FrameTabWidget, opt);
}

void SingleTabbedWidget::changeEvent(QEvent* event)
{
    if(event->type() == QEvent::StyleChange) {
        p->setupLayout();
    }

    QWidget::changeEvent(event);
}

bool SingleTabbedWidget::event(QEvent* event)
{
    if(event->type() == QEvent::LayoutRequest) {
        p->setupLayout();
    }

    return QWidget::event(event);
}
} // namespace Fooyin

#include "gui/widgets/moc_singletabbedwidget.cpp"
