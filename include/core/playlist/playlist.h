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

#pragma once

#include "fycore_export.h"

#include <core/library/libraryinfo.h>
#include <core/track.h>
#include <utils/containers.h>
#include <utils/id.h>

#include <QObject>
#include <QVariant>

namespace Fooyin {
class MusicLibrary;
class PlaylistPrivate;
class PlaylistNavigator;
namespace Testing {
class PlaylistTestUtils;
}
struct PlaylistTrack;
struct PlaylistChangeset;
struct ScriptSearchOptions;
class SettingsManager;

using PlaylistTrackList = std::vector<PlaylistTrack>;

struct FYCORE_EXPORT PlaylistTrack
{
    Track track;
    UId playlistId;
    UId entryId;
    int indexInPlaylist{-1};

    [[nodiscard]] bool isValid() const;
    [[nodiscard]] bool isInPlaylist() const;
    [[nodiscard]] bool hasEntryId() const;

    static PlaylistTrackList fromTracks(const TrackList& tracks, const UId& playlistId);
    static TrackList toTracks(const PlaylistTrackList& playlistTracks);
    static PlaylistTrackList updateIndexes(const PlaylistTrackList& playlistTracks);

    static const Track& extractor(const PlaylistTrack& item);

    bool operator==(const PlaylistTrack& other) const = default;
    bool operator<(const PlaylistTrack& other) const;

    [[nodiscard]] bool sameIdentityAs(const PlaylistTrack& other) const;
    [[nodiscard]] bool sameOccurrenceAs(const PlaylistTrack& other) const;

    operator QVariant() const
    {
        return QVariant::fromValue(*this);
    }

    struct PlaylistTrackHash
    {
        size_t operator()(const PlaylistTrack& plTrack) const
        {
            return (std::hash<QString>{}(plTrack.track.uniqueFilepath()))
                 ^ (std::hash<int>{}(plTrack.indexInPlaylist) << 11) ^ (qHash(plTrack.playlistId) << 22)
                 ^ (qHash(plTrack.entryId) << 7);
        }
    };
};

/*!
 * Represents a list of tracks for playback.
 * Playlists are saved to the database and restored on startup unless marked temporary.
 *
 * Owned by PlaylistHandler and accessed only on the main thread. Pass
 * copied track data and metadata to workers instead of the live playlist.
 */
class FYCORE_EXPORT Playlist final
{
    struct PrivateKey;

public:
    using ExtraProperties = FlatStringMap<QString>;

    enum PlayMode : uint16_t
    {
        Default        = 0,
        RepeatPlaylist = 1 << 0,
        RepeatAlbum    = 1 << 1,
        RepeatTrack    = 1 << 2,
        ShuffleAlbums  = 1 << 3,
        ShuffleTracks  = 1 << 4,
        Random         = 1 << 5,
    };
    Q_DECLARE_FLAGS(PlayModes, PlayMode)

    Playlist(PrivateKey, int dbId, QString name, int index, SettingsManager* settings);

    Playlist(const Playlist&)            = delete;
    Playlist& operator=(const Playlist&) = delete;

    ~Playlist();

    [[nodiscard]] UId id() const;
    [[nodiscard]] int dbId() const;
    [[nodiscard]] QString name() const;
    [[nodiscard]] int index() const;

    [[nodiscard]] const TrackList& tracks() const;
    [[nodiscard]] PlaylistTrackList playlistTracks() const;
    [[nodiscard]] std::optional<Track> track(int index) const;
    [[nodiscard]] std::optional<PlaylistTrack> playlistTrack(int index) const;
    [[nodiscard]] std::optional<PlaylistTrack> playlistTrack(const UId& entryId) const;
    [[nodiscard]] int trackCount() const;
    [[nodiscard]] int indexOfTrackEntry(const UId& entryId) const;

    [[nodiscard]] int currentTrackIndex() const;
    [[nodiscard]] Track currentTrack() const;

    /** Returns @c true if this playlist's index or name have been changed. */
    [[nodiscard]] bool modified() const;
    /** Returns @c true if this playlist's tracks have been changed. */
    [[nodiscard]] bool tracksModified() const;
    /** Returns @c true if tracks were added, removed, replaced, or reordered in this playlist since the last save. */
    [[nodiscard]] bool entriesModified() const;
    /** Returns @c true if this playlist does not persist (saved to db). */
    [[nodiscard]] bool isTemporary() const;
    /** Returns @c true if this an autoplaylist (generated from a query). */
    [[nodiscard]] bool isAutoPlaylist() const;
    /** Returns @c true if changes to this playlist's contents are disabled. */
    [[nodiscard]] bool isLocked() const;
    /** Returns @c true if this playlist is linked to a remote playlist for synchronisation. */
    [[nodiscard]] bool isRemote() const;
    /** Returns the query used to generate this autoplaylist, else an empty string. */
    [[nodiscard]] QString query() const;
    /** Returns the optional sort pattern used to order this autoplaylist. */
    [[nodiscard]] QString sortQuery() const;
    /** Returns @c true if this autoplaylist should be fully resorted on regeneration. */
    [[nodiscard]] bool forceSorted() const;
    //! Capture information for the libraries referenced by this playlist.
    [[nodiscard]] LibraryInfoMap trackLibraries() const;
    /** Returns the tracks this autoplaylist would contain after regeneration with @p tracks. */
    [[nodiscard]] TrackList autoPlaylistTracks(const TrackList& tracks) const;

