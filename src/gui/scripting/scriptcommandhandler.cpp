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

#include "scriptcommandhandler.h"

#include <core/player/playercontroller.h>
#include <core/track.h>
#include <gui/guiconstants.h>
#include <gui/playlist/currentplaylistcontroller.h>
#include <gui/propertiesdialog.h>
#include <gui/trackselectioncontroller.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/actions/widgetcontext.h>
#include <utils/fileutils.h>
#include <utils/id.h>

#include <QAction>
#include <QFileInfo>
#include <QPointer>

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
const CommandInvocation*& currentCmdInvocation()
{
    static thread_local const CommandInvocation* invocation{nullptr};
    return invocation;
}

class CommandInvocationScope
{
public:
    explicit CommandInvocationScope(const CommandInvocation& invocation)
        : m_previous{currentCmdInvocation()}
    {
        currentCmdInvocation() = &invocation;
    }

    ~CommandInvocationScope()
    {
        currentCmdInvocation() = m_previous;
    }

private:
    const CommandInvocation* m_previous;
};

std::optional<ResolvedScriptCommand> resolveCommandId(const QString& commandId)
{
    const QString trimmed = commandId.trimmed();
    if(trimmed.isEmpty()) {
        return {};
    }

    const QString normalized = trimmed.toLower();
    for(const auto& alias : ScriptCommandHandler::scriptCommandAliases()) {
        if(normalized == alias.alias) {
            if(alias.type == ScriptCommandAliasType::PlayingProperties) {
                return ResolvedScriptCommand{
                    .id          = u"playingproperties"_s,
                    .category    = QString::fromLatin1(alias.category),
                    .description = QString::fromLatin1(alias.description),
                    .type        = alias.type,
                };
            }
            if(alias.type == ScriptCommandAliasType::PlayingFolder) {
                return ResolvedScriptCommand{
                    .id          = u"playingfolder"_s,
                    .category    = QString::fromLatin1(alias.category),
                    .description = QString::fromLatin1(alias.description),
                    .type        = alias.type,
                };
            }
            return ResolvedScriptCommand{
                .id          = QString::fromLatin1(alias.actionId),
                .category    = QString::fromLatin1(alias.category),
                .description = QString::fromLatin1(alias.description),
                .type        = alias.type,
            };
        }
    }

    return ResolvedScriptCommand{
        .id          = trimmed,
        .category    = {},
        .description = {},
        .type        = ScriptCommandAliasType::Action,
    };
}

std::optional<TrackSelectionTarget> resolveTarget(ScriptCommandTarget target, const PlayerController& playerController,
                                                  const TrackSelectionController& selectionController,
                                                  const CurrentPlaylistController& currentPlaylistController)
{
    if(target == ScriptCommandTarget::FollowActiveContext) {
        return {};
    }

    if(target == ScriptCommandTarget::NowPlaying) {
        TrackSelection selection;
        if(const Track track = playerController.currentTrack();
           playerController.playState() != Player::PlayState::Stopped && track.isValid()) {
            selection.tracks.emplace_back(track);
        }
        return TrackSelectionTarget{.selection = std::move(selection)};
    }

    if(target == ScriptCommandTarget::CurrentPlaylist || target == ScriptCommandTarget::CurrentPlaylistSelection) {
        auto selection = selectionController.playlistSelectionTarget(currentPlaylistController.currentPlaylistId())
                             .value_or(TrackSelectionTarget{});
        if(target == ScriptCommandTarget::CurrentPlaylist) {
            WidgetContext* context = selection.context;
            selection              = TrackSelectionTarget{.selection = {}, .context = context};

            if(const auto* playlist = currentPlaylistController.currentPlaylist()) {
                selection.selection.tracks         = playlist->tracks();
                selection.selection.playlistId     = playlist->id();
                selection.selection.playlistBacked = true;

                const auto playlistTracks = playlist->playlistTracks();
                selection.selection.playlistIndexes.reserve(playlistTracks.size());
                selection.selection.playlistEntryIds.reserve(playlistTracks.size());
                for(const PlaylistTrack& track : playlistTracks) {
                    selection.selection.playlistIndexes.emplace_back(track.indexInPlaylist);
                    selection.selection.playlistEntryIds.emplace_back(track.entryId);
                }
            }
        }

        return selection;
    }

    if(auto selection = selectionController.activeSelectionTarget()) {
        return selection;
    }

    return TrackSelectionTarget{};
}

