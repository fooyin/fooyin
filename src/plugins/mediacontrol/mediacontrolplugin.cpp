/*
 * Fooyin
 * Copyright © 2025, Carter Li <zhangsongcui@live.cn>
 * Copyright © 2025, Luke Taylor <luket@pm.me>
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

#define NOMINMAX
#include "mediacontrolplugin.h"

#include <core/player/playercontroller.h>
#include <core/track.h>
#include <gui/windowcontroller.h>

#include <QBuffer>
#include <QLoggingCategory>
#include <QMainWindow>
#include <QPixmap>

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>

#include <algorithm>
#include <chrono>

using namespace winrt::Windows::Media;
using namespace winrt::Windows::Storage;
using namespace winrt::Windows::Storage::Streams;

Q_LOGGING_CATEGORY(MEDIA_CONTROL, "fy.mediacontrol")

namespace {
winrt::Windows::Foundation::IAsyncAction setThumbnailAsync(QByteArray ba,
                                                           SystemMediaTransportControlsDisplayUpdater updater)
{
    co_await winrt::resume_background(); // ensure we’re on a background thread

    InMemoryRandomAccessStream stream;
    DataWriter writer{stream.GetOutputStreamAt(0)};

    writer.WriteBytes({reinterpret_cast<uint8_t*>(ba.data()), static_cast<uint32_t>(ba.size())});
    co_await writer.StoreAsync();

    updater.Thumbnail(RandomAccessStreamReference::CreateFromStream(stream));
    updater.Update();
}

winrt::Windows::Foundation::TimeSpan timeSpanFromMs(uint64_t ms)
{
    return std::chrono::duration_cast<winrt::Windows::Foundation::TimeSpan>(std::chrono::milliseconds{ms});
}
} // namespace

namespace Fooyin::MediaControl {
MediaControlPlugin::MediaControlPlugin()
    : m_playerController{nullptr}
    , m_windowController{nullptr}
    , m_settings{nullptr}
    , m_coverProvider{nullptr}
    , m_smtc{nullptr}
{ }

MediaControlPlugin::~MediaControlPlugin()
{
    destroySmtc();
}

void MediaControlPlugin::initialise(const CorePluginContext& context)
{
    m_playerController = context.playerController;
    m_audioLoader      = context.audioLoader;
    m_settings         = context.settingsManager;

    QObject::connect(m_playerController, &PlayerController::playlistTrackUpdated, this,
                     &MediaControlPlugin::trackChanged);
    QObject::connect(m_playerController, &PlayerController::playStateChanged, this,
                     &MediaControlPlugin::playStateChanged);
    QObject::connect(m_playerController, &PlayerController::positionChangedSeconds, this,
                     &MediaControlPlugin::updateTimeline);
    QObject::connect(m_playerController, &PlayerController::positionMoved, this, &MediaControlPlugin::updateTimeline);
    QObject::connect(m_playerController, &PlayerController::currentTrackSeekableChanged, this,
                     &MediaControlPlugin::updateTimeline);
}

void MediaControlPlugin::initialise(const GuiPluginContext& context)
{
    m_coverProvider = new CoverProvider(context.coverRepository, this);
    m_coverProvider->setUsePlaceholder(false);

    m_windowController = context.windowController;
}

void MediaControlPlugin::shutdown()
{
    destroySmtc();
}

bool MediaControlPlugin::ensureSmtc()
{
    if(m_smtc) {
        try {
            if(m_smtc.IsEnabled()) {
                return true;
            }
        }
        catch(const winrt::hresult_error& ex) {
            qCDebug(MEDIA_CONTROL) << "SMTC is no longer valid:" << ex.code().value;
        }
        destroySmtc();
    }

    if(!m_windowController || !m_windowController->mainWindow()) {
        return false;
    }

    try {
        HWND hWnd = reinterpret_cast<HWND>(m_windowController->mainWindow()->winId());

        // Check if window is valid
        if(!::IsWindow(hWnd)) {
            return false;
        }

        auto interop
            = winrt::get_activation_factory<SystemMediaTransportControls, ISystemMediaTransportControlsInterop>();
        winrt::check_hresult(
            interop->GetForWindow(hWnd, winrt::guid_of<ISystemMediaTransportControls>(), winrt::put_abi(m_smtc)));

        m_smtc.IsPlayEnabled(true);
        m_smtc.IsPauseEnabled(true);
        m_smtc.IsNextEnabled(true);
        m_smtc.IsPreviousEnabled(true);
        m_smtc.IsStopEnabled(true);
        m_smtc.IsRewindEnabled(true);

        m_buttonPressedToken = m_smtc.ButtonPressed({this, &MediaControlPlugin::buttonPressed});
        m_positionChangeRequestedToken
            = m_smtc.PlaybackPositionChangeRequested({this, &MediaControlPlugin::playbackPositionChangeRequested});

        qCDebug(MEDIA_CONTROL) << "SMTC initialized successfully";
        return true;
    }
    catch(const winrt::hresult_error& ex) {
        qCWarning(MEDIA_CONTROL) << "Failed to initialize SMTC:" << ex.code().value;
        destroySmtc();
        return false;
    }
}

void MediaControlPlugin::destroySmtc()
{
    if(!m_smtc) {
        return;
    }

    try {
        if(m_buttonPressedToken) {
            m_smtc.ButtonPressed(m_buttonPressedToken);
            m_buttonPressedToken = {};
        }
        if(m_positionChangeRequestedToken) {
            m_smtc.PlaybackPositionChangeRequested(m_positionChangeRequestedToken);
            m_positionChangeRequestedToken = {};
        }
        m_smtc.DisplayUpdater().ClearAll();
        m_smtc = nullptr;
        qCDebug(MEDIA_CONTROL) << "SMTC destroyed successfully";
    }
    catch(...) {
        m_buttonPressedToken           = {};
        m_positionChangeRequestedToken = {};
        m_smtc                         = nullptr;
    }
}

void MediaControlPlugin::trackChanged(const PlaylistTrack& playlistTrack)
{
    if(!playlistTrack.isValid()) {
        return;
    }

    if(!ensureSmtc()) {
        return;
    }

    try {
        m_smtc.IsNextEnabled(m_playerController->hasNextTrack());
        m_smtc.IsPreviousEnabled(m_playerController->hasPreviousTrack());
        updateDisplay();
        updateTimeline();
    }
    catch(const winrt::hresult_error&) {
        destroySmtc();
    }
}

void MediaControlPlugin::playStateChanged()
{
    if(!ensureSmtc()) {
        return;
    }

    try {
        switch(m_playerController->playState()) {
            case Player::PlayState::Playing:
                m_smtc.PlaybackStatus(MediaPlaybackStatus::Playing);
                break;
            case Player::PlayState::Paused:
                m_smtc.PlaybackStatus(MediaPlaybackStatus::Paused);
                break;
            case Player::PlayState::Stopped:
                m_smtc.PlaybackStatus(MediaPlaybackStatus::Stopped);
                break;
        }

        updateTimeline();
    }
    catch(const winrt::hresult_error&) {
        destroySmtc();
    }
}

void MediaControlPlugin::updateDisplay()
{
    if(!ensureSmtc()) {
        return;
    }

    try {
        auto updater             = m_smtc.DisplayUpdater();
        const auto playlistTrack = m_playerController->currentPlaylistTrack();

        if(!playlistTrack.isValid()) {
            updater.ClearAll();
            return;
        }

        const auto& track = playlistTrack.track;

        updater.Type(MediaPlaybackType::Music);
        updater.MusicProperties().Title(track.title().toStdWString());
        updater.MusicProperties().Artist(track.artist().toStdWString());
        updater.MusicProperties().AlbumArtist(track.albumArtist().toStdWString());
        updater.MusicProperties().AlbumTitle(track.album().toStdWString());
        updater.MusicProperties().TrackNumber(track.trackNumber().toInt());

        auto genres = updater.MusicProperties().Genres();
        genres.Clear();
        for(qsizetype index{0}; index < track.genreCount(); ++index) {
            genres.Append(track.genreAt(index).toStdWString());
        }

        m_coverProvider->trackCoverThumbnailAsync(track, ThumbnailSize::Medium, Track::Cover::Front)
            .then([this, updater](const QPixmap& cover) {
                if(!ensureSmtc()) {
                    return;
                }

                if(!cover.isNull()) {
                    QByteArray ba;
                    QBuffer buffer{&ba};
                    buffer.open(QIODevice::WriteOnly);
                    cover.save(&buffer, "PNG");

                    setThumbnailAsync(ba, updater);
                }
                else {
                    updater.Thumbnail(nullptr);
                    updater.Update();
                }
            });
    }
    catch(const winrt::hresult_error&) {
        destroySmtc();
    }
}

void MediaControlPlugin::updateTimeline()
{
    if(!ensureSmtc()) {
        return;
    }

    try {
        const Track track         = m_playerController->currentTrack();
        const uint64_t durationMs = track.isValid() ? track.duration() : 0;
        const bool seekable       = durationMs > 0 && m_playerController->currentTrackSeekable();
        uint64_t positionMs       = track.isValid() ? m_playerController->currentPosition() : 0;
        if(durationMs > 0) {
            positionMs = std::min(positionMs, durationMs);
        }

        const auto start    = timeSpanFromMs(0);
        const auto end      = timeSpanFromMs(durationMs > 0 ? durationMs : positionMs);
        const auto position = timeSpanFromMs(positionMs);

        SystemMediaTransportControlsTimelineProperties timeline;
        timeline.StartTime(start);
        timeline.EndTime(end);
        timeline.Position(position);
        timeline.MinSeekTime(seekable ? start : position);
        timeline.MaxSeekTime(seekable ? end : position);
        m_smtc.UpdateTimelineProperties(timeline);
    }
    catch(const winrt::hresult_error&) {
        destroySmtc();
    }
}

void MediaControlPlugin::buttonPressed(const ISystemMediaTransportControls& /*sender*/,
                                       const SystemMediaTransportControlsButtonPressedEventArgs& args)
{
    switch(args.Button()) {
        case SystemMediaTransportControlsButton::Play:
            QMetaObject::invokeMethod(m_playerController, &PlayerController::play, Qt::QueuedConnection);
            break;
        case SystemMediaTransportControlsButton::Pause:
            QMetaObject::invokeMethod(m_playerController, &PlayerController::pause, Qt::QueuedConnection);
            break;
        case SystemMediaTransportControlsButton::Stop:
            QMetaObject::invokeMethod(m_playerController, &PlayerController::stop, Qt::QueuedConnection);
            break;
        case SystemMediaTransportControlsButton::Next:
            QMetaObject::invokeMethod(m_playerController, &PlayerController::next, Qt::QueuedConnection);
            break;
        case SystemMediaTransportControlsButton::Previous:
            QMetaObject::invokeMethod(m_playerController, &PlayerController::previous, Qt::QueuedConnection);
            break;
        case SystemMediaTransportControlsButton::Rewind:
            QMetaObject::invokeMethod(m_playerController, &PlayerController::setCurrentPosition, Qt::QueuedConnection,
                                      uint64_t{0});
            break;
        default:
            break;
    }
}

void MediaControlPlugin::playbackPositionChangeRequested(const ISystemMediaTransportControls& /*sender*/,
                                                         const PlaybackPositionChangeRequestedEventArgs& args)
{
    const auto requestedMs
        = std::chrono::duration_cast<std::chrono::milliseconds>(args.RequestedPlaybackPosition()).count();
    if(requestedMs < 0) {
        return;
    }

    QMetaObject::invokeMethod(m_playerController, &PlayerController::seek, Qt::QueuedConnection,
                              static_cast<uint64_t>(requestedMs));
}

} // namespace Fooyin::MediaControl

#include "moc_mediacontrolplugin.cpp"
