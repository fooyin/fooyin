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

#include "fytabbar.h"

#include <QAbstractButton>
#include <QApplication>
#include <QBasicTimer>
#include <QEvent>
#include <QMouseEvent>
#include <QStyle>
#include <QStyleOptionTab>
#include <QStylePainter>
#include <QTabWidget>
#include <QToolTip>
#include <QVariantAnimation>

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>
#include <vector>

using namespace Qt::StringLiterals;

constexpr auto AnimationDuration = 250;

namespace Fooyin {
namespace {
constexpr bool verticalTabs(FyTabBar::Shape shape) noexcept
{
    return shape == FyTabBar::RoundedWest || shape == FyTabBar::RoundedEast || shape == FyTabBar::TriangularWest
        || shape == FyTabBar::TriangularEast;
}

QPoint useRowCoordinates(QStyleOptionTab& option)
{
    // Some styles assume the bar is a single row starting at the origin
    const QPoint origin = verticalTabs(option.shape) ? QPoint{option.rect.x(), 0} : QPoint{0, option.rect.y()};
    option.rect.translate(-origin);
    return origin;
}

QString computeElidedText(Qt::TextElideMode mode, const QString& text)
{
    if(text.size() <= 3) {
        return text;
    }

    static constexpr auto Ellipses = "..."_L1;

    QString ret;
    switch(mode) {
        case Qt::ElideRight:
            ret = text.left(2) + Ellipses;
            break;
        case Qt::ElideMiddle:
            ret = text.left(1) + Ellipses + text.right(1);
            break;
        case Qt::ElideLeft:
            ret = Ellipses + text.right(2);
            break;
        case Qt::ElideNone:
            ret = text;
            break;
    }
    return ret;
}

class CloseButton : public QAbstractButton
{
    Q_OBJECT

public:
    explicit CloseButton(QWidget* parent = nullptr)
        : QAbstractButton{parent}
    {
        setFocusPolicy(Qt::NoFocus);
#ifndef QT_NO_CURSOR
        setCursor(Qt::ArrowCursor);
#endif
        setToolTip(FyTabBar::tr("Close tab"));
        resize(CloseButton::sizeHint());
    }

    [[nodiscard]] QSize sizeHint() const override
    {
        ensurePolished();
        const int width  = style()->pixelMetric(QStyle::PM_TabCloseIndicatorWidth, nullptr, this);
        const int height = style()->pixelMetric(QStyle::PM_TabCloseIndicatorHeight, nullptr, this);
        return {width, height};
    }

    [[nodiscard]] QSize minimumSizeHint() const override
    {
        return sizeHint();
    }

protected:
    void enterEvent(QEnterEvent* event) override
    {
        if(isEnabled()) {
            update();
        }
        QAbstractButton::enterEvent(event);
    }

    void leaveEvent(QEvent* event) override
    {
        if(isEnabled()) {
            update();
        }
        QAbstractButton::leaveEvent(event);
    }

    void paintEvent(QPaintEvent* /*event*/) override
    {
        QPainter painter{this};

        QStyleOption opt;
        opt.initFrom(this);
        opt.state |= QStyle::State_AutoRaise;

        if(isEnabled() && underMouse() && !isChecked() && !isDown()) {
            opt.state |= QStyle::State_Raised;
        }
        if(isChecked()) {
            opt.state |= QStyle::State_On;
        }
        if(isDown()) {
            opt.state |= QStyle::State_Sunken;
        }

        if(const auto* tabBar = qobject_cast<const FyTabBar*>(parent())) {
            const int index     = tabBar->currentIndex();
            const auto position = static_cast<FyTabBar::ButtonPosition>(
                style()->styleHint(QStyle::SH_TabBar_CloseButtonPosition, nullptr, tabBar));
            if(tabBar->tabButton(index, position) == this) {
                opt.state |= QStyle::State_Selected;
            }
        }

        style()->drawPrimitive(QStyle::PE_IndicatorTabClose, &opt, &painter, this);
    }
};

class MovableTabWidget : public QWidget
{
public:
    explicit MovableTabWidget(QWidget* parent = nullptr)
        : QWidget{parent}
    { }

    void setPixmap(const QPixmap& pixmap)
    {
        m_pixmap = pixmap;
        update();
    }

protected:
    void paintEvent(QPaintEvent* /*event*/) override
    {
        QPainter painter{this};
        painter.drawPixmap(0, 0, m_pixmap);
    }

private:
    QPixmap m_pixmap;
};
} // namespace

class FyTabBarPrivate
{
public:
    explicit FyTabBarPrivate(FyTabBar* self)
        : m_self{self}
    { }

    ~FyTabBarPrivate()
    {
        for(const auto* tab : m_tabList) {
            delete tab;
        }
    }

    struct Tab
    {
        Tab(QIcon tabIcon, QString tabText)
            : text{std::move(tabText)}
            , icon{std::move(tabIcon)}
        { }

        QString text;
        QString toolTip;
        QIcon icon;
        QRect rect;
        int extent{0};
        int row{0};
        bool first{true};
        bool last{true};

        QColor textColor;
        QVariant data;
        QWidget* leftWidget{nullptr};
        QWidget* rightWidget{nullptr};
        int shortcutId{0};
        int lastTab{-1};
        QPoint dragOffset;
        bool enabled{true};
        bool visible{true};
        bool measuringMinimum{false};

        struct TabBarAnimation : public QVariantAnimation
        {
            TabBarAnimation(Tab* tab, FyTabBarPrivate* tabBar)
                : m_tab{tab}
                , m_tabBar{tabBar}
            {
                setEasingCurve(QEasingCurve::InOutQuad);
            }

        protected:
            void updateCurrentValue(const QVariant& current) override;
            void updateState(State newState, State oldState) override;

        private:
            Tab* m_tab;
            FyTabBarPrivate* m_tabBar;
        };

        std::unique_ptr<TabBarAnimation> animation;

        void startAnimation(FyTabBarPrivate* tabBar, int duration)
        {
            if(!tabBar->isAnimated()) {
                tabBar->moveTabFinished(tabBar->indexOf(this));
                return;
            }

            if(!animation) {
                animation = std::make_unique<TabBarAnimation>(this, tabBar);
            }

            animation->setStartValue(dragOffset);
            animation->setEndValue(QPoint{});
            animation->setDuration(duration);
            animation->start();
        }
    };

    Tab* at(int index);
    [[nodiscard]] const Tab* at(int index) const;
    [[nodiscard]] int indexOf(const Tab* tab) const;
    [[nodiscard]] bool isAnimated() const;

    void init();
    [[nodiscard]] int indexAtPos(const QPoint& position) const;
    [[nodiscard]] int nearestTabInRow(const QPoint& pos, bool enabledOnly) const;
    void setCurrentNextEnabledIndex(int offset);
    void closeTab(const QObject* button);
    void moveTab(int index, const QPoint& offset);
    void moveTabFinished(int index);

    void calculateFirstLastVisible(int index, bool visible, bool remove);
    [[nodiscard]] int selectNewCurrentIndexFrom(int fromIndex) const;
    [[nodiscard]] int calculateNewPosition(int from, int to, int index) const;

    [[nodiscard]] bool validIndex(int index) const;

    void initBasicStyleOption(QStyleOptionTab* option, int tabIndex) const;

    static void initStyleBaseOption(QStyleOptionTabBarBase* optTabBase, FyTabBar* tabBar, QSize size);

    void refresh();
    void layoutTabs();
    int layoutRows(int available, bool apply);
    void layoutWidgets();
    void layoutTab(int index);
    void setupMovableTab();
    void autoHideTabs();
    void killSwitchTabTimer();

    FyTabBar* m_self;

