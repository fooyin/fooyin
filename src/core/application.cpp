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

#include "application.h"

#include "corepaths.h"
#include "database/database.h"
#include "database/settingsdatabase.h"
#include "engine/dsp/dspchainstore.h"
#include "engine/dsp/dspregistry.h"
#include "engine/enginehandler.h"
#include "engine/enginehelpers.h"
#include "engine/input/archiveinput.h"
#include "engine/input/ffmpeg/ffmpegencoder.h"
#include "engine/input/ffmpeg/ffmpeginput.h"
#include "engine/input/taglibparser.h"
#include "internalcoresettings.h"
#include "library/librarymanager.h"
#include "library/sortingregistry.h"
#include "library/unifiedmusiclibrary.h"
#include "playlist/parsers/cueparser.h"
#include "playlist/parsers/m3uparser.h"
#include "playlist/parsers/plsparser.h"
#include "plugins/pluginmanager.h"
#include "version.h"

#include <core/coresettings.h>
#include <core/engine/audiobuffer.h>
#include <core/engine/audioencoderregistry.h>
#include <core/engine/audioloader.h>
#include <core/engine/dsp/dspplugin.h>
#include <core/engine/encoderplugin.h>
#include <core/engine/outputplugin.h>
#include <core/library/librarysourceregistry.h>
#include <core/network/networkaccessmanager.h>
#include <core/network/remoteioservice.h>
#include <core/network/remotetrackregistry.h>
#include <core/player/playbackhistoryservice.h>
#include <core/player/playbacklisteningtracker.h>
#include <core/player/playercontroller.h>
#include <core/playlist/playlisthandler.h>
#include <core/playlist/playlistloader.h>
#include <core/plugins/coreplugin.h>
#include <core/plugins/librarysourceplugin.h>
#include <core/scripting/scriptcontextservice.h>
#include <core/scripting/scriptregistry.h>
#include <utils/fileutils.h>
#include <utils/settings/settingsmanager.h>
#include <utils/timer.h>

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QProcess>
#include <QSaveFile>
#include <QTimerEvent>

Q_LOGGING_CATEGORY(APP, "fy.app")

using namespace std::chrono_literals;
using namespace Qt::StringLiterals;

#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
constexpr auto PlaylistSaveInterval      = 30s;
constexpr auto PlaybackQueueSaveInterval = 1s;
constexpr auto SettingsSaveInterval      = 5min;
#else
constexpr auto PlaylistSaveInterval      = 30000;
constexpr auto PlaybackQueueSaveInterval = 1000;
constexpr auto SettingsSaveInterval      = 300000;
#endif

namespace {
void registerTypes()
{
    qRegisterMetaType<Fooyin::Track>("Track");
    qRegisterMetaType<Fooyin::TrackList>("TrackList");
    qRegisterMetaType<Fooyin::TrackIds>("TrackIds");
    qRegisterMetaType<Fooyin::ScanProgress>("ScanProgress");
    qRegisterMetaType<Fooyin::AudioBuffer>("AudioBuffer");
    qRegisterMetaType<Fooyin::OutputCreator>("OutputCreator");
    qRegisterMetaType<Fooyin::LibraryInfo>("LibraryInfo");
    qRegisterMetaType<Fooyin::LibraryInfoMap>("LibraryInfoMap");
    qRegisterMetaType<Fooyin::Engine::PlaybackItem>("Fooyin::Engine::PlaybackItemRef");
    qRegisterMetaType<Fooyin::Engine::TrackCommitContext>("Fooyin::Engine::TrackCommitContext");
    qRegisterMetaType<Fooyin::Player::TrackChangeRequest>("Fooyin::Player::TrackChangeRequest");
    qRegisterMetaType<Fooyin::Player::UpcomingTrack>("Fooyin::Player::UpcomingTrack");
}
} // namespace

