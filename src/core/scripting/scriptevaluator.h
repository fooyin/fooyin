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

#pragma once

#include <core/scripting/scriptregistry.h>

#include <QCoreApplication>

#include <functional>
#include <optional>

namespace Fooyin {
QString escapeRichText(const ScriptEvaluationOptions* options, QString value);
QString formattedRatingStars(const Track& track, const ScriptEvaluationOptions& options, bool includeEmptyStars);

/*!
 * Runtime evaluation state for the shared scripting catalogue.
 */
class ScriptEvaluator
{
    Q_DECLARE_TR_FUNCTIONS(Fooyin::ScriptRegistry)

public:
    using FuncRet = ScriptFieldValue;

    explicit ScriptEvaluator(ScriptRegistry* registry);
    ~ScriptEvaluator();

    struct Variable
    {
        VariableKind kind;
        QString name;
        const ScriptVariableDescriptor* descriptor;
    };

    [[nodiscard]] ScriptResult value(const Variable& variable, const ScriptSubject& subject) const;
    [[nodiscard]] ScriptResult function(ScriptFunctionId functionId, const QString& func, const ScriptValueList& args,
                                        const ScriptSubject& subject) const;

    template <typename Func>
    decltype(auto) withContext(const ScriptContext& context, Func&& func)
    {
        const auto* previous = m_context;
        m_context            = &context;
        clearTrackListCache();
        struct Restore
        {
            ScriptEvaluator* evaluator;
            const ScriptContext* context;
            ~Restore()
            {
                evaluator->m_context = context;
                evaluator->clearTrackListCache();
            }
        } restore{this, previous};
        return std::invoke(std::forward<Func>(func));
    }

    struct TrackListAggregateCache
    {
        const TrackList* tracks{nullptr};
        int trackCount{-1};
        int currentPosition{-1};
        int playlistIndex{-1};
        std::optional<QString> playtime;
        std::optional<QString> averageBitrate;
        std::optional<QString> playlistSize;
        std::optional<QString> genres;
        std::optional<QString> playlistElapsed;
    };

    [[nodiscard]] const ScriptContext& currentContext() const;

    [[nodiscard]] ScriptResult valueForTrack(const Variable& variable, const Track& track,
                                             const Playlist* playlist) const;
    [[nodiscard]] ScriptResult valueForTrackList(const Variable& variable, const TrackList& tracks) const;
    [[nodiscard]] ScriptResult valueForPlaylist(const Variable& variable, const Playlist& playlist) const;

    [[nodiscard]] ScriptResult calculateResult(const FuncRet& funcRet) const;

    [[nodiscard]] FuncRet albumArtistMetadata(const Track& track) const;
    [[nodiscard]] FuncRet bitrateMetadata(const Track& track) const;
    [[nodiscard]] bool playbackValueAvailableForTrack(const Track& track = {}) const;
    [[nodiscard]] QString playbackTime() const;
    [[nodiscard]] QString playbackTimeSeconds() const;
    [[nodiscard]] QString playbackTimeRemaining() const;
    [[nodiscard]] QString playbackTimeRemainingSeconds() const;
    [[nodiscard]] QString decoder() const;
    [[nodiscard]] QString outputInfo(VariableKind kind) const;
    [[nodiscard]] QString isPlaying() const;
    [[nodiscard]] QString isPaused() const;
    [[nodiscard]] QString isStopped() const;
    [[nodiscard]] QString libraryVariable(const Track& track, QString LibraryInfo::* field) const;
    [[nodiscard]] QString relativePathVariable(const Track& track) const;
    [[nodiscard]] QString getBitrate(const Track& track) const;
    [[nodiscard]] QString playlistDuration(const TrackList& tracks) const;

    void clearTrackListCache();
    [[nodiscard]] std::optional<FuncRet> trackListValue(VariableKind kind, const TrackList& tracks) const;

    ScriptEvaluationOptions options;

private:
    ScriptContext m_emptyContext;
    const ScriptContext* m_context{&m_emptyContext};
    ScriptRegistry* m_registry;
    mutable TrackListAggregateCache m_trackListCache;
};
} // namespace Fooyin