    QRect m_hoverRect;
    QPoint m_dragStartPosition;
    QPoint m_mousePosition{-1, -1};
    QPoint m_accumulatedAngleDelta;
    QSize m_iconSize;
    MovableTabWidget* m_movingTab{nullptr};
    int m_switchTabCurrentIndex{-1};
    QBasicTimer m_switchTabTimer;
    Qt::TextElideMode m_elideMode{Qt::ElideNone};
    FyTabBar::SelectionBehavior m_selectionBehaviorOnRemove{FyTabBar::SelectRightTab};
    FyTabBar::Shape m_shape{FyTabBar::RoundedNorth};
    Qt::MouseButtons m_mouseButtons{Qt::NoButton};

    int m_currentIndex{-1};
    int m_pressedIndex{-1};
    int m_firstVisible{0};
    int m_lastVisible{-1};

    bool m_layoutDirty{false};
    bool m_drawBase{true};
    bool m_elideModeSetByUser{false};
    bool m_expanding{true};
    bool m_closeButtonOnTabs{false};
    bool m_movable{false};
    bool m_dragInProgress{false};
    bool m_documentMode{false};
    bool m_autoHide{false};
    bool m_changeCurrentOnDrag{false};

    QSize m_sizeHint{0, 0};
    QSize m_minimumSizeHint{0, 0};
    std::vector<Tab*> m_visibleTabs;
    std::vector<Tab*> m_tabList;
    mutable std::map<QString, QSize> m_textSizes;
};

void FyTabBarPrivate::Tab::TabBarAnimation::updateCurrentValue(const QVariant& current)
{
    m_tabBar->moveTab(m_tabBar->indexOf(m_tab), current.toPoint());
}

void FyTabBarPrivate::Tab::TabBarAnimation::updateState(State newState, QAbstractAnimation::State /*oldState*/)
{
    if(newState == Stopped) {
        m_tabBar->moveTabFinished(m_tabBar->indexOf(m_tab));
    }
}

FyTabBarPrivate::Tab* FyTabBarPrivate::at(int index)
{
    return validIndex(index) ? m_tabList.at(index) : nullptr;
}

const FyTabBarPrivate::Tab* FyTabBarPrivate::at(int index) const
{
    return validIndex(index) ? m_tabList.at(index) : nullptr;
}

int FyTabBarPrivate::indexOf(const Tab* tab) const
{
    const auto it = std::ranges::find(m_tabList, tab);
    return it != m_tabList.end() ? static_cast<int>(it - m_tabList.begin()) : -1;
}

bool FyTabBarPrivate::isAnimated() const
{
    return m_self->style()->styleHint(QStyle::SH_Widget_Animation_Duration, nullptr, m_self) > 0;
}

void FyTabBarPrivate::init()
{
    m_self->setAttribute(Qt::WA_Hover);
    m_self->setAttribute(Qt::WA_StyledBackground);
    m_self->setFocusPolicy(Qt::TabFocus);

    QSizePolicy policy{QSizePolicy::Preferred, QSizePolicy::Fixed};
    policy.setHeightForWidth(true);
    m_self->setSizePolicy(policy);

    m_elideMode
        = static_cast<Qt::TextElideMode>(m_self->style()->styleHint(QStyle::SH_TabBar_ElideMode, nullptr, m_self));
}

int FyTabBarPrivate::indexAtPos(const QPoint& position) const
{
    if(m_self->tabRect(m_currentIndex).contains(position)) {
        return m_currentIndex;
    }

    for(int i{0}; std::cmp_less(i, m_tabList.size()); ++i) {
        if(m_tabList.at(i)->enabled && m_self->tabRect(i).contains(position)) {
            return i;
        }
    }

    return -1;
}

int FyTabBarPrivate::nearestTabInRow(const QPoint& pos, bool enabledOnly) const
{
    const bool vertical = verticalTabs(m_shape);
    const int along     = vertical ? pos.y() : pos.x();
    const int across    = vertical ? pos.x() : pos.y();

    int nearest{-1};
    int distance{0};
    for(int i{0}; i < m_self->count(); ++i) {
        const auto rect = m_self->tabRect(i);
        if(rect.isEmpty() || (enabledOnly && !at(i)->enabled)) {
            continue;
        }
        if(across < (vertical ? rect.left() : rect.top()) || across > (vertical ? rect.right() : rect.bottom())) {
            continue;
        }

        const int point
            = vertical ? std::clamp(along, rect.top(), rect.bottom()) : std::clamp(along, rect.left(), rect.right());
        const int gap = std::abs(along - point);
        if(!gap) {
            return i;
        }

        if(nearest < 0 || gap < distance) {
            nearest  = i;
            distance = gap;
        }
    }
    return nearest;
}

void FyTabBarPrivate::setCurrentNextEnabledIndex(int offset)
{
    if(offset == 0) {
        return;
    }

    for(int index{m_currentIndex + offset}; validIndex(index); index += offset) {
        if(m_tabList.at(index)->enabled && m_tabList.at(index)->visible) {
            m_self->setCurrentIndex(index);
            break;
        }
    }
}

void FyTabBarPrivate::closeTab(const QObject* button)
{
    int tabToClose{-1};
    const auto closeSide = static_cast<FyTabBar::ButtonPosition>(
        m_self->style()->styleHint(QStyle::SH_TabBar_CloseButtonPosition, nullptr, m_self));
    for(int i{0}; std::cmp_less(i, m_tabList.size()); ++i) {
        if(closeSide == FyTabBar::LeftSide) {
            if(m_tabList.at(i)->leftWidget == button) {
                tabToClose = i;
                break;
            }
        }
        else {
            if(m_tabList.at(i)->rightWidget == button) {
                tabToClose = i;
                break;
            }
        }
    }
    if(tabToClose != -1) {
        Q_EMIT m_self->tabCloseRequested(tabToClose);
    }
}

void FyTabBarPrivate::moveTab(int index, const QPoint& offset)
{
    if(!validIndex(index)) {
        return;
    }

    m_tabList.at(index)->dragOffset = offset;
    layoutTab(index);
    m_self->update();
}

void FyTabBarPrivate::moveTabFinished(int index)
{
    bool allAnimationsFinished{true};
    for(auto* tab : std::as_const(m_tabList)) {
        if(tab->animation && tab->animation->state() == QAbstractAnimation::Running) {
            allAnimationsFinished = false;
            break;
        }
    }

    const bool cleanup = (m_pressedIndex == index) || (m_pressedIndex == -1) || !validIndex(index);
    if(allAnimationsFinished && cleanup) {
        if(m_movingTab) {
            m_movingTab->setVisible(false); // We might not get a mouse release
        }

        for(auto* tab : std::as_const(m_tabList)) {
            tab->dragOffset = {};
        }

        if(m_pressedIndex != -1 && m_movable) {
            m_pressedIndex      = -1;
            m_dragInProgress    = false;
            m_dragStartPosition = {};
        }

        layoutWidgets();
    }
    else {
        if(!validIndex(index)) {
            return;
        }

        m_tabList.at(index)->dragOffset = {};
    }

    m_self->update();
}

void FyTabBarPrivate::calculateFirstLastVisible(int index, bool visible, bool remove)
{
    if(visible) {
        m_firstVisible = std::min(index, m_firstVisible);
        m_lastVisible  = std::max(index, m_lastVisible);
    }
    else {
        if(remove || (index == m_firstVisible)) {
            m_firstVisible = -1;
            for(int i{0}; std::cmp_less(i, m_tabList.size()); ++i) {
                if(m_tabList.at(i)->visible) {
                    m_firstVisible = i;
                    break;
                }
            }
        }
        if(remove || (index == m_lastVisible)) {
            m_lastVisible = -1;
            for(int i{static_cast<int>(m_tabList.size()) - 1}; i >= 0; --i) {
                if(m_tabList.at(i)->visible) {
                    m_lastVisible = i;
                    break;
                }
            }
        }
    }
}

int FyTabBarPrivate::selectNewCurrentIndexFrom(int fromIndex) const
{
    int newIndex{-1};
    for(int i{fromIndex}; std::cmp_less(i, m_tabList.size()); ++i) {
        if(at(i)->visible && at(i)->enabled) {
            newIndex = i;
            break;
        }
    }
    if(newIndex < 0) {
        for(int i{fromIndex - 1}; i > -1; --i) {
            if(at(i)->visible && at(i)->enabled) {
                newIndex = i;
                break;
            }
        }
    }

    return newIndex;
}

int FyTabBarPrivate::calculateNewPosition(int from, int to, int index) const
{
    if(index == from) {
        return to;
    }

    const int start = std::min(from, to);
    const int end   = std::max(from, to);
    if(index >= start && index <= end) {
        index += (from < to) ? -1 : 1;
    }

    return index;
}

bool FyTabBarPrivate::validIndex(int index) const
{
    return index >= 0 && std::cmp_less(index, m_tabList.size());
}

void FyTabBarPrivate::initBasicStyleOption(QStyleOptionTab* option, int tabIndex) const
{
    if(!option || !validIndex(tabIndex)) {
        return;
    }

    const auto& tab      = *m_tabList.at(tabIndex);
    const bool isCurrent = tabIndex == m_currentIndex;

    option->initFrom(m_self);
    option->state &= ~(QStyle::State_HasFocus | QStyle::State_MouseOver);
    option->rect = m_self->tabRect(tabIndex);
    option->row  = tab.row;

    if(tabIndex == m_pressedIndex) {
        option->state |= QStyle::State_Sunken;
    }
    if(isCurrent) {
        option->state |= QStyle::State_Selected;
    }
    if(isCurrent && m_self->hasFocus()) {
        option->state |= QStyle::State_HasFocus;
    }
    if(!tab.enabled) {
        option->state &= ~QStyle::State_Enabled;
    }
    if(m_self->isActiveWindow()) {
        option->state |= QStyle::State_Active;
    }
    if(!m_dragInProgress && option->rect == m_hoverRect) {
        option->state |= QStyle::State_MouseOver;
    }

    option->shape = m_shape;
    option->text  = tab.text;

    if(tab.textColor.isValid()) {
        option->palette.setColor(m_self->foregroundRole(), tab.textColor);
    }

    option->icon     = tab.icon;
    option->iconSize = m_self->iconSize();

    option->leftButtonSize  = tab.leftWidget ? tab.leftWidget->size() : QSize{};
    option->rightButtonSize = tab.rightWidget ? tab.rightWidget->size() : QSize{};
    option->documentMode    = m_documentMode;

    if(!tab.first && tabIndex - 1 == m_currentIndex) {
        option->selectedPosition = QStyleOptionTab::PreviousIsSelected;
    }
    else if(!tab.last && tabIndex + 1 == m_currentIndex) {
        option->selectedPosition = QStyleOptionTab::NextIsSelected;
    }
    else {
        option->selectedPosition = QStyleOptionTab::NotAdjacent;
    }

    const bool paintBeginning = tab.first || (m_dragInProgress && tabIndex == m_pressedIndex + 1);
    const bool paintEnd       = tab.last || (m_dragInProgress && tabIndex == m_pressedIndex - 1);
    if(paintBeginning) {
        if(paintEnd) {
            option->position = QStyleOptionTab::OnlyOneTab;
        }
        else {
            option->position = QStyleOptionTab::Beginning;
        }
    }
    else if(paintEnd) {
        option->position = QStyleOptionTab::End;
    }
    else {
        option->position = QStyleOptionTab::Middle;
    }

    if(const auto* tabWidget = qobject_cast<const QTabWidget*>(m_self->parentWidget())) {
        option->features |= QStyleOptionTab::HasFrame;
        if(tabWidget->cornerWidget(Qt::TopLeftCorner) || tabWidget->cornerWidget(Qt::BottomLeftCorner)) {
            option->cornerWidgets |= QStyleOptionTab::LeftCornerWidget;
        }
        if(tabWidget->cornerWidget(Qt::TopRightCorner) || tabWidget->cornerWidget(Qt::BottomRightCorner)) {
            option->cornerWidgets |= QStyleOptionTab::RightCornerWidget;
        }
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    if(tab.measuringMinimum) {
        option->features |= QStyleOptionTab::MinimumSizeHint;
    }
#endif
    option->tabIndex = tabIndex;
}

void FyTabBarPrivate::initStyleBaseOption(QStyleOptionTabBarBase* optTabBase, FyTabBar* tabBar, QSize size)
{
    QStyleOptionTab tabOverlap;
    tabOverlap.shape = tabBar->shape();

    const int overlap  = tabBar->style()->pixelMetric(QStyle::PM_TabBarBaseOverlap, &tabOverlap, tabBar);
    const auto* parent = tabBar->parentWidget();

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
            case QTabBar::RoundedEast:
            case QTabBar::TriangularEast:
                rect.setRect(0, 0, overlap, size.height());
                break;
            case QTabBar::RoundedWest:
            case QTabBar::TriangularWest:
                rect.setRect(size.width() - overlap, 0, overlap, size.height());
                break;
        }
        optTabBase->rect = rect;
    }
}

