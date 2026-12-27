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

#include "reseteditor.h"

#include <gui/guiconstants.h>
#include <gui/iconloader.h>

#include <QAbstractItemDelegate>
#include <QCoreApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QToolButton>

namespace Fooyin::Gui {
ResetEditor::ResetEditor(QWidget* parent)
    : QWidget{parent}
    , m_input{nullptr}
    , m_resetButton{new QToolButton(this)}
    , m_extraButton{nullptr}
    , m_resetRequested{false}
{
    setAutoFillBackground(true);
    setBackgroundRole(QPalette::Base);

    m_resetButton->setIconSize({12, 12});
    m_resetButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::MinimumExpanding);
    m_resetButton->setFocusPolicy(Qt::TabFocus);
    setThemeIcon(m_resetButton, Constants::Icons::Reset);

    QObject::connect(m_resetButton, &QToolButton::clicked, this, [this] {
        m_resetRequested = true;
        Q_EMIT resetRequested();
    });
}

void ResetEditor::setup(QWidget* widget, QObject* filter, QWidget* extraButton)
{
    m_filter      = filter;
    m_input       = widget;
    m_extraButton = extraButton;

    auto* layout = new QHBoxLayout(this);
    layout->setSizeConstraint(QLayout::SetNoConstraint);
    layout->setContentsMargins({});
    layout->setSpacing(2);
    layout->addWidget(m_input, 1);

    if(m_extraButton) {
        layout->addWidget(m_extraButton);
        m_extraButton->installEventFilter(this);
    }

    layout->addWidget(m_resetButton);

    setFocusProxy(m_input);
    m_input->installEventFilter(this);
    m_resetButton->installEventFilter(this);
}

void ResetEditor::commitOnReset(QAbstractItemDelegate* delegate)
{
    QObject::connect(this, &ResetEditor::resetRequested, delegate, [this, delegate] {
        Q_EMIT delegate->commitData(this);
        Q_EMIT delegate->closeEditor(this);
    });
}

bool ResetEditor::takeResetRequest()
{
    return std::exchange(m_resetRequested, false);
}

QWidget* ResetEditor::input() const
{
    return m_input;
}

QToolButton* ResetEditor::resetButton() const
{
    return m_resetButton;
}

bool ResetEditor::eventFilter(QObject* watched, QEvent* event)
{
    if(event->type() == QEvent::FocusOut) {
        // The view detaches its delegate from the wrapper before moving focus on close
        QFocusEvent focusOut{QEvent::FocusOut, static_cast<QFocusEvent*>(event)->reason()};
        QCoreApplication::sendEvent(this, &focusOut);
        return false;
    }

    if(event->type() != QEvent::KeyPress) {
        return false;
    }

    const auto* key = static_cast<QKeyEvent*>(event);
    if(key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
        if(watched == m_resetButton) {
            m_resetButton->click();
            return true;
        }
        // Line edits pass Return up to the wrapper after processing completion
        if(qobject_cast<QLineEdit*>(m_input) || qobject_cast<QPlainTextEdit*>(m_input)) {
            return false;
        }
    }

    const bool backwards
        = key->key() == Qt::Key_Backtab || (key->key() == Qt::Key_Tab && (key->modifiers() & Qt::ShiftModifier));
    if(backwards && (watched == m_resetButton || watched == m_extraButton)) {
        (watched == m_resetButton && m_extraButton ? m_extraButton : m_input)->setFocus(Qt::BacktabFocusReason);
        return true;
    }
    if(key->key() == Qt::Key_Tab && !backwards && watched != m_resetButton) {
        QWidget* next = m_extraButton && watched != m_extraButton ? m_extraButton : m_resetButton;
        if(next->isEnabled() && !next->isHidden()) {
            next->setFocus(Qt::TabFocusReason);
            return true;
        }
    }

    return m_filter && m_filter->eventFilter(this, event);
}
} // namespace Fooyin::Gui

#include "moc_reseteditor.cpp"
