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

#include "searchactionhandler.h"

#include "internalguisettings.h"
#include "scripting/scriptcommandhandler.h"
#include "settings/search/searchactionspage.h"

#include <core/scripting/scriptregistry.h>
#include <gui/guiconstants.h>
#include <gui/trackselectioncontroller.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/settings/settingsdialogcontroller.h>

#include <QAction>
#include <QMenu>

using namespace Qt::StringLiterals;

namespace Fooyin {
using namespace Settings::Gui::Internal;

namespace {
Id searchActionId(int id)
{
    return Id{u"Tracks.SearchForSame.%1"_s.arg(id)};
}

QString quotedLiteral(QString value)
{
    value.replace(u'\\', u"\\\\"_s);
    value.replace(u'"', u"\\\""_s);
    return u'"' + value + u'"';
}

// Queries discard unquoted whitespace and interpret commas as argument separators
QString queryPattern(const ExpressionList& expressions)
{
    QString result;
    for(const auto& expr : expressions) {
        switch(expr.type) {
            case Expr::Literal:
            case Expr::QuotedLiteral:
                result += quotedLiteral(std::get<QString>(expr.value));
                break;
            case Expr::Variable:
                result += u'%' + std::get<QString>(expr.value) + u'%';
                break;
            case Expr::VariableList:
                result += u"%<"_s + std::get<QString>(expr.value) + u">%"_s;
                break;
            case Expr::Conditional:
                result += u'[' + queryPattern(std::get<ExpressionList>(expr.value)) + u']';
                break;
            case Expr::Function: {
                const auto& function = std::get<FuncValue>(expr.value);
                QStringList args;
                for(const auto& arg : function.args) {
                    args.push_back(queryPattern(std::get<ExpressionList>(arg.value)));
                }
                result += u'$' + function.name + u'(' + args.join(u',') + u')';
                break;
            }
            default:
                return {};
        }
    }
    return result;
}
} // namespace

SearchActionHandler::SearchActionHandler(ActionManager* actionManager, TrackSelectionController* selectionController,
                                         SettingsManager* settings, QObject* parent)
    : QObject{parent}
    , m_actionManager{actionManager}
    , m_selectionController{selectionController}
    , m_settings{settings}
    , m_registry{settings, this}
{
    m_selectionController->registerTrackContextDynamicSubmenu(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::TrackSelection, Constants::Actions::SearchForSame,
        tr("Search for same"), [this](QMenu* menu, const TrackSelection&) { populateMenu(menu); },
        Constants::Actions::OpenFolder);

    QObject::connect(&m_registry, &RegistryBase::itemAdded, this, &SearchActionHandler::refreshActions);
    QObject::connect(&m_registry, &RegistryBase::itemChanged, this, &SearchActionHandler::refreshActions);
    QObject::connect(&m_registry, &RegistryBase::itemRemoved, this, &SearchActionHandler::refreshActions);
    // Includes the temporary selection used while a track context menu is open.
    QObject::connect(m_selectionController, &TrackSelectionController::actionDestinationsChanged, this,
                     &SearchActionHandler::updateActions);
    QObject::connect(m_actionManager, &ActionManager::contextChanged, this, &SearchActionHandler::updateActions);

    m_settings->subscribe<SearchActionCaseSensitive>(this, &SearchActionHandler::updateActions);

    refreshActions();
}

SearchActionHandler::~SearchActionHandler()
{
    unregisterActions();
}

void SearchActionHandler::registerSettingsPage()
{
    new SearchActionsPage(&m_registry, m_settings, this);
}

void SearchActionHandler::refreshActions()
{
    unregisterActions();

    const auto items = m_registry.items();
    for(const auto& item : items) {
        if(!item.isEnabled) {
            continue;
        }

        auto* action  = new QAction(item.name, this);
        const Id id   = searchActionId(item.id);
        auto* command = m_actionManager->registerAction(action, id);
        command->setDescription(tr("Search for same: %1").arg(item.name));
        command->setCategories({tr("Tracks"), tr("Search for same")});
        command->setAttribute(ProxyAction::UpdateText);
        command->setSupportsShortcutTarget(ShortcutTarget::NowPlaying, true);
        command->action()->setShortcutVisibleInContextMenu(true);

        m_selectionController->setSelectionActionValidator(action,
                                                           [this, itemId = item.id](const TrackSelection& selection) {
                                                               return !searchForItem(itemId, selection).query.isEmpty();
                                                           });

        QObject::connect(action, &QAction::triggered, this, [this, action, itemId = item.id] {
            const auto* invocation = ScriptCommandHandler::currentInvocation(action);
            const auto* selection  = invocation && invocation->selectionTarget
                                       ? &invocation->selectionTarget->selection
                                       : m_selectionController->selectedSelection();
            if(selection) {
                requestSearch(searchForItem(itemId, *selection));
            }
        });

        m_actions.emplace_back(item.id, action, command, item.name);
    }

    updateActions();
}

void SearchActionHandler::updateActions()
{
    const auto* selection = m_selectionController->selectedSelection();
    for(const auto& item : m_actions) {
        const auto search = selection ? searchForItem(item.id, *selection) : Search{};
        QString label     = search.name.isEmpty() ? item.name : search.name;
        item.action->setText(label.replace(u'&', u"&&"_s));
        item.action->setStatusTip(search.query);
        item.action->setEnabled(!search.query.isEmpty());
    }
}

void SearchActionHandler::unregisterActions()
{
    for(const auto& item : m_actions) {
        m_selectionController->setSelectionActionValidator(item.action, {});
        m_actionManager->unregisterAction(item.action, searchActionId(item.id));
        item.action->deleteLater();
    }
    m_actions.clear();
}

void SearchActionHandler::populateMenu(QMenu* menu)
{
    for(const auto& item : m_actions) {
        menu->addAction(item.command->action());
    }

    menu->addSeparator();

    const auto* configure = menu->addAction(tr("Configure…"));
    QObject::connect(configure, &QAction::triggered, this,
                     [this] { m_settings->settingsDialog()->openAtPage(Constants::Page::LibrarySearchActions); });
}

SearchActionHandler::Search SearchActionHandler::searchForItem(int id, const TrackSelection& selection)
{
    if(selection.tracks.size() != 1 || !ScriptRegistry::instance().isFinalised()) {
        // Only support a single track for now
        return {};
    }

    const auto item = m_registry.itemById(id);
    if(!item || !item->isEnabled) {
        return {};
    }

    const auto& track = selection.tracks.front();

    Search search;
    search.name        = m_parser.evaluate(item->name, track).trimmed();
    const auto pattern = m_parser.parse(item->pattern);
    search.value       = m_parser.evaluate(pattern, track);
    if(search.name.isEmpty() || search.value.trimmed().isEmpty()) {
        return search;
    }

    const auto compare = m_settings->value<SearchActionCaseSensitive>() ? u"$strcmp"_s : u"$stricmp"_s;
    const QString query
        = u"%1(%2,%3) IS 1"_s.arg(compare, queryPattern(pattern.expressions), quotedLiteral(search.value));
    if(ScriptParser::canEvaluateAsQuery(m_parser.parseQuery(query))) {
        search.query = query;
    }
    return search;
}

void SearchActionHandler::requestSearch(const Search& search)
{
    if(search.query.isEmpty()) {
        return;
    }

    const bool newPlaylist = m_settings->value<SearchResultsInNewPlaylist>();

    QString name{search.name};
    if(newPlaylist) {
        const auto mode = static_cast<SearchActionPlaylistNameMode>(m_settings->value<SearchActionPlaylistNaming>());
        if(mode == SearchActionPlaylistNameMode::PatternValue) {
            name = search.value.trimmed();
        }
        else if(mode == SearchActionPlaylistNameMode::CustomName) {
            name = m_settings->value<SearchActionCustomPlaylistName>().trimmed();
        }
    }

    Q_EMIT searchRequested(name.isEmpty() ? search.name : name, search.query, newPlaylist);
}
} // namespace Fooyin

#include "moc_searchactionhandler.cpp"