void FyTabBarPrivate::refresh()
{
    // A subclass may have consumed the mouse release
    if(m_pressedIndex != -1 && m_movable && m_mouseButtons == Qt::NoButton) {
        moveTabFinished(m_pressedIndex);
        if(!validIndex(m_pressedIndex)) {
            m_pressedIndex = -1;
        }
    }

    if(!m_self->isVisible()) {
        m_layoutDirty = true;
    }
    else {
        layoutTabs();
        m_self->update();
        m_self->updateGeometry();
    }
}

void FyTabBarPrivate::layoutTabs()
{
    m_layoutDirty = false;

    const bool vertical = verticalTabs(m_shape);

    m_sizeHint        = {0, 0};
    m_minimumSizeHint = {0, 0};
    m_visibleTabs.clear();

    for(int i{0}; i < m_self->count(); ++i) {
        auto* tab = at(i);
        if(!tab->visible) {
            tab->rect = {};
            continue;
        }

        const QSize hint = m_self->tabSizeHint(i);
        tab->extent      = vertical ? hint.height() : hint.width();
        m_sizeHint.rwidth() += tab->extent;
        m_sizeHint.setHeight(std::max(m_sizeHint.height(), vertical ? hint.width() : hint.height()));
        m_minimumSizeHint = m_minimumSizeHint.expandedTo(m_self->minimumTabSizeHint(i));
        m_visibleTabs.push_back(tab);
    }

    if(vertical) {
        m_sizeHint.transpose();
    }

    layoutRows(vertical ? m_self->height() : m_self->width(), true);
    m_hoverRect = m_self->tabRect(m_self->tabAt(m_mousePosition));
    layoutWidgets();
    m_self->tabLayoutChange();
}

