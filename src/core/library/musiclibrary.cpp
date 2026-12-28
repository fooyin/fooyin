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

#include <core/library/musiclibrary.h>

#include <core/library/librarysourceregistry.h>
#include <core/scripting/trackqueryfilter.h>
#include <utils/async.h>

#include <QPromise>
#include <QStringList>

#include <numeric>

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
QString combinedExpression(const LibraryFilterList& filters)
{
    QStringList expressions;
    expressions.reserve(static_cast<qsizetype>(filters.size()));

    for(const LibraryFilter& filter : filters) {
        expressions.push_back(u"("_s + filter.expression + u")"_s);
    }

    return expressions.join(u" AND "_s);
}
} // namespace

class MusicLibraryPrivate
{
public:
    explicit MusicLibraryPrivate(MusicLibrary* self)
        : m_self{self}
    { }

    void refreshVisibleLibraryTracks()
    {
        const uint64_t revision = ++m_libraryFilterRevision;
        if(!m_self->hasActiveLibraryRestrictions()) {
            m_visibleLibraryTracks.clear();
            Q_EMIT m_self->visibleLibraryTracksChanged();
            return;
        }

        const QString expression = combinedExpression(m_activeLibraryFilters);

        auto tracks{m_self->libraryTracks()};
        auto libraries = expression.isEmpty() ? LibraryInfoMap{} : m_self->libraryInfoForTracks(tracks);

        Utils::asyncExec([expression, selection = m_activeLibrarySelection, tracks = std::move(tracks),
                          libraries = std::move(libraries)] mutable {
            if(!selection.empty()) {
                std::erase_if(tracks,
                              [&selection](const Track& track) { return !selection.contains(track.libraryId()); });
            }
            if(expression.isEmpty()) {
                return std::move(tracks);
            }

            TrackQueryFilter filter;
            return filter.filter(expression, tracks, ScriptContext{.libraries = &libraries});
        }).then(m_self, [this, revision](TrackList visibleTracks) {
            if(revision != m_libraryFilterRevision) {
                return;
            }

            m_visibleLibraryTracks = std::move(visibleTracks);
            Q_EMIT m_self->visibleLibraryTracksChanged();
        });
    }

    MusicLibrary* m_self;
    std::weak_ptr<LibrarySourceRegistry> m_sources;
    LibraryFilterList m_activeLibraryFilters;
    LibraryIdList m_activeLibrarySelection;
    TrackList m_visibleLibraryTracks;
    uint64_t m_libraryFilterRevision{0};
};

MusicLibrary::MusicLibrary(QObject* parent)
    : QObject{parent}
    , p{std::make_unique<MusicLibraryPrivate>(this)}
{
    const auto refreshActiveFilter = [this] {
        if(hasActiveLibraryRestrictions()) {
            p->refreshVisibleLibraryTracks();
        }
    };

    QObject::connect(this, &MusicLibrary::tracksLoaded, this, refreshActiveFilter);
    QObject::connect(this, &MusicLibrary::tracksAdded, this, refreshActiveFilter);
    QObject::connect(this, &MusicLibrary::tracksMetadataChanged, this, refreshActiveFilter);
    QObject::connect(this, &MusicLibrary::tracksUpdated, this, refreshActiveFilter);
    QObject::connect(this, &MusicLibrary::tracksStatsChanged, this, refreshActiveFilter);
    QObject::connect(this, &MusicLibrary::tracksDeleted, this, refreshActiveFilter);
    QObject::connect(this, &MusicLibrary::tracksSorted, this, refreshActiveFilter);
}

MusicLibrary::~MusicLibrary() = default;

LibraryInfoMap MusicLibrary::libraryInfoForTracks(const TrackList& tracks) const
{
    LibraryInfoMap libraries;
    for(const auto& track : tracks) {
        if(const int id = track.libraryId(); !libraries.contains(id)) {
            if(auto info = libraryInfo(id)) {
                libraries.emplace(id, std::move(*info));
            }
        }
    }

    return libraries;
}

TrackList MusicLibrary::visibleLibraryTracks() const
{
    return hasActiveLibraryRestrictions() ? p->m_visibleLibraryTracks : libraryTracks();
}

bool MusicLibrary::hasActiveLibraryRestrictions() const
{
    return hasActiveLibraryFilters() || hasActiveLibrarySelection();
}

