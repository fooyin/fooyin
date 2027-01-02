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

#include "layoutmenu.h"

#include <gui/guiconstants.h>
#include <gui/guisettings.h>
#include <gui/layout/layoutprovider.h>
#include <utils/actions/actioncontainer.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/settings/settingsmanager.h>
#include <utils/utils.h>

#include <QAction>
#include <QActionGroup>
#include <QMenu>

using namespace Qt::StringLiterals;

namespace Fooyin {
LayoutMenu::LayoutMenu(ActionManager* actionManager, LayoutProvider* layoutProvider, SettingsManager* settings,
                       QObject* parent)
    : QObject{parent}
    , m_actionManager{actionManager}
    , m_layoutProvider{layoutProvider}
    , m_settings{settings}
    , m_layoutMenu{nullptr}
    , m_layoutEditing{nullptr}
    , m_layoutEditingCmd{nullptr}
    , m_lockSplitters{nullptr}
    , m_lockSplittersCmd{nullptr}
    , m_newLayout{nullptr}
    , m_clearLayout{nullptr}
    , m_resetLayout{nullptr}
    , m_layoutActionGroup{nullptr}
{
    QObject::connect(m_layoutProvider, &LayoutProvider::layoutAdded, this, &LayoutMenu::refreshLayouts);
    QObject::connect(m_layoutProvider, &LayoutProvider::layoutChanged, this, &LayoutMenu::refreshLayouts);
    QObject::connect(m_layoutProvider, &LayoutProvider::layoutRemoved, this, &LayoutMenu::refreshLayouts);
    QObject::connect(m_layoutProvider, &LayoutProvider::currentLayoutChanged, this, &LayoutMenu::updateCurrentLayout);
}

void LayoutMenu::setup()
{
    m_layoutMenu = m_actionManager->actionContainer(Constants::Menus::Layout);
    m_layoutMenu->clear();

    const QStringList layoutCategory = {tr("Layout")};

    if(!m_layoutEditing) {
        m_layoutEditing = new QAction(tr("&Editing mode"), this);
        m_layoutEditing->setStatusTip(tr("Toggle layout editing mode"));
        m_layoutEditingCmd = m_actionManager->registerAction(m_layoutEditing, Constants::Actions::LayoutEditing);
        m_layoutEditingCmd->setCategories(layoutCategory);
        m_layoutEditing->setCheckable(true);
        m_layoutEditing->setChecked(m_settings->value<Settings::Gui::LayoutEditing>());
        QObject::connect(m_layoutEditing, &QAction::triggered, this,
                         [this](bool checked) { m_settings->set<Settings::Gui::LayoutEditing>(checked); });
        m_settings->subscribe<Settings::Gui::LayoutEditing>(m_layoutEditing, &QAction::setChecked);
    }

    if(!m_lockSplitters) {
        m_lockSplitters = new QAction(tr("Loc&k splitters"), this);
        m_lockSplitters->setStatusTip(tr("Prevent manual resizing of splitters when not in layout editing mode"));
        m_lockSplittersCmd = m_actionManager->registerAction(m_lockSplitters, Constants::Actions::LockSplitters);
        m_lockSplittersCmd->setCategories(layoutCategory);
        m_lockSplitters->setCheckable(true);
        m_lockSplitters->setChecked(m_settings->value<Settings::Gui::LockSplitterHandles>());
        QObject::connect(m_lockSplitters, &QAction::triggered, this,
                         [this](bool checked) { m_settings->set<Settings::Gui::LockSplitterHandles>(checked); });
        m_settings->subscribe<Settings::Gui::LockSplitterHandles>(m_lockSplitters, &QAction::setChecked);
    }

    auto* importLayout = new QAction(tr("&Import layout…"), m_layoutMenu->menu());
    importLayout->setStatusTip(tr("Add the layout from the specified file"));
    QObject::connect(importLayout, &QAction::triggered, this, &LayoutMenu::importLayout);
    auto* exportLayout = new QAction(tr("E&xport layout…"), m_layoutMenu->menu());
    exportLayout->setStatusTip(tr("Save the current layout to the specified file"));
    QObject::connect(exportLayout, &QAction::triggered, this, &LayoutMenu::exportLayout);

    if(!m_newLayout) {
        m_newLayout = new QAction(tr("&New layout…"), this);
        m_newLayout->setStatusTip(tr("Create a new layout"));
        QObject::connect(m_newLayout, &QAction::triggered, this, &LayoutMenu::newLayout);
    }

    if(!m_clearLayout) {
        m_clearLayout = new QAction(tr("&Clear layout"), this);
        m_clearLayout->setStatusTip(tr("Clear the current layout"));
        QObject::connect(m_clearLayout, &QAction::triggered, this, &LayoutMenu::clearLayout);
    }

    if(!m_resetLayout) {
        m_resetLayout = new QAction(tr("&Reset layout to default"), this);
        m_resetLayout->setStatusTip(tr("Reset the current layout to the built-in default"));
        QObject::connect(m_resetLayout, &QAction::triggered, this, &LayoutMenu::resetCurrentLayout);
    }

    m_layoutMenu->addAction(m_layoutEditingCmd, Actions::Groups::One);
    m_layoutMenu->addAction(m_lockSplittersCmd);
    m_layoutMenu->addSeparator();
    m_layoutMenu->addAction(m_newLayout);
    m_layoutMenu->addAction(m_clearLayout);
    m_layoutMenu->addAction(m_resetLayout);
    m_layoutMenu->addSeparator();
    m_layoutMenu->addAction(importLayout);
    m_layoutMenu->addAction(exportLayout);
    m_layoutMenu->addSeparator();

    if(!m_layoutActionGroup) {
        m_layoutActionGroup = new QActionGroup(this);
        m_layoutActionGroup->setExclusive(true);
    }

    refreshLayouts();
}

void LayoutMenu::refreshLayouts()
{
    if(!m_layoutMenu) {
        return;
    }

    for(auto* action : m_layoutActions) {
        if(!action) {
            continue;
        }

        const Id id{u"Layout.Switch.%1"_s.arg(action->text())};

        m_actionManager->unregisterAction(action, id);

        if(m_layoutActionGroup) {
            m_layoutActionGroup->removeAction(action);
        }

        m_layoutMenu->menu()->removeAction(action);
        action->deleteLater();
    }

    m_layoutActions.clear();

    const auto layouts   = m_layoutProvider->layouts();
    const auto addLayout = [this](const FyLayout& layout) {
        const QString name = layout.name();

        auto* layoutAction = new QAction(name, m_layoutMenu->menu());
        layoutAction->setStatusTip(tr("Replace the current layout"));
        layoutAction->setCheckable(true);
        layoutAction->setVisible(layout.isShownInMenu());

        auto* layoutCmd = m_actionManager->registerAction(layoutAction, Id{u"Layout.Switch.%1"_s.arg(name)});
        layoutCmd->setCategories({tr("Layout"), tr("Switch")});
        m_layoutActionGroup->addAction(layoutCmd->action());

        QObject::connect(layoutAction, &QAction::triggered, this, [this, name] {
            if(name == m_layoutProvider->currentLayout().name()) {
                return;
            }
            const auto fyLayout = m_layoutProvider->layoutByName(name);
            if(fyLayout.isValid()) {
                Q_EMIT changeLayout(fyLayout);
            }
        });

        m_layoutMenu->addAction(layoutCmd->action());
        m_layoutActions.emplace_back(layoutAction);
    };

    const auto defaultLayout
        = std::ranges::find_if(layouts, [](const FyLayout& layout) { return layout.name() == u"Default"_s; });
    if(defaultLayout != layouts.cend()) {
        addLayout(*defaultLayout);
    }

    for(const auto& layout : layouts) {
        if(layout.name() != u"Default"_s) {
            addLayout(layout);
        }
    }

    updateCurrentLayout();
}

void LayoutMenu::updateCurrentLayout()
{
    const QString current = m_layoutProvider->currentLayout().name();
    for(auto* action : m_layoutActions) {
        if(action) {
            action->setChecked(action->text() == current);
        }
    }

    if(m_resetLayout) {
        m_resetLayout->setVisible(m_layoutProvider->isBuiltInLayout(current));
        m_resetLayout->setEnabled(m_layoutProvider->canResetLayout(current));
    }
}

void LayoutMenu::resetCurrentLayout()
{
    const QString current = m_layoutProvider->currentLayout().name();
    if(current.isEmpty() || !m_layoutProvider->resetLayout(current)) {
        return;
    }

    Q_EMIT changeLayout(m_layoutProvider->currentLayout());
}
} // namespace Fooyin

#include "moc_layoutmenu.cpp"
