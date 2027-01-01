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

#include <core/library/tracksort.h>
#include <core/scripting/scriptregistry.h>
#include <utils/async.h>

#include <QFutureSynchronizer>
#include <QThreadPool>

#include <algorithm>
#include <utility>

namespace Fooyin {
TrackSorter::TrackSorter()
    : TrackSorter{LibraryInfoMap{}}
{ }

TrackSorter::TrackSorter(LibraryInfoMap libraries)
    : TrackSorter{std::move(libraries), &ScriptRegistry::instance()}
{ }

TrackSorter::TrackSorter(LibraryInfoMap libraries, ScriptRegistry* registry)
    : m_parser{registry}
    , m_libraries{std::move(libraries)}
{ }

TrackSorter::~TrackSorter() = default;

TrackList TrackSorter::calcSortTracks(const QString& sort, TrackList tracks, Qt::SortOrder order)
{
    return calcSortTracks(parseSortScript(sort), std::move(tracks), order);
}

TrackList TrackSorter::calcSortTracks(const QString& sort, TrackList tracks, const std::vector<int>& indexes,
                                      Qt::SortOrder order)
{
    return calcSortTracks(parseSortScript(sort), std::move(tracks), indexes, order);
}

TrackList TrackSorter::calcSortTracks(const ParsedScript& sortScript, TrackList tracks, Qt::SortOrder order)
{
    return sortTracks(sortScript, std::move(tracks), order, 1);
}

TrackList TrackSorter::calcSortTracks(const ParsedScript& sortScript, TrackList tracks, const std::vector<int>& indexes,
                                      Qt::SortOrder order)
{
    TrackList sortedTracks{std::move(tracks)};
    TrackList tracksToSort;
    tracksToSort.reserve(indexes.size());

    auto validIndexes = indexes | std::views::filter([&sortedTracks](int index) {
                            return (index >= 0 && std::cmp_less(index, sortedTracks.size()));
                        });

    for(const int index : validIndexes) {
        tracksToSort.push_back(sortedTracks.at(index));
    }

    auto sortEntries = calcOwnedSortEntries(sortScript, std::move(tracksToSort), std::identity{});
    sortSortEntries(sortEntries, order);
    auto sortedSubTracks = stripSortEntries<TrackList>(std::move(sortEntries));

    for(auto i{0}; const int index : validIndexes) {
        sortedTracks[index] = sortedSubTracks.at(i++);
    }

    return sortedTracks;
}

TrackList TrackSorter::calcSortTracksParallel(const QString& sort, TrackList tracks, LibraryInfoMap libraries)
{
    static constexpr size_t TracksPerWorker = 4096;
    static constexpr int MaxWorkers         = 4;

    const int poolSize   = std::clamp(QThreadPool::globalInstance()->maxThreadCount(), 1, MaxWorkers);
    const size_t workers = std::clamp<size_t>(tracks.size() / TracksPerWorker, 1, poolSize);

    TrackSorter sorter{std::move(libraries)};
    return sorter.sortTracks(sorter.parseSortScript(sort), std::move(tracks), Qt::AscendingOrder, workers);
}

ParsedScript TrackSorter::parseSortScript(const QString& sort)
{
    const std::scoped_lock lock{m_parserGuard};
    return m_parser.parse(sort);
}

TrackList TrackSorter::sortTracks(const ParsedScript& script, TrackList tracks, Qt::SortOrder order, size_t workers)
{
    std::vector<SortEntry<size_t>> entries(tracks.size());
    const auto evaluate = [&](ScriptParser& parser, size_t worker) {
        const size_t first = tracks.size() * worker / workers;
        const size_t end   = tracks.size() * (worker + 1) / workers;
        parser.withContext({.libraries = &m_libraries}, [&] {
            for(size_t i{first}; i < end; ++i) {
                entries[i] = {.item = i, .sortKey = parser.evaluate(script, tracks[i])};
            }
        });
    };

    {
        QFutureSynchronizer<void> pending;
        for(size_t worker{1}; worker < workers; ++worker) {
            pending.addFuture(Utils::asyncExec([&, worker] {
                ScriptParser parser;
                evaluate(parser, worker);
            }));
        }
        const std::scoped_lock lock{m_parserGuard};
        evaluate(m_parser, 0);
    }

    sortSortEntries(entries, order);

    TrackList sorted;
    sorted.reserve(tracks.size());
    for(const auto& entry : entries) {
        sorted.push_back(tracks[entry.item]);
    }
    return sorted;
}
} // namespace Fooyin
