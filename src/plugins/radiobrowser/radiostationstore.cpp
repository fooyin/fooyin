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

#include "radiostationstore.h"

#include "radiobrowserdatabase.h"

#include <utils/database/dbconnectionprovider.h>
#include <utils/helpers.h>
#include <utils/id.h>

#include <QDateTime>
#include <QDebug>
#include <QPromise>

using namespace Qt::StringLiterals;

namespace Fooyin::RadioBrowser {
namespace {
QString stationKey(const RadioStation& station)
{
    if(!station.uuid.isEmpty()) {
        return u"uuid:%1"_s.arg(station.uuid);
    }

    const QString url = station.effectiveStreamUrl();
    return url.isEmpty() ? QString{} : u"url:%1"_s.arg(url);
}

std::vector<RadioBrowserDatabase::StationEntry> stationEntries(const RadioStationList& stations)
{
    std::vector<RadioBrowserDatabase::StationEntry> entries;
    entries.reserve(stations.size());

    for(const RadioStation& station : stations) {
        entries.emplace_back(stationKey(station), station);
    }

    return entries;
}

QString uniqueSavedSearchName(const QString& name, const RadioSavedSearchList& searches, const QString& ignoreId = {})
{
    RadioSavedSearchList candidates;
    candidates.reserve(searches.size());

    for(const RadioSavedSearch& search : searches) {
        if(search.id != ignoreId) {
            candidates.push_back(search);
        }
    }

    return Utils::findUniqueString(name.trimmed(), candidates,
                                   [](const RadioSavedSearch& search) { return search.name; });
}
} // namespace

struct RadioStationStoreState
{
    struct Update
    {
        std::optional<RadioStationList> stations;
        std::optional<RadioSavedSearchList> searches;
        SavedStationChange stationChange{SavedStationChange::Contents};
        std::optional<RadioStation> played;
        SavedStationImportResult imported;
        QString error;
    };

    bool ensureLoaded(const DbConnectionProvider& provider);
    void saveStation(const RadioStation& station);
    void updateStation(const RadioStation& previousStation, const RadioStation& station);
    void removeStation(const RadioStation& station);
    void reorderStations(const RadioStationList& stations);
    SavedStationImportResult importStations(const RadioStationList& stations, SavedStationImportMode mode);
    void recordPlayed(const RadioStation& station, qint64 playedAt);
    void saveSearch(const QString& name, const RadioSearchRequest& request);
    void renameSearch(const QString& id, const QString& name);
    void removeSearch(const QString& id);
    void storeStations();
    void storeSearches();