    [[nodiscard]] bool hasExtraProperty(const QString& prop) const;
    [[nodiscard]] ExtraProperties extraProperties() const;

    void setExtraProperty(const QString& prop, const QString& value);
    void removeExtraProperty(const QString& prop);
    void clearExtraProperties();

    [[nodiscard]] QByteArray serialiseExtraProperties() const;
    void storeExtraProperties(const QByteArray& props);

    /** Regenerates this autoplaylist using the tracks @p tracks. */
    bool regenerateTracks(const TrackList& tracks);

    int nextIndex(int delta, PlayModes mode);
    int nextIndexFrom(int currentIndex, int delta, PlayModes mode);
    int firstIndex(PlayModes mode);
    int lastIndex(PlayModes mode);
    int randomTrackIndexFrom(int currentIndex);
    int randomAlbumIndexFrom(int currentIndex);
    int previousAlbumIndexFrom(int currentIndex, PlayModes mode);
    int nextAlbumIndexFrom(int currentIndex, PlayModes mode);
    /*!
     * Returns the next track to be played based on the @p delta from the current
     * index and the @p mode.
     * @note this will return an invalid track if @p mode is 'Default' and
     * the index +- delta is out of range.
     */
    Track nextTrack(int delta, PlayModes mode);
    Track nextTrackFrom(int currentIndex, int delta, PlayModes mode);
    Track nextTrackChangeFrom(int currentIndex, int delta, PlayModes mode);
    /*!
     * Changes to and returns the next track to be played based on the @p delta from the current
     * index and the @p mode.
     * @note this will return an invalid track if @p mode is 'Default' and
     * the index +- delta is out of range.
     */
    Track nextTrackChange(int delta, PlayModes mode);

    void changeCurrentIndex(int index);

    /** Clears the shuffle order history */
    void reset();
    /** Resets the modified, tracksModified and entriesModified flags. */
    void resetFlags();

    static QStringList supportedPlaylistExtensions();

private:
    friend class PlaylistHandler;
    friend class PlaylistHandlerPrivate;
    friend class PlaylistNavigator;
    friend class Testing::PlaylistTestUtils;

    static std::unique_ptr<Playlist> create(const QString& name, SettingsManager* settings);
    static std::unique_ptr<Playlist> create(int dbId, const QString& name, int index, SettingsManager* settings);
    static std::unique_ptr<Playlist> createAuto(int dbId, const QString& name, int index, const QString& query,
                                                const QString& sortQuery, bool forceSorted, SettingsManager* settings);

    void setName(const QString& name);
    void setDbId(int id);
    void setIndex(int index);
    void setQuery(const QString& query);
    void setSortQuery(const QString& query);
    void setForceSorted(bool forceSorted);
    void setLocked(bool locked);
    void setMusicLibrary(MusicLibrary* library);

    void setModified(bool modified);
    void setTracksModified(bool modified);

    [[nodiscard]] uint64_t contentRevision() const;
    static TrackList calculateAutoPlaylistTracks(const TrackList& libraryTracks, const TrackList& previousTracks,
                                                 const QString& query, const QString& sortQuery, bool forceSorted,
                                                 const ScriptSearchOptions& searchOptions,
                                                 const LibraryInfoMap& libraries);
    void replaceTracks(const TrackList& tracks);
    void replaceTracks(const PlaylistTrackList& tracks);
    void replaceTracksUnchecked(const PlaylistTrackList& tracks);
    void applyTrackChanges(const PlaylistTrackList& tracks, const PlaylistChangeset& changeSet);
    std::vector<int> updateTrackMetadata(const TrackList& tracks);
    void appendTracks(const TrackList& tracks);
    void updateTrackAtIndex(int index, const Track& track);
    std::vector<int> removeTracks(const std::vector<int>& indexes);

    std::unique_ptr<PlaylistPrivate> p;
};
using PlaylistList = std::vector<Playlist*>;
} // namespace Fooyin

Q_DECLARE_OPERATORS_FOR_FLAGS(Fooyin::Playlist::PlayModes)
