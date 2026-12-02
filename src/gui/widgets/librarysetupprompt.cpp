/*
 * Fooyin
 * Copyright © 2023, Luke Taylor <luket@pm.me>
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

#include "librarysetupprompt.h"

#include <core/library/librarymanager.h>
#include <gui/guiconstants.h>
#include <gui/iconloader.h>
#include <utils/id.h>
#include <utils/settings/settingsdialogcontroller.h>
#include <utils/settings/settingsmanager.h>

#include <QEvent>
#include <QLabel>
#include <QPushButton>
#include <QStyle>

namespace Fooyin {
LibrarySetupPrompt::LibrarySetupPrompt(LibraryManager* libraryManager, SettingsManager* settings, QWidget* parent)
    : QWidget{parent}
    , m_libraryManager{libraryManager}
    , m_label{new QLabel(tr("No music library configured"), this)}
    , m_button{new QPushButton(tr("Library settings…"), this)}
    , m_librarySource{true}
{
    m_label->setAlignment(Qt::AlignCenter);
    m_label->setWordWrap(true);

    Gui::setThemeIcon(m_button, Constants::Icons::Settings);
    m_button->setToolTip(tr("Open library settings"));
    m_button->setAutoDefault(false);

    parent->installEventFilter(this);
    setGeometry(parent->rect());

    QObject::connect(m_button, &QPushButton::clicked, this,
                     [settings]() { settings->settingsDialog()->openAtPage(Constants::Page::LibraryGeneral); });
    QObject::connect(m_libraryManager, &LibraryManager::librariesChanged, this, &LibrarySetupPrompt::updateVisibility);

    updateVisibility();
}

void LibrarySetupPrompt::setLibrarySource(bool enabled)
{
    m_librarySource = enabled;
    updateVisibility();
}

bool LibrarySetupPrompt::eventFilter(QObject* watched, QEvent* event)
{
    if(watched == parentWidget() && event->type() == QEvent::Resize) {
        setGeometry(parentWidget()->rect());
    }
    return QWidget::eventFilter(watched, event);
}

void LibrarySetupPrompt::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    updateContents();
}

void LibrarySetupPrompt::updateVisibility()
{
    setVisible(m_librarySource && !m_libraryManager->hasLibrary());
    if(!isHidden()) {
        raise();
        updateContents();
    }
}

void LibrarySetupPrompt::updateContents()
{
    m_button->setText(tr("Library settings…"));

    const int margin         = style()->pixelMetric(QStyle::PM_LayoutLeftMargin);
    const int spacing        = style()->pixelMetric(QStyle::PM_LayoutVerticalSpacing);
    const int availableWidth = std::max(0, width() - 2 * margin);
    if(m_button->sizeHint().width() > availableWidth) {
        m_button->setText({});
    }

    const QSize buttonSize = m_button->sizeHint().boundedTo(size());
    const int labelHeight  = m_label->heightForWidth(availableWidth);
    const bool showLabel   = availableWidth >= m_label->minimumSizeHint().width()
                          && labelHeight + spacing + buttonSize.height() + 2 * margin <= height();
    m_label->setVisible(showLabel);

    const int contentHeight = buttonSize.height() + (showLabel ? labelHeight + spacing : 0);
    const int top           = (height() - contentHeight) / 2;
    if(showLabel) {
        m_label->setGeometry(margin, top, availableWidth, labelHeight);
    }
    m_button->setGeometry((width() - buttonSize.width()) / 2, top + (showLabel ? labelHeight + spacing : 0),
                          buttonSize.width(), buttonSize.height());
}
} // namespace Fooyin

#include "moc_librarysetupprompt.cpp"
