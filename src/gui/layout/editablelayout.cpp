/*
 * Fooyin
 * Copyright © 2022, Luke Taylor <luket@pm.me>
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

#include "editablelayout_p.h"

#include "contextmenuids.h"
#include "dialog/exportlayoutdialog.h"
#include "internalguisettings.h"
#include "layoutcommands.h"
#include "layoutdragcontroller.h"
#include "layoututils.h"
#include "splitters/splitterwidget.h"
#include "toolbarmanager.h"
#include "utils/actions/command.h"
#include "widgetmigration.h"
#include "widgetpalette.h"
#include "widgets/dummy.h"
#include "widgets/menuheader.h"

#include <core/coresettings.h>
#include <gui/contextmenuutils.h>
#include <gui/guiconstants.h>
#include <gui/guisettings.h>
#include <gui/guiutils.h>
#include <gui/layout/editablelayout.h>
#include <gui/layout/layoutprovider.h>
#include <gui/widgetprovider.h>
#include <gui/widgets/messagebanner.h>
#include <gui/widgets/overlaywidget.h>
#include <utils/actions/actioncontainer.h>
#include <utils/actions/actionmanager.h>
#include <utils/crypto.h>
#include <utils/id.h>
#include <utils/settings/settingsmanager.h>

#include <QApplication>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStyle>
#include <QUndoStack>
#include <QVariantAnimation>
#include <QWidgetAction>

#include <array>

using namespace Qt::StringLiterals;

constexpr auto LayoutVersion = 1;

namespace Fooyin {
namespace {
FyWidget* findLayoutWidget(QWidget* widget)
{
    while(widget) {
        if(auto* candidate = qobject_cast<FyWidget*>(widget)) {
            auto* parent = qobject_cast<WidgetContainer*>(candidate->findParent());
            if(parent && parent->widgetAtId(candidate->id()) == candidate) {
                return candidate;
            }
        }
        widget = widget->parentWidget();
    }

    return nullptr;
}

FyWidget* findSplitterChild(QWidget* widget, const QPoint& pos)
{
    auto* fyWidget = findLayoutWidget(widget);
    if(!fyWidget) {
        return nullptr;
    }

    if(auto* container = qobject_cast<WidgetContainer*>(fyWidget)) {
        const QPoint widgetPos = container->mapFromGlobal(pos);
        if(auto* childWidget = container->widgetAtPosition(widgetPos)) {
            return childWidget;
        }
    }

    return fyWidget;
}

void preserveWidgetIds(QJsonObject& widgetObject, FyWidget* widget)
{
    if(!widget || widgetObject.empty() || !widgetObject.constBegin()->isObject()) {
        return;
    }

    const QString widgetName = widgetObject.constBegin().key();
    QJsonObject widgetData   = widgetObject.value(widgetName).toObject();
    widgetData["ID"_L1]      = widget->id().name();

    if(const auto* container = qobject_cast<WidgetContainer*>(widget)) {
        QJsonArray children = widgetData.value("Widgets"_L1).toArray();
        const auto widgets  = container->widgets();

        for(qsizetype i{0}; i < children.size() && std::cmp_less(i, widgets.size()); ++i) {
            if(children.at(i).isObject()) {
                QJsonObject childObject = children.at(i).toObject();
                preserveWidgetIds(childObject, widgets.at(i));
                children[i] = childObject;
            }
        }

        widgetData["Widgets"_L1] = children;
    }

    widgetObject[widgetName] = widgetData;
}
} // namespace

class LayoutTransitionOverlay : public QWidget
{
public:
    struct Options
    {
        LayoutTransitionType method{Settings::Gui::Internal::DefaultLayoutTransitionMethod};
        LayoutSlideDirection slideDirection{Settings::Gui::Internal::DefaultLayoutTransitionSlideDirection};
        LayoutScaleDirection scaleDirection{Settings::Gui::Internal::DefaultLayoutTransitionScaleDirection};
        int scaleAmount{Settings::Gui::Internal::DefaultLayoutTransitionScaleAmount};
    };

    LayoutTransitionOverlay(QPixmap snapshot, int duration, Options options, QWidget* content, QWidget* parent)
        : QWidget{parent}
        , m_content{content}
        , m_snapshot{std::move(snapshot)}
        , m_options{options}
    {
        if(m_options.method < LayoutTransitionType::CrossFade
           || m_options.method > LayoutTransitionType::SlideAndFade) {
            m_options.method = Settings::Gui::Internal::DefaultLayoutTransitionMethod;
        }
        m_options.scaleAmount = std::clamp(m_options.scaleAmount, 1, 100);

        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setGeometry(parent->rect());
        parent->installEventFilter(this);

        m_animation.setStartValue(1.0);
        m_animation.setEndValue(0.0);
        m_animation.setDuration(std::clamp(duration, 1, 3000));
        m_animation.setEasingCurve(m_options.method == LayoutTransitionType::FadeThroughBackground
                                       ? QEasingCurve::InOutCubic
                                       : QEasingCurve::OutCubic);

        QObject::connect(&m_animation, &QVariantAnimation::valueChanged, this, [this] {
            if(!m_nextSnapshot.isNull() && isVisible()) {
                updateNextSnapshot();
            }
            update();
        });
        QObject::connect(&m_animation, &QVariantAnimation::finished, this, [this] {
            hide();
            deleteLater();
        });

        show();
        raise();
    }

    void startTransition()
    {
        QMetaObject::invokeMethod(
            this,
            [this] {
                if(!isVisible()) {
                    return;
                }

                if((m_options.method == LayoutTransitionType::ScaleAndFade
                    && m_options.scaleDirection != LayoutScaleDirection::Shrink)
                   || m_options.method == LayoutTransitionType::SlideAndFade) {
                    updateNextSnapshot();
                    if(m_nextSnapshot.isNull()) {
                        m_options.method = LayoutTransitionType::CrossFade;
                    }
                    else {
                        setAttribute(Qt::WA_OpaquePaintEvent);
                    }
                }
                m_animation.start();
            },
            Qt::QueuedConnection);
    }

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if(watched == parentWidget()) {
            if(event->type() == QEvent::Resize) {
                setGeometry(parentWidget()->rect());
            }
            else if(event->type() == QEvent::Hide) {
                hide();
                deleteLater();
            }
        }
        return QWidget::eventFilter(watched, event);
    }

protected:
    void paintEvent(QPaintEvent* /*event*/) override
    {
        QPainter painter{this};
        const qreal opacity   = m_animation.currentValue().toReal();
        const qreal progress  = 1.0 - opacity;
        const auto background = palette().brush(QPalette::Window);

        if(testAttribute(Qt::WA_OpaquePaintEvent) && !background.isOpaque()) {
            QColor colour = palette().color(QPalette::Window);
            colour.setAlpha(255);
            painter.fillRect(rect(), colour);
        }

        switch(m_options.method) {
            case LayoutTransitionType::CrossFade:
                painter.setOpacity(opacity);
                painter.drawPixmap(rect(), m_snapshot);
                break;
            case LayoutTransitionType::ScaleAndFade: {
                const bool shrink = m_options.scaleDirection == LayoutScaleDirection::Shrink;
                if(!shrink) {
                    painter.fillRect(rect(), background);
                    painter.drawPixmap(rect(), m_snapshot);
                }
                painter.setRenderHint(QPainter::SmoothPixmapTransform);
                painter.setOpacity(shrink ? opacity : progress);
                const qreal scale = 1.0 - ((m_options.scaleAmount / 100.0) * (shrink ? progress : opacity));
                painter.translate(width() / 2.0, height() / 2.0);
                painter.scale(scale, scale);
                painter.translate(-width() / 2.0, -height() / 2.0);
                painter.drawPixmap(rect(), shrink ? m_snapshot : m_nextSnapshot);
                break;
            }
            case LayoutTransitionType::SlideAndFade: {
                painter.fillRect(rect(), background);
                painter.setRenderHint(QPainter::SmoothPixmapTransform);
                const QPointF offset = slideOffset();
                const QRectF target{rect()};
                painter.setOpacity(opacity);
                painter.drawPixmap(target.translated(-progress * offset), m_snapshot, QRectF{m_snapshot.rect()});
                painter.setOpacity(progress);
                painter.drawPixmap(target.translated(opacity * offset), m_nextSnapshot, QRectF{m_nextSnapshot.rect()});
                break;
            }
            case LayoutTransitionType::FadeThroughBackground:
            default:
                if(opacity > 0.5) {
                    painter.fillRect(rect(), background);
                    painter.setOpacity((2.0 * opacity) - 1.0);
                    painter.drawPixmap(rect(), m_snapshot);
                }
                else {
                    painter.setOpacity(2.0 * opacity);
                    painter.fillRect(rect(), background);
                }
                break;
        }
    }