int FyTabBarPrivate::layoutRows(int available, bool apply)
{
    available = std::max(1, available);

    const bool vertical = verticalTabs(m_shape);
    const int thickness = vertical ? m_sizeHint.width() : m_sizeHint.height();

    int row{0};
    auto first = m_visibleTabs.begin();
    while(first != m_visibleTabs.end()) {
        auto end{first};
        int used{0};
        while(end != m_visibleTabs.end()) {
            const int extent = std::min((*end)->extent, available);
            if(used + extent > available) {
                break;
            }
            used += extent;
            ++end;
        }

        if(apply) {
            const bool expand = m_expanding || row > 0 || end != m_visibleTabs.end();
            int spare{available - used};
            int pos{0};
            if(!expand) {
                const auto alignment
                    = Qt::Alignment(m_self->style()->styleHint(QStyle::SH_TabBar_Alignment, nullptr, m_self));
                if(alignment & Qt::AlignHCenter) {
                    pos = spare / 2;
                }
                else if(alignment & Qt::AlignRight) {
                    pos = spare;
                }
            }

            for(auto it{first}; it != end; ++it) {
                auto* tab{*it};
                const int extra  = expand ? spare / static_cast<int>(end - it) : 0;
                const int extent = std::min(tab->extent, available) + extra;
                tab->row         = row;
                tab->first       = it == first;
                tab->last        = it + 1 == end;
                tab->rect        = vertical ? QRect{row * thickness, pos, thickness, extent}
                                            : QRect{pos, row * thickness, extent, thickness};
                spare -= extra;
                pos += extent;
            }
        }
        first = end;
        ++row;
    }

    return row * thickness;
}

void FyTabBarPrivate::layoutWidgets()
{
    for(int i{0}; i < m_self->count(); ++i) {
        layoutTab(i);
    }
}

void FyTabBarPrivate::layoutTab(int index)
{
    Q_ASSERT(index >= 0);

    const Tab* tab = m_tabList.at(index);
    if(!tab->visible || !(tab->leftWidget || tab->rightWidget)) {
        return;
    }

    QStyleOptionTab opt;
    m_self->initStyleOption(&opt, index);

    const auto origin = useRowCoordinates(opt);
    if(tab->leftWidget) {
        const auto rect = m_self->style()->subElementRect(QStyle::SE_TabBarTabLeftButton, &opt, m_self);
        tab->leftWidget->move(origin + rect.topLeft() + tab->dragOffset);
    }
    if(tab->rightWidget) {
        const auto rect = m_self->style()->subElementRect(QStyle::SE_TabBarTabRightButton, &opt, m_self);
        tab->rightWidget->move(origin + rect.topLeft() + tab->dragOffset);
    }
}

void FyTabBarPrivate::setupMovableTab()
{
    if(!m_movingTab) {
        m_movingTab = new MovableTabWidget(m_self);
    }

    const int tabOverlap = m_self->style()->pixelMetric(QStyle::PM_TabBarTabOverlap, nullptr, m_self);
    QRect grabRect       = m_self->tabRect(m_pressedIndex);
    if(verticalTabs(m_shape)) {
        grabRect.adjust(0, -tabOverlap, 0, tabOverlap);
    }
    else {
        grabRect.adjust(-tabOverlap, 0, tabOverlap, 0);
    }

    QPixmap grabImage{grabRect.size() * m_self->devicePixelRatio()};
    grabImage.setDevicePixelRatio(m_self->devicePixelRatio());
    grabImage.fill(Qt::transparent);

    QStylePainter painter{&grabImage, m_self};

    QStyleOptionTab tab;
    m_self->initStyleOption(&tab, m_pressedIndex);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    tab.position = QStyleOptionTab::Moving;
#endif
    if(verticalTabs(m_shape)) {
        tab.rect.moveTopLeft(QPoint{0, tabOverlap});
    }
    else {
        tab.rect.moveTopLeft(QPoint{tabOverlap, 0});
    }
    painter.drawControl(QStyle::CE_TabBarTab, tab);
    painter.end();

    m_movingTab->setPixmap(grabImage);
    m_movingTab->setGeometry(grabRect);
    m_movingTab->raise();

    const auto& pressedTab = *m_tabList.at(m_pressedIndex);
    if(pressedTab.leftWidget) {
        pressedTab.leftWidget->raise();
    }
    if(pressedTab.rightWidget) {
        pressedTab.rightWidget->raise();
    }
    m_movingTab->setVisible(true);
}

void FyTabBarPrivate::autoHideTabs()
{
    if(m_autoHide) {
        m_self->setVisible(m_self->count() > 1);
    }
}

void FyTabBarPrivate::killSwitchTabTimer()
{
    m_switchTabTimer.stop();
    m_switchTabCurrentIndex = -1;
}

FyTabBar::FyTabBar(QWidget* parent)
    : QWidget{parent}
    , p{std::make_unique<FyTabBarPrivate>(this)}
{
    p->init();
}

FyTabBar::~FyTabBar() = default;

FyTabBar::Shape FyTabBar::shape() const
{
    return p->m_shape;
}

void FyTabBar::setShape(Shape shape)
{
    if(std::exchange(p->m_shape, shape) == shape) {
        return;
    }

    p->refresh();
}

int FyTabBar::addTab(const QString& text)
{
    return insertTab(-1, text);
}

int FyTabBar::addTab(const QIcon& icon, const QString& text)
{
    return insertTab(-1, icon, text);
}

int FyTabBar::insertTab(int index, const QString& text)
{
    return insertTab(index, {}, text);
}

int FyTabBar::insertTab(int index, const QIcon& icon, const QString& text)
{
    if(!p->validIndex(index)) {
        index = static_cast<int>(p->m_tabList.size());
        p->m_tabList.push_back(new FyTabBarPrivate::Tab{icon, text});
    }
    else {
        p->m_tabList.insert(p->m_tabList.begin() + index, new FyTabBarPrivate::Tab{icon, text});
    }
#ifndef QT_NO_SHORTCUT
    p->m_tabList.at(index)->shortcutId = grabShortcut(QKeySequence::mnemonic(text));
#endif
    p->m_firstVisible = std::max(std::min(index, p->m_firstVisible), 0);
    p->refresh();

    if(std::cmp_equal(p->m_tabList.size(), 1)) {
        setCurrentIndex(index);
    }
    else if(index <= p->m_currentIndex) {
        ++p->m_currentIndex;
    }

    if(index <= p->m_lastVisible) {
        ++p->m_lastVisible;
    }
    else {
        p->m_lastVisible = index;
    }

    if(p->m_closeButtonOnTabs) {
        const auto closeSide
            = static_cast<ButtonPosition>(style()->styleHint(QStyle::SH_TabBar_CloseButtonPosition, nullptr, this));
        auto* closeButton = new CloseButton(this);
        QObject::connect(closeButton, &QAbstractButton::clicked, this,
                         [this, closeButton] { p->closeTab(closeButton); });
        setTabButton(index, closeSide, closeButton);
    }

    for(auto* tab : std::as_const(p->m_tabList)) {
        if(tab->lastTab >= index) {
            ++tab->lastTab;
        }
    }

    tabInserted(index);
    p->autoHideTabs();
    return index;
}