CommandSelectionScope selectionScope(ScriptCommandTarget target)
{
    switch(target) {
        case ScriptCommandTarget::CurrentPlaylist:
            return CommandSelectionScope::WholeContext;
        case ScriptCommandTarget::CurrentPlaylistSelection:
        case ScriptCommandTarget::ActiveSelection:
            return CommandSelectionScope::Selection;
        default:
            return CommandSelectionScope::ContextDefault;
    }
}

QAction* actionForTarget(const Command& command, const std::optional<TrackSelectionTarget>& target)
{
    if(!target) {
        return command.action();
    }

    if(target->context) {
        for(const Id& contextId : target->context->context()) {
            if(QAction* action = command.actionForContext(contextId)) {
                return action;
            }
        }
    }

    return command.actionForContext(Constants::Context::Global);
}

bool actionEnabled(const QAction* action, const std::optional<TrackSelectionTarget>& target,
                   const TrackSelectionController& selectionController)
{
    if(!action) {
        return false;
    }
    if(target) {
        if(const auto enabled = selectionController.selectionActionEnabled(action, target->selection)) {
            return *enabled;
        }
    }
    return action->isEnabled();
}
} // namespace

ScriptCommandHandler::ScriptCommandHandler(ActionManager* actionManager, PlayerController* playerController,
                                           PropertiesDialog* propertiesDialog,
                                           TrackSelectionController* selectionController,
                                           CurrentPlaylistController* currentPlaylistController)
    : m_actionManager{actionManager}
    , m_playerController{playerController}
    , m_propertiesDialog{propertiesDialog}
    , m_selectionController{selectionController}
    , m_currentPlaylistController{currentPlaylistController}
{
    m_shortcutConnection = QObject::connect(
        m_actionManager, &ActionManager::shortcutActivated, m_selectionController,
        [this](const Id& commandId, ShortcutTarget target) {
            const auto* command = m_actionManager->command(commandId);
            if(target == ShortcutTarget::NowPlaying && command && command->supportsShortcutTarget(target)) {
                if(const auto* action = command->actionForContext(Constants::Context::Global);
                   action && action->isVisible()) {
                    execute(commandId.name(), ScriptCommandTarget::NowPlaying);
                }
            }
        });
}

ScriptCommandHandler::~ScriptCommandHandler()
{
    QObject::disconnect(m_shortcutConnection);
}