private:
    [[nodiscard]] QPointF slideOffset() const
    {
        switch(m_options.slideDirection) {
            case LayoutSlideDirection::Left:
                return {-static_cast<qreal>(width()), 0.0};
            case LayoutSlideDirection::Right:
                return {static_cast<qreal>(width()), 0.0};
            case LayoutSlideDirection::Top:
                return {0.0, -static_cast<qreal>(height())};
            case LayoutSlideDirection::Bottom:
                return {0.0, static_cast<qreal>(height())};
            case LayoutSlideDirection::Automatic:
            default:
                return {isRightToLeft() ? -static_cast<qreal>(width()) : static_cast<qreal>(width()), 0.0};
        }
    }

    void updateNextSnapshot()
    {
        if(size().isEmpty()) {
            return;
        }

        const qreal dpr          = devicePixelRatioF();
        const QSize snapshotSize = size() * dpr;
        if(m_nextSnapshot.size() != snapshotSize || m_nextSnapshot.devicePixelRatio() != dpr) {
            m_nextSnapshot = QPixmap{snapshotSize};
            m_nextSnapshot.setDevicePixelRatio(dpr);
        }
        m_nextSnapshot.fill(Qt::transparent);

        parentWidget()->render(&m_nextSnapshot, {}, {}, DrawWindowBackground);
        m_content->render(&m_nextSnapshot, m_content->pos(), {}, DrawChildren);
    }

    QWidget* m_content;
    QPixmap m_snapshot;
    QPixmap m_nextSnapshot;
    Options m_options;
    QVariantAnimation m_animation;
};

RootContainer::RootContainer(WidgetProvider* provider, SettingsManager* settings, QWidget* parent)
    : WidgetContainer{provider, settings, parent}
    , m_settings{settings}
    , m_layout{new QVBoxLayout(this)}
    , m_widget{new Dummy(m_settings, this)}
{
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->addWidget(m_widget);
}

void RootContainer::reset()
{
    delete m_widget;
    m_widget = new Dummy(m_settings, this);
    m_layout->addWidget(m_widget);
}

FyWidget* RootContainer::widget() const
{
    return m_widget;
}

QString RootContainer::name() const
{
    return u"Root"_s;
}

QString RootContainer::layoutName() const
{
    return name();
}

bool RootContainer::canAddWidget() const
{
    return !m_widget || qobject_cast<Dummy*>(m_widget);
}

bool RootContainer::canInsertWidget(int index) const
{
    const auto* dummy = qobject_cast<Dummy*>(m_widget.data());
    return index == 0 && (!m_widget || (dummy && dummy->missingName().isEmpty()));
}

bool RootContainer::canMoveWidget(int /*index*/, int /*newIndex*/) const
{
    return false;
}

int RootContainer::widgetIndex(const Id& id) const
{
    return m_widget && m_widget->id() == id ? 0 : -1;
}

FyWidget* RootContainer::widgetAtId(const Id& id) const
{
    return m_widget && m_widget->id() == id ? m_widget : nullptr;
}

FyWidget* RootContainer::widgetAtIndex(int index) const
{
    return index == 0 ? m_widget : nullptr;
}

int RootContainer::widgetCount() const
{
    return m_widget && !qobject_cast<Dummy*>(m_widget) ? 1 : 0;
}

WidgetList RootContainer::widgets() const
{
    if(m_widget) {
        return {m_widget};
    }

    return {};
}

int RootContainer::addWidget(FyWidget* widget)
{
    insertWidget(0, widget);
    return 0;
}

void RootContainer::insertWidget(int index, FyWidget* widget)
{
    if(!widget || !canInsertWidget(index)) {
        return;
    }

    if(m_widget) {
        replaceWidget(index, widget);
    }
    else {
        m_widget = widget;
        m_layout->addWidget(widget);
    }
    widget->show();
}

void RootContainer::moveWidget(int /*index*/, int /*newIndex*/) { }

FyWidget* RootContainer::takeWidget(int index)
{
    if(index != 0 || !m_widget) {
        return nullptr;
    }

    auto* widget = m_widget.data();
    m_layout->removeWidget(widget);
    widget->hide();
    widget->setParent(nullptr);
    m_widget = nullptr;
    return widget;
}

FyWidget* RootContainer::exchangeWidgetImpl(int /*index*/, FyWidget* newWidget)
{
    auto* previous   = m_widget.data();
    const auto* item = m_layout->replaceWidget(previous, newWidget);
    if(!item) {
        return nullptr;
    }
    delete item;
    previous->hide();
    previous->setParent(nullptr);
    m_widget = newWidget;
    return previous;
}

EditableLayoutPrivate::EditableLayoutPrivate(EditableLayout* self, ActionManager* actionManager,
                                             WidgetProvider* widgetProvider, LayoutProvider* layoutProvider,
                                             SettingsManager* settings)
    : m_self{self}
    , m_actionManager{actionManager}
    , m_settings{settings}
    , m_widgetProvider{widgetProvider}
    , m_layoutProvider{layoutProvider}
    , m_box{new QHBoxLayout(m_self)}
    , m_root{new RootContainer(m_widgetProvider, m_settings, m_self)}
    , m_layoutEditing{false}
    , m_changingLayout{false}
    , m_editingContext{new WidgetContext(m_self, Context{"Fooyin.LayoutEditing"}, m_self)}
    , m_layoutHistory{new QUndoStack(m_self)}
{
    updateMargins();
    m_box->addWidget(m_root);

    QObject::connect(m_layoutProvider, &LayoutProvider::currentLayoutChanged, m_self,
                     [this] { refreshLayoutUpdateNotice(); });

    QObject::connect(m_layoutHistory, &QUndoStack::indexChanged, m_root, [this] {
        if(!m_root->widget()) {
            m_root->reset();
        }
        if(!m_changingLayout) {
            Q_EMIT m_self->widgetsChanged();
        }
    });

    m_widgetProvider->setCommandStack(m_layoutHistory);
    m_dragController = std::make_unique<LayoutDragController>(m_self, m_layoutHistory, m_widgetProvider, m_settings);

    m_settings->subscribe<Settings::Gui::LayoutEditing>(m_self, [this](bool enabled) { changeEditingState(enabled); });
    m_settings->subscribe<Settings::Gui::Internal::EditableLayoutMargin>(m_self, [this] { updateMargins(); });
}

