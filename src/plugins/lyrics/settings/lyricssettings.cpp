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

#include "lyricssettings.h"

#include "lyricscolours.h"
#include "lyricssaver.h"
#include "lyricswidget.h"

#include <utils/settings/settingsmanager.h>

#include <QPalette>

using namespace Qt::StringLiterals;

namespace Fooyin::Lyrics::Defaults {
QStringList paths()
{
    static const QStringList values{u"%path%/%filename%.lrc"_s};
    return values;
}

QStringList searchTags()
{
    static const QStringList values{u"LYRICS"_s, u"SYNCEDLYRICS"_s, u"UNSYNCEDLYRICS"_s, u"UNSYNCED LYRICS"_s};
    return values;
}

QString autoSearchSkipScript()
{
    return u"$if($stristr(%title%,instrumental),skip,)$if($stristr(%genre%,instrumental),skip,)$if($stristr(%genre%,classical),skip,)"_s;
}

QMargins margins()
{
    return {20, 20, 20, 20};
}

QColor editorEditingColour(const QPalette& palette)
{
    QColor colour = palette.color(QPalette::Highlight);
    colour.setAlpha(60);
    return colour;
}

QColor editorPlaybackColour(const QPalette& palette)
{
    QColor colour = palette.color(QPalette::LinkVisited);
    colour.setAlpha(40);
    return colour;
}
} // namespace Fooyin::Lyrics::Defaults

namespace Fooyin::Lyrics {
LyricsSettings::LyricsSettings(SettingsManager* settings)
{
    qRegisterMetaType<QMargins>("QMargins");
    qRegisterMetaType<Colours>("Fooyin::Lyrics::Colours");

    settings->createSetting(QString::fromLatin1(Settings::EditorEditingColour), QColor{});
    settings->createSetting(QString::fromLatin1(Settings::EditorPlaybackColour), QColor{});
    settings->createSetting(QString::fromLatin1(Settings::EditorFollowPlayback), false);
}
} // namespace Fooyin::Lyrics