const ScriptCommandAliasList& ScriptCommandHandler::scriptCommandAliases()
{
    using Type = ScriptCommandAliasType;

    static const ScriptCommandAliasList Aliases = {
        {.alias       = u"play",
         .actionId    = Constants::Actions::PlayPause,
         .category    = "Playback",
         .description = "Play or pause playback"},
        {.alias       = u"playpause",
         .actionId    = Constants::Actions::PlayPause,
         .category    = "Playback",
         .description = "Play or pause playback"},
        {.alias       = u"stop",
         .actionId    = Constants::Actions::Stop,
         .category    = "Playback",
         .description = "Stop playback"},
        {.alias       = u"next",
         .actionId    = Constants::Actions::Next,
         .category    = "Playback",
         .description = "Skip to the next track"},
        {.alias       = u"prev",
         .actionId    = Constants::Actions::Previous,
         .category    = "Playback",
         .description = "Skip to the previous track"},
        {.alias       = u"previous",
         .actionId    = Constants::Actions::Previous,
         .category    = "Playback",
         .description = "Skip to the previous track"},
        {.alias       = u"playrandom",
         .actionId    = Constants::Actions::RandomTrack,
         .category    = "Playback",
         .description = "Play a random track immediately"},
        {.alias       = u"randomtrack",
         .actionId    = Constants::Actions::RandomTrack,
         .category    = "Playback",
         .description = "Play a random track immediately"},
        {.alias       = u"playrandomalbum",
         .actionId    = Constants::Actions::RandomAlbum,
         .category    = "Playback",
         .description = "Play a random album immediately"},
        {.alias       = u"randomalbum",
         .actionId    = Constants::Actions::RandomAlbum,
         .category    = "Playback",
         .description = "Play a random album immediately"},
        {.alias       = u"playnextalbum",
         .actionId    = Constants::Actions::NextAlbum,
         .category    = "Playback",
         .description = "Play the next album immediately"},
        {.alias       = u"nextalbum",
         .actionId    = Constants::Actions::NextAlbum,
         .category    = "Playback",
         .description = "Play the next album immediately"},
        {.alias       = u"playpreviousalbum",
         .actionId    = Constants::Actions::PreviousAlbum,
         .category    = "Playback",
         .description = "Play the previous album immediately"},
        {.alias       = u"previousalbum",
         .actionId    = Constants::Actions::PreviousAlbum,
         .category    = "Playback",
         .description = "Play the previous album immediately"},
        {.alias       = u"prevalbum",
         .actionId    = Constants::Actions::PreviousAlbum,
         .category    = "Playback",
         .description = "Play the previous album immediately"},
        {.alias       = u"random",
         .actionId    = Constants::Actions::Random,
         .category    = "Playback",
         .description = "Play a random track"},
        {.alias       = u"shuffle",
         .actionId    = Constants::Actions::ShuffleTracks,
         .category    = "Playback",
         .description = "Shuffle tracks"},
        {.alias       = u"shufflealbums",
         .actionId    = Constants::Actions::ShuffleAlbums,
         .category    = "Playback",
         .description = "Shuffle albums"},
        {.alias       = u"repeattrack",
         .actionId    = Constants::Actions::RepeatTrack,
         .category    = "Playback order",
         .description = "Repeat the current track"},
        {.alias       = u"repeatalbum",
         .actionId    = Constants::Actions::RepeatAlbum,
         .category    = "Playback order",
         .description = "Repeat the current album"},
        {.alias       = u"repeatplaylist",
         .actionId    = Constants::Actions::RepeatPlaylist,
         .category    = "Playback order",
         .description = "Repeat the active playlist"},
        {.alias       = u"defaultorder",
         .actionId    = Constants::Actions::PlaybackDefault,
         .category    = "Playback order",
         .description = "Restore the default playback order"},
        {.alias       = u"stopaftercurrent",
         .actionId    = Constants::Actions::StopAfterCurrent,
         .category    = "Playback order",
         .description = "Stop after the current track finishes"},
        {.alias       = u"stopaftercurrentreset",
         .actionId    = Constants::Actions::StopAfterCurrentReset,
         .category    = "Playback order",
         .description = "Clear stop-after-current"},
        {.alias = u"mute", .actionId = Constants::Actions::Mute, .category = "Playback", .description = "Toggle mute"},
        {.alias       = u"volup",
         .actionId    = Constants::Actions::VolumeUp,
         .category    = "Playback",
         .description = "Increase volume"},
        {.alias       = u"volumeup",
         .actionId    = Constants::Actions::VolumeUp,
         .category    = "Playback",
         .description = "Increase volume"},
        {.alias       = u"voldown",
         .actionId    = Constants::Actions::VolumeDown,
         .category    = "Playback",
         .description = "Decrease volume"},
        {.alias       = u"volumedown",
         .actionId    = Constants::Actions::VolumeDown,
         .category    = "Playback",
         .description = "Decrease volume"},
        {.alias       = u"seekforward",
         .actionId    = Constants::Actions::SeekForwardSmall,
         .category    = "Playback",
         .description = "Seek forward by a small step"},
        {.alias       = u"seekback",
         .actionId    = Constants::Actions::SeekBackwardSmall,
         .category    = "Playback",
         .description = "Seek backward by a small step"},
        {.alias       = u"seekbackward",
         .actionId    = Constants::Actions::SeekBackwardSmall,
         .category    = "Playback",
         .description = "Seek backward by a small step"},
        {.alias       = u"seekforwardlarge",
         .actionId    = Constants::Actions::SeekForwardLarge,
         .category    = "Playback",
         .description = "Seek forward by a large step"},
        {.alias       = u"seekbacklarge",
         .actionId    = Constants::Actions::SeekBackwardLarge,
         .category    = "Playback",
         .description = "Seek backward by a large step"},
        {.alias       = u"seekbackwardlarge",
         .actionId    = Constants::Actions::SeekBackwardLarge,
         .category    = "Playback",
         .description = "Seek backward by a large step"},
        {.alias       = u"settings",
         .actionId    = Constants::Actions::Settings,
         .category    = "Application",
         .description = "Open settings"},
        {.alias       = u"preferences",
         .actionId    = Constants::Actions::Settings,
         .category    = "Application",
         .description = "Open settings"},
        {.alias       = u"search",
         .actionId    = Constants::Actions::SearchPlaylist,
         .category    = "Search",
         .description = "Open playlist search"},
        {.alias       = u"quicksearch",
         .actionId    = Constants::Actions::QuickSearch,
         .category    = "Search",
         .description = "Open quick search"},
        {.alias       = u"searchlibrary",
         .actionId    = Constants::Actions::SearchLibrary,
         .category    = "Search",
         .description = "Open library search"},
        {.alias       = u"refresh",
         .actionId    = Constants::Actions::Refresh,
         .category    = "Library",
         .description = "Refresh the library"},
        {.alias       = u"refreshlibrary",
         .actionId    = Constants::Actions::Refresh,
         .category    = "Library",
         .description = "Refresh the library"},
        {.alias       = u"rescan",
         .actionId    = Constants::Actions::Rescan,
         .category    = "Library",
         .description = "Rescan the library"},
        {.alias       = u"rescanlibrary",
         .actionId    = Constants::Actions::Rescan,
         .category    = "Library",
         .description = "Rescan the library"},
        {.alias       = u"addfiles",
         .actionId    = Constants::Actions::AddFiles,
         .category    = "Playlist",
         .description = "Add files to the playlist"},
        {.alias       = u"addfolders",
         .actionId    = Constants::Actions::AddFolders,
         .category    = "Playlist",
         .description = "Add folders to the playlist"},
        {.alias       = u"addstream",
         .actionId    = Constants::Actions::AddStreamUrl,
         .category    = "Playlist",
         .description = "Add a stream URL to the playlist"},
        {.alias       = u"newplaylist",
         .actionId    = Constants::Actions::NewPlaylist,
         .category    = "Playlist",
         .description = "Create a new playlist"},
        {.alias       = u"newautoplaylist",
         .actionId    = Constants::Actions::NewAutoPlaylist,
         .category    = "Playlist",
         .description = "Create a new autoplaylist"},
        {.alias       = u"loadplaylist",
         .actionId    = Constants::Actions::LoadPlaylist,
         .category    = "Playlist",
         .description = "Load a playlist"},
        {.alias       = u"saveplaylist",
         .actionId    = Constants::Actions::SavePlaylist,
         .category    = "Playlist",
         .description = "Save the active playlist"},
        {.alias       = u"saveallplaylists",
         .actionId    = Constants::Actions::SaveAllPlaylists,
         .category    = "Playlist",
         .description = "Save all playlists"},
        {.alias       = u"clearplaylist",
         .actionId    = Constants::Actions::ClearPlaylist,
         .category    = "Playlist",
         .description = "Clear the current playlist"},
        {.alias       = u"quit",
         .actionId    = Constants::Actions::Exit,
         .category    = "Application",
         .description = "Quit fooyin"},
        {.alias       = u"exit",
         .actionId    = Constants::Actions::Exit,
         .category    = "Application",
         .description = "Quit fooyin"},
        {.alias = u"log", .actionId = Constants::Actions::Log, .category = "View", .description = "Open the log view"},
        {.alias       = u"scripteditor",
         .actionId    = Constants::Actions::ScriptEditor,
         .category    = "View",
         .description = "Open the script editor"},
        {.alias       = u"nowplaying",
         .actionId    = Constants::Actions::ShowNowPlaying,
         .category    = "View",
         .description = "Show the now playing item"},
        {.alias       = u"quicksetup",
         .actionId    = Constants::Actions::QuickSetup,
         .category    = "Application",
         .description = "Open quick setup"},
        {.alias       = u"togglemenubar",
         .actionId    = Constants::Actions::ToggleMenubar,
         .category    = "View",
         .description = "Toggle the menu bar"},
        {.alias       = u"mainmenu",
         .actionId    = Constants::Actions::ShowMainMenu,
         .category    = "View",
         .description = "Show the main menu"},
        {.alias       = u"properties",
         .actionId    = Constants::Actions::OpenProperties,
         .category    = "View",
         .description = "Open properties for the current selection"},
        {.alias       = u"playingproperties",
         .type        = Type::PlayingProperties,
         .category    = "View",
         .description = "Open properties for the currently playing track"},
        {.alias       = u"nowplayingproperties",
         .type        = Type::PlayingProperties,
         .category    = "View",
         .description = "Open properties for the currently playing track"},
        {.alias       = u"playingfolder",
         .type        = Type::PlayingFolder,
         .category    = "View",
         .description = "Open the folder of the currently playing track"},
        {.alias       = u"nowplayingfolder",
         .type        = Type::PlayingFolder,
         .category    = "View",
         .description = "Open the folder of the currently playing track"},
    };

    return Aliases;
}

