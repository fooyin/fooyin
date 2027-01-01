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

#include "trackdisplayactions.h"

#include <core/track.h>
#include <gui/guiconstants.h>
#include <gui/trackselectioncontroller.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/fileutils.h>

#include <QAction>
#include <QComboBox>
#include <QCoreApplication>
#include <QFileInfo>

namespace Fooyin {
void addTrackDisplayActions(QComboBox* box)
{
    box->addItem(QCoreApplication::translate("TrackDisplayActions", "None"),
                 static_cast<int>(TrackDisplayAction::None));
    box->addItem(QCoreApplication::translate("TrackDisplayActions", "Show track"),
                 static_cast<int>(TrackDisplayAction::ShowTrack));
    box->addItem(QCoreApplication::translate("TrackDisplayActions", "Open containing folder"),
                 static_cast<int>(TrackDisplayAction::OpenContainingFolder));
    box->addItem(QCoreApplication::translate("TrackDisplayActions", "Open properties"),
                 static_cast<int>(TrackDisplayAction::OpenProperties));
}

void performTrackDisplayAction(TrackDisplayAction action, const Track& track, ActionManager* actionManager,
                               TrackSelectionController* trackSelection)
{
    switch(action) {
        case TrackDisplayAction::None:
            break;
        case TrackDisplayAction::ShowTrack:
            if(const auto* command = actionManager->command(Constants::Actions::ShowNowPlaying)) {
                command->action()->trigger();
            }
            break;
        case TrackDisplayAction::OpenProperties:
            if(track.isValid()) {
                Q_EMIT trackSelection->requestPropertiesDialog({track});
            }
            break;
        case TrackDisplayAction::OpenContainingFolder: {
            if(!track.isValid()) {
                return;
            }
            const QString directory
                = track.isInArchive() ? QFileInfo{track.archivePath()}.absolutePath() : track.path();
            if(!directory.isEmpty()) {
                Utils::File::openDirectory(directory);
            }
            break;
        }
    }
}
} // namespace Fooyin