void FyTabBar::removeTab(int index)
{
    if(p->validIndex(index)) {
        auto* removedTab = p->m_tabList.at(index);
        if(p->m_dragInProgress) {
            p->moveTabFinished(p->m_pressedIndex);
        }

#ifndef QT_NO_SHORTCUT
        releaseShortcut(p->m_tabList.at(index)->shortcutId);
#endif
        if(removedTab->leftWidget) {
            removedTab->leftWidget->hide();
            removedTab->leftWidget->deleteLater();
            removedTab->leftWidget = nullptr;
        }
        if(removedTab->rightWidget) {
            removedTab->rightWidget->hide();
            removedTab->rightWidget->deleteLater();
            removedTab->rightWidget = nullptr;
        }

        int newIndex{removedTab->lastTab};
        p->m_tabList.erase(p->m_tabList.begin() + index);
        p->m_layoutDirty = true;
        delete removedTab;

        for(auto* tab : std::as_const(p->m_tabList)) {
            if(tab->lastTab == index) {
                tab->lastTab = -1;
            }
            if(tab->lastTab > index) {
                --tab->lastTab;
            }
        }

        p->calculateFirstLastVisible(index, false, true);

        if(index == p->m_currentIndex) {
            // Reset first so selecting a replacement always emits currentChanged()
            p->m_currentIndex = -1;
            if(p->m_firstVisible >= 0 && p->m_lastVisible >= 0) {
                switch(p->m_selectionBehaviorOnRemove) {
                    case SelectPreviousTab:
                        if(newIndex > index) {
                            newIndex--;
                        }
                        if(p->validIndex(newIndex) && p->m_tabList.at(newIndex)->visible) {
                            break;
                        }
                        [[fallthrough]];
                    case SelectRightTab:
                        newIndex = std::clamp(index, p->m_firstVisible, p->m_lastVisible);
                        break;
                    case SelectLeftTab:
                        newIndex = std::clamp(index - 1, p->m_firstVisible, p->m_lastVisible);
                        break;
                    default:
                        break;
                }

                if(p->validIndex(newIndex)) {
                    // Preserve the replacement tab’s selection history
                    const int previousTab = p->m_tabList.at(newIndex)->lastTab;
                    setCurrentIndex(newIndex);
                    p->m_tabList.at(newIndex)->lastTab = previousTab;
                }
                else {
                    Q_EMIT currentChanged(-1);
                }
            }
            else {
                Q_EMIT currentChanged(-1);
            }
        }
        else if(index < p->m_currentIndex) {
            setCurrentIndex(p->m_currentIndex - 1);
        }

        p->refresh();
        p->autoHideTabs();
        tabRemoved(index);
    }
}

void FyTabBar::moveTab(int from, int to)
{
    if(from == to || !p->validIndex(from) || !p->validIndex(to)) {
        return;
    }

    const QPoint pressedPos = tabRect(p->m_pressedIndex).topLeft();

    auto* movedTab = p->m_tabList.at(from);
    p->m_tabList.erase(p->m_tabList.begin() + from);
    p->m_tabList.insert(p->m_tabList.begin() + to, movedTab);

    for(auto* tab : std::as_const(p->m_tabList)) {
        tab->lastTab = p->calculateNewPosition(from, to, tab->lastTab);
    }

    const int previousIndex = p->m_currentIndex;
    p->m_currentIndex       = p->calculateNewPosition(from, to, p->m_currentIndex);

    p->m_pressedIndex = p->calculateNewPosition(from, to, p->m_pressedIndex);

    std::vector<QPoint> prevPositions;
    if(p->m_dragInProgress && p->isAnimated()) {
        prevPositions.reserve(count());
        for(int i{0}; i < count(); ++i) {
            prevPositions.push_back(tabRect(i).topLeft());
        }
    }

    p->layoutTabs();

    for(int i{0}; std::cmp_less(i, prevPositions.size()); ++i) {
        const QPoint delta = prevPositions.at(i) - tabRect(i).topLeft();
        if(i == p->m_pressedIndex || delta.isNull()) {
            continue;
        }

        auto* tab           = p->at(i);
        const QPoint offset = tab->dragOffset + delta;
        if(tab->animation) {
            tab->animation->stop();
        }
        tab->dragOffset = offset;
        tab->startAnimation(p.get(), AnimationDuration);
    }

    if(p->m_dragInProgress) {
        p->m_dragStartPosition += tabRect(p->m_pressedIndex).topLeft() - pressedPos;
    }

    updateGeometry();
    update();
    Q_EMIT tabMoved(from, to);
    if(previousIndex != p->m_currentIndex) {
        Q_EMIT currentChanged(p->m_currentIndex);
    }
}

bool FyTabBar::isTabEnabled(int index) const
{
    if(const auto* tab = p->at(index)) {
        return tab->enabled;
    }

    return false;
}

void FyTabBar::setTabEnabled(int index, bool enabled)
{
    if(auto* tab = p->at(index)) {
        tab->enabled = enabled;
#ifndef QT_NO_SHORTCUT
        setShortcutEnabled(tab->shortcutId, enabled);
#endif
        update();
        if(!enabled && index == p->m_currentIndex) {
            setCurrentIndex(p->selectNewCurrentIndexFrom(index + 1));
        }
        else if(enabled && !isTabVisible(p->m_currentIndex)) {
            setCurrentIndex(p->selectNewCurrentIndexFrom(index));
        }
    }
}

bool FyTabBar::isTabVisible(int index) const
{
    if(p->validIndex(index)) {
        return p->m_tabList.at(index)->visible;
    }

    return false;
}

void FyTabBar::setTabVisible(int index, bool visible)
{
    if(auto* tab = p->at(index)) {
        if(visible == tab->visible) {
            return;
        }

        tab->visible = visible;
        if(tab->leftWidget) {
            tab->leftWidget->setVisible(visible);
        }
        if(tab->rightWidget) {
            tab->rightWidget->setVisible(visible);
        }
#ifndef QT_NO_SHORTCUT
        setShortcutEnabled(tab->shortcutId, visible);
#endif
        p->calculateFirstLastVisible(index, visible, false);
        if(!visible && index == p->m_currentIndex) {
            const int newIndex = p->selectNewCurrentIndexFrom(index + 1);
            setCurrentIndex(newIndex);
        }

        p->refresh();
    }
}

QString FyTabBar::tabText(int index) const
{
    if(const auto* tab = p->at(index)) {
        return tab->text;
    }

    return {};
}

void FyTabBar::setTabText(int index, const QString& text)
{
    if(auto* tab = p->at(index)) {
        if(tab->text == text) {
            return;
        }

        p->m_textSizes.erase(tab->text);
        tab->text = text;
#ifndef QT_NO_SHORTCUT
        releaseShortcut(tab->shortcutId);
        tab->shortcutId = grabShortcut(QKeySequence::mnemonic(text));
        setShortcutEnabled(tab->shortcutId, tab->enabled);
#endif
        p->refresh();
    }
}

QColor FyTabBar::tabTextColor(int index) const
{
    if(const auto* tab = p->at(index)) {
        return tab->textColor;
    }

    return {};
}

void FyTabBar::setTabTextColor(int index, const QColor& colour)
{
    if(auto* tab = p->at(index)) {
        tab->textColor = colour;
        update(tabRect(index));
    }
}

QIcon FyTabBar::tabIcon(int index) const
{
    if(const auto* tab = p->at(index)) {
        return tab->icon;
    }

    return {};
}

void FyTabBar::setTabIcon(int index, const QIcon& icon)
{
    if(auto* tab = p->at(index)) {
        const bool simpleIconChange = (!icon.isNull() && !tab->icon.isNull());
        tab->icon                   = icon;
        if(simpleIconChange) {
            update(tabRect(index));
        }
        else {
            p->refresh();
        }
    }
}

QString FyTabBar::tabToolTip(int index) const
{
    if(const auto* tab = p->at(index)) {
        return tab->toolTip;
    }

    return {};
}

void FyTabBar::setTabToolTip(int index, const QString& tip)
{
    if(auto* tab = p->at(index)) {
        tab->toolTip = tip;
    }
}

Qt::TextElideMode FyTabBar::elideMode() const
{
    return p->m_elideMode;
}

void FyTabBar::setElideMode(Qt::TextElideMode mode)
{
    p->m_elideMode          = mode;
    p->m_elideModeSetByUser = true;
    p->m_textSizes.clear();
    p->refresh();
}

QVariant FyTabBar::tabData(int index) const
{
    if(const auto* tab = p->at(index)) {
        return tab->data;
    }

    return {};
}

void FyTabBar::setTabData(int index, const QVariant& value)
{
    if(auto* tab = p->at(index)) {
        tab->data = value;
    }
}

QRect FyTabBar::tabRect(int index) const
{
    if(const auto* tab = p->at(index)) {
        if(p->m_layoutDirty) {
            p->layoutTabs();
        }
        if(!tab->visible) {
            return {};
        }

        return QStyle::visualRect(layoutDirection(), rect(), tab->rect);
    }

    return {};
}

