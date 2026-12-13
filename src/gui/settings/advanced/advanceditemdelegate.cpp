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

#include "advanceditemdelegate.h"

#include "advancedsettingsmodel.h"

#include <gui/guiconstants.h>
#include <gui/guiutils.h>
#include <gui/iconloader.h>

#include <QAbstractItemView>
#include <QApplication>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QMouseEvent>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>

namespace Fooyin {
namespace {
class AdvancedEditor : public QWidget
{
    Q_OBJECT

public:
    explicit AdvancedEditor(QWidget* parent)
        : QWidget{parent}
        , reset{new QToolButton(this)}
    {
        setAutoFillBackground(true);
        setBackgroundRole(QPalette::Base);

        reset->setIconSize({12, 12});
        reset->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::MinimumExpanding);
        reset->setFocusPolicy(Qt::TabFocus);
    }

    QWidget* input{nullptr};
    QToolButton* reset;
    bool resetRequested{false};
};
} // namespace

QWidget* AdvancedItemDelegate::createEditor(QWidget* parent, const QStyleOptionViewItem& option,
                                            const QModelIndex& index) const
{
    using Role = AdvancedSettingsModel::AdvancedItemRole;

    auto* editor = new AdvancedEditor(parent);

    if(index.data(Role::IsSpinBoxEditor).toBool()) {
        auto* spinBox = new QSpinBox(editor);
        spinBox->setRange(index.data(Role::MinimumValue).toInt(), index.data(Role::MaximumValue).toInt());
        spinBox->setSingleStep(std::max(1, index.data(Role::SingleStep).toInt()));
        spinBox->setSuffix(index.data(Role::Suffix).toString());
        spinBox->setSpecialValueText(index.data(Role::SpecialValueText).toString());

        QObject::connect(spinBox, &QSpinBox::valueChanged, editor->reset,
                         [editor]() { editor->reset->setEnabled(true); });
        editor->input = spinBox;
    }
    else if(index.data(Role::IsDoubleSpinBoxEditor).toBool()) {
        auto* spinBox = new QDoubleSpinBox(editor);
        spinBox->setDecimals(index.data(Role::Decimals).toInt());
        spinBox->setRange(index.data(Role::MinimumValue).toDouble(), index.data(Role::MaximumValue).toDouble());
        spinBox->setSingleStep(index.data(Role::SingleStep).toDouble());
        spinBox->setSuffix(index.data(Role::Suffix).toString());
        spinBox->setSpecialValueText(index.data(Role::SpecialValueText).toString());

        QObject::connect(spinBox, &QDoubleSpinBox::valueChanged, editor->reset,
                         [editor]() { editor->reset->setEnabled(true); });
        editor->input = spinBox;
    }
    else {
        editor->input = QStyledItemDelegate::createEditor(editor, option, index);
    }

    if(!editor->input) {
        delete editor;
        return nullptr;
    }

    auto* self     = const_cast<AdvancedItemDelegate*>(this); // NOLINT
    auto* lineEdit = qobject_cast<QLineEdit*>(editor->input);
    if(!lineEdit) {
        lineEdit = editor->input->findChild<QLineEdit*>();
    }
    if(lineEdit) {
        QObject::connect(lineEdit, &QLineEdit::textEdited, editor->reset,
                         [editor]() { editor->reset->setEnabled(true); });
        lineEdit->installEventFilter(self);
    }

    editor->input->installEventFilter(self);
    editor->reset->installEventFilter(self);
    editor->reset->setToolTip(tr("Reset to default"));

    QObject::connect(editor->reset, &QToolButton::clicked, self, [self, editor]() {
        editor->resetRequested = true;
        Q_EMIT self->commitData(editor);
        editor->input->setFocus();
    });

    auto* layout = new QHBoxLayout(editor);
    layout->setContentsMargins({});
    layout->setSpacing(2);
    layout->addWidget(editor->input, 1);
    layout->addWidget(editor->reset);
    editor->setFocusProxy(editor->input);
    return editor;
}

void AdvancedItemDelegate::setEditorData(QWidget* widget, const QModelIndex& index) const
{
    const auto* editor = static_cast<AdvancedEditor*>(widget);
    const QSignalBlocker blocker{editor->input};

    if(auto* spinBox = qobject_cast<QSpinBox*>(editor->input)) {
        spinBox->setValue(index.data(Qt::EditRole).toInt());
    }
    else if(auto* doubleSpinBox = qobject_cast<QDoubleSpinBox*>(editor->input)) {
        doubleSpinBox->setValue(index.data(Qt::EditRole).toDouble());
    }
    else {
        QStyledItemDelegate::setEditorData(editor->input, index);
    }

    Gui::setThemeIcon(editor->reset, Constants::Icons::Reset);
    editor->reset->setEnabled(index.data(AdvancedSettingsModel::ResetRole).toBool());
}

void AdvancedItemDelegate::setModelData(QWidget* widget, QAbstractItemModel* model, const QModelIndex& index) const
{
    auto* editor = static_cast<AdvancedEditor*>(widget);
    if(std::exchange(editor->resetRequested, false)) {
        model->setData(index, {}, AdvancedSettingsModel::ResetRole);
        return;
    }
    if(const auto* spinBox = qobject_cast<QSpinBox*>(editor->input)) {
        model->setData(index, spinBox->value(), Qt::EditRole);
        return;
    }
    if(const auto* spinBox = qobject_cast<QDoubleSpinBox*>(editor->input)) {
        model->setData(index, spinBox->value(), Qt::EditRole);
        return;
    }

    QStyledItemDelegate::setModelData(editor->input, model, index);
}