namespace Fooyin {
Application::Application(QObject* parent)
    : QObject{parent}
    , m_settings{new SettingsManager(Core::settingsPath(), this)}
    , m_database{new Database(this)}
    , m_coreSettings{m_settings, m_database->connectionPool()}
    , m_audioEncoderRegistry{std::make_unique<AudioEncoderRegistry>()}
    , m_dspRegistry{std::make_unique<DspRegistry>()}
    , m_dspChainStore{std::make_unique<DspChainStore>(m_settings, m_dspRegistry.get())}
    , m_networkManager{std::make_shared<NetworkAccessManager>(m_settings)}
    , m_remoteIo{std::make_shared<RemoteIoService>(m_networkManager, m_settings)}
    , m_libraryManager{new LibraryManager(m_database->connectionPool(), m_settings, this)}
    , m_audioLoader{std::make_shared<AudioLoader>(m_remoteIo, m_libraryManager->sourceRegistry())}
    , m_playlistLoader{std::make_shared<PlaylistLoader>()}
    , m_library{new UnifiedMusicLibrary(m_libraryManager, m_database->connectionPool(), m_playlistLoader, m_audioLoader,
                                        m_remoteIo, m_settings, this)}
    , m_playlistHandler{new PlaylistHandler(m_database->connectionPool(), m_audioLoader, m_library, m_settings, this)}
    , m_playerController{new PlayerController(m_settings, m_playlistHandler, this)}
    , m_scriptContext{new ScriptContextService(m_playerController, m_playlistHandler, this)}
    , m_playbackHistoryService{std::make_unique<PlaybackHistoryService>(m_playerController,
                                                                        m_database->connectionPool())}
    , m_playbackQueueStore{m_database->connectionPool(), m_library, m_playlistHandler}
    , m_engine{std::make_unique<EngineHandler>(m_audioLoader, m_playerController, m_settings, m_dspRegistry.get())}
    , m_sortingRegistry{new SortingRegistry(m_settings, this)}
    , m_pluginManager{std::make_unique<PluginManager>(m_settings)}
    , m_corePluginContext{m_engine.get(),
                          m_playerController,
                          m_libraryManager,
                          m_library,
                          m_playlistHandler,
                          m_settings,
                          m_audioLoader,
                          m_playlistLoader,
                          m_sortingRegistry,
                          m_networkManager,
                          m_database->connectionPool(),
                          m_scriptContext}
    , m_playbackQueueReady{false}
    , m_playbackQueueChanged{false}
    , m_shuttingDown{false}
{
    m_translations.initialiseTranslations(m_settings->value<Settings::Core::Language>());
    loadDatabaseSettings();

    m_playbackHistoryService->setTrackingMode(m_settings->value<Settings::Core::ListeningHistoryMode>());
    m_settings->subscribe<Settings::Core::ListeningHistoryMode>(m_playbackHistoryService.get(),
                                                                &PlaybackHistoryService::setTrackingMode);

    QObject::connect(m_playlistHandler, &PlaylistHandler::playlistAdded, this, &Application::startSaveTimer);
    QObject::connect(m_playlistHandler, &PlaylistHandler::playlistRemoved, this, &Application::startSaveTimer);
    QObject::connect(m_playlistHandler, &PlaylistHandler::tracksAdded, this, &Application::startSaveTimer);
    QObject::connect(m_playlistHandler, &PlaylistHandler::tracksPatched, this, &Application::startSaveTimer);
    QObject::connect(m_playlistHandler, &PlaylistHandler::tracksChanged, this, &Application::startSaveTimer);
    QObject::connect(m_playlistHandler, &PlaylistHandler::tracksUpdated, this, &Application::startSaveTimer);
    QObject::connect(m_playlistHandler, &PlaylistHandler::tracksRemoved, this, &Application::startSaveTimer);
    QObject::connect(m_playlistHandler, &PlaylistHandler::playlistsPopulated, this, &Application::restorePlaybackQueue,
                     Qt::SingleShotConnection);
    QObject::connect(m_playerController, &PlayerController::tracksQueued, this,
                     &Application::startPlaybackQueueSaveTimer);
    QObject::connect(m_playerController, &PlayerController::tracksDequeued, this,
                     &Application::startPlaybackQueueSaveTimer);
    QObject::connect(m_playerController, &PlayerController::trackIndexesDequeued, this,
                     &Application::startPlaybackQueueSaveTimer);
    QObject::connect(m_playerController, &PlayerController::trackQueueChanged, this,
                     &Application::startPlaybackQueueSaveTimer);
    QObject::connect(m_playerController, &PlayerController::playbackQueuePositionChanged, this,
                     &Application::startPlaybackQueueSaveTimer);

    QObject::connect(m_library, &MusicLibrary::tracksMetadataChanged, this,
                     [this](const TrackList& tracks) { tracksWereUpdated(tracks); });
    QObject::connect(m_library, &MusicLibrary::tracksUpdated, this,
                     [this](const TrackList& tracks) { tracksWereUpdated(tracks); });

    const auto* listening = m_playerController->listeningTracker();
    const auto nowPlaying
        = [this](const ListeningSession& session, uint64_t positionMs, LibrarySource::NowPlayingEvent event) {
              if(const auto item = m_libraryManager->sourceRegistry()->item(session.track)) {
                  item->source->nowPlaying(item->id, positionMs, event);
              }
          };
    const auto reportPosition = [this, listening, nowPlaying](uint64_t positionMs) {
        if(m_playerController->playState() != Player::PlayState::Playing) {
            return;
        }
        if(const auto session = listening->currentSession();
           session && session->itemId == m_playerController->currentPlaybackItemId()) {
            nowPlaying(*session, positionMs, LibrarySource::NowPlayingEvent::PositionChanged);
        }
    };

    QObject::connect(listening, &PlaybackListeningTracker::sessionStarted, this,
                     [this, nowPlaying](const ListeningSession& session) {
                         nowPlaying(session, m_playerController->currentPosition(),
                                    LibrarySource::NowPlayingEvent::Started);
                     });
    QObject::connect(m_engine.get(), &EngineHandler::seekApplied, this, reportPosition);
    QObject::connect(m_playerController, &PlayerController::playStateChanged, this,
                     [this, reportPosition](Player::PlayState state, Player::PlayState previous) {
                         if(state == Player::PlayState::Playing && previous == Player::PlayState::Paused) {
                             reportPosition(m_playerController->currentPosition());
                         }
                     });
    QObject::connect(m_playerController, &PlayerController::trackPlayed, this, [this, listening](const Track& track) {
        if(const auto session = listening->currentSession(); session && session->track.filepath() == track.filepath()) {
            if(const auto item = m_libraryManager->sourceRegistry()->item(session->track)) {
                item->source->scrobble(item->id, session->startedAt);
            }
        }
    });
    QObject::connect(m_playerController, &PlayerController::trackPlayed, m_library,
                     &UnifiedMusicLibrary::trackWasPlayed);
    QObject::connect(m_playerController, &PlayerController::currentTrackChanged, m_library,
                     &UnifiedMusicLibrary::setActivePlaybackTrack);
    QObject::connect(m_playerController, &PlayerController::playStateChanged, m_library,
                     [this](Player::PlayState state) {
                         if(state == Player::PlayState::Stopped) {
                             m_library->flushPendingWrites();
                         }
                     });

    const auto publishLibraries = [this]() {
        m_scriptContext->publishLibraries(m_libraryManager->allLibraries());
    };
    publishLibraries();
    QObject::connect(m_libraryManager, &LibraryManager::librariesChanged, this, publishLibraries);

    QObject::connect(m_libraryManager, &LibraryManager::libraryAboutToBeRemoved, m_playlistHandler,
                     &PlaylistHandler::savePlaylists);
    QObject::connect(m_engine.get(), &EngineHandler::trackChanged, this, [this](const Track& track) {
        // Decoder metadata can arrive before the new playback item is committed
        if(track.isRemote() && track.id() >= 0 && track.fileSize() > 0) {
            m_library->updateTrackMetadata({track});
        }

        const auto currentTrack = m_playerController->currentPlaylistTrack();
        if(!sameTrackIdentity(track, currentTrack.track)) {
            return;
        }

        m_playerController->updateCurrentTrack(track);
    });
    QObject::connect(m_engine.get(), &EngineController::trackStatusContextChanged, this,
                     [this](const Engine::TrackStatusContext& context) {
                         if(context.status == Engine::TrackStatus::Invalid) {
                             m_playbackHistoryService->playbackError();
                             m_playerController->pause();
                         }
                     });
}

Application::~Application() = default;

void Application::startup()
{
    initialise();
}

void Application::completeStartup()
{
    Q_ASSERT(ScriptRegistry::instance().isFinalised());
    QObject::connect(
        m_library, &MusicLibrary::tracksLoaded, this,
        [timer = Timer{}]() { qCInfo(APP) << "Library loaded in" << timer.elapsedFormatted(); },
        Qt::SingleShotConnection);
    m_library->loadAllTracks();
}

void Application::shutdown()
{
    m_shuttingDown = true;
    RemoteTrackRegistry::instance().cancelOperations();
    m_libraryManager->sourceRegistry()->cancelOperations();
    m_library->shutdownSources();
    m_libraryManager->finishPendingUpdates();
    m_playlistHandler->finishPendingUpdates();
    m_playbackHistoryService->shutdown();
    m_playbackQueueSaveTimer.stop();
    saveDatabaseSettings();

    if(m_settings->fileValue(Settings::Core::Internal::AutoExportPlaylists).toBool()) {
        exportAllPlaylists(true);
    }

    if(m_playbackQueueChanged) {
        m_playbackQueueStore.save(m_playerController->playbackQueue());
    }
    m_playbackQueueStore.shutdown();

    m_playlistHandler->savePlaylists();
    m_scriptContext->shutdown();
    ScriptRegistry::instance().shutdown();
    m_engine->shutdown();
    m_library->finishDatabaseWork();
    RemoteTrackRegistry::instance().shutdown();
    m_libraryManager->sourceRegistry()->shutdown();
    m_pluginManager->unloadPlugins();
    m_audioLoader->saveState();
    m_settings->storeSettings();
    m_database->executor().shutdown();
}

void Application::quit()
{
    QMetaObject::invokeMethod(QCoreApplication::instance(), []() { QCoreApplication::quit(); }, Qt::QueuedConnection);
}

void Application::restart()
{
    QMetaObject::invokeMethod(
        QCoreApplication::instance(),
        []() {
            const QString appPath = QCoreApplication::applicationFilePath();
            QCoreApplication::quit();
            QProcess::startDetached(appPath, {u"--skip-single"_s});
        },
        Qt::QueuedConnection);
}

bool Application::exportPlaylist(const Playlist& playlist, const QString& filepath, const QString& extension) const
{
    auto* parser = m_playlistLoader->parserForExtension(extension);
    if(!parser) {
        qCInfo(APP) << "Could not save playlist: No parser found for" << extension;
        return false;
    }

    QSaveFile file{filepath};
    if(!file.open(QIODevice::WriteOnly)) {
        qCWarning(APP) << "Could not open playlist file" << filepath << "for writing:" << file.errorString();
        return false;
    }

    const QDir playlistDir{QFileInfo{file}.absolutePath()};
    const auto pathType = static_cast<PlaylistParser::PathType>(
        m_settings->fileValue(Settings::Core::Internal::PlaylistSavePathType, 0).toInt());
    const bool writeMetadata = m_settings->fileValue(Settings::Core::Internal::PlaylistSaveMetadata, false).toBool();

    parser->savePlaylist(&file, extension, playlist.tracks(), playlistDir, pathType, writeMetadata);
    if(!file.commit()) {
        qCWarning(APP) << "Could not save playlist file" << filepath << ":" << file.errorString();
        return false;
    }
    return true;
}

bool Application::refreshLibraryFolder(const QString& folder)
{
    const auto library = m_library->libraryForPath(folder);
    if(!library) {
        return false;
    }

    m_library->refreshDirectory(*library, folder);
    return true;
}

const CorePluginContext& Application::corePluginContext() const
{
    return m_corePluginContext;
}

Database* Application::database() const
{
    return m_database;
}

DbConnectionPoolPtr Application::databasePool() const
{
    return m_database->connectionPool();
}

PluginManager* Application::pluginManager() const
{
    return m_pluginManager.get();
}

PlayerController* Application::playerController() const
{
    return m_playerController;
}

ScriptContextService* Application::scriptContextService() const
{
    return m_scriptContext;
}

PlaybackHistoryService* Application::playbackHistoryService() const
{
    return m_playbackHistoryService.get();
}

LibraryManager* Application::libraryManager() const
{
    return m_libraryManager;
}

MusicLibrary* Application::library() const
{
    return m_library;
}

PendingTrackCoverProvider* Application::pendingTrackCoverProvider() const
{
    return m_library->pendingTrackCoverProvider();
}

PlaylistHandler* Application::playlistHandler() const
{
    return m_playlistHandler;
}

bool Application::isPlaybackQueueReady() const
{
    return m_playbackQueueReady;
}

SettingsManager* Application::settingsManager() const
{
    return m_settings;
}

EngineController* Application::engine() const
{
    return m_engine.get();
}

std::shared_ptr<PlaylistLoader> Application::playlistLoader() const
{
    return m_playlistLoader;
}

std::shared_ptr<AudioLoader> Application::audioLoader() const
{
    return m_audioLoader;
}

AudioEncoderRegistry* Application::audioEncoderRegistry() const
{
    return m_audioEncoderRegistry.get();
}

std::shared_ptr<NetworkAccessManager> Application::networkManager() const
{
    return m_networkManager;
}

std::shared_ptr<RemoteIoService> Application::remoteIoService() const
{
    return m_remoteIo;
}

SortingRegistry* Application::sortingRegistry() const
{
    return m_sortingRegistry;
}

DspRegistry* Application::dspRegistry() const
{
    return m_dspRegistry.get();
}

DspChainStore* Application::dspChainStore() const
{
    return m_dspChainStore.get();
}

void Application::timerEvent(QTimerEvent* event)
{
    if(event->timerId() == m_playlistSaveTimer.timerId()) {
        m_playlistSaveTimer.stop();
        if(m_settings->fileValue(Settings::Core::Internal::AutoExportPlaylists).toBool()) {
            exportAllPlaylists(false);
        }
        m_playlistHandler->savePlaylistsAsync();
    }
    else if(event->timerId() == m_playbackQueueSaveTimer.timerId()) {
        m_playbackQueueSaveTimer.stop();
        m_playbackQueueStore.save(m_playerController->playbackQueue());
    }
    else if((event->timerId() == m_settingsSaveTimer.timerId()) && (m_settings->settingsHaveChanged())) {
        m_settings->storeSettings();
    }

    QObject::timerEvent(event);
}

void Application::initialise()
{
    registerTypes();
    registerInputs();
    registerPlaylistParsers();
    setupConnections();
    loadPlugins();

    m_dspChainStore->setEngine(m_engine.get());
    m_audioLoader->restoreState();
    m_settingsSaveTimer.start(SettingsSaveInterval, this);

    m_engine->setup();
}

void Application::registerPlaylistParsers()
{
    m_playlistLoader->addParser(std::make_unique<CueParser>());
    m_playlistLoader->addParser(std::make_unique<M3uParser>());
    m_playlistLoader->addParser(std::make_unique<PlsParser>());
}

void Application::registerInputs()
{
    m_audioEncoderRegistry->addEncoderBackend(
        u"ffmpeg"_s, u"FFmpeg"_s, []() { return std::make_unique<FFmpegEncoder>(); },
        AudioEncoderRegistry::BackendPriority::Fallback);
    m_audioLoader->addReader(
        u"Archive"_s, [this]() { return std::make_unique<GeneralArchiveReader>(m_audioLoader); }, 100, true);
    m_audioLoader->addReader(u"TagLib"_s, []() { return std::make_unique<TagLibReader>(); }, 100);
    m_audioLoader->addDecoder(u"FFmpeg"_s, []() { return std::make_unique<FFmpegDecoder>(); }, 1000);
    m_audioLoader->addReader(u"FFmpeg"_s, []() { return std::make_unique<FFmpegReader>(); }, 1000);
}

void Application::setupConnections()
{
    QObject::connect(m_library, &MusicLibrary::tracksDeleted, this,
                     [this](const TrackList& tracks) { m_playlistHandler->handleTracksDeleted(tracks); });

    QObject::connect(m_engine.get(), &EngineController::trackStatusContextChanged, this,
                     [this](const Engine::TrackStatusContext& context) {
                         if(context.status == Engine::TrackStatus::Invalid) {
                             const Track track = m_playerController->currentTrack();
                             markTrack(track);
                         }
                     });

    QObject::connect(m_playerController, &PlayerController::currentTrackChanged, this,
                     [this](const Track& track) { markTrack(track); });
    QObject::connect(m_playerController, &PlayerController::currentTrackUpdated, m_engine.get(),
                     &EngineHandler::updateCurrentTrackMetadata);

    m_settings->subscribe<Settings::Core::Shutdown>(this, [this]() {
        const auto state = m_engine->engineState();
        if(state != Engine::PlaybackState::Stopped && state != Engine::PlaybackState::Error) {
            QObject::connect(m_engine.get(), &EngineController::finished, this, Application::quit);
            m_playerController->stop();
        }
        else {
            Application::quit();
        }
    });
}

void Application::markTrack(const Track& track) const
{
    if(!track.isValid()) {
        return;
    }

    const auto updateTrack = [this, &track](bool enable) {
        Track markedTrack{track};
        markedTrack.setIsEnabled(enable);
        m_library->updateTrack(markedTrack);
    };

    if(!track.isEnabled() && track.exists()) {
        updateTrack(true);
    }
    else if(track.isEnabled() && m_settings->fileValue(Settings::Core::Internal::MarkUnavailable).toBool()
            && !track.exists()) {
        updateTrack(false);
    }
}

void Application::tracksWereUpdated(const TrackList& tracks) const
{
    m_playerController->updateQueuedTrackMetadata(tracks);

    const Track currentTrack = m_playerController->currentTrack();
    const auto trackIt       = std::ranges::find_if(
        tracks, [&currentTrack](const Track& track) { return sameTrackIdentity(track, currentTrack); });
    if(trackIt != tracks.cend()) {
        const Track& updatedTrack{*trackIt};
        qCDebug(APP) << "Refreshing current track from library update:" << "id=" << updatedTrack.id()
                     << "path=" << updatedTrack.uniqueFilepath() << "playCount=" << updatedTrack.playCount()
                     << "rating=" << updatedTrack.rating();
        m_playerController->updateCurrentTrack(updatedTrack);
    }

    for(const auto& track : tracks) {
        m_scriptContext->publish(ScriptSources::TrackMetadata, track);
    }
}

void Application::loadPlugins()
{
    const QStringList pluginPaths{Core::pluginPaths()};
    qCInfo(APP) << "Plugin search paths:" << pluginPaths.join("; "_L1);
    m_pluginManager->findPlugins(pluginPaths);
    m_pluginManager->loadPlugins();

    m_pluginManager->initialisePlugins<CorePlugin>(
        [this](CorePlugin* plugin) { plugin->initialise(m_corePluginContext); });
    m_pluginManager->initialisePlugins<LibrarySourcePlugin>([this](LibrarySourcePlugin* plugin) {
        plugin->initialiseSources(*m_libraryManager->sourceRegistry(), m_corePluginContext);
    });
    m_pluginManager->initialisePlugins<RemoteTrackProvider>([](RemoteTrackProvider* provider) {
        if(!RemoteTrackRegistry::instance().registerProvider(provider)) {
            qCWarning(APP) << "Invalid or conflicting remote track schemes" << provider->schemes();
        }
    });
    m_pluginManager->initialisePlugins<OutputPlugin>(
        [this](OutputPlugin* plugin) { m_engine->addOutput(plugin->name(), plugin->creator()); });
    m_pluginManager->initialisePlugins<InputPlugin>([this](InputPlugin* plugin) {
        const auto creator = plugin->inputCreator();
        if(creator.decoder) {
            m_audioLoader->addDecoder(plugin->inputName(), creator.decoder, creator.priority);
        }
        if(creator.reader) {
            m_audioLoader->addReader(plugin->inputName(), creator.reader, creator.priority);
        }
        if(creator.archiveReader) {
            m_audioLoader->addArchiveReader(plugin->inputName(), creator.archiveReader, creator.priority);
        }
    });
    m_pluginManager->initialisePlugins<EncoderPlugin>([this](EncoderPlugin* plugin) {
        if(const auto creator = plugin->encoderCreator()) {
            m_audioEncoderRegistry->addEncoderBackend(plugin->encoderName(), plugin->encoderName(), creator);
        }
    });
    m_pluginManager->initialisePlugins<DspPlugin>([this](DspPlugin* plugin) {
        const auto dsps = plugin->dspCreators();
        for(const auto& creator : dsps) {
            if(creator.id.isEmpty() || creator.name.isEmpty() || !creator.factory) {
                continue;
            }

            m_dspRegistry->registerDsp(creator);
        }
    });
}

void Application::startSaveTimer()
{
    m_playlistSaveTimer.start(PlaylistSaveInterval, this);
}

void Application::startPlaybackQueueSaveTimer()
{
    m_playbackQueueChanged = true;
    if(!m_playbackQueueReady || m_shuttingDown) {
        return;
    }
    m_playbackQueueSaveTimer.start(PlaybackQueueSaveInterval, this);
}

void Application::restorePlaybackQueue()
{
    if(m_shuttingDown) {
        return;
    }

    if(m_settings->value<Settings::Core::ClearPlaybackQueueOnStartup>()) {
        if(!m_playbackQueueChanged) {
            m_playbackQueueStore.save(PlaybackQueue{});
        }
        finishPlaybackQueueRestore();
        return;
    }

    m_playbackQueueStore.load().then(this, [this](const PlaybackQueueStore::LoadResult& result) {
        if(m_shuttingDown) {
            return;
        }
        if(!result) {
            qCWarning(APP) << "Unable to restore playback queue:" << result.error();
        }
        else if(!m_playbackQueueChanged) {
            m_playerController->restorePlaybackQueue(m_playbackQueueStore.resolve(*result));
        }
        finishPlaybackQueueRestore();
    });
}

void Application::finishPlaybackQueueRestore()
{
    if(m_shuttingDown || m_playbackQueueReady) {
        return;
    }

    m_playbackQueueReady = true;
    if(m_playbackQueueChanged) {
        startPlaybackQueueSaveTimer();
    }
    Q_EMIT playbackQueueReady();
}

void Application::exportAllPlaylists(bool shutdown)
{
    using namespace Settings::Core::Internal;

    const auto ext = m_settings->fileValue(AutoExportPlaylistsType).toString();

    if(!m_playlistLoader->parserForExtension(ext)) {
        return;
    }

    const QString path = m_settings->fileValue(AutoExportPlaylistsPath, Core::playlistsPath()).toString();
    const QDir playlistPath{path};

    enum ExportType : uint8_t
    {
        Save,
        SaveAndDeleteEmpty,
        ForceDelete
    };

    auto saveOrDeletePlaylist = [&](Playlist* playlist, ExportType exportType) {
        const QString playlistFilepath = playlistPath.absoluteFilePath(playlist->name() + u'.' + ext);
        playlistPath.mkpath(path);

        const bool emptyPlaylist = playlist->trackCount() == 0;
        if(exportType == ForceDelete || (exportType == SaveAndDeleteEmpty && emptyPlaylist)) {
            if(QFile::exists(playlistFilepath) && !Utils::File::moveToTrash(playlistFilepath)) {
                qCInfo(APP) << "Could not remove" << (emptyPlaylist ? "empty" : "") << "playlist:" << playlistFilepath;
            }
            return;
        }

        exportPlaylist(*playlist, playlistFilepath, ext);
    };

    auto playlists       = m_playlistHandler->playlists();
    const auto canDelete = shutdown && m_settings->fileValue(AutoExportPlaylistsRemove, true).toBool();

    for(const auto& playlist : playlists) {
        if(playlist->tracksModified() || (canDelete && playlist->trackCount() == 0)) {
            saveOrDeletePlaylist(playlist, canDelete ? SaveAndDeleteEmpty : Save);
        }
    }

    const auto saveRemoved = shutdown && m_settings->fileValue(AutoExportPlaylistsSaveRemoved, false).toBool();
    if(canDelete || saveRemoved) {
        for(const auto& playlist : m_playlistHandler->pendingRemovedPlaylists()) {
            saveOrDeletePlaylist(playlist, canDelete ? ForceDelete : Save);
        }
    }
}

void Application::loadDatabaseSettings() const
{
    const QString version = m_database->executor()
                                .submit([](const DbConnectionProvider& provider) {
                                    SettingsDatabase settingsDb;
                                    settingsDb.initialise(provider);
                                    return settingsDb.value(u"Version"_s, {});
                                })
                                .onFailed([] {
                                    qCWarning(APP) << "Unable to load database settings";
                                    return QString{};
                                })
                                .result();
    if(!version.isEmpty()) {
        m_settings->set<Settings::Core::Version>(version);
    }
}

void Application::saveDatabaseSettings() const
{
    m_database->executor()
        .submit([version = QString::fromLatin1(VERSION)](const DbConnectionProvider& provider) {
            SettingsDatabase settingsDb;
            settingsDb.initialise(provider);
            if(!settingsDb.set(u"Version"_s, version)) {
                qCWarning(APP) << "Unable to save database settings";
            }
        })
        .onFailed([] { qCWarning(APP) << "Unable to access the database when saving settings"; });
}
} // namespace Fooyin

#include "moc_application.cpp"