std::optional<ResolvedScriptCommand> ScriptCommandHandler::resolveCommand(const QString& commandId)
{
    return resolveCommandId(commandId);
}

const CommandInvocation* ScriptCommandHandler::currentInvocation(const QAction* action)
{
    if(!currentCmdInvocation() || (action && currentCmdInvocation()->action != action)) {
        return nullptr;
    }
    return currentCmdInvocation();
}

const TrackSelection* ScriptCommandHandler::selectionForAction(const QAction* action,
                                                               const TrackSelectionController* controller)
{
    // An explicit shortcut target takes precedence over a temporary context menu selection
    const auto* invocation = currentInvocation(action);
    return invocation && invocation->selectionTarget ? &invocation->selectionTarget->selection
                                                     : controller->selectedSelection();
}

bool ScriptCommandHandler::canExecute(const QString& commandId, ScriptCommandTarget target) const
{
    const auto resolved = resolveCommandId(commandId);
    if(!resolved) {
        return false;
    }

    if(resolved->type == ScriptCommandAliasType::PlayingProperties
       || resolved->type == ScriptCommandAliasType::PlayingFolder) {
        return m_playerController && m_playerController->currentTrack().isValid();
    }

    if(auto* command = m_actionManager->command(Id{resolved->id})) {
        const auto selectionTarget
            = resolveTarget(target, *m_playerController, *m_selectionController, *m_currentPlaylistController);
        if(target == ScriptCommandTarget::NowPlaying && selectionTarget->selection.tracks.empty()) {
            return false;
        }
        const QAction* action = actionForTarget(*command, selectionTarget);
        return actionEnabled(action, selectionTarget, *m_selectionController);
    }

    return false;
}

