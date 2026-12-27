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

#pragma once

#include "lyrics.h"

#include <core/scripting/scriptparser.h>
#include <core/track.h>

#include <QBasicTimer>
#include <QObject>

#include <optional>

class QTimerEvent;

namespace Fooyin {
class AudioLoader;
class MusicLibrary;
class SettingsManager;
class Track;
struct WriteRequest;

namespace Lyrics {
enum class SaveMethod : uint8_t;

class LyricsSaver : public QObject
{
    Q_OBJECT

public:
    enum SaveOption : uint8_t
    {
        None                 = 0,
        Collapse             = 1 << 0,
        Metadata             = 1 << 1,
        MillisecondPrecision = 1 << 2,
    };
    Q_DECLARE_FLAGS(SaveOptions, SaveOption)
    Q_FLAG(SaveOptions)

    explicit LyricsSaver(MusicLibrary* library, AudioLoader* audioLoader, SettingsManager* settings,
                         QObject* parent = nullptr);

    [[nodiscard]] QString saveFilePath(const Track& track);
    [[nodiscard]] bool savesToDatabase(const Track& track) const;
    [[nodiscard]] bool canEditLyrics(const Track& track) const;
    bool canSaveLyrics(const Track& track);
    void autoSaveLyrics(const Lyrics& lyrics, const Track& track);
    bool saveLyrics(const Lyrics& lyrics, const Track& track);
    [[nodiscard]] Lyrics savedLyrics(const Lyrics& lyrics, const Track& track);
    WriteRequest writeLyricsToTags(const TrackList& tracks);
    bool saveLyricsToFile(const Lyrics& lyrics, const Track& track);
    std::optional<Track> writeLyricsToTag(const Lyrics& lyrics, const Track& track);
    [[nodiscard]] std::optional<Track> updateLyricsTag(const Lyrics& lyrics, const Track& track) const;
    [[nodiscard]] Track restoreLyricsTags(const Track& originalTrack, const Track& track) const;

    static QString lyricsToLrc(const Lyrics& lyrics, const SaveOptions& options);
    static void lyricsToLrc(const Lyrics& lyrics, QIODevice* device, const SaveOptions& options);

Q_SIGNALS:
    void lyricsSaved(const Fooyin::Track& track, const Fooyin::Lyrics::Lyrics& lyrics);

protected:
    void timerEvent(QTimerEvent* event) override;

private:
    void clearAutoSaveTimer();
    [[nodiscard]] SaveMethod saveMethod() const;
    [[nodiscard]] QString configuredLyricsFilepath(const Track& track);
    [[nodiscard]] QString configuredLyricsTag(const Lyrics& lyrics) const;
    bool saveToConfiguredMethod(const Lyrics& lyrics, const Track& track);

    MusicLibrary* m_library;
    AudioLoader* m_audioLoader;
    SettingsManager* m_settings;

    ScriptParser m_parser;
    QBasicTimer m_autosaveTimer;

    Lyrics m_pendingAutoSaveLyrics;
    Track m_pendingAutoSaveTrack;
    bool m_hasPendingAutoSave;
};
} // namespace Lyrics
} // namespace Fooyin

Q_DECLARE_OPERATORS_FOR_FLAGS(Fooyin::Lyrics::LyricsSaver::SaveOptions)