    RadioBrowserDatabase m_database;
    bool loaded{false};
    RadioStationList m_savedStations;
    RadioSavedSearchList m_savedSearches;
    std::set<QString> m_savedKeys;
    Update update;
};

void RadioStationStoreState::saveStation(const RadioStation& station)
{
    const QString key = stationKey(station);
    if(key.isEmpty() || m_savedKeys.contains(key)) {
        return;
    }

    m_savedStations.emplace_back(station);
    m_savedKeys.emplace(key);
    storeStations();
    update.stations = m_savedStations;
}

void RadioStationStoreState::updateStation(const RadioStation& previousStation, const RadioStation& station)
{
    const QString previousKey = stationKey(previousStation);
    const QString key         = stationKey(station);
    if(previousKey.isEmpty() || key.isEmpty()) {
        return;
    }

    for(RadioStation& savedStation : m_savedStations) {
        if(stationKey(savedStation) == previousKey) {
            const int playCount     = savedStation.playCount;
            const qint64 lastPlayed = savedStation.lastPlayed;
            savedStation            = station;
            savedStation.playCount  = playCount;
            savedStation.lastPlayed = lastPlayed;
            m_savedKeys.erase(previousKey);
            m_savedKeys.emplace(key);
            storeStations();
            update.stations = m_savedStations;
            return;
        }
    }

    saveStation(station);
}

void RadioStationStoreState::removeStation(const RadioStation& station)
{
    const QString key = stationKey(station);
    if(key.isEmpty() || !m_savedKeys.contains(key)) {
        return;
    }

    std::erase_if(m_savedStations,
                  [&key](const RadioStation& savedStation) { return stationKey(savedStation) == key; });
    m_savedKeys.erase(key);
    storeStations();
    update.stations = m_savedStations;
}

void RadioStationStoreState::reorderStations(const RadioStationList& stations)
{
    std::set<QString> keys;
    RadioStationList reordered;
    reordered.reserve(m_savedStations.size());
    for(const RadioStation& station : stations) {
        const QString key = stationKey(station);
        if(key.isEmpty() || !keys.emplace(key).second) {
            return;
        }
        const auto saved = std::ranges::find_if(
            m_savedStations, [&key](const RadioStation& candidate) { return stationKey(candidate) == key; });
        if(saved != m_savedStations.end()) {
            reordered.push_back(*saved);
        }
    }
    // Keep stations added since the UI captured its order, and use current playback statistics.
    for(const RadioStation& station : m_savedStations) {
        if(!keys.contains(stationKey(station))) {
            reordered.push_back(station);
        }
    }
    m_savedStations = std::move(reordered);
    storeStations();
    update.stations      = m_savedStations;
    update.stationChange = SavedStationChange::Order;
}

SavedStationImportResult RadioStationStoreState::importStations(const RadioStationList& stations,
                                                                SavedStationImportMode mode)
{
    SavedStationImportResult result;

    if(mode == SavedStationImportMode::Replace) {
        m_savedStations.clear();
        m_savedKeys.clear();
    }

    for(const RadioStation& station : stations) {
        const QString key = stationKey(station);
        if(key.isEmpty() || m_savedKeys.contains(key)) {
            ++result.skipped;
            continue;
        }

        m_savedStations.emplace_back(station);
        m_savedKeys.emplace(key);
        ++result.imported;
    }

    if(result.imported <= 0 && mode != SavedStationImportMode::Replace) {
        return result;
    }

    storeStations();
    update.stations = m_savedStations;
    return result;
}

void RadioStationStoreState::recordPlayed(const RadioStation& station, qint64 playedAt)
{
    const QString key = stationKey(station);
    if(key.isEmpty()) {
        return;
    }

    RadioStation updatedStation = station;

    for(RadioStation& savedStation : m_savedStations) {
        if(stationKey(savedStation) == key) {
            ++savedStation.playCount;
            savedStation.lastPlayed = playedAt;
            updatedStation          = savedStation;
            if(!m_database.updateStationStats(key, savedStation)) {
                update.error = u"Could not save radio station statistics"_s;
            }
            update.stations = m_savedStations;
            break;
        }
    }

    update.played = updatedStation;
}

void RadioStationStoreState::saveSearch(const QString& name, const RadioSearchRequest& request)
{
    const QString uniqueName = uniqueSavedSearchName(name, m_savedSearches);
    if(uniqueName.isEmpty() || isDefaultSearchRequest(request)) {
        return;
    }

    for(RadioSavedSearch& search : m_savedSearches) {
        if(sameSavedSearchRequest(search.request, request)) {
            const QString updatedName = uniqueSavedSearchName(name, m_savedSearches, search.id);
            if(updatedName.isEmpty()) {
                return;
            }
            search.name = updatedName;
            storeSearches();
            update.searches = m_savedSearches;
            return;
        }
    }

    RadioSavedSearch search;
    search.id             = QUuid::createUuid().toString(QUuid::WithoutBraces);
    search.name           = uniqueName;
    search.request        = request;
    search.request.offset = 0;
    search.request.limit  = 0;

    m_savedSearches.emplace_back(std::move(search));
    storeSearches();
    update.searches = m_savedSearches;
}

void RadioStationStoreState::renameSearch(const QString& id, const QString& name)
{
    const QString uniqueName = uniqueSavedSearchName(name, m_savedSearches, id);
    if(id.isEmpty() || uniqueName.isEmpty()) {
        return;
    }

    for(RadioSavedSearch& search : m_savedSearches) {
        if(search.id == id) {
            search.name = uniqueName;
            storeSearches();
            update.searches = m_savedSearches;
            return;
        }
    }
}

void RadioStationStoreState::removeSearch(const QString& id)
{
    if(id.isEmpty()) {
        return;
    }

    const auto previousSize = m_savedSearches.size();
    std::erase_if(m_savedSearches, [&id](const RadioSavedSearch& search) { return search.id == id; });
    if(m_savedSearches.size() == previousSize) {
        return;
    }

    storeSearches();
    update.searches = m_savedSearches;
}

bool RadioStationStoreState::ensureLoaded(const DbConnectionProvider& provider)
{
    if(!provider.db().isOpen()) {
        update.error = u"Could not access the radio station database"_s;
        return false;
    }
    if(loaded) {
        return true;
    }
    m_database.initialise(provider);
    if(!m_database.initialiseDatabase()) {
        update.error = u"Could not initialise the radio station database"_s;
        return false;
    }
    auto stationResult = m_database.savedStations();
    auto searchResult  = m_database.savedSearches();
    if(!stationResult || !searchResult) {
        const auto& error = stationResult ? searchResult.error() : stationResult.error();
        update.error      = error.text();
        return false;
    }
    m_savedStations.clear();
    m_savedSearches.clear();
    m_savedKeys.clear();

    RadioStationList stations = std::move(*stationResult);
    m_savedStations.reserve(stations.size());

    for(RadioStation& station : stations) {
        const QString key = stationKey(station);
        if(key.isEmpty() || m_savedKeys.contains(key)) {
            continue;
        }

        m_savedKeys.emplace(key);
        m_savedStations.emplace_back(std::move(station));
    }

    RadioSavedSearchList searches = std::move(*searchResult);
    m_savedSearches.reserve(searches.size());

    std::set<QString> searchIds;
    for(RadioSavedSearch& search : searches) {
        if(search.id.isEmpty()) {
            search.id = UId::create().toString(QUuid::WithoutBraces);
        }
        if(search.name.trimmed().isEmpty() || searchIds.contains(search.id) || isDefaultSearchRequest(search.request)) {
            continue;
        }

        searchIds.emplace(search.id);
        m_savedSearches.emplace_back(std::move(search));
    }
    loaded          = true;
    update.stations = m_savedStations;
    update.searches = m_savedSearches;
    return true;
}

void RadioStationStoreState::storeStations()
{
    if(!m_database.replaceSavedStations(stationEntries(m_savedStations))) {
        update.error = u"Could not save radio stations"_s;
    }
}

void RadioStationStoreState::storeSearches()
{
    if(!m_database.replaceSavedSearches(m_savedSearches)) {
        update.error = u"Could not save radio searches"_s;
    }
}

RadioStationStore::RadioStationStore(DbConnectionPoolPtr dbPool, QObject* parent)
    : QObject{parent}
    , m_executor{std::move(dbPool)}
    , m_state{std::make_shared<RadioStationStoreState>()}
    , m_ready{false}
{
    dispatch([](RadioStationStoreState&) { });
}

RadioStationStore::~RadioStationStore()
{
    // Finish SQL and the synchronous delivery bridges while this QObject is still alive.
    m_executor.shutdown();
}

bool RadioStationStore::isReady() const
{
    return m_ready;
}

RadioStationList RadioStationStore::savedStations() const
{
    return m_savedStations;
}

RadioSavedSearchList RadioStationStore::savedSearches() const
{
    return m_savedSearches;
}

bool RadioStationStore::isSaved(const RadioStation& station) const
{
    return m_savedKeys.contains(stationKey(station));
}

std::optional<RadioSavedSearch> RadioStationStore::savedSearchForRequest(const RadioSearchRequest& request) const
{
    for(const RadioSavedSearch& search : m_savedSearches) {
        if(sameSavedSearchRequest(search.request, request)) {
            return search;
        }
    }
    return {};
}

void RadioStationStore::saveStation(const RadioStation& station)
{
    dispatch([station](RadioStationStoreState& state) { state.saveStation(station); });
}

void RadioStationStore::updateStation(const RadioStation& previousStation, const RadioStation& station)
{
    dispatch(
        [previousStation, station](RadioStationStoreState& state) { state.updateStation(previousStation, station); });
}

void RadioStationStore::removeStation(const RadioStation& station)
{
    dispatch([station](RadioStationStoreState& state) { state.removeStation(station); });
}

void RadioStationStore::reorderStations(const RadioStationList& stations)
{
    dispatch([stations](RadioStationStoreState& state) { state.reorderStations(stations); });
}

QFuture<RadioStationStore::ImportResult> RadioStationStore::importStations(const RadioStationList& stations,
                                                                           SavedStationImportMode mode)
{
    return dispatch([stations, mode](RadioStationStoreState& state) {
        state.update.imported = state.importStations(stations, mode);
    });
}

void RadioStationStore::recordPlayed(const RadioStation& station)
{
    dispatch([station, playedAt = QDateTime::currentMSecsSinceEpoch()](RadioStationStoreState& state) {
        state.recordPlayed(station, playedAt);
    });
}

void RadioStationStore::saveSearch(const QString& name, const RadioSearchRequest& request)
{
    dispatch([name, request](RadioStationStoreState& state) { state.saveSearch(name, request); });
}

void RadioStationStore::renameSearch(const QString& id, const QString& name)
{
    dispatch([id, name](RadioStationStoreState& state) { state.renameSearch(id, name); });
}

void RadioStationStore::removeSearch(const QString& id)
{
    dispatch([id](RadioStationStoreState& state) { state.removeSearch(id); });
}

QFuture<RadioStationStore::ImportResult>
RadioStationStore::dispatch(std::function<void(RadioStationStoreState&)> operation)
{
    auto promise = std::make_shared<QPromise<ImportResult>>();
    promise->start();
    auto future = promise->future();
    m_executor
        .submit([state = m_state, operation = std::move(operation)](const DbConnectionProvider& provider) {
            state->update = {};
            if(!state->ensureLoaded(provider)) {
                return std::move(state->update);
            }
            auto initial  = std::move(state->update);
            state->update = {};
            operation(*state);
            if(!state->update.error.isEmpty()) {
                // Keep the last committed frontend snapshot and reload before accepting another edit.
                // The failed transaction may have left the worker's proposed state ahead of the database.
                initial.error = std::move(state->update.error);
                state->update = std::move(initial);
                state->loaded = false;
            }
            else {
                if(!state->update.stations) {
                    state->update.stations = std::move(initial.stations);
                }
                if(!state->update.searches) {
                    state->update.searches = std::move(initial.searches);
                }
            }
            return std::move(state->update);
        })
        .onFailed([] {
            RadioStationStoreState::Update update;
            update.error = u"Could not access the radio station database"_s;
            return update;
        })
        .then(QtFuture::Launch::Sync, [this, promise](RadioStationStoreState::Update update) {
            // Always queue delivery, including when a future finished before its continuation was attached.
            // This preserves snapshot order and keeps all frontend access on the owning thread.
            QMetaObject::invokeMethod(
                this,
                [this, promise, update = std::move(update)]() mutable {
                    if(update.stations) {
                        std::set<QString> keys;
                        for(const auto& station : *update.stations) {
                            keys.emplace(stationKey(station));
                        }
                        if(keys != m_savedKeys) {
                            update.stationChange = SavedStationChange::Contents;
                        }
                        m_savedKeys     = std::move(keys);
                        m_savedStations = std::move(*update.stations);
                        m_ready         = true;
                    }
                    if(update.searches) {
                        m_savedSearches = std::move(*update.searches);
                    }
                    if(update.stations) {
                        Q_EMIT savedStationsChanged(m_savedStations, update.stationChange);
                    }
                    if(update.searches) {
                        Q_EMIT savedSearchesChanged(m_savedSearches);
                    }
                    if(update.played) {
                        Q_EMIT stationStatsChanged(*update.played);
                    }
                    if(update.error.isEmpty()) {
                        promise->addResult(update.imported);
                    }
                    else {
                        qWarning() << "Radio Browser:" << update.error;
                        promise->addResult(std::unexpected{std::move(update.error)});
                    }
                    promise->finish();
                },
                Qt::QueuedConnection);
        });
    return future;
}
} // namespace Fooyin::RadioBrowser