int FyTabBar::tabAt(const QPoint& position) const
{
    if(p->validIndex(p->m_currentIndex) && tabRect(p->m_currentIndex).contains(position)) {
        return p->m_currentIndex;
    }

    for(int i{0}; i < count(); ++i) {
        if(tabRect(i).contains(position)) {
            return i;
        }
    }

    return -1;
}

int FyTabBar::currentIndex() const
{
    if(p->validIndex(p->m_currentIndex)) {
        return p->m_currentIndex;
    }

    return -1;
}

int FyTabBar::count() const
{
    return static_cast<int>(p->m_tabList.size());
}

QSize FyTabBar::sizeHint() const
{
    if(p->m_layoutDirty) {
        p->layoutTabs();
    }

    return p->m_sizeHint;
}

QSize FyTabBar::minimumSizeHint() const
{
    if(p->m_layoutDirty) {
        p->layoutTabs();
    }

    return p->m_minimumSizeHint;
}

bool FyTabBar::hasHeightForWidth() const
{
    return !verticalTabs(p->m_shape);
}

int FyTabBar::heightForWidth(int width) const
{
    if(!hasHeightForWidth()) {
        return -1;
    }

    if(p->m_layoutDirty) {
        p->layoutTabs();
    }

    return p->layoutRows(width, false);
}

bool FyTabBar::drawBase() const
{
    return p->m_drawBase;
}

void FyTabBar::setDrawBase(bool drawBase)
{
    if(p->m_drawBase == drawBase) {
        return;
    }

    p->m_drawBase = drawBase;
    update();
}

QSize FyTabBar::iconSize() const
{
    if(p->m_iconSize.isValid()) {
        return p->m_iconSize;
    }

    const int iconExtent = style()->pixelMetric(QStyle::PM_TabBarIconSize, nullptr, this);
    return {iconExtent, iconExtent};
}

void FyTabBar::setIconSize(const QSize& size)
{
    p->m_iconSize = size;
    p->refresh();
}

bool FyTabBar::tabsClosable() const
{
    return p->m_closeButtonOnTabs;
}

void FyTabBar::setTabsClosable(bool closable)
{
    if(p->m_closeButtonOnTabs == closable) {
        return;
    }

    p->m_closeButtonOnTabs = closable;

    const auto closeSide
        = static_cast<ButtonPosition>(style()->styleHint(QStyle::SH_TabBar_CloseButtonPosition, nullptr, this));
    if(!closable) {
        for(auto* tab : std::as_const(p->m_tabList)) {
            if(closeSide == LeftSide && tab->leftWidget) {
                tab->leftWidget->hide();
                tab->leftWidget->deleteLater();
                tab->leftWidget = nullptr;
            }
            if(closeSide == RightSide && tab->rightWidget) {
                tab->rightWidget->hide();
                tab->rightWidget->deleteLater();
                tab->rightWidget = nullptr;
            }
        }
    }
    else {
        for(int i{0}; std::cmp_less(i, p->m_tabList.size()); ++i) {
            if(tabButton(i, closeSide)) {
                continue;
            }

            auto* closeButton = new CloseButton(this);
            QObject::connect(closeButton, &QAbstractButton::clicked, this,
                             [this, closeButton] { p->closeTab(closeButton); });
            setTabButton(i, closeSide, closeButton);
        }
    }

    p->refresh();
}

QWidget* FyTabBar::tabButton(int index, ButtonPosition position) const
{
    if(const auto* tab = p->at(index)) {
        return position == LeftSide ? tab->leftWidget : tab->rightWidget;
    }

    return nullptr;
}

void FyTabBar::setTabButton(int index, ButtonPosition position, QWidget* widget)
{
    if(!p->validIndex(index)) {
        return;
    }

    if(widget) {
        widget->setParent(this);
        widget->lower();
        widget->setVisible(isTabVisible(index));
    }

    auto& tab = *p->m_tabList.at(index);
    if(position == LeftSide) {
        if(tab.leftWidget) {
            tab.leftWidget->hide();
        }
        tab.leftWidget = widget;
    }
    else {
        if(tab.rightWidget) {
            tab.rightWidget->hide();
        }
        tab.rightWidget = widget;
    }

    p->refresh();
}

FyTabBar::SelectionBehavior FyTabBar::selectionBehaviorOnRemove() const
{
    return p->m_selectionBehaviorOnRemove;
}

void FyTabBar::setSelectionBehaviorOnRemove(FyTabBar::SelectionBehavior behavior)
{
    p->m_selectionBehaviorOnRemove = behavior;
}

bool FyTabBar::expanding() const
{
    return p->m_expanding;
}

void FyTabBar::setExpanding(bool enabled)
{
    if(std::exchange(p->m_expanding, enabled) == enabled) {
        return;
    }

    p->refresh();
}

bool FyTabBar::isMovable() const
{
    return p->m_movable;
}

void FyTabBar::setMovable(bool movable)
{
    p->m_movable = movable;
}

bool FyTabBar::documentMode() const
{
    return p->m_documentMode;
}

void FyTabBar::setDocumentMode(bool enabled)
{
    p->m_documentMode = enabled;
    p->refresh();
}

bool FyTabBar::autoHide() const
{
    return p->m_autoHide;
}

void FyTabBar::setAutoHide(bool hide)
{
    if(std::exchange(p->m_autoHide, hide) == hide) {
        return;
    }

    if(hide) {
        p->autoHideTabs();
    }
    else {
        setVisible(true);
    }
}

bool FyTabBar::changeCurrentOnDrag() const
{
    return p->m_changeCurrentOnDrag;
}

void FyTabBar::setChangeCurrentOnDrag(bool change)
{
    p->m_changeCurrentOnDrag = change;
    if(!change) {
        p->killSwitchTabTimer();
    }
}

void FyTabBar::clearHoverState()
{
    p->m_mousePosition = {-1, -1};
    if(p->m_hoverRect.isValid()) {
        update(p->m_hoverRect);
    }

    p->m_hoverRect             = {};
    p->m_accumulatedAngleDelta = {};
}

void FyTabBar::setCurrentIndex(int index)
{
    if(p->m_dragInProgress && p->m_pressedIndex != -1) {
        return;
    }

    if(p->m_currentIndex == index) {
        return;
    }

    const int oldIndex{p->m_currentIndex};
    if(auto* tab = p->at(index)) {
        p->m_currentIndex = index;
        p->refresh();
        if(p->validIndex(oldIndex)) {
            tab->lastTab = oldIndex;
        }

        Q_EMIT currentChanged(index);
    }
}