void AdvancedItemDelegate::updateEditorGeometry(QWidget* editor, const QStyleOptionViewItem& option,
                                                const QModelIndex& /*index*/) const
{
    editor->setGeometry(option.rect);
}

QSize AdvancedItemDelegate::sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const
{
    return QStyledItemDelegate::sizeHint(option, index).expandedTo(QSize{0, option.fontMetrics.height() + 10});
}

void AdvancedItemDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const
{
    if(index.data(AdvancedSettingsModel::AdvancedItemRole::ItemType).toInt()
       != static_cast<int>(AdvancedItemType::RadioOption)) {
        QStyledItemDelegate::paint(painter, option, index);
        return;
    }

    QStyleOptionViewItem opt{option};
    initStyleOption(&opt, index);
    opt.features &= ~QStyleOptionViewItem::HasCheckIndicator;
    opt.text.clear();

    const QStyle* style = opt.widget ? opt.widget->style() : QApplication::style();
    style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, opt.widget);

    QStyleOptionButton radioOption;
    radioOption.state = QStyle::State_Enabled;
    if(opt.state & QStyle::State_MouseOver) {
        radioOption.state |= QStyle::State_MouseOver;
    }
    if(index.data(Qt::CheckStateRole).toInt() == Qt::Checked) {
        radioOption.state |= QStyle::State_On;
    }
    else {
        radioOption.state |= QStyle::State_Off;
    }

    const QRect indicatorRect = style->subElementRect(QStyle::SE_RadioButtonIndicator, &radioOption, opt.widget);

    radioOption.rect = QRect{opt.rect.left(), opt.rect.top(), indicatorRect.width(), opt.rect.height()};
    radioOption.rect.moveTop(opt.rect.top() + ((opt.rect.height() - indicatorRect.height()) / 2));
    radioOption.rect.setHeight(indicatorRect.height());

    style->drawPrimitive(QStyle::PE_IndicatorRadioButton, &radioOption, painter, opt.widget);

    QRect textRect{opt.rect};
    textRect.setLeft(radioOption.rect.right()
                     + style->pixelMetric(QStyle::PM_CheckBoxLabelSpacing, nullptr, opt.widget));

    const auto textRole = opt.state & QStyle::State_Selected ? Gui::itemViewSelectionTextRole(opt) : QPalette::Text;
    style->drawItemText(painter, textRect, static_cast<int>(opt.displayAlignment), opt.palette, true,
                        index.data().toString(), textRole);
}

bool AdvancedItemDelegate::eventFilter(QObject* watched, QEvent* event)
{
    const auto* view = qobject_cast<QAbstractItemView*>(parent());
    auto* widget     = qobject_cast<QWidget*>(watched);
    if(!view || !widget) {
        return QStyledItemDelegate::eventFilter(watched, event);
    }

    while(widget && widget->parentWidget() != view->viewport()) {
        widget = widget->parentWidget();
    }

    auto* editor = qobject_cast<AdvancedEditor*>(widget);
    if(!editor) {
        return QStyledItemDelegate::eventFilter(watched, event);
    }

    if(event->type() == QEvent::KeyPress) {
        const auto* key = static_cast<QKeyEvent*>(event);
        const bool backwards
            = key->key() == Qt::Key_Backtab || (key->key() == Qt::Key_Tab && (key->modifiers() & Qt::ShiftModifier));
        if(backwards && watched == editor->reset) {
            editor->input->setFocus(Qt::BacktabFocusReason);
            return true;
        }
        if(key->key() == Qt::Key_Tab && !backwards && watched != editor->reset && editor->reset->isEnabled()) {
            editor->reset->setFocus(Qt::TabFocusReason);
            return true;
        }
    }
    return QStyledItemDelegate::eventFilter(editor, event);
}

bool AdvancedItemDelegate::editorEvent(QEvent* event, QAbstractItemModel* model, const QStyleOptionViewItem& option,
                                       const QModelIndex& index)
{
    if(index.data(AdvancedSettingsModel::AdvancedItemRole::ItemType).toInt()
       != static_cast<int>(AdvancedItemType::RadioOption)) {
        return QStyledItemDelegate::editorEvent(event, model, option, index);
    }

    if(event->type() == QEvent::MouseButtonRelease) {
        const auto* mouseEvent = static_cast<QMouseEvent*>(event);
        if(mouseEvent->button() == Qt::LeftButton) {
            return model->setData(index, Qt::Checked, Qt::CheckStateRole);
        }
    }

    if(event->type() == QEvent::KeyPress) {
        const auto* keyEvent = static_cast<QKeyEvent*>(event);
        if(keyEvent->key() == Qt::Key_Space || keyEvent->key() == Qt::Key_Select) {
            return model->setData(index, Qt::Checked, Qt::CheckStateRole);
        }
    }

    return false;
}
} // namespace Fooyin

#include "advanceditemdelegate.moc"
#include "moc_advanceditemdelegate.cpp"