bool ScriptCommandHandler::execute(const QString& commandId, ScriptCommandTarget target, QWidget* sourceWidget) const
{
    const auto resolved = resolveCommandId(commandId);
    if(!resolved) {
        return false;
    }

    if(resolved->type == ScriptCommandAliasType::PlayingProperties) {
        if(!m_propertiesDialog || !m_playerController) {
            return false;
        }

        const Track currentTrack = m_playerController->currentTrack();
        if(!currentTrack.isValid()) {
            return false;
        }

        TrackList tracks;
        tracks.emplace_back(currentTrack);
        m_propertiesDialog->show(tracks);
        return true;
    }

    if(resolved->type == ScriptCommandAliasType::PlayingFolder) {
        if(!m_playerController) {
            return false;
        }

        const Track currentTrack = m_playerController->currentTrack();
        if(!currentTrack.isValid()) {
            return false;
        }

        if(currentTrack.isInArchive()) {
            Utils::File::openDirectory(QFileInfo{currentTrack.archivePath()}.absolutePath());
        }
        else {
            Utils::File::openDirectory(currentTrack.path());
        }
        return true;
    }

    if(auto* command = m_actionManager->command(Id{resolved->id})) {
        const auto selectionTarget
            = resolveTarget(target, *m_playerController, *m_selectionController, *m_currentPlaylistController);
        if(target == ScriptCommandTarget::NowPlaying && selectionTarget->selection.tracks.empty()) {
            return false;
        }
        QAction* action = actionForTarget(*command, selectionTarget);
        if(!actionEnabled(action, selectionTarget, *m_selectionController)) {
            return false;
        }

        const CommandInvocation invocation{.action          = action,
                                           .sourceWidget    = sourceWidget,
                                           .target          = target,
                                           .selectionTarget = selectionTarget,
                                           .selectionScope  = selectionScope(target)};
        const QPointer actionGuard{action};
        const bool wasEnabled = action->isEnabled();
        {
            const CommandInvocationScope invocationScope{invocation};
            if(!wasEnabled) {
                action->setEnabled(true);
            }
            action->trigger();
        }

        if(actionGuard && !wasEnabled) {
            const bool enabled = m_selectionController->selectionActionEnabled(actionGuard).value_or(wasEnabled);
            actionGuard->setEnabled(enabled);
        }
        return true;
    }

    return false;
}
} // namespace Fooyin