bool MusicLibrary::hasActiveLibraryFilters() const
{
    return !p->m_activeLibraryFilters.empty();
}

LibraryFilterList MusicLibrary::activeLibraryFilters() const
{
    return p->m_activeLibraryFilters;
}

void MusicLibrary::setActiveLibraryFilters(LibraryFilterList filters)
{
    for(LibraryFilter& filter : filters) {
        filter.expression = filter.expression.trimmed();
    }
    std::erase_if(filters, [](const LibraryFilter& filter) { return filter.expression.isEmpty(); });

    if(p->m_activeLibraryFilters == filters) {
        return;
    }

    p->m_activeLibraryFilters = std::move(filters);
    Q_EMIT activeLibraryFiltersChanged();

    p->refreshVisibleLibraryTracks();
}

void MusicLibrary::clearActiveLibraryFilters()
{
    setActiveLibraryFilters({});
}

bool MusicLibrary::hasActiveLibrarySelection() const
{
    return !p->m_activeLibrarySelection.empty();
}

LibraryIdList MusicLibrary::activeLibrarySelection() const
{
    return p->m_activeLibrarySelection;
}

void MusicLibrary::setActiveLibrarySelection(LibraryIdList libraryIds)
{
    std::erase_if(libraryIds, [this](const int id) { return !libraryInfo(id).has_value(); });

    if(p->m_activeLibrarySelection == libraryIds) {
        return;
    }

    p->m_activeLibrarySelection = std::move(libraryIds);
    Q_EMIT activeLibrarySelectionChanged();

    p->refreshVisibleLibraryTracks();
}

void MusicLibrary::clearActiveLibrarySelection()
{
    setActiveLibrarySelection({});
}

int MusicLibrary::ratingSteps(const Track& track) const
{
    if(const auto registry = p->m_sources.lock()) {
        if(const auto item = registry->item(track)) {
            const auto capabilities = item->source->statistics();
            if(capabilities.synchronised.testFlag(Track::Stat::Rating)) {
                return capabilities.editable().testFlag(Track::Stat::Rating) ? capabilities.ratingSteps : 0;
            }
        }
        else if(isLibrarySourcePath(track.filepath())) {
            return 0;
        }
    }
    return 10;
}

int MusicLibrary::ratingSteps(const TrackList& tracks) const
{
    int steps{0};
    for(const auto& track : tracks) {
        const int count = ratingSteps(track);
        if(count == 0) {
            return 0;
        }
        steps = std::gcd(steps, count);
    }
    return steps;
}

Track::Stats MusicLibrary::writableStats(const Track& track) const
{
    if(const auto registry = p->m_sources.lock()) {
        if(const auto item = registry->item(track)) {
            const auto capabilities = item->source->statistics();
            return capabilities.editable();
        }
        if(isLibrarySourcePath(track.filepath())) {
            return Track::Stat::Playcount;
        }
    }
    return Track::Stat::All;
}

WriteRequest MusicLibrary::writeMetadata(std::vector<MetadataWrite> writes)
{
    if(auto* provider = dynamic_cast<MetadataWriteProvider*>(this)) {
        return provider->handleMetadataWrites(std::move(writes));
    }

    QPromise<WriteResult> promise;
    promise.start();
    promise.addResult(WriteResult{.failed = static_cast<int>(writes.size())});
    promise.finish();
    return {.cancel = [] { }, .finished = promise.future()};
}

QFuture<PlaybackStatisticsResult> MusicLibrary::managePlaybackStatistics(const PlaybackStatisticsRequest& request)
{
    if(auto* provider = dynamic_cast<PlaybackStatisticsProvider*>(this)) {
        return provider->handlePlaybackStatistics(request);
    }

    QPromise<PlaybackStatisticsResult> promise;
    promise.start();

    PlaybackStatisticsResult result;
    result.error = tr("Playback statistics maintenance is unavailable for this library.");
    promise.addResult(result);
    promise.finish();

    return promise.future();
}

MusicLibrary::MusicLibrary(std::shared_ptr<LibrarySourceRegistry> sources, QObject* parent)
    : MusicLibrary{parent}
{
    p->m_sources = sources;
}
} // namespace Fooyin

#include "core/library/moc_musiclibrary.cpp"