QSize FyTabBar::tabSizeHint(int index) const
{
    // Keep the size calculation consistent with QCommonStylePrivate::tabLayout

    const auto* tab = p->at(index);
    if(!tab) {
        return {};
    }

    QStyleOptionTab opt;
    p->initBasicStyleOption(&opt, index);
    opt.text = tab->text;

    const QSize iconSize       = tab->icon.isNull() ? QSize{0, 0} : opt.iconSize;
    const int horizontalFrame  = style()->pixelMetric(QStyle::PM_TabBarTabHSpace, &opt, this);
    const int verticalFrame    = style()->pixelMetric(QStyle::PM_TabBarTabVSpace, &opt, this);
    const QFontMetrics metrics = fontMetrics();

    const int maxWidgetHeight = std::max(opt.leftButtonSize.height(), opt.rightButtonSize.height());
    const int maxWidgetWidth  = std::max(opt.leftButtonSize.width(), opt.rightButtonSize.width());

    int widgetWidth{0};
    int widgetHeight{0};
    int padding{0};
    if(!opt.leftButtonSize.isEmpty()) {
        padding += 4;
        widgetWidth += opt.leftButtonSize.width();
        widgetHeight += opt.leftButtonSize.height();
    }
    if(!opt.rightButtonSize.isEmpty()) {
        padding += 4;
        widgetWidth += opt.rightButtonSize.width();
        widgetHeight += opt.rightButtonSize.height();
    }
    if(!opt.icon.isNull()) {
        padding += 4;
    }

    auto it = p->m_textSizes.find(tab->text);
    if(it == p->m_textSizes.end()) {
        it = p->m_textSizes.emplace(tab->text, metrics.size(Qt::TextShowMnemonic, tab->text)).first;
    }

    const int textWidth = it->second.width();
    QSize contentsSize;
    if(verticalTabs(p->m_shape)) {
        contentsSize = {std::max({maxWidgetWidth, metrics.height(), iconSize.height()}) + verticalFrame,
                        textWidth + iconSize.width() + horizontalFrame + widgetHeight + padding};
    }
    else {
        contentsSize = {textWidth + iconSize.width() + horizontalFrame + widgetWidth + padding,
                        std::max({maxWidgetHeight, metrics.height(), iconSize.height()}) + verticalFrame};
    }

    return style()->sizeFromContents(QStyle::CT_TabBarTab, &opt, contentsSize, this);
}

QSize FyTabBar::minimumTabSizeHint(int index) const
{
    auto* tab             = p->m_tabList.at(index);
    const QString oldText = tab->text;
    tab->text = computeElidedText(p->m_elideMode == Qt::ElideNone ? Qt::ElideRight : p->m_elideMode, oldText);
    tab->measuringMinimum = true;
    const QSize size      = tabSizeHint(index);
    tab->text             = oldText;
    tab->measuringMinimum = false;
    return size;
}

void FyTabBar::tabInserted(int /*index*/) { }

void FyTabBar::tabRemoved(int /*index*/) { }

void FyTabBar::tabLayoutChange() { }

bool FyTabBar::event(QEvent* event)
{
    switch(event->type()) {
        case QEvent::HoverMove:
        case QEvent::HoverEnter: {
            const auto* hoverEvent = static_cast<QHoverEvent*>(event);
            p->m_mousePosition     = hoverEvent->position().toPoint();
            const auto hovered     = tabRect(tabAt(p->m_mousePosition));
            if(hovered != p->m_hoverRect) {
                update(p->m_hoverRect);
                p->m_hoverRect = hovered;
                update(hovered);
            }

            return true;
        }
        case QEvent::HoverLeave: {
            clearHoverState();
            return true;
        }
        case QEvent::ToolTip:
            if(const auto* tab = p->at(tabAt(static_cast<QHelpEvent*>(event)->pos()));
               tab && (!tab->toolTip.isEmpty())) {
                QToolTip::showText(static_cast<QHelpEvent*>(event)->globalPos(), tab->toolTip, this);
                return true;
            }

            break;
#ifndef QT_NO_SHORTCUT
        case QEvent::Shortcut: {
            const auto* shortcutEvent = static_cast<QShortcutEvent*>(event);
            for(int i{0}; std::cmp_less(i, p->m_tabList.size()); ++i) {
                const auto* tab = p->m_tabList.at(i);
                if(tab->shortcutId == shortcutEvent->shortcutId()) {
                    setCurrentIndex(i);
                    return true;
                }
            }
            break;
        }
#endif
        case QEvent::DragEnter:
            if(p->m_changeCurrentOnDrag) {
                event->accept();
            }
            break;
        case QEvent::DragMove:
            if(p->m_changeCurrentOnDrag) {
                const int tabIndex = tabAt(static_cast<QDragMoveEvent*>(event)->position().toPoint());
                if(isTabEnabled(tabIndex) && p->m_switchTabCurrentIndex != tabIndex) {
                    p->m_switchTabCurrentIndex = tabIndex;
                    p->m_switchTabTimer.start(style()->styleHint(QStyle::SH_TabBar_ChangeCurrentDelay, nullptr, this),
                                              this);
                }
                event->ignore();
            }
            break;
        case QEvent::DragLeave:
        case QEvent::Drop:
            p->killSwitchTabTimer();
            event->ignore();
            break;
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseMove:
            p->m_mousePosition = static_cast<QMouseEvent*>(event)->position().toPoint();
            p->m_mouseButtons  = static_cast<QMouseEvent*>(event)->buttons();
            break;
        default:
            break;
    }

    return QWidget::event(event);
}

void FyTabBar::resizeEvent(QResizeEvent* /*event*/)
{
    if(p->m_layoutDirty) {
        updateGeometry();
    }
    p->layoutTabs();
}

void FyTabBar::showEvent(QShowEvent* /*event*/)
{
    if(p->m_layoutDirty) {
        p->refresh();
    }
    if(!p->validIndex(p->m_currentIndex)) {
        setCurrentIndex(0);
    }
}

void FyTabBar::hideEvent(QHideEvent* event)
{
    QWidget::hideEvent(event);
}

void FyTabBar::paintEvent(QPaintEvent* /*event*/)
{
    QStylePainter painter{this};

    const int selected = p->m_dragInProgress ? p->m_pressedIndex : p->m_currentIndex;
    if(p->m_drawBase) {
        QStyleOptionTabBarBase base;
        FyTabBarPrivate::initStyleBaseOption(&base, this, size());
        for(int i{0}; i < count(); ++i) {
            base.tabBarRect |= tabRect(i);
        }
        base.selectedTabRect = tabRect(selected);
        painter.drawPrimitive(QStyle::PE_FrameTabBarBase, base);
    }

    const auto drawTab = [&](int index) {
        QStyleOptionTab opt;
        initStyleOption(&opt, index);

        const auto offset = p->at(index)->dragOffset;
        if(!offset.isNull()) {
            opt.rect.translate(offset);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
            opt.position = QStyleOptionTab::Moving;
#endif
        }
        if(!(opt.state & QStyle::State_Enabled)) {
            opt.palette.setCurrentColorGroup(QPalette::Disabled);
        }

        const bool vertical = verticalTabs(p->m_shape);
        painter.save();
        painter.translate(useRowCoordinates(opt));
        // Keep the selected tab’s base from obscuring the next row
        painter.setClipRect(vertical ? QRect{0, 0, opt.rect.width(), height()}
                                     : QRect{0, 0, width(), opt.rect.height()});
        painter.drawControl(QStyle::CE_TabBarTab, opt);
        painter.restore();
    };

    for(int i{0}; i < count(); ++i) {
        if(i != selected && isTabVisible(i)) {
            drawTab(i);
        }
    }
    if(isTabVisible(selected) && !p->m_dragInProgress) {
        drawTab(selected);
    }
}

void FyTabBar::mousePressEvent(QMouseEvent* event)
{
    const QPoint pos = event->position().toPoint();
    Q_EMIT tabBarClicked(p->indexAtPos(pos));

    if(event->button() != Qt::LeftButton) {
        event->ignore();
        return;
    }

    if(p->m_pressedIndex != -1 && p->m_movable) {
        p->moveTabFinished(p->m_pressedIndex);
    }

    const int index = p->indexAtPos(pos);
    if(const auto* tab = p->at(index); tab && tab->animation) {
        tab->animation->stop();
        p->layoutTab(index);
    }
    p->m_pressedIndex = index;

    if(p->validIndex(p->m_pressedIndex)) {
        QStyleOptionTabBarBase optTabBase;
        optTabBase.initFrom(this);
        optTabBase.documentMode = p->m_documentMode;

        if(event->type() == style()->styleHint(QStyle::SH_TabBar_SelectMouseType, &optTabBase, this)) {
            setCurrentIndex(p->m_pressedIndex);
        }
        else {
            repaint(tabRect(p->m_pressedIndex));
        }
        if(p->m_movable) {
            p->m_dragStartPosition = event->position().toPoint();
        }
    }
}