void EditableLayoutPrivate::refreshLayoutUpdateNotice()
{
    const auto name    = m_layoutProvider->currentLayout().name();
    const bool pending = m_layoutProvider->hasLayoutUpdate(name);
    if(m_updateNotice) {
        if(pending && m_noticeLayout == name) {
            return;
        }
        m_updateNotice->hide();
        m_updateNotice->deleteLater();
        m_noticeLayout.clear();
    }
    if(!pending) {
        return;
    }

    m_noticeLayout = name;
    m_updateNotice = new MessageBanner(m_self);
    m_updateNotice->setPosition(MessageBanner::Position::Top);
    m_updateNotice->setDismissible(false);

    auto* saveCopy = new QCheckBox(EditableLayout::tr("Save a copy of the current layout"), m_updateNotice);
    saveCopy->setToolTip(
        EditableLayout::tr("Save the current layout as ‘%1’ before applying the update.").arg(layoutCopyName()));
    m_updateNotice->addWidget(saveCopy);

    auto* buttons = new QDialogButtonBox(m_updateNotice);
    buttons->addButton(EditableLayout::tr("Use new layout"), QDialogButtonBox::AcceptRole);
    buttons->addButton(EditableLayout::tr("Keep current layout"), QDialogButtonBox::RejectRole);
    m_updateNotice->addWidget(buttons);

    QObject::connect(buttons, &QDialogButtonBox::rejected, m_updateNotice, [this, name] {
        if(!m_layoutProvider->acknowledgeLayoutUpdate(name)) {
            QMessageBox::warning(m_self, EditableLayout::tr("Layout Update"),
                                 EditableLayout::tr("Couldn’t save the layout revision for ‘%1’.").arg(name));
            return;
        }
        refreshLayoutUpdateNotice();
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, m_updateNotice,
                     [this, saveCopy] { applyLayoutUpdate(saveCopy->isChecked()); });

    m_updateNotice->setText(
        EditableLayout::tr(
            "An updated ‘%1’ layout is available.\nTo apply it later, choose Layout → Reset layout to default.")
            .arg(name));
}

QString EditableLayoutPrivate::layoutCopyName() const
{
    return m_layoutProvider->uniqueLayoutName(
        EditableLayout::tr("%1 (custom)").arg(m_layoutProvider->currentLayout().name()));
}

void EditableLayoutPrivate::applyLayoutUpdate(bool saveCopy)
{
    const auto name = m_layoutProvider->currentLayout().name();

    QString backup;
    if(saveCopy) {
        backup = layoutCopyName();
        if(!m_layoutProvider->createLayout(backup, m_self->saveCurrentToLayout(name, true))) {
            QMessageBox::warning(
                m_self, EditableLayout::tr("Layout Update"),
                EditableLayout::tr("Couldn’t save a copy of ‘%1’. Your current layout hasn’t changed.").arg(name));
            return;
        }
    }

    if(!m_layoutProvider->resetLayout(name)) {
        const auto error
            = saveCopy
                ? EditableLayout::tr("Couldn’t update ‘%1’. Your current layout was copied to ‘%2’.").arg(name, backup)
                : EditableLayout::tr("Couldn’t update ‘%1’. Your current layout hasn’t changed.").arg(name);
        QMessageBox::warning(m_self, EditableLayout::tr("Layout Update"), error);
        return;
    }

    // A normal layout switch would save the previous widgets over the restored default
    m_layoutHistory->clear();
    changeLayout(m_layoutProvider->currentLayout());
}

void EditableLayoutPrivate::setupDefault() const
{
    m_root->reset();
    m_settings->set<Settings::Gui::LayoutEditing>(true);
}

void EditableLayoutPrivate::updateMargins() const
{
    const int margin = m_settings->value<Settings::Gui::Internal::EditableLayoutMargin>();
    if(margin >= 0) {
        m_box->setContentsMargins(margin, margin, margin, margin);
    }
    else {
        m_box->setContentsMargins(m_self->style()->pixelMetric(QStyle::PM_LayoutLeftMargin),
                                  m_self->style()->pixelMetric(QStyle::PM_LayoutTopMargin),
                                  m_self->style()->pixelMetric(QStyle::PM_LayoutRightMargin),
                                  m_self->style()->pixelMetric(QStyle::PM_LayoutBottomMargin));
    }
}

void EditableLayoutPrivate::changeEditingState(bool editing)
{
    if(std::exchange(m_layoutEditing, editing) == editing) {
        return;
    }

    m_dragController->setEditing(editing);

    if(editing) {
        m_actionManager->overrideContext(m_editingContext, true);
        m_overlay = new OverlayWidget(m_self);
        qApp->installEventFilter(m_self);

        const FyStateSettings savedState;
        if(savedState.value(Settings::Gui::Internal::ShowLayoutEditingHint, true).toBool()) {
            QMetaObject::invokeMethod(
                m_self,
                [this] {
                    const FyStateSettings state;
                    if(!m_layoutEditing
                       || !state.value(Settings::Gui::Internal::ShowLayoutEditingHint, true).toBool()) {
                        return;
                    }

                    QMessageBox hint{QMessageBox::Information, EditableLayout::tr("Layout Editing"),
                                     EditableLayout::tr("Add and arrange widgets to customise your layout."),
                                     QMessageBox::Ok, m_self};
                    hint.setTextFormat(Qt::PlainText);
                    //: %1 and %2 are native names or symbols for the split and replace modifier keys.
                    hint.setInformativeText(
                        EditableLayout::tr(
                            "• Find widgets in the palette on the right (hover near the right edge if it's hidden).\n\n"
                            "• Drag widgets from the palette to add them, or drag existing ones to move them. "
                            "Hold %1 to split the target widget, or %2 to replace it.\n\n"
                            "• Select a widget to see its parent containers in the breadcrumb bar. "
                            "Select a parent to move an entire section.\n\n"
                            "• Right-click any widget to split, replace, or remove it using the context menu.")
                            .arg(LayoutUtils::modifierName(Qt::ShiftModifier),
                                 LayoutUtils::modifierName(Qt::ControlModifier)));
                    auto* dontShowAgain = new QCheckBox(EditableLayout::tr("Don't show this again"), &hint);
                    hint.setCheckBox(dontShowAgain);
                    hint.exec();

                    if(dontShowAgain->isChecked()) {
                        FyStateSettings stateSettings;
                        stateSettings.setValue(Settings::Gui::Internal::ShowLayoutEditingHint, false);
                    }
                },
                Qt::QueuedConnection);
        }
    }
    else {
        m_actionManager->overrideContext(m_editingContext, false);
        qApp->removeEventFilter(m_self);
        if(m_overlay) {
            m_overlay->deleteLater();
        }

        if(!m_changingLayout) {
            m_self->saveLayout();
            m_layoutHistory->clear();
            Q_EMIT m_self->widgetsChanged();
        }
    }
}

void EditableLayoutPrivate::changeLayout(const FyLayout& layout)
{
    using namespace Settings::Gui::Internal;

    const QScopedValueRollback changingLayout{m_changingLayout, true};

    const int duration = m_settings->fileValue(LayoutTransitionDuration, DefaultLayoutTransitionDuration).toInt();
    const bool enabled = layout.name() != m_layoutProvider->currentLayout().name()
                      && m_settings->fileValue(LayoutTransitionEnabled, DefaultLayoutTransitionEnabled).toBool();

    QPixmap snapshot;
    if(enabled && m_self->isVisible() && m_self->updatesEnabled() && !m_self->size().isEmpty()) {
        snapshot = m_self->grab();
    }

    delete m_transitionOverlay;
    if(!snapshot.isNull()) {
        const LayoutTransitionOverlay::Options options{
            .method = static_cast<LayoutTransitionType>(
                m_settings->fileValue(LayoutTransitionMethod, static_cast<int>(DefaultLayoutTransitionMethod)).toInt()),
            .slideDirection = static_cast<LayoutSlideDirection>(
                m_settings
                    ->fileValue(LayoutTransitionSlideDirection, static_cast<int>(DefaultLayoutTransitionSlideDirection))
                    .toInt()),
            .scaleDirection = static_cast<LayoutScaleDirection>(
                m_settings
                    ->fileValue(LayoutTransitionScaleDirection, static_cast<int>(DefaultLayoutTransitionScaleDirection))
                    .toInt()),
            .scaleAmount
            = m_settings->fileValue(LayoutTransitionScaleAmount, DefaultLayoutTransitionScaleAmount).toInt(),
        };
        m_transitionOverlay = new LayoutTransitionOverlay(snapshot, duration, options, m_root, m_self);
    }

    auto* window{m_self->window()};
    const bool updatesEnabled = window->updatesEnabled();
    window->setUpdatesEnabled(false);

    if(m_toolbarManager) {
        m_toolbarManager->clear();
    }
    m_root->reset();

    if(m_self->loadLayout(layout)) {
        m_layoutProvider->changeLayout(layout);
    }
    else {
        setupDefault();
    }

    if(m_root->widgetCount() == 0) {
        m_settings->set<Settings::Gui::LayoutEditing>(true);
    }
    else {
        m_settings->set<Settings::Gui::LayoutEditing>(false);
    }

    Q_EMIT m_self->layoutChanged();

    window->setUpdatesEnabled(updatesEnabled);

    if(m_transitionOverlay) {
        m_transitionOverlay->raise();
        m_transitionOverlay->startTransition();
    }
}

void EditableLayoutPrivate::showOverlay(FyWidget* widget) const
{
    if(const auto* container = qobject_cast<WidgetContainer*>(widget->findParent())) {
        const QRect widgetGeometry = container->widgetGeometry(widget);
        if(widgetGeometry.isValid()) {
            m_overlay->setGeometry(QRect{container->mapTo(m_self, widgetGeometry.topLeft()), widgetGeometry.size()});
            m_overlay->raise();
            m_overlay->show();
            return;
        }
    }

    m_overlay->setGeometry(QRect{widget->mapTo(m_self, QPoint{}), widget->size()});
    m_overlay->raise();
    m_overlay->show();
}

void EditableLayoutPrivate::hideOverlay() const
{
    m_overlay->hide();
}

void EditableLayoutPrivate::setupAddWidgetMenu(QMenu* menu, WidgetContainer* parent, FyWidget* prev,
                                               FyWidget* current) const
{
    const auto addWidgetMenu = [this](QMenu* targetMenu, WidgetContainer* container, int index) {
        m_widgetProvider->setupAddWidgetMenu(m_self, targetMenu, container, index);
        return !targetMenu->isEmpty();
    };

    if(qobject_cast<Dummy*>(current)) {
        if(!parent || !parent->canAddWidget()) {
            return;
        }

        auto* addMenu = new QMenu(EditableLayout::tr("&Insert"), menu);
        addMenu->setEnabled(parent->canAddWidget());
        m_widgetProvider->setupReplaceWidgetMenu(m_self, addMenu, parent, current->id());
        menu->addMenu(addMenu);
    }
    else if(current == prev) {
        if(parent && parent->canAddWidget()) {
            const int currentIndex = parent->widgetIndex(current->id());

            auto* beforeMenu = new QMenu(EditableLayout::tr("Insert &before"), menu);
            if(addWidgetMenu(beforeMenu, parent, currentIndex)) {
                menu->addMenu(beforeMenu);
            }

            auto* afterMenu = new QMenu(EditableLayout::tr("Insert &after"), menu);
            if(addWidgetMenu(afterMenu, parent, currentIndex + 1)) {
                menu->addMenu(afterMenu);
            }
        }

        if(auto* container = qobject_cast<WidgetContainer*>(current); container && container->canAddWidget()) {
            auto* insideMenu      = new QMenu(EditableLayout::tr("Insert &inside"), menu);
            const int insertIndex = container->widgetCount();
            if(addWidgetMenu(insideMenu, container, insertIndex)) {
                menu->addMenu(insideMenu);
            }
        }
    }
}

bool EditableLayoutPrivate::setupMoveWidgetMenu(QMenu* menu, WidgetContainer* parent, FyWidget* current) const
{
    if(!menu->isEmpty()) {
        return false;
    }

    const int widgetIndex = parent->widgetIndex(current->id());
    const bool horizontal = parent->orientation() == Qt::Horizontal;

    auto* moveLeft = new QAction(horizontal ? EditableLayout::tr("&Left") : EditableLayout::tr("&Up"), menu);
    moveLeft->setEnabled(parent->canMoveWidget(widgetIndex, widgetIndex - 1));
    QObject::connect(moveLeft, &QAction::triggered, parent, [this, parent, widgetIndex] {
        m_layoutHistory->push(new MoveWidgetCommand(m_self, m_widgetProvider, parent, widgetIndex, widgetIndex - 1));
    });
    menu->addAction(moveLeft);

    auto* moveRight = new QAction(horizontal ? EditableLayout::tr("&Right") : EditableLayout::tr("&Down"), menu);
    moveRight->setEnabled(parent->canMoveWidget(widgetIndex, widgetIndex + 1));
    QObject::connect(moveRight, &QAction::triggered, parent, [this, parent, widgetIndex] {
        m_layoutHistory->push(new MoveWidgetCommand(m_self, m_widgetProvider, parent, widgetIndex, widgetIndex + 1));
    });
    menu->addAction(moveRight);

    auto* moveFarLeft = new QAction(horizontal ? EditableLayout::tr("Far Lef&t") : EditableLayout::tr("&Top"), menu);
    moveFarLeft->setEnabled(parent->canMoveWidget(widgetIndex, 0));
    QObject::connect(moveFarLeft, &QAction::triggered, parent, [this, parent, widgetIndex] {
        m_layoutHistory->push(new MoveWidgetCommand(m_self, m_widgetProvider, parent, widgetIndex, 0));
    });
    menu->addAction(moveFarLeft);

    auto* moveFarRight
        = new QAction(horizontal ? EditableLayout::tr("Far Rig&ht") : EditableLayout::tr("&Bottom"), menu);
    moveFarRight->setEnabled(parent->canMoveWidget(widgetIndex, parent->fullWidgetCount() - 1));
    QObject::connect(moveFarRight, &QAction::triggered, parent, [this, parent, widgetIndex] {
        m_layoutHistory->push(
            new MoveWidgetCommand(m_self, m_widgetProvider, parent, widgetIndex, parent->fullWidgetCount() - 1));
    });
    menu->addAction(moveFarRight);

    return moveLeft->isEnabled() || moveRight->isEnabled() || moveFarLeft->isEnabled() || moveFarRight->isEnabled();
}

void EditableLayoutPrivate::setupUnsplitAction(QMenu* menu, WidgetContainer* parent, FyWidget* current) const
{
    if(!parent || parent == m_root || !current || qobject_cast<Dummy*>(current) || parent->widgetCount() != 1) {
        return;
    }

    auto* grandParent = qobject_cast<WidgetContainer*>(parent->findParent());
    if(!grandParent) {
        return;
    }

    auto* unsplit = new QAction(EditableLayout::tr("Remove spli&t"), menu);
    QObject::connect(unsplit, &QAction::triggered, current, [this, grandParent, parent] {
        m_layoutHistory->push(new CollapseContainerCommand(m_self, m_widgetProvider, grandParent, parent->id()));
    });
    menu->addAction(unsplit);
}

void EditableLayoutPrivate::setupPasteMenu(QMenu* menu, WidgetContainer* parent, FyWidget* prev, FyWidget* current,
                                           bool isDummy)
{
    if(m_widgetClipboard.isEmpty() || !m_widgetProvider->canCreateWidget(m_widgetClipboard.constBegin().key())) {
        return;
    }

    auto* pasteMenu = new QMenu(EditableLayout::tr("&Paste"), menu);

    if(parent) {
        auto* replace = new QAction(EditableLayout::tr("Rep&lace"), pasteMenu);
        QObject::connect(replace, &QAction::triggered, current, [this, parent, current] {
            m_layoutHistory->push(
                new ReplaceWidgetCommand(m_self, m_widgetProvider, parent, m_widgetClipboard, current->id()));
        });
        pasteMenu->addAction(replace);
    }

    if(current == prev && parent && !isDummy && parent->canAddWidget()) {
        const int currentIndex = parent->widgetIndex(current->id());

        auto* before = new QAction(EditableLayout::tr("&Before"), pasteMenu);
        QObject::connect(before, &QAction::triggered, parent, [this, parent, currentIndex] {
            m_layoutHistory->push(
                new AddWidgetCommand(m_self, m_widgetProvider, parent, m_widgetClipboard, currentIndex));
        });
        pasteMenu->addAction(before);

        auto* after = new QAction(EditableLayout::tr("&After"), pasteMenu);
        QObject::connect(after, &QAction::triggered, parent, [this, parent, currentIndex] {
            m_layoutHistory->push(
                new AddWidgetCommand(m_self, m_widgetProvider, parent, m_widgetClipboard, currentIndex + 1));
        });
        pasteMenu->addAction(after);
    }

    if(auto* container = qobject_cast<WidgetContainer*>(current); container && container->canAddWidget()) {
        const int insertIndex = current == prev ? container->widgetCount() : container->widgetIndex(prev->id()) + 1;
        auto* inside          = new QAction(EditableLayout::tr("&Inside"), pasteMenu);
        QObject::connect(inside, &QAction::triggered, container, [this, container, insertIndex] {
            m_layoutHistory->push(
                new AddWidgetCommand(m_self, m_widgetProvider, container, m_widgetClipboard, insertIndex));
        });
        pasteMenu->addAction(inside);
    }

    if(!pasteMenu->isEmpty()) {
        menu->addMenu(pasteMenu);
    }
}

void EditableLayoutPrivate::setupMarginsMenu(FyWidget* widget, QMenu* menu)
{
    auto* editor = new QWidget();
    auto* form   = new QFormLayout(editor);

    struct EditingSession
    {
        Id id;
        QMargins margins;
        bool custom{false};
    };
    const auto session = std::make_shared<EditingSession>();

    const std::array labels{EditableLayout::tr("Left"), EditableLayout::tr("Top"), EditableLayout::tr("Right"),
                            EditableLayout::tr("Bottom")};

    std::array<QSpinBox*, 4> spinBoxes{};
    for(size_t i{0}; i < spinBoxes.size(); ++i) {
        auto* spinBox = new QSpinBox(editor);
        spinBox->setRange(0, 999);
        form->addRow(labels[i], spinBox);
        spinBoxes[i] = spinBox;
    }

    auto* reset = new QPushButton(EditableLayout::tr("Restore defaults"), editor);
    form->addRow(reset);

    const auto updateControls = [widget = QPointer{widget}, spinBoxes, reset, editor] {
        if(!widget || !widget->layout()) {
            editor->setEnabled(false);
            return;
        }

        const auto margins = widget->layout()->contentsMargins();
        const std::array values{margins.left(), margins.top(), margins.right(), margins.bottom()};
        for(size_t i{0}; i < spinBoxes.size(); ++i) {
            const QSignalBlocker blocker{spinBoxes[i]};
            spinBoxes[i]->setMaximum(std::max(999, values[i]));
            spinBoxes[i]->setValue(values[i]);
        }

        reset->setEnabled(widget->hasCustomLayoutMargins());
    };

    updateControls();
    QObject::connect(m_layoutHistory, &QUndoStack::indexChanged, editor, updateControls);

    for(const auto* spinBox : spinBoxes) {
        QObject::connect(spinBox, &QSpinBox::valueChanged, widget, [this, widget, spinBoxes, session] {
            const QMargins margins{spinBoxes[0]->value(), spinBoxes[1]->value(), spinBoxes[2]->value(),
                                   spinBoxes[3]->value()};
            const auto override
                = !session->custom && margins == session->margins ? std::nullopt : std::optional{margins};
            m_layoutHistory->push(new SetWidgetMarginsCommand(m_self, widget, override, session->id));
        });
    }
    QObject::connect(reset, &QPushButton::clicked, widget, [this, widget, session] {
        m_layoutHistory->push(new SetWidgetMarginsCommand(m_self, widget, {}, session->id));
    });

    auto* marginsMenu = menu->addMenu(EditableLayout::tr("Margins"));
    auto* action      = new QWidgetAction(marginsMenu);
    action->setDefaultWidget(editor);
    marginsMenu->addAction(action);

    QObject::connect(marginsMenu, &QMenu::aboutToShow, widget, [widget, session, updateControls] {
        session->id = Id{Utils::generateUniqueHash()};
        if(const auto* layout = widget->layout()) {
            session->margins = layout->contentsMargins();
        }
        session->custom = widget->hasCustomLayoutMargins();
        updateControls();
    });
}

void EditableLayoutPrivate::setupContextMenu(FyWidget* widget, QMenu* menu)
{
    using namespace Settings::Gui::Internal;

    if(!widget || !menu) {
        return;
    }

    FyWidget* prevWidget{widget};
    FyWidget* currentWidget{widget};
    int level = m_settings->value<EditingMenuLevels>();

    while(level > 0 && currentWidget && currentWidget != m_root) {
        const bool isDummy = qobject_cast<Dummy*>(currentWidget);

        const QString header = currentWidget == widget ? (isDummy ? u"Widget"_s : currentWidget->name())
                                                       : EditableLayout::tr("Parent: %1").arg(currentWidget->name());
        menu->addAction(new MenuHeaderAction(header, menu));

        auto* parent = qobject_cast<WidgetContainer*>(currentWidget->findParent());

        ContextMenuUtils::renderStaticContextMenu(
            menu, ContextMenuIds::LayoutEditing::DefaultItems, m_settings->value<ContextMenuLayoutEditingLayout>(),
            m_settings->value<ContextMenuLayoutEditingDisabledSections>(),
            [&](const auto& id, QMenu* targetMenu, const auto& sectionEnabled) {
                if(id == QLatin1StringView{ContextMenuIds::LayoutEditing::WidgetActions}) {
                    if(sectionEnabled(ContextMenuIds::LayoutEditing::WidgetActions)) {
                        currentWidget->layoutEditingMenu(targetMenu);

                        if(!isDummy) {
                            if(currentWidget->layout()) {
                                setupMarginsMenu(currentWidget, targetMenu);
                            }

                            if(auto* splitter = qobject_cast<SplitterWidget*>(parent)) {
                                const int index   = splitter->widgetIndex(currentWidget->id());
                                const bool locked = splitter->isWidgetLocked(index);

                                const bool lockWidth = splitter->orientation() == Qt::Horizontal;
                                const QString text
                                    = lockWidth ? EditableLayout::tr("Lock width") : EditableLayout::tr("Lock height");
                                const QString statusTip
                                    = lockWidth
                                        ? EditableLayout::tr("Keep the width unchanged during automatic resizing; "
                                                             "splitter handles can still resize it")
                                        : EditableLayout::tr("Keep the height unchanged during automatic resizing; "
                                                             "splitter handles can still resize it");

                                auto* lockDimension = new QAction(text, targetMenu);
                                lockDimension->setStatusTip(statusTip);
                                lockDimension->setCheckable(true);
                                lockDimension->setChecked(locked);
                                lockDimension->setEnabled(locked || splitter->canLockWidget(index));
                                QObject::connect(
                                    lockDimension, &QAction::toggled, currentWidget,
                                    [splitter, index](bool lock) { splitter->setWidgetLocked(index, lock); });
                                targetMenu->addAction(lockDimension);
                            }
                        }
                    }
                    return;
                }
                if(id == QLatin1StringView{ContextMenuIds::LayoutEditing::Replace}) {
                    if(!isDummy && parent && sectionEnabled(ContextMenuIds::LayoutEditing::Replace)) {
                        auto* changeMenu = new QMenu(EditableLayout::tr("R&eplace"), targetMenu);
                        m_widgetProvider->setupReplaceWidgetMenu(m_self, changeMenu, parent, currentWidget->id());
                        targetMenu->addMenu(changeMenu);
                    }
                    return;
                }
                if(id == QLatin1StringView{ContextMenuIds::LayoutEditing::Split}) {
                    if(!isDummy && parent && sectionEnabled(ContextMenuIds::LayoutEditing::Split)) {
                        auto* splitMenu = new QMenu(EditableLayout::tr("&Split"), targetMenu);
                        m_widgetProvider->setupSplitWidgetMenu(m_self, splitMenu, parent, currentWidget->id());
                        targetMenu->addMenu(splitMenu);
                    }
                    return;
                }
                if(id == QLatin1StringView{ContextMenuIds::LayoutEditing::RemoveSplit}) {
                    if(!isDummy && sectionEnabled(ContextMenuIds::LayoutEditing::RemoveSplit)) {
                        setupUnsplitAction(targetMenu, parent, currentWidget);
                    }
                    return;
                }
                if(id == QLatin1StringView{ContextMenuIds::LayoutEditing::Copy}) {
                    if(!isDummy && sectionEnabled(ContextMenuIds::LayoutEditing::Copy)) {
                        auto* copy = new QAction(EditableLayout::tr("&Copy"), targetMenu);
                        copy->setEnabled(m_widgetProvider->canCreateWidget(currentWidget->layoutName()));
                        QObject::connect(copy, &QAction::triggered, currentWidget, [this, currentWidget] {
                            m_widgetClipboard = EditableLayout::saveBaseWidget(currentWidget);
                        });
                        targetMenu->addAction(copy);
                    }
                    return;
                }
                if(id == QLatin1StringView{ContextMenuIds::LayoutEditing::Paste}) {
                    if(sectionEnabled(ContextMenuIds::LayoutEditing::Paste)) {
                        setupPasteMenu(targetMenu, parent, prevWidget, currentWidget, isDummy);
                    }
                    return;
                }
                if(id == QLatin1StringView{ContextMenuIds::LayoutEditing::Insert}) {
                    if(sectionEnabled(ContextMenuIds::LayoutEditing::Insert)) {
                        setupAddWidgetMenu(targetMenu, parent, prevWidget, currentWidget);
                    }
                    return;
                }
                if(id == QLatin1StringView{ContextMenuIds::LayoutEditing::Move}) {
                    if(parent && parent != m_root && sectionEnabled(ContextMenuIds::LayoutEditing::Move)) {
                        auto* moveMenu = new QMenu(EditableLayout::tr("&Move"), targetMenu);
                        if(setupMoveWidgetMenu(moveMenu, parent, currentWidget)) {
                            targetMenu->addMenu(moveMenu);
                        }
                    }
                    return;
                }
                if(id == QLatin1StringView{ContextMenuIds::LayoutEditing::Remove}) {
                    if(sectionEnabled(ContextMenuIds::LayoutEditing::Remove)
                       && (!isDummy || (parent && parent->widgetCount() > 1))) {
                        auto* remove = new QAction(EditableLayout::tr("&Remove"), targetMenu);
                        QObject::connect(remove, &QAction::triggered, currentWidget, [this, parent, currentWidget] {
                            m_layoutHistory->push(
                                new RemoveWidgetCommand(m_self, m_widgetProvider, parent, currentWidget->id()));
                        });
                        targetMenu->addAction(remove);
                    }
                }
            });

        if(isDummy) {
            // Don't show parent menus
            return;
        }

        prevWidget    = currentWidget;
        currentWidget = parent;
        --level;
    }
}

WidgetList EditableLayoutPrivate::findAllWidgets() const
{
    if(!m_root) {
        return {};
    }

    WidgetList widgets;

    std::stack<FyWidget*> widgetsToCheck;
    widgetsToCheck.push(m_root);

    while(!widgetsToCheck.empty()) {
        auto* current = widgetsToCheck.top();
        widgetsToCheck.pop();

        if(!current) {
            continue;
        }

        widgets.push_back(current);

        if(const auto* container = qobject_cast<WidgetContainer*>(current)) {
            const auto containerWidgets = container->widgets();
            for(FyWidget* containerWidget : containerWidgets) {
                widgetsToCheck.push(containerWidget);
            }
        }
    }

    return widgets;
}

EditableLayout::EditableLayout(ActionManager* actionManager, WidgetProvider* widgetProvider,
                               LayoutProvider* layoutProvider, SettingsManager* settings, QWidget* parent)
    : QWidget{parent}
    , p{std::make_unique<EditableLayoutPrivate>(this, actionManager, widgetProvider, layoutProvider, settings)}
{
    setObjectName(u"EditableLayout"_s);
}

EditableLayout::~EditableLayout()
{
    p->m_settings->set<Settings::Gui::LayoutEditing>(false);
}

void EditableLayout::initialise()
{
    auto* editMenu = p->m_actionManager->actionContainer(Constants::Menus::Edit);

    const QStringList editCategory{tr("Edit")};

    auto* undo = new QAction(tr("&Undo"), this);
    undo->setStatusTip(tr("Undo the previous layout edit"));
    auto* undoCmd = p->m_actionManager->registerAction(undo, Constants::Actions::Undo, p->m_editingContext->context());
    undoCmd->setCategories(editCategory);
    undoCmd->setDefaultShortcut(QKeySequence::Undo);
    undoCmd->setAttribute(ProxyAction::UpdateText);
    editMenu->addAction(undoCmd);
    QObject::connect(undo, &QAction::triggered, this, [this] { p->m_layoutHistory->undo(); });
    QObject::connect(p->m_layoutHistory, &QUndoStack::canUndoChanged, this,
                     [undo](bool canUndo) { undo->setEnabled(canUndo); });
    undo->setEnabled(p->m_layoutHistory->canUndo());

    auto* redo = new QAction(tr("&Redo"), this);
    undo->setStatusTip(tr("Redo the previous layout edit"));
    auto* redoCmd = p->m_actionManager->registerAction(redo, Constants::Actions::Redo, p->m_editingContext->context());
    redoCmd->setCategories(editCategory);
    redoCmd->setDefaultShortcut(QKeySequence::Redo);
    redoCmd->setAttribute(ProxyAction::UpdateText);
    editMenu->addAction(redoCmd);
    QObject::connect(redo, &QAction::triggered, this, [this] { p->m_layoutHistory->redo(); });
    QObject::connect(p->m_layoutHistory, &QUndoStack::canRedoChanged, this,
                     [redo](bool canRedo) { redo->setEnabled(canRedo); });
    redo->setEnabled(p->m_layoutHistory->canRedo());

    p->changeLayout(p->m_layoutProvider->currentLayout());
}

void EditableLayout::setToolbarManager(ToolbarManager* toolbarManager)
{
    if(p->m_toolbarManager) {
        QObject::disconnect(p->m_toolbarManager, nullptr, this, nullptr);
    }
    p->m_toolbarManager = toolbarManager;
    if(toolbarManager) {
        QObject::connect(toolbarManager, &ToolbarManager::widgetsChanged, this, &EditableLayout::widgetsChanged);
    }
}

FyLayout EditableLayout::saveCurrentToLayout(const QString& name, bool saveWindowSize)
{
    QJsonObject root;
    QJsonArray array;

    if(p->m_root->widget()) {
        p->m_root->widget()->saveLayout(array);
    }
    else {
        array.append(QJsonObject{});
    }

    QString layoutName{name};
    if(layoutName.isEmpty()) {
        layoutName = u"Layout %1"_s.arg(p->m_layoutProvider->layouts().size());
    }

    root["Name"_L1]    = layoutName;
    root["Version"_L1] = LayoutVersion;
    root["Widgets"_L1] = array;

    if(p->m_toolbarManager) {
        root["Toolbars"_L1]     = p->m_toolbarManager->saveLayout();
        root["ToolbarState"_L1] = QString::fromUtf8(p->m_toolbarManager->saveState().toBase64());
    }

    const QByteArray json = QJsonDocument(root).toJson();

    FyLayout layout{json};
    const auto sourceLayout = p->m_layoutProvider->layoutByName(layoutName);
    if(p->m_layoutProvider->isBuiltInLayout(layoutName)) {
        layout.setRevision(sourceLayout.revision());
    }

    const auto themeOptions = sourceLayout.themeOptions();
    if(sourceLayout.appliesTheme()) {
        const auto theme = p->m_settings->value<Settings::Gui::CustomTheme>().value<FyTheme>();
        if(theme.isValid()) {
            layout.saveTheme(theme, themeOptions);
        }
        else {
            layout.setThemeOptions(themeOptions);
        }
    }

    layout.setAppliesWindowSize(sourceLayout.appliesWindowSize());
    if(layout.appliesWindowSize() && saveWindowSize) {
        layout.saveWindowSize();
    }

    return layout;
}

FyWidget* EditableLayout::root() const
{
    return p->m_root;
}

WidgetList EditableLayout::allWidgets() const
{
    auto widgets = p->findAllWidgets();
    if(p->m_toolbarManager) {
        const auto toolbarWidgets = p->m_toolbarManager->widgets();
        widgets.insert(widgets.end(), toolbarWidgets.cbegin(), toolbarWidgets.cend());
    }
    return widgets;
}

FyWidget* EditableLayout::findWidget(const Id& id) const
{
    if(auto* widget = p->findWidgets<FyWidget*>([&id](FyWidget* candidate) { return candidate->id() == id; })) {
        return widget;
    }
    if(p->m_toolbarManager) {
        const auto widgets = p->m_toolbarManager->widgets();
        const auto it      = std::ranges::find_if(widgets, [&id](FyWidget* widget) { return widget->id() == id; });
        if(it != widgets.end()) {
            return *it;
        }
    }
    return nullptr;
}

WidgetList EditableLayout::findWidgetsByName(const QString& name) const
{
    auto widgets = p->findWidgets<WidgetList>([&name](FyWidget* widget) { return widget->name() == name; });
    if(p->m_toolbarManager) {
        const auto toolbarWidgets = p->m_toolbarManager->widgets();
        std::ranges::copy_if(toolbarWidgets, std::back_inserter(widgets),
                             [&name](FyWidget* widget) { return widget->name() == name; });
    }
    return widgets;
}

WidgetList EditableLayout::findWidgetsByFeatures(const FyWidget::Features& features) const
{
    auto widgets = p->findWidgets<WidgetList>([&features](FyWidget* widget) { return widget->features() & features; });
    if(p->m_toolbarManager) {
        const auto toolbarWidgets = p->m_toolbarManager->widgets();
        std::ranges::copy_if(toolbarWidgets, std::back_inserter(widgets),
                             [&features](FyWidget* widget) { return widget->features() & features; });
    }
    return widgets;
}

bool EditableLayout::eventFilter(QObject* watched, QEvent* event)
{
    if(!p->m_layoutEditing || event->type() != QEvent::MouseButtonPress) {
        return QWidget::eventFilter(watched, event);
    }
    if(const auto* watchedWidget = qobject_cast<QWidget*>(watched);
       watchedWidget && watchedWidget->window() != window()) {
        return QWidget::eventFilter(watched, event);
    }
    for(const auto* widget = qobject_cast<QWidget*>(watched); widget; widget = widget->parentWidget()) {
        if(widget == p->m_dragController->palette()) {
            return QWidget::eventFilter(watched, event);
        }
    }

    if(const auto* clickedWidget = qobject_cast<QWidget*>(watched);
       clickedWidget && (clickedWidget == this || isAncestorOf(clickedWidget))) {
        if(const auto* focusedWidget = QApplication::focusWidget();
           focusedWidget && p->m_dragController->palette()->isAncestorOf(focusedWidget)) {
            setFocus(Qt::MouseFocusReason);
        }
    }

    if(event->type() == QEvent::MouseButtonPress) {
        const auto* mouseEvent = static_cast<QMouseEvent*>(event);
        if(!mouseEvent || mouseEvent->button() != Qt::RightButton
           || (p->m_editingMenu && !p->m_editingMenu->isHidden())) {
            return QWidget::eventFilter(watched, event);
        }

        p->m_editingMenu = new QMenu(this);
        p->m_editingMenu->setAttribute(Qt::WA_DeleteOnClose);
        QObject::connect(p->m_editingMenu, &QMenu::aboutToHide, this, [this] { p->hideOverlay(); });

        const QPoint pos = mouseEvent->globalPosition().toPoint();
        QWidget* widget  = childAt(mapFromGlobal(pos));
        FyWidget* child  = widget && widget->property("LayoutWidgetId").isValid()
                             ? findWidget(Id{widget->property("LayoutWidgetId").toString()})
                             : findSplitterChild(widget, pos);

        if(!child) {
            return QWidget::eventFilter(watched, event);
        }

        p->m_dragController->clearSelection(child);
        p->setupContextMenu(child, p->m_editingMenu);
        p->showOverlay(child);
        setFocus(Qt::MouseFocusReason);
        p->m_editingMenu->popup(pos);
    }

    event->accept();
    return true;
}

void EditableLayout::changeLayout(const FyLayout& layout)
{
    p->m_layoutHistory->push(new SwitchLayoutCommand(p.get(), layout));
}

void EditableLayout::saveLayout()
{
    const auto currentLayout = p->m_layoutProvider->currentLayout();
    const QString layoutName = currentLayout.name().isEmpty() ? u"Default"_s : currentLayout.name();
    const auto layout        = saveCurrentToLayout(layoutName, true);
    if(layout.isValid()) {
        p->m_layoutProvider->changeLayout(layout);
        p->m_layoutProvider->saveCurrentLayout();
    }
}

bool EditableLayout::loadLayout(const FyLayout& layout)
{
    if(!layout.isValid()) {
        return false;
    }

    const auto json = layout.json();
    if(!json.contains("Widgets"_L1)) {
        return false;
    }
    if(!json.value("Widgets"_L1).isArray()) {
        return false;
    }

    const auto rootWidgets = json.value("Widgets"_L1).toArray();
    const auto rootObject  = rootWidgets.at(0).toObject();
    if(rootObject.isEmpty()) {
        return false;
    }

    if(layout.appliesTheme()) {
        const FyTheme importedTheme = layout.loadTheme();
        const auto themeOptions     = layout.themeOptions();
        auto theme                  = p->m_settings->value<Settings::Gui::CustomTheme>().value<FyTheme>();
        if(themeOptions.testFlag(FyLayout::SaveColours)
           && (!QApplication::style() || Gui::styleSupportsCustomPalette(Gui::styleName(QApplication::style())))) {
            theme.colours = importedTheme.colours;
        }
        if(themeOptions.testFlag(FyLayout::SaveFonts)) {
            theme.fonts = importedTheme.fonts;
        }

        if(theme.isValid()) {
            p->m_settings->set<Settings::Gui::CustomTheme>(QVariant::fromValue(theme));
        }
        else {
            p->m_settings->reset<Settings::Gui::CustomTheme>();
        }
    }

    const auto optionsIt = rootObject.constBegin();
    const auto widgetKey = WidgetMigration::resolveWidget(optionsIt.key(), optionsIt->toObject());
    auto* topWidget      = p->m_widgetProvider->createWidget(widgetKey);
    if(!topWidget) {
        topWidget = new Dummy(widgetKey, p->m_settings, p->m_root);
    }

    p->m_root->addWidget(topWidget);

    if(optionsIt->isObject()) {
        topWidget->loadLayout(optionsIt->toObject());
    }

    if(const auto* dummy = qobject_cast<Dummy*>(topWidget)) {
        const auto missingData = dummy->missingLayoutData();
        const auto missingName = WidgetMigration::resolveWidget(dummy->missingName(), missingData);

        if(!missingName.isEmpty() && p->m_widgetProvider->canCreateWidget(missingName)) {
            topWidget = p->m_widgetProvider->createWidget(missingName);

            if(!topWidget) {
                return false;
            }

            if(!missingData.empty()) {
                topWidget->loadLayout(missingData);
            }
            p->m_root->replaceWidget(0, topWidget);
        }
    }

    topWidget->finalise();

    if(p->m_toolbarManager) {
        const auto toolbarState = QByteArray::fromBase64(json.value("ToolbarState"_L1).toString().toUtf8());
        p->m_toolbarManager->loadLayout(json.value("Toolbars"_L1).toArray(), toolbarState);
    }

    if(layout.appliesWindowSize()) {
        // Refresh constraints from the content upwards before restoring a smaller window size
        for(const QWidget* widget = p->m_root; widget; widget = widget->parentWidget()) {
            if(auto* widgetLayout = widget->layout()) {
                widgetLayout->activate();
            }
        }
        layout.loadWindowSize();
    }

    return true;
}

void EditableLayout::exportLayout(QWidget* parent)
{
    auto* exportDialog = new ExportLayoutDialog(this, p->m_layoutProvider, p->m_settings, parent);
    exportDialog->setAttribute(Qt::WA_DeleteOnClose);
    exportDialog->show();
}

QJsonObject EditableLayout::saveWidget(FyWidget* widget)
{
    QJsonArray array;

    widget->saveLayout(array);

    if(!array.empty() && array.constBegin()->isObject()) {
        QJsonObject widgetObject = array.constBegin()->toObject();
        preserveWidgetIds(widgetObject, widget);
        return widgetObject;
    }

    return {};
}

QJsonObject EditableLayout::saveBaseWidget(FyWidget* widget)
{
    QJsonArray array;
    LayoutCopyContext context;

    widget->saveCopyLayout(array, context);

    if(!array.empty() && array.constBegin()->isObject()) {
        return array.constBegin()->toObject();
    }

    return {};
}

FyWidget* EditableLayout::loadWidget(WidgetProvider* provider, const QJsonObject& layout)
{
    if(layout.empty()) {
        return nullptr;
    }

    const QJsonObject options = layout.constBegin()->toObject();
    const auto name           = WidgetMigration::resolveWidget(layout.constBegin().key(), options);
    if(auto* widget = provider->createWidget(name)) {
        widget->loadLayout(options);
        return widget;
    }

    return nullptr;
}

} // namespace Fooyin

#include "gui/layout/moc_editablelayout.cpp"