void FyTabBar::mouseMoveEvent(QMouseEvent* event)
{
    if(p->m_movable) {
        if(p->m_pressedIndex != -1 && event->buttons() == Qt::NoButton) {
            p->moveTabFinished(p->m_pressedIndex);
        }

        if((!p->m_dragInProgress && p->m_pressedIndex != -1)
           && ((event->position().toPoint() - p->m_dragStartPosition).manhattanLength()
               > QApplication::startDragDistance())) {
            p->m_dragInProgress = true;
            p->setupMovableTab();
        }

        if(event->buttons() == Qt::LeftButton && p->m_dragInProgress && p->validIndex(p->m_pressedIndex)) {
            const QPoint pos    = event->position().toPoint();
            const bool vertical = verticalTabs(p->m_shape);
            const int target    = p->nearestTabInRow(pos, false);
            if(target >= 0 && target != p->m_pressedIndex) {
                const auto centre = tabRect(target).center();
                const bool after  = vertical ? pos.y() >= centre.y()
                                             : (isRightToLeft() ? pos.x() <= centre.x() : pos.x() >= centre.x());
                // Account for removing the dragged tab before inserting it at the gap
                const int gap = after ? target + 1 : target;
                moveTab(p->m_pressedIndex, gap > p->m_pressedIndex ? gap - 1 : gap);
            }
            if(!p->validIndex(p->m_pressedIndex)) {
                return;
            }

            const auto offset                    = pos - p->m_dragStartPosition;
            p->at(p->m_pressedIndex)->dragOffset = offset;
            const int overlap                    = style()->pixelMetric(QStyle::PM_TabBarTabOverlap, nullptr, this);
            const QPoint margin                  = vertical ? QPoint{0, overlap} : QPoint{overlap, 0};
            p->m_movingTab->move(tabRect(p->m_pressedIndex).topLeft() + offset - margin);
            p->layoutTab(p->m_pressedIndex);
            update();
        }
    }

    if(event->buttons() != Qt::LeftButton) {
        event->ignore();
        return;
    }
}

void FyTabBar::mouseReleaseEvent(QMouseEvent* event)
{
    if(p->m_closeButtonOnTabs && event->button() == Qt::MiddleButton) {
        const int index = tabAt(event->pos());
        if(index != -1) {
            Q_EMIT tabCloseRequested(index);
            return;
        }
    }

    if(event->button() != Qt::LeftButton) {
        event->ignore();
        return;
    }

    if(p->m_movable && p->m_dragInProgress && p->validIndex(p->m_pressedIndex)) {
        const int length = p->m_tabList.at(p->m_pressedIndex)->dragOffset.manhattanLength();
        const int width
            = verticalTabs(p->m_shape) ? tabRect(p->m_pressedIndex).height() : tabRect(p->m_pressedIndex).width();
        const int duration = std::min(AnimationDuration, (std::abs(length) * AnimationDuration) / std::max(1, width));
        p->m_tabList.at(p->m_pressedIndex)->startAnimation(p.get(), duration);
        p->m_dragInProgress = false;
        p->m_movingTab->setVisible(false);
        p->m_dragStartPosition = {};
    }

    // The mouse may have been released outside the pressed tab
    const int oldPressedIndex{p->m_pressedIndex};
    const int releasedIndex = p->indexAtPos(event->position().toPoint()) == oldPressedIndex ? oldPressedIndex : -1;
    p->m_pressedIndex       = -1;

    QStyleOptionTabBarBase optTabBase;
    optTabBase.initFrom(this);
    optTabBase.documentMode = p->m_documentMode;

    const bool selectOnRelease
        = (style()->styleHint(QStyle::SH_TabBar_SelectMouseType, &optTabBase, this) == QEvent::MouseButtonRelease);
    if(selectOnRelease) {
        setCurrentIndex(releasedIndex);
    }
    if(p->validIndex(oldPressedIndex)) {
        update(tabRect(oldPressedIndex));
    }
}

void FyTabBar::mouseDoubleClickEvent(QMouseEvent* event)
{
    const QPoint pos = event->position().toPoint();
    Q_EMIT tabBarDoubleClicked(tabAt(pos));
    mousePressEvent(event);
}

void FyTabBar::wheelEvent(QWheelEvent* event)
{
    if(style()->styleHint(QStyle::SH_TabBar_AllowWheelScrolling, nullptr, this)) {
        p->m_accumulatedAngleDelta += event->angleDelta();

        const int xSteps = p->m_accumulatedAngleDelta.x() / QWheelEvent::DefaultDeltasPerStep;
        const int ySteps = p->m_accumulatedAngleDelta.y() / QWheelEvent::DefaultDeltasPerStep;
        int offset{0};
        if(xSteps > 0 || ySteps > 0) {
            offset                     = -1;
            p->m_accumulatedAngleDelta = {};
        }
        else if(xSteps < 0 || ySteps < 0) {
            offset                     = 1;
            p->m_accumulatedAngleDelta = {};
        }

        const int oldCurrentIndex = p->m_currentIndex;
        p->setCurrentNextEnabledIndex(offset);
        if(oldCurrentIndex != p->m_currentIndex) {
            event->accept();
            return;
        }

        QWidget::wheelEvent(event);
    }
}

void FyTabBar::keyPressEvent(QKeyEvent* event)
{
    if(!verticalTabs(p->m_shape) && (event->key() == Qt::Key_Up || event->key() == Qt::Key_Down)) {
        const auto current = tabRect(currentIndex());
        const int y        = current.center().y() + (event->key() == Qt::Key_Up ? -current.height() : current.height());
        const int nearest  = p->nearestTabInRow({current.center().x(), y}, true);
        if(nearest >= 0) {
            setCurrentIndex(nearest);
        }
        else {
            event->ignore();
        }

        return;
    }

    if(event->key() != Qt::Key_Left && event->key() != Qt::Key_Right) {
        event->ignore();
        return;
    }

    const int offset = event->key() == (isRightToLeft() ? Qt::Key_Right : Qt::Key_Left) ? -1 : 1;
    p->setCurrentNextEnabledIndex(offset);
}

void FyTabBar::changeEvent(QEvent* event)
{
    switch(event->type()) {
        case QEvent::StyleChange:
            if(!p->m_elideModeSetByUser) {
                p->m_elideMode
                    = static_cast<Qt::TextElideMode>(style()->styleHint(QStyle::SH_TabBar_ElideMode, nullptr, this));
            }
            [[fallthrough]];
        case QEvent::LayoutDirectionChange:
        case QEvent::FontChange:
            p->m_textSizes.clear();
            p->refresh();
            break;
        default:
            break;
    }

    QWidget::changeEvent(event);
}

void FyTabBar::timerEvent(QTimerEvent* event)
{
    if(event->timerId() == p->m_switchTabTimer.timerId()) {
        p->m_switchTabTimer.stop();
        setCurrentIndex(p->m_switchTabCurrentIndex);
        p->m_switchTabCurrentIndex = -1;
    }

    QWidget::timerEvent(event);
}

void FyTabBar::initStyleOption(QStyleOptionTab* option, int tabIndex) const
{
    p->initBasicStyleOption(option, tabIndex);

    const auto origin   = useRowCoordinates(*option);
    const auto textRect = style()->subElementRect(QStyle::SE_TabBarTabText, option, this);
    option->rect.translate(origin);
    const auto mode = p->m_elideMode == Qt::ElideNone ? Qt::ElideRight : p->m_elideMode;
    option->text    = fontMetrics().elidedText(option->text, mode, textRect.width(), Qt::TextShowMnemonic);
}
} // namespace Fooyin

#include "fytabbar.moc"
#include "moc_fytabbar.cpp"
