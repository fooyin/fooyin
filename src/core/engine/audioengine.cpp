/*
 * Fooyin
 * Copyright © 2023, Luke Taylor <luket@pm.me>
 * Copyright © 2025, Gustav Oechler <gustavoechler@gmail.com>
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

#include "audioengine.h"

#include "audioanalysisbus.h"
#include "audiopipeline.h"
#include "audioutils.h"
#include "core/engine/pipeline/audiostream.h"
#include "core/playback/trackplaybacksettings.h"
#include "decodingcontroller.h"
#include "dsp/dspregistry.h"
#include "enginehelpers.h"
#include "internalcoresettings.h"
#include "nexttrackpreparer.h"
#include "output/fadecontroller.h"
#include "output/outputcontroller.h"
#include "output/postprocessor/replaygainprocessor.h"
#include "playbackintentreducer.h"
#include "playbacktransitioncoordinator.h"
#include "seekplanner.h"
#include "trackloadplanner.h"
#include "visualisationbackend.h"

#include <core/coresettings.h>
#include <core/engine/audioloader.h>
#include <core/library/libraryutils.h>
#include <core/playlist/playlist.h>
#include <utils/enum.h>
#include <utils/settings/settingsmanager.h>
#include <utils/timeconstants.h>

#include <QCoreApplication>
#include <QEvent>
#include <QLoggingCategory>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <array>
#include <atomic>
#include <limits>
#include <string_view>
#include <utility>

Q_LOGGING_CATEGORY(ENGINE, "fy.engine")

using namespace Qt::StringLiterals;

constexpr auto BasePrefillDecodeFrames      = 4096;
constexpr auto MaxPrefillDecodeFrames       = 262144;
constexpr auto PrefillChunkDurationMs       = 10;
constexpr auto PositionSyncTimerCoalesceKey = 0;
constexpr auto GaplessPrepareLeadMs         = 300;
constexpr auto MaxCrossfadePrefillMs        = 1000;
constexpr auto GaplessHandoffPrefillMs      = 250;
constexpr auto GaplessBoundaryWatchdogMinMs = 250;
constexpr auto GaplessBoundaryWatchdogMaxMs = 2000;
constexpr auto DecodeHighWatermarkMaxRatio  = 0.99;
constexpr auto DecodeWatermarkMinHeadroomMs = 20;
constexpr auto DecodeWatermarkMinGapMs      = 30;
constexpr auto PrefillSafetyMarginMs        = 100;
constexpr auto AudiblePauseDrainPollMs      = 10;
constexpr auto AudiblePauseWatchdogMinMs    = 250;
constexpr auto AudiblePauseWatchdogMaxMs    = 1500;
constexpr auto AudiblePauseWatchdogMarginMs = 100;
constexpr auto MinLiveBitrateKbps           = 8;
constexpr auto LiveBitrateWindowMs          = 1000;
constexpr auto RemoteDecodedBufferMinMs     = 2000;
constexpr auto RemotePrebufferMinMs         = 500;
constexpr auto RemotePrebufferMaxMs         = 5000;
constexpr auto InputRebufferFloorMs         = 100;
constexpr auto RemoteCrossfadePrefillMaxMs  = 1500;

namespace Fooyin {
namespace {
bool isBoundedSegmentTrack(const Track& track)
{
    return track.isBoundedSegment();
}

bool supportsAutomaticPreparation(const Track& track)
{
    return !track.isStream();
}

void logConfiguredDspChains(const Engine::DspChains& chains)
{
    const auto describeChain = [](const Engine::DspChain& chain) {
        QString description;
        for(const auto& entry : chain) {
            if(!description.isEmpty()) {
                description += u" → ";
            }
            description += entry.name.isEmpty() ? entry.id : entry.name;
            if(!entry.enabled) {
                description += u" (disabled)";
            }
        }
        return description.isEmpty() ? u"(empty)"_s : description;
    };

    qCDebug(ENGINE) << "Configured DSP chains:" << "perTrack=" << describeChain(chains.perTrackChain)
                    << "master=" << describeChain(chains.masterChain);
}

bool outputReinitRequired(const AudioFormat& currentOutput, const AudioFormat& desiredOutput)
{
    if(!currentOutput.isValid() || !desiredOutput.isValid()) {
        return false;
    }

    const auto normalisedCurrent = normaliseChannelLayout(currentOutput);
    const auto normalisedDesired = normaliseChannelLayout(desiredOutput);
    return !Audio::outputFormatsMatch(normalisedCurrent, normalisedDesired);
}

std::pair<double, double> sanitiseWatermarkRatios(double lowRatio, double highRatio)
{
    lowRatio  = std::clamp(lowRatio, 0.05, DecodeHighWatermarkMaxRatio);
    highRatio = std::clamp(highRatio, 0.05, DecodeHighWatermarkMaxRatio);

    if(lowRatio > highRatio) {
        std::swap(lowRatio, highRatio);
    }

    return {lowRatio, highRatio};
}

std::pair<int, int> decodeWatermarksForBufferMs(int bufferLengthMs, double lowRatio, double highRatio)
{
    const int clampedBufferMs = std::max(200, bufferLengthMs);

    const auto [safeLowRatio, safeHighRatio] = sanitiseWatermarkRatios(lowRatio, highRatio);
    const int requestedLowMs                 = std::clamp(
        static_cast<int>(std::lround(static_cast<double>(clampedBufferMs) * safeLowRatio)), 1, clampedBufferMs);
    const int requestedHighMs
        = std::clamp(static_cast<int>(std::lround(static_cast<double>(clampedBufferMs) * safeHighRatio)),
                     requestedLowMs, clampedBufferMs);

    const int minLowMs = std::clamp(100, 1, clampedBufferMs);
    const int maxHighByRatioMs
        = std::max(1, static_cast<int>(std::floor(static_cast<double>(clampedBufferMs) * DecodeHighWatermarkMaxRatio)));
    const int maxHighByHeadroomMs = std::max(1, clampedBufferMs - DecodeWatermarkMinHeadroomMs);
    const int maxHighMs           = std::max(1, std::min({clampedBufferMs, maxHighByRatioMs, maxHighByHeadroomMs}));
    const int highMs              = std::clamp(requestedHighMs, minLowMs, maxHighMs);

    const int lowFloorMs        = std::min(minLowMs, highMs);
    const int effectiveMinGapMs = std::min(DecodeWatermarkMinGapMs, highMs - lowFloorMs);
    const int lowCeilForGapMs   = highMs - effectiveMinGapMs;
    const int lowMs             = std::clamp(requestedLowMs, lowFloorMs, lowCeilForGapMs);

    return {lowMs, highMs};
}

int startupPrefillFromOutputQueueMs(const AudioPipeline::OutputQueueSnapshot& snapshot, const AudioFormat& outputFormat)
{
    if(!snapshot.valid || !outputFormat.isValid() || outputFormat.sampleRate() <= 0) {
        return 0;
    }

    const int outputSampleRate = outputFormat.sampleRate();
    const auto framesToMs      = [outputSampleRate](int frames) {
        const int safeFrames = std::max(0, frames);
        if(safeFrames == 0) {
            return 0;
        }

        const auto scaledMs
            = std::llround((static_cast<long double>(safeFrames) * static_cast<long double>(Time::MsPerSecond))
                           / static_cast<long double>(outputSampleRate));
        return static_cast<int>(std::clamp<long double>(scaledMs, 0.0L, std::numeric_limits<int>::max()));
    };

    const double delaySeconds = std::isfinite(snapshot.state.delay) ? std::max(0.0, snapshot.state.delay) : 0.0;
    const int freeFrames      = std::max(0, snapshot.state.freeFrames);
    const int queuedFrames    = std::max(0, snapshot.state.queuedFrames);
    const int bufferFrames    = std::max(0, snapshot.bufferFrames);

    const int queueDemandFrames = std::max({freeFrames, bufferFrames, queuedFrames});
    const int delayDemandMs
        = std::max(0, static_cast<int>(std::llround(delaySeconds * static_cast<double>(Time::MsPerSecond))));

    return std::max(framesToMs(queueDemandFrames), delayDemandMs);
}

int gaplessBoundaryWatchdogDelayMs(int playbackBufferLengthMs)
{
    const int safeBufferMs = std::max(GaplessBoundaryWatchdogMinMs, playbackBufferLengthMs);
    return std::clamp(safeBufferMs / 2, GaplessBoundaryWatchdogMinMs, GaplessBoundaryWatchdogMaxMs);
}

AudioDecoder::PlaybackHints decoderPlaybackHintsForPlayMode(Playlist::PlayModes playMode)
{
    AudioDecoder::PlaybackHints hints{AudioDecoder::NoHints};

    hints.setFlag(AudioDecoder::PlaybackHint::RepeatTrackEnabled, (playMode & Playlist::PlayMode::RepeatTrack) != 0);

    return hints;
}

size_t prefillFramesPerChunk(int sampleRate)
{
    if(sampleRate <= 0) {
        return BasePrefillDecodeFrames;
    }

    const uint64_t desiredFrames
        = (static_cast<uint64_t>(sampleRate) * static_cast<uint64_t>(PrefillChunkDurationMs)) / Time::MsPerSecond;

    return std::clamp<uint64_t>(desiredFrames, BasePrefillDecodeFrames, MaxPrefillDecodeFrames);
}

uint64_t scaledDelayMs(uint64_t delay, double scale)
{
    const double delayToTrackScale = std::clamp(scale, 0.05, 8.0);

    if(delay == 0) {
        return 0;
    }

    const auto scaledDelay = std::llround(static_cast<long double>(delay) * delayToTrackScale);
    return static_cast<uint64_t>(
        std::clamp<long double>(scaledDelay, 0.0, static_cast<long double>(std::numeric_limits<uint64_t>::max())));
}

bool audiblePauseDrainComplete(const AudioPipeline::OutputQueueSnapshot& snapshot, const AudioFormat& outputFormat)
{
    if(!snapshot.valid) {
        return true;
    }

    const double delaySeconds = std::isfinite(snapshot.state.delay) ? std::max(0.0, snapshot.state.delay) : 0.0;
    const int queuedFrames    = std::max(0, snapshot.state.queuedFrames);
    const int outputRate      = outputFormat.sampleRate();

    if(outputRate <= 0) {
        return queuedFrames == 0
            && delaySeconds
                   <= (static_cast<double>(AudiblePauseWatchdogMarginMs) / static_cast<double>(Time::MsPerSecond));
    }

    const int delayFrames = std::max(0, static_cast<int>(std::llround(delaySeconds * outputRate)));
    const int thresholdFrames
        = std::max(1, static_cast<int>((static_cast<int64_t>(outputRate) * AudiblePauseWatchdogMarginMs)
                                       / static_cast<int64_t>(Time::MsPerSecond)));

    return std::max(queuedFrames, delayFrames) <= thresholdFrames;
}

int audiblePauseWatchdogMs(int playbackBufferLengthMs, const AudioPipeline::OutputQueueSnapshot& snapshot,
                           const AudioFormat& outputFormat)
{
    int initialDelayMs{0};
    if(snapshot.valid) {
        if(std::isfinite(snapshot.state.delay) && snapshot.state.delay > 0.0) {
            initialDelayMs = std::max(
                initialDelayMs,
                static_cast<int>(std::llround(snapshot.state.delay * static_cast<double>(Time::MsPerSecond))));
        }

        if(outputFormat.isValid() && outputFormat.sampleRate() > 0) {
            initialDelayMs = std::max(static_cast<uint64_t>(initialDelayMs),
                                      outputFormat.durationForFrames(std::max(0, snapshot.state.queuedFrames)));
        }
    }

    const int requestedMs = std::max({0, playbackBufferLengthMs, initialDelayMs}) + AudiblePauseWatchdogMarginMs;
    return std::clamp(requestedMs, AudiblePauseWatchdogMinMs, AudiblePauseWatchdogMaxMs);
}

bool samePlaybackItem(const Engine::PlaybackItem& lhs, const Engine::PlaybackItem& rhs)
{
    if(lhs.itemId != 0 && rhs.itemId != 0) {
        return lhs.itemId == rhs.itemId;
    }
    return sameTrackIdentity(lhs.track, rhs.track);
}

bool gaplessFormatsMatch(const AudioFormat& currentMixFormat, const AudioFormat& nextMixFormat)
{
    return currentMixFormat.isValid() && nextMixFormat.isValid()
        && Audio::inputFormatsMatch(currentMixFormat, nextMixFormat);
}

bool isFormatMismatchReadinessReason(const char* readinessReason)
{
    return readinessReason != nullptr && std::string_view{readinessReason} == "format-mismatch";
}

QEvent::Type engineTaskEventType()
{
    static const auto eventType = static_cast<QEvent::Type>(QEvent::registerEventType());
    return eventType;
}

QEvent::Type pipelineWakeEventType()
{
    static const auto eventType = static_cast<QEvent::Type>(QEvent::registerEventType());
    return eventType;
}
} // namespace

using EngineTaskType = EngineTaskQueue::TaskType;

AudioEngine::AudioEngine(std::shared_ptr<AudioLoader> audioLoader, SettingsManager* settings, DspRegistry* dspRegistry,
                         std::shared_ptr<VisualisationBackend> visualisationBackend, QObject* parent)
    : QObject{parent}
    , m_settings{settings}
    , m_dspRegistry{dspRegistry}
    , m_audioLoader{std::move(audioLoader)}
    , m_engineTaskQueue{this, engineTaskEventType()}
    , m_playbackState{Engine::PlaybackState::Stopped}
    , m_trackStatus{Engine::TrackStatus::NoTrack}
    , m_phase{Playback::Phase::Stopped}
    , m_trackGeneration{0}
    , m_streamToTrackOriginMs{0}
    , m_nextTransitionId{1}
    , m_decoder{this}
    , m_nextManualRemoteCrossfadeRequestId{1}
    , m_levelFrameMailbox{8}
    , m_pcmFrameMailbox{8}
    , m_visualisationBackend{std::move(visualisationBackend)}
    , m_levelFrameDispatchQueued{false}
    , m_pcmFrameDispatchQueued{false}
    , m_pipelineWakeTaskQueued{false}
    , m_outputReconnectQueued{false}
    , m_fadeController{&m_pipeline}
    , m_outputController{this, &m_pipeline}
    , m_volumeControlEnabled{m_settings->value<Settings::Core::VolumeControlEnabled>()}
    , m_requestedVolume{std::clamp(m_settings->value<Settings::Core::OutputVolume>(), 0.0, 1.0)}
    , m_volume{m_volumeControlEnabled ? m_requestedVolume : 1.0}
    , m_playbackBufferLengthMs{m_settings->value<Settings::Core::BufferLength>()}
    , m_remoteDecodedBufferMs{std::max(RemoteDecodedBufferMinMs,
                                       m_settings->value<Settings::Core::Internal::RemoteBufferLengthMs>())}
    , m_remotePrebufferMs{std::max(0, m_settings->value<Settings::Core::Internal::RemotePrebufferMs>())}
    , m_decodeLowWatermarkRatio{m_settings->value<Settings::Core::Internal::DecodeLowWatermarkRatio>()}
    , m_decodeHighWatermarkRatio{m_settings->value<Settings::Core::Internal::DecodeHighWatermarkRatio>()}
    , m_fadingEnabled{m_settings->value<Settings::Core::Internal::EngineFading>()}
    , m_crossfadeEnabled{m_settings->value<Settings::Core::Internal::EngineCrossfading>()}
    , m_skipAutoCrossfadeSameAlbum{m_settings->value<Settings::Core::Internal::SkipSameAlbumCrossfade>()}
    , m_crossfadeSwitchPolicy{static_cast<Engine::CrossfadeSwitchPolicy>(
          m_settings->value<Settings::Core::Internal::CrossfadeSwitchPolicy>())}
    , m_audioClock{this}
    , m_lastReportedBitrate{0}
    , m_vbrUpdateIntervalMs{std::max(0, m_settings->value<Settings::Core::Internal::VBRUpdateInterval>())}
    , m_vbrUpdateTimerId{0}
    , m_lastAppliedSeekRequestId{0}
    , m_positionContextTrackGeneration{0}
    , m_positionContextTimelineEpoch{0}
    , m_positionContextSeekRequestId{0}
    , m_autoCrossfadeTailFadeActive{false}
    , m_autoCrossfadeTailFadeStreamId{InvalidStreamId}
    , m_autoCrossfadeTailFadeGeneration{0}
    , m_autoBoundaryFadeActive{false}
    , m_autoBoundaryFadeGeneration{0}
    , m_pausedStreamSuspended{false}
{
    setupSettings();

    m_outputController.setOutputStateHandler([this](AudioOutput::State state) {
        if(m_engineTaskQueue.isShuttingDown()) {
            return;
        }

        if(state == AudioOutput::State::FatalError) {
            if(m_pipeline.hasOutput()) {
                const auto error = m_pipeline.outputError();
                stopImmediate();
                Q_EMIT deviceError(error.isEmpty() ? tr("Audio output failed.") : error);
            }
            return;
        }

        if(state != AudioOutput::State::Disconnected) {
            return;
        }

        if(m_outputReconnectQueued.exchange(true, std::memory_order_relaxed)) {
            return;
        }

        QMetaObject::invokeMethod(
            this,
            [this, state] {
                m_outputReconnectQueued.store(false, std::memory_order_relaxed);

                if(m_engineTaskQueue.isShuttingDown()) {
                    return;
                }

                handleOutputStateChange(state);
            },
            Qt::QueuedConnection);
    });
    m_outputController.setOutputVolumeHandler([this](double volume) { handleOutputVolumeChange(volume); });

    const auto updateRecordingSource = [this] {
        const bool live = playbackState() == Engine::PlaybackState::Playing && m_currentTrack.isStream()
                       && m_currentTrack.duration() == 0 && m_decoder.isValid() && !m_decoder.isSeekable();
        Q_EMIT recordingSourceChanged(live ? currentTrackTimingStream() : nullptr);
    };
    QObject::connect(this, &AudioEngine::stateChanged, this, updateRecordingSource);
    QObject::connect(this, &AudioEngine::trackCommitted, this, updateRecordingSource);

    QObject::connect(
        &m_audioClock, &AudioClock::positionChanged, this, [this](uint64_t positionMs, uint64_t generation) {
            if(generation == m_positionContextTrackGeneration) {
                Q_EMIT positionChanged(positionMs);
                Q_EMIT positionChangedWithContext(positionMs, m_positionContextTrackGeneration,
                                                  m_positionContextTimelineEpoch, m_positionContextSeekRequestId);
            }
        });
    QObject::connect(&m_audioClock, &AudioClock::requestSyncPosition, this, [this] {
        if(!m_engineTaskQueue.isBarrierActive() && !m_engineTaskQueue.isDraining()) {
            updatePosition();
            return;
        }
        m_engineTaskQueue.enqueue(
            EngineTaskType::Timer, [engine = this] { engine->updatePosition(); }, PositionSyncTimerCoalesceKey);
    });

    m_pipeline.setDspRegistry(m_dspRegistry);
    m_pipeline.addTrackProcessorFactory(
        [settings = std::shared_ptr<const ReplayGainProcessor::SharedSettings>(m_replayGainSharedSettings)] {
            return std::make_unique<ReplayGainProcessor>(settings);
        });

    m_analysisBus = std::make_unique<AudioAnalysisBus>();
    m_analysisBus->setLevelReadyHandler(this, &AudioEngine::onLevelFrameReady);
    m_analysisBus->setPcmReadyHandler(this, &AudioEngine::onPcmFrameReady);
    m_visualisationAnalysisBus = std::make_unique<AudioAnalysisBus>();
    m_visualisationAnalysisBus->setPcmReadyHandler(this, &AudioEngine::onVisualisationPcmFrameReady);

    m_pipeline.start();
    m_pipeline.setAutomaticResampling(m_settings->value<Settings::Core::Internal::OutputAutoResample>(),
                                      m_settings->value<Settings::Core::Internal::OutputResamplerPreference>());
    m_pipeline.setFaderCurve(m_fadingValues.pause.curve);
    m_pipeline.setSignalWakeTarget(this, pipelineWakeEventType());
    m_pipeline.setAnalysisBus(m_analysisBus.get());
    m_pipeline.setVisualisationAnalysisBus(m_visualisationAnalysisBus.get());

    m_nextTrackPrepareWorker.start([this](uint64_t jobToken, uint64_t requestId,
                                          NextTrackPrepareWorker::Purpose purpose, const Engine::PlaybackItem& item,
                                          NextTrackPreparationState preparedState) {
        m_engineTaskQueue.enqueue(EngineTaskType::Worker, [this, jobToken, requestId, purpose, item,
                                                           preparedState = std::move(preparedState)] mutable {
            applyPreparedNextTrackResult(jobToken, requestId, purpose, item, std::move(preparedState));
        });
    });
}

AudioEngine::~AudioEngine()
{
    beginShutdown();

    if(QThread::currentThread() == thread()) {
        stopImmediate();
        m_engineTaskQueue.drain();
    }
    else {
        qCWarning(ENGINE) << "AudioEngine destroyed off-thread; performing non-blocking shutdown";
        m_decoder.stopDecoding();
        m_pipeline.stop();
    }

    if(m_analysisBus) {
        m_analysisBus->setSubscriptions(Engine::AnalysisDataTypes{});
        m_analysisBus->setLevelReadyHandler({});
        m_analysisBus->setPcmReadyHandler({});
    }
    if(m_visualisationAnalysisBus) {
        m_visualisationAnalysisBus->setSubscriptions(Engine::AnalysisDataTypes{});
        m_visualisationAnalysisBus->setPcmReadyHandler({});
    }

    m_pipeline.setAnalysisBus(nullptr);
    m_pipeline.setVisualisationAnalysisBus(nullptr);
    m_pipeline.setSignalWakeTarget(nullptr);
    m_analysisBus.reset();
    m_visualisationAnalysisBus.reset();
    m_nextTrackPrepareWorker.stop();
    m_engineTaskQueue.clear();
}

void AudioEngine::requestBlockingDecoderAbort()
{
    m_decoder.requestAbort();
    m_nextTrackPrepareWorker.requestActiveJobAbort();
}

Engine::PlaybackState AudioEngine::playbackState() const
{
    return m_playbackState.load(std::memory_order_relaxed);
}

Engine::TrackStatus AudioEngine::trackStatus() const
{
    return m_trackStatus.load(std::memory_order_relaxed);
}

uint64_t AudioEngine::position() const
{
    return m_audioClock.position();
}

void AudioEngine::publishPlaybackOutputInfo()
{
    const auto runtimeInfo = m_pipeline.runtimeOutputInfo();

    Engine::PlaybackOutputInfo info;
    info.format         = runtimeInfo.format;
    info.device         = runtimeInfo.device.isEmpty() ? m_outputController.outputDevice() : runtimeInfo.device;
    info.dsps           = m_activeDspNames;
    info.dspPreset      = m_activeDspPreset;
    info.volume         = m_volume;
    info.bufferLengthMs = runtimeInfo.format.isValid()
                            ? static_cast<int>(runtimeInfo.format.durationForFrames(runtimeInfo.bufferFrames))
                            : 0;

    if(const auto settings = m_replayGainSharedSettings ? m_replayGainSharedSettings->load() : nullptr) {
        info.replayGain = ReplayGainProcessor::outputInfo(m_currentTrack, settings->value);
    }

    Q_EMIT playbackOutputInfoChanged(info);
}

void AudioEngine::setDspChain(const Engine::DspChains& chain, const QString& preset)
{
    logConfiguredDspChains(chain);
    m_activeDspNames.clear();

    for(const auto& entry : chain.perTrackChain) {
        if(entry.enabled) {
            m_activeDspNames.push_back(entry.name.isEmpty() ? entry.id : entry.name);
        }
    }
    for(const auto& entry : chain.masterChain) {
        if(entry.enabled) {
            m_activeDspNames.push_back(entry.name.isEmpty() ? entry.id : entry.name);
        }
    }

    m_activeDspPreset = preset;

    const auto buildNodes = [this](const Engine::DspChain& defs) -> std::vector<DspNodePtr> {
        if(!m_dspRegistry) {
            return {};
        }

        std::vector<DspNodePtr> nodes;
        nodes.reserve(defs.size());

        for(const auto& entry : defs) {
            auto node = m_dspRegistry->create(entry.id);
            if(!node) {
                continue;
            }

            node->setInstanceId(entry.instanceId);
            node->setEnabled(entry.enabled);
            if(!entry.settings.isEmpty()) {
                node->loadSettings(entry.settings);
            }

            nodes.push_back(std::move(node));
        }

        return nodes;
    };

    std::vector<DspNodePtr> masterNodes = buildNodes(chain.masterChain);

    const AudioFormat inputFormat   = m_format;
    const AudioFormat currentOutput = m_pipeline.outputFormat();
    AudioFormat desiredOutput       = m_pipeline.setDspChain(std::move(masterNodes), chain.perTrackChain, inputFormat);

    if(!desiredOutput.isValid() && inputFormat.isValid()) {
        desiredOutput = inputFormat;
    }

    const bool outputFormatChanged
        = inputFormat.isValid() && m_pipeline.hasOutput() && outputReinitRequired(currentOutput, desiredOutput);

    if(outputFormatChanged) {
        reinitOutputForCurrentFormat();
    }
    else {
        publishPlaybackOutputInfo();
    }
}

void AudioEngine::requestFileWrite(const QString& sourceKey)
{
    const auto matches = [&sourceKey](const Track& track) {
        return Utils::physicalSourceKey(track) == sourceKey;
    };

    if(m_fileWrite || !matches(m_currentTrack) || !matches(m_decoder.track()) || !m_decoder.isSeekable()
       || !m_decoder.activeStream() || m_currentTrack.hasCue() || m_currentTrack.isInArchive()
       || m_currentTrack.isBoundedSegment() || m_currentTrack.subsong() != 0
       || (m_phase != Playback::Phase::Playing && m_phase != Playback::Phase::Paused)
       || m_transitions.isSeekInProgress() || m_preparedGaplessTransition.active || m_preparedCrossfadeTransition.active
       || m_nextTrackPrepareWorker.preparingSource(sourceKey) || m_pendingManualRemoteCrossfade) {
        Q_EMIT fileWriteReleased();
        return;
    }

    // An earlier preparation can still own a second handle to this file even when it is no longer the upcoming item
    if(m_preparedNext && matches(m_preparedNext->item.track)) {
        Q_EMIT nextTrackReadiness(m_preparedNext->item, false, 0);
        clearPreparedNextTrack();
    }

    auto& write      = m_fileWrite.emplace();
    write.sourceKey  = sourceKey;
    write.streamId   = m_decoder.activeStreamId();
    write.generation = m_trackGeneration;

    m_decoder.suspendForWrite(m_phase == Playback::Phase::Paused, [this](bool suspended) {
        if(!suspended) {
            completeFileWrite(true);
            return;
        }
        Q_EMIT fileWriteGranted();
    });
}

void AudioEngine::finishFileWrite()
{
    if(!m_fileWrite) {
        return;
    }
    if(m_fileWrite->generation != m_trackGeneration || m_fileWrite->streamId != m_decoder.activeStreamId()) {
        completeFileWrite(true);
        return;
    }
    m_decoder.resumeAfterWrite([this](bool restored) { completeFileWrite(restored); });
}

void AudioEngine::resumeTrack(const Engine::PlaybackItem& item, uint64_t positionMs)
{
    if(writingSource(item.track)) {
        m_fileWrite->reload = [this, item, positionMs] {
            resumeTrack(item, positionMs);
        };
        return;
    }

    m_transitions.queueInitialSeek(positionMs, item.track.id(), 0);
    loadTrack(item, true);
    // A failed load may leave the initial seek unconsumed
    m_transitions.takePendingInitialSeekForTrack(item.track.id());
}

void AudioEngine::loadTrack(const Engine::PlaybackItem& item, bool manualChange)
{
    if(writingSource(item.track)) {
        m_fileWrite->reload = [this, item, manualChange] {
            loadTrack(item, manualChange);
        };
        return;
    }

    if(m_fileWrite) {
        m_fileWrite->reload = {};
        m_fileWrite->seek   = {};
        m_fileWrite->play   = false;
    }
    clearPendingAudiblePause();
    m_pausedStreamSuspended = false;

    if(manualChange) {
        interruptTransportFade();
    }

    const Track& track = item.track;
    if(manualChange) {
        m_pendingManualTrackItemId = 0;
        if(!m_pendingManualRemoteCrossfade || !samePlaybackItem(item, m_pendingManualRemoteCrossfade->item)) {
            clearPendingManualRemoteCrossfade(true);
        }
    }

    if(manualChange) {
        clearPreparedCrossfadeTransition();
        discardPreparedGaplessTransition(false);
    }
    else {
        disarmStalePreparedTransitions(track, m_trackGeneration);
    }

    const TrackLoadContext loadContext = buildLoadContext(track, manualChange);
    // A resume seek must be applied before the new stream starts rendering
    if(manualChange && m_transitions.hasPendingInitialSeekForTrack(track.id())) {
        executeFullReinitLoad(item, true, loadContext.hasPendingTransportFade);
        return;
    }
    const LoadPlan loadPlan = planTrackLoad(loadContext);
    executeLoadPlan(item, manualChange, loadContext, loadPlan);
}

void AudioEngine::setTrackEndAutoTransitionEnabled(bool enabled)
{
    if(std::exchange(m_trackEndAutoTransitionEnabled, enabled) == enabled) {
        return;
    }

    if(!enabled) {
        // A gapless handoff may have already adopted the next decoder before its audible boundary
        if(hasStagedPreparedGaplessDecoder()
           && !rebuildCurrentTrackStreamAt(m_audioClock.position(), 0, false, "disable-auto-transition")) {
            qCWarning(ENGINE) << "Failed to restore current track when disabling automatic transitions";
        }
        clearTrackEndAutoTransitions();
    }

    updateCurrentStreamReadLimit();
}

void AudioEngine::setUpcomingTrackCandidate(const Engine::PlaybackItem& item)
{
    const Track& track    = item.track;
    const uint64_t itemId = item.itemId;

    const bool crossfadingChanged
        = TrackPlayback::crossfadingDisabled(track) != TrackPlayback::crossfadingDisabled(m_upcomingTrackCandidate);
    if(samePlaybackItem(item, upcomingTrackCandidateItem()) && !crossfadingChanged) {
        return;
    }

    if(crossfadingChanged) {
        clearPreparedCrossfadeTransition();
        m_transitions.clearAutoTransitionReadiness();
    }

    if(m_preparedGaplessTransition.active && !samePlaybackItem(item, preparedGaplessTargetItem())) {
        if(hasStagedPreparedGaplessDecoder()) {
            // The decoder already belongs to the old candidate
            // Restore the outgoing track before preparing its replacement so the controller and engine agree at the
            // boundary
            if(!rebuildCurrentTrackStreamAt(m_audioClock.position(), 0, false, "upcoming-track-changed")) {
                qCWarning(ENGINE) << "Failed to restore current track after upcoming track changed";
                return;
            }
        }
        else {
            discardPreparedGaplessTransition(false);
        }
    }

    m_upcomingTrackCandidate       = track;
    m_upcomingTrackCandidateItemId = itemId;
    updateCurrentStreamReadLimit();
    updateAutoCrossfadeAlbumMatch();
    m_autoAdvanceState.generation            = m_trackGeneration;
    m_autoAdvanceState.drainPrepareRequested = false;
    m_autoAdvanceState.drainPrepareAttempted = false;
    m_drainFillPrepareDiagnostic             = {};

    const auto configuredMode = configuredTrackEndAutoTransitionMode();

    qCDebug(ENGINE) << "Upcoming track candidate updated:" << "currentTrackId=" << m_currentTrack.id()
                    << "currentItemId=" << m_currentTrackItemId << "candidateTrackId=" << track.id()
                    << "candidateItemId=" << itemId << "sameAsCurrent=" << samePlaybackItem(item, currentPlaybackItem())
                    << "configuredMode=" << Utils::Enum::toString(configuredMode);

    if(m_pendingManualRemoteCrossfade) {
        qCDebug(ENGINE) << "Deferring upcoming track preparation until manual remote crossfade commits:"
                        << "candidateTrackId=" << track.id() << "candidateItemId=" << itemId
                        << "manualTargetTrackId=" << m_pendingManualRemoteCrossfade->item.track.id()
                        << "manualTargetItemId=" << m_pendingManualRemoteCrossfade->item.itemId;
        return;
    }

    cancelPendingPrepareJobs();
    prepareUpcomingTrackCandidate();
}

void AudioEngine::prepareUpcomingTrackCandidate()
{
    const Engine::PlaybackItem item = upcomingTrackCandidateItem();
    const Track& track              = item.track;
    const uint64_t itemId           = item.itemId;
    const auto configuredMode       = configuredTrackEndAutoTransitionMode();

    if(!track.isValid() || !m_currentTrack.isValid() || samePlaybackItem(item, currentPlaybackItem())) {
        qCDebug(ENGINE) << "Upcoming track candidate will not be prepared immediately:"
                        << "candidateTrackId=" << track.id() << "candidateItemId=" << itemId << "reason="
                        << (!track.isValid() || !m_currentTrack.isValid() ? "invalid-track"
                                                                          : "candidate-matches-current");
        clearPreparedNextTrack();
        return;
    }

    if(m_preparedNext && !samePlaybackItem(item, m_preparedNext->item)) {
        clearPreparedNextTrack();
    }

    if(!supportsAutomaticPreparation(m_currentTrack) || !supportsAutomaticPreparation(track)) {
        qCDebug(ENGINE) << "Upcoming remote stream candidate will not be prepared:"
                        << "currentTrackId=" << m_currentTrack.id() << "currentItemId=" << m_currentTrackItemId
                        << "candidateTrackId=" << track.id() << "candidateItemId=" << itemId
                        << "mode=" << Utils::Enum::toString(configuredMode);
        clearPreparedNextTrack();
        return;
    }

    const bool prepareRemoteFile
        = configuredMode != AutoTransitionMode::None && (m_currentTrack.isRemote() || track.isRemote());
    if(configuredMode == AutoTransitionMode::Crossfade || prepareRemoteFile) {
        if(m_preparedNext && samePlaybackItem(item, m_preparedNext->item) && m_preparedNext->format.isValid()
           && m_preparedNext->preparedStream) {
            qCDebug(ENGINE) << "Upcoming track candidate reusing prepared crossfade state:"
                            << "candidateTrackId=" << track.id() << "candidateItemId=" << itemId
                            << "preparedBufferedMs=" << m_preparedNext->preparedStream->bufferedDurationMs();
            return;
        }

        enqueuePrepareNextTrack(item, 0, preferredPreparedPrefillMs());
        return;
    }

    // Short tracks can already be entirely queued when the controller supplies the next item
    if(configuredMode == AutoTransitionMode::Gapless && hasPlaybackState(Engine::PlaybackState::Playing)) {
        if(const auto stream = currentTrackTimingStream(); stream && stream->endOfInput()) {
            maybePrepareUpcomingTrackForDrainFill(stream);
            return;
        }
    }

    qCDebug(ENGINE) << "Upcoming track candidate stored for deferred end-of-track preparation:"
                    << "candidateTrackId=" << track.id() << "candidateItemId=" << itemId
                    << "mode=" << Utils::Enum::toString(configuredMode);
}

void AudioEngine::prepareNextTrack(const Engine::PlaybackItem& item, uint64_t requestId)
{
    const Track& track    = item.track;
    const uint64_t itemId = item.itemId;
    if(!track.isValid()) {
        qCDebug(ENGINE) << "Next-track prepare request cleared:" << "requestId=" << requestId;
        clearPreparedNextTrackAndCancelPendingJobs();
        Q_EMIT nextTrackReadiness(item, false, requestId);
        return;
    }

    if(!supportsAutomaticPreparation(m_currentTrack) || !supportsAutomaticPreparation(track)) {
        qCDebug(ENGINE) << "Next-track prepare request skipped for remote stream:"
                        << "trackId=" << track.id() << "itemId=" << itemId << "requestId=" << requestId;
        clearPreparedNextTrackAndCancelPendingJobs();
        Q_EMIT nextTrackReadiness(item, false, requestId);
        return;
    }

    if(m_preparedNext && samePlaybackItem(item, m_preparedNext->item) && m_preparedNext->format.isValid()) {
        const char* readinessReason = "eligible";
        const bool ready = evaluateAutoTransitionEligibility(track, false, false, &readinessReason).has_value();
        qCDebug(ENGINE) << "Next-track prepare request reused prepared state:" << "trackId=" << track.id()
                        << "itemId=" << itemId << "requestId=" << requestId
                        << "preparedStream=" << (m_preparedNext->preparedStream != nullptr) << "preparedBufferedMs="
                        << (m_preparedNext->preparedStream ? m_preparedNext->preparedStream->bufferedDurationMs() : 0)
                        << "ready=" << ready << "readyReason=" << readinessReason;
        Q_EMIT nextTrackReadiness(item, ready, requestId);
        return;
    }

    qCDebug(ENGINE) << "Next-track prepare request queued:" << "trackId=" << track.id() << "itemId=" << itemId
                    << "requestId=" << requestId << "preferredPrefillMs=" << preferredPreparedPrefillMs();
    clearPreparedNextTrack();
    enqueuePrepareNextTrack(item, requestId, preferredPreparedPrefillMs());
}

bool AudioEngine::armPreparedCrossfadeTransition(const Engine::PlaybackItem& item, uint64_t generation)
{
    const Track& track = item.track;
    disarmStalePreparedTransitions(track, generation);

    if(!track.isValid() || generation != m_trackGeneration || !hasPlaybackState(Engine::PlaybackState::Playing)
       || m_transitions.isSeekInProgress()) {
        return false;
    }

    if(effectiveAutoTransitionMode() != AutoTransitionMode::Crossfade
       || isMultiTrackFileTransition(m_currentTrack, track)) {
        return false;
    }

    if(m_preparedCrossfadeTransition.active) {
        return m_preparedCrossfadeTransition.sourceGeneration == generation
            && samePlaybackItem(item, preparedCrossfadeTargetItem());
    }

    if(!m_preparedNext || !samePlaybackItem(item, m_preparedNext->item) || !m_preparedNext->format.isValid()
       || !m_preparedNext->preparedStream) {
        return false;
    }

    const auto eligibility = evaluateAutoTransitionEligibility(track, false, false);
    if(!eligibility.has_value() || !eligibility->crossfadeMix) {
        return false;
    }

    int fadeOutDurationMs = eligibility->fadeOutDurationMs;
    int fadeInDurationMs  = eligibility->fadeInDurationMs;

    auto currentStream = m_decoder.activeStream();
    if(!currentStream) {
        return false;
    }

    if(fadeOutDurationMs > 0) {
        prefillActiveStream(std::min(fadeOutDurationMs, m_playbackBufferLengthMs));
        currentStream = m_decoder.activeStream();
        if(!currentStream) {
            return false;
        }
        fadeOutDurationMs = std::min(fadeOutDurationMs, static_cast<int>(currentStream->bufferedDurationMs()));
    }

    const uint64_t transitionDelayMs  = m_pipeline.transitionPlaybackDelayMs();
    const uint64_t preparedBufferedMs = m_preparedNext->preparedStream->bufferedDurationMs();
    const uint64_t safetyWindowMs{100};

    int overlapDurationMs = std::min(std::max(0, fadeOutDurationMs), std::max(0, fadeInDurationMs));
    if(overlapDurationMs > 0) {
        const uint64_t availableOverlapMs = preparedBufferedMs > (transitionDelayMs + safetyWindowMs)
                                              ? (preparedBufferedMs - (transitionDelayMs + safetyWindowMs))
                                              : 0;
        const auto requestedOverlapMs     = static_cast<uint64_t>(overlapDurationMs);

        if(availableOverlapMs < requestedOverlapMs) {
            const int clampedOverlapMs
                = static_cast<int>(std::min<uint64_t>(availableOverlapMs, std::numeric_limits<int>::max()));
            if(clampedOverlapMs <= 0) {
                return false;
            }

            fadeOutDurationMs = std::min(fadeOutDurationMs, clampedOverlapMs);
            fadeInDurationMs  = std::min(fadeInDurationMs, clampedOverlapMs);
            overlapDurationMs = std::min(std::max(0, fadeOutDurationMs), std::max(0, fadeInDurationMs));
        }
    }

    const StreamId activeStreamId   = currentStream->id();
    const bool hasEarlyAutoTailFade = m_autoCrossfadeTailFadeActive && m_autoCrossfadeTailFadeGeneration == generation
                                   && m_autoCrossfadeTailFadeStreamId == activeStreamId
                                   && activeStreamId != InvalidStreamId;
    const bool skipFadeOutStart     = hasEarlyAutoTailFade && overlapDurationMs <= 0;

    const uint64_t overlapWindowMs = static_cast<uint64_t>(std::max(0, overlapDurationMs));
    const uint64_t requiredBufferedMs
        = saturatingAdd(saturatingAdd(overlapWindowMs, transitionDelayMs), safetyWindowMs);

    if(preparedBufferedMs < requiredBufferedMs) {
        return false;
    }

    const uint64_t currentRelativePosMs
        = relativeTrackPositionMs(currentStream->positionMs(), m_streamToTrackOriginMs, m_currentTrack.offset());
    const uint64_t remainingToBoundaryMs
        = (m_currentTrack.duration() > currentRelativePosMs) ? (m_currentTrack.duration() - currentRelativePosMs) : 0;
    const uint64_t boundarySwitchWindowMs = saturatingAdd(overlapWindowMs, transitionDelayMs);

    if(m_crossfadeSwitchPolicy == Engine::CrossfadeSwitchPolicy::Boundary
       && remainingToBoundaryMs > boundarySwitchWindowMs) {
        return false;
    }

    clearAutoCrossfadeTailFadeState();
    clearAutoBoundaryFadeState(true);

    AudioPipeline::TransitionRequest request;
    request.type             = AudioPipeline::TransitionType::Crossfade;
    request.stream           = m_preparedNext->preparedStream;
    request.fadeOutMs        = fadeOutDurationMs;
    request.fadeInMs         = fadeInDurationMs;
    request.skipFadeOutStart = skipFadeOutStart;
    request.reanchorTimeline = false;

    const auto transitionResult = m_pipeline.executeTransition(request);
    if(!transitionResult.success || transitionResult.streamId == InvalidStreamId) {
        return false;
    }

    const bool armedWithOrphan = m_pipeline.hasOrphanStream();

    if(armedWithOrphan) {
        setPhase(Playback::Phase::TrackCrossfading, PhaseChangeReason::AutoTransitionCrossfadeActive);
    }
    else if(hasPlaybackState(Engine::PlaybackState::Playing)) {
        setPhase(Playback::Phase::Playing, PhaseChangeReason::AutoTransitionPlayingNoOrphan);
    }

    if(m_decoder.isDecodeTimerActive() || hasPlaybackState(Engine::PlaybackState::Playing)) {
        m_decoder.ensureDecodeTimerRunning();
    }

    m_preparedCrossfadeTransition.active                = true;
    m_preparedCrossfadeTransition.targetTrack           = track;
    m_preparedCrossfadeTransition.targetItemId          = item.itemId;
    m_preparedCrossfadeTransition.sourceGeneration      = generation;
    m_preparedCrossfadeTransition.streamId              = transitionResult.streamId;
    m_preparedCrossfadeTransition.boundaryLeadMs        = remainingToBoundaryMs;
    m_preparedCrossfadeTransition.overlapMidpointLeadMs = overlapWindowMs / 2;
    m_preparedCrossfadeTransition.bufferedAtArmMs       = preparedBufferedMs;
    m_preparedCrossfadeTransition.boundarySignalled     = false;
    discardPreparedGaplessTransition(false);

    // If the current stream has already ended by the time we arm the prepared
    // transition, there is no live source stream left to provide an overlap
    // anchor. Treat the arm as an immediate boundary handoff so the prepared
    // stream is committed before its prebuffer drains.
    if(!armedWithOrphan) {
        m_preparedCrossfadeTransition.boundarySignalled = true;
        Q_EMIT trackBoundaryReached(m_currentTrack, m_trackGeneration, 0, true);
    }

    qCDebug(ENGINE) << "Prepared crossfade transition armed:" << "trackId=" << track.id() << "generation=" << generation
                    << "streamId=" << transitionResult.streamId << "preparedBufferedMs=" << preparedBufferedMs
                    << "preparedPosMs=" << m_preparedNext->preparedDecodePositionMs
                    << "remainingToBoundaryMs=" << remainingToBoundaryMs << "transitionDelayMs=" << transitionDelayMs;
    return true;
}

bool AudioEngine::commitPreparedCrossfadeTransition(const Engine::PlaybackItem& item)
{
    const Track& track = item.track;
    disarmStalePreparedTransitions(track, m_trackGeneration);

    if(!track.isValid() || !m_preparedCrossfadeTransition.active
       || !samePlaybackItem(item, preparedCrossfadeTargetItem())) {
        return false;
    }

    const StreamId preparedStreamId = m_preparedCrossfadeTransition.streamId;

    if(m_decoder.activeStreamId() != preparedStreamId && !m_pipeline.hasOrphanStream()) {
        cleanupDecoderActiveStreamFromPipeline(false);
    }

    if(!initDecoder(item, true)) {
        clearPreparedCrossfadeTransition();
        return false;
    }

    const auto preparedStream = m_decoder.activeStream();
    if(!preparedStream || preparedStream->id() != preparedStreamId) {
        qCWarning(ENGINE) << "Prepared crossfade commit could not adopt armed stream:"
                          << "expectedStreamId=" << preparedStreamId
                          << "actualStreamId=" << (preparedStream ? preparedStream->id() : InvalidStreamId);
        clearPreparedCrossfadeTransition();
        return false;
    }

    m_format = m_decoder.format();
    m_decoder.startDecoding();
    clearAutoCrossfadeTailFadeState();
    clearAutoBoundaryFadeState(true);

    setCurrentTrackContext(item);
    setStreamToTrackOriginForTrack(track);
    updateCurrentStreamReadLimit();
    clearTrackEndLatch();
    m_transitions.clearTrackEnding();

    m_positionCoordinator.clearGaplessHold();

    const uint64_t committedSourcePosMs = (preparedStream->positionMs() > preparedStream->bufferedDurationMs())
                                            ? (preparedStream->positionMs() - preparedStream->bufferedDurationMs())
                                            : 0;
    const uint64_t committedRelativePosMs
        = relativeTrackPositionMs(committedSourcePosMs, m_streamToTrackOriginMs, track.offset());
    const uint64_t pipelineDelayMs  = m_pipeline.playbackDelayMs();
    const double delayToSourceScale = std::clamp(m_pipeline.playbackDelayToTrackScale(), 0.05, 8.0);
    updatePositionContext(m_pipeline.currentStatus().timelineEpoch);
    publishPosition(committedRelativePosMs, pipelineDelayMs, delayToSourceScale, AudioClock::UpdateMode::Discontinuity,
                    true);

    qCDebug(ENGINE) << "Prepared crossfade commit accepted:" << "trackId=" << track.id()
                    << "streamId=" << preparedStreamId << "preparedBufferedMs=" << preparedStream->bufferedDurationMs()
                    << "preparedPosMs=" << preparedStream->positionMs();

    updateTrackStatus(Engine::TrackStatus::Buffered);
    finaliseTrackCommit(Engine::TransitionMode::Crossfade);
    clearPreparedCrossfadeTransition();
    clearPreparedGaplessTransition();
    return true;
}

bool AudioEngine::shouldEnableTimelineTransitionHints(const Track& track,
                                                      const AudioDecoder::PlaybackHints playbackHints,
                                                      const AudioDecoder::RepeatHandling repeatHandling)
{
    const bool decoderOwnsRepeat = playbackHints.testFlag(AudioDecoder::PlaybackHint::RepeatTrackEnabled)
                                && repeatHandling == AudioDecoder::RepeatHandling::DecoderLoop;
    return track.duration() > 0 && !decoderOwnsRepeat;
}

bool AudioEngine::armPreparedGaplessTransition(const Engine::PlaybackItem& item, uint64_t generation)
{
    const Track& track = item.track;
    disarmStalePreparedTransitions(track, generation);

    if(!track.isValid() || generation != m_trackGeneration || !hasPlaybackState(Engine::PlaybackState::Playing)
       || m_transitions.isSeekInProgress()) {
        return false;
    }

    const auto transitionMode = effectiveAutoTransitionMode();
    if((transitionMode != AutoTransitionMode::Gapless && transitionMode != AutoTransitionMode::BoundaryFade)
       || isMultiTrackFileTransition(m_currentTrack, track)) {
        return false;
    }

    // Staging moves the decoder out of m_preparedNext before the audible boundary
    if(m_preparedGaplessTransition.active) {
        return m_preparedGaplessTransition.sourceGeneration == generation
            && samePlaybackItem(item, preparedGaplessTargetItem());
    }

    if(!m_preparedNext || !samePlaybackItem(item, m_preparedNext->item) || !m_preparedNext->format.isValid()) {
        return false;
    }

    const AudioFormat currentMixFormat = m_pipeline.predictPerTrackFormat(m_format);
    const AudioFormat nextMixFormat    = m_pipeline.predictPerTrackFormat(m_preparedNext->format);
    if(!gaplessFormatsMatch(currentMixFormat, nextMixFormat)) {
        return false;
    }

    if(!m_preparedNext->preparedStream) {
        return false;
    }

    AudioPipeline::TransitionRequest request;
    request.type                    = AudioPipeline::TransitionType::Gapless;
    request.stream                  = m_preparedNext->preparedStream;
    request.signalCurrentEndOfInput = false;
    request.reanchorTimeline        = false;

    const auto transitionResult = m_pipeline.executeTransition(request);
    if(!transitionResult.success || transitionResult.streamId == InvalidStreamId) {
        return false;
    }

    m_preparedGaplessTransition.active           = true;
    m_preparedGaplessTransition.targetTrack      = track;
    m_preparedGaplessTransition.targetItemId     = item.itemId;
    m_preparedGaplessTransition.sourceGeneration = generation;
    m_preparedGaplessTransition.streamId         = transitionResult.streamId;
    m_preparedGaplessTransition.boundaryFadeMode = (transitionMode == AutoTransitionMode::BoundaryFade);
    m_preparedGaplessTransition.decoderAdopted   = false;
    m_preparedGaplessTransition.preCommitTimingStream.reset();
    clearPreparedCrossfadeTransition();
    qCDebug(ENGINE) << "Prepared gapless transition armed:" << "trackId=" << track.id() << "generation=" << generation
                    << "preparedStreamId=" << transitionResult.streamId
                    << "preparedBufferedMs=" << m_preparedNext->preparedStream->bufferedDurationMs()
                    << "currentStreamId="
                    << (m_decoder.activeStream() ? m_decoder.activeStream()->id() : InvalidStreamId)
                    << "mode=" << (transitionMode == AutoTransitionMode::BoundaryFade ? "boundary-fade" : "gapless");
    return true;
}

bool AudioEngine::commitPreparedGaplessTransition(const Engine::PlaybackItem& item)
{
    const Track& track = item.track;
    if(!stagePreparedGaplessDecoder(item)) {
        return false;
    }

    const bool boundaryFadeMode = m_preparedGaplessTransition.boundaryFadeMode;
    const auto preparedStream   = m_decoder.activeStream();

    clearAutoCrossfadeTailFadeState();
    if(!boundaryFadeMode) {
        clearAutoBoundaryFadeState();
    }

    setCurrentTrackContext(item);
    setStreamToTrackOriginForTrack(track);
    updateCurrentStreamReadLimit();
    clearTrackEndLatch();
    m_transitions.clearTrackEnding();

    m_positionCoordinator.clearGaplessHold();

    const uint64_t committedSourcePosMs = (preparedStream->positionMs() > preparedStream->bufferedDurationMs())
                                            ? (preparedStream->positionMs() - preparedStream->bufferedDurationMs())
                                            : 0;
    const uint64_t committedRelativePosMs
        = relativeTrackPositionMs(committedSourcePosMs, m_streamToTrackOriginMs, track.offset());
    const uint64_t pipelineDelayMs  = m_pipeline.playbackDelayMs();
    const double delayToSourceScale = std::clamp(m_pipeline.playbackDelayToTrackScale(), 0.05, 8.0);
    updatePositionContext(m_pipeline.currentStatus().timelineEpoch);
    publishPosition(committedRelativePosMs, pipelineDelayMs, delayToSourceScale, AudioClock::UpdateMode::Discontinuity,
                    true);

    if(boundaryFadeMode) {
        applyAutoBoundaryFadeIn(true);
    }

    qCDebug(ENGINE) << "Prepared gapless commit accepted:" << "trackId=" << track.id()
                    << "streamId=" << (preparedStream ? preparedStream->id() : InvalidStreamId)
                    << "preparedBufferedMs=" << (preparedStream ? preparedStream->bufferedDurationMs() : 0)
                    << "preparedPosMs=" << (preparedStream ? preparedStream->positionMs() : 0);

    updateTrackStatus(Engine::TrackStatus::Buffered);
    finaliseTrackCommit(boundaryFadeMode ? Engine::TransitionMode::BoundaryFade : Engine::TransitionMode::Gapless);
    clearPreparedGaplessTransition();
    return true;
}

void AudioEngine::play()
{
    if(m_fileWrite && (m_fileWrite->reload || (writingSource(m_currentTrack) && !m_decoder.isValid()))) {
        m_fileWrite->play = true;
        return;
    }
    const auto status = m_trackStatus.load(std::memory_order_relaxed);
    if(status == Engine::TrackStatus::Loading || status == Engine::TrackStatus::Invalid
       || status == Engine::TrackStatus::Unreadable) {
        return;
    }

    if(cancelPendingAudiblePause()) {
        return;
    }

    const auto prevState  = m_playbackState.load(std::memory_order_relaxed);
    const auto playAction = reducePlaybackIntent(
        {
            .playbackState  = prevState,
            .fadeState      = m_fadeController.state(),
            .fadingEnabled  = m_fadingEnabled,
            .pauseFadeInMs  = m_fadingValues.pause.effectiveInMs(),
            .pauseFadeOutMs = m_fadingValues.pause.effectiveOutMs(),
            .stopFadeOutMs  = m_fadingValues.stop.effectiveOutMs(),
        },
        PlaybackIntent::Play);

    if(playAction == PlaybackAction::NoOp) {
        return;
    }

    const bool resumeLoadedTrack        = m_phase == Playback::Phase::Loading;
    const bool interruptedTransportFade = isFadingTransport(m_phase);
    if(playAction == PlaybackAction::Continue && !resumeLoadedTrack && !interruptedTransportFade
       && !m_fadeController.hasPendingFade()) {
        return;
    }

    if(interruptedTransportFade) {
        clearTransportTransition();
    }

    if(m_pausedStreamSuspended) {
        m_pausedStreamSuspended = false;
        if(m_currentTrack.isValid()) {
            loadTrack(currentPlaybackItem(), false);
            play();
        }
        return;
    }

    if(!m_decoder.isValid() || !m_decoder.activeStream()) {
        if(hasPlaybackState(Engine::PlaybackState::Stopped) && m_currentTrack.isValid()) {
            loadTrack(currentPlaybackItem(), false);
        }
        if(!m_decoder.isValid() || !m_decoder.activeStream()) {
            return;
        }
    }

    if(!m_pipeline.hasOutput()) {
        reinitOutputForCurrentFormat();
        if(!m_pipeline.hasOutput()) {
            Q_EMIT stateChanged(playbackState());
            return;
        }
    }

    const bool hasActiveTransportFade = m_fadeController.hasPendingFade() || m_pipeline.faderIsFading();
    if(!hasActiveTransportFade && m_fadeController.fadeOnNext()) {
        m_fadeController.setFadeOnNext(false);
    }

    const bool preserveTransportFade
        = !m_fadeController.hasPendingResumeFadeIn() && m_fadeController.fadeOnNext() && hasActiveTransportFade;
    if(!preserveTransportFade) {
        m_fadeController.applyPlayFade(prevState, m_fadingEnabled, m_fadingValues, m_volume);
    }

    if(auto stream = m_decoder.activeStream()) {
        m_pipeline.sendStreamCommand(stream->id(), AudioStream::Command::Play);
    }

    m_decoder.startDecoding();
    updatePosition();
    updatePlaybackState(Engine::PlaybackState::Playing);
    if(resumeLoadedTrack && m_phase == Playback::Phase::Loading) {
        setPhase(Playback::Phase::Playing, PhaseChangeReason::PlaybackStatePlaying);
    }
    maybeUpdateInputBuffering("play", true);
    m_pipeline.play(m_inputBuffering.active);

    if(!m_inputBuffering.active) {
        updateTrackStatus(Engine::TrackStatus::Buffered);
        m_audioClock.start();
    }
}

void AudioEngine::pause()
{
    if(m_fileWrite) {
        m_fileWrite->play = false;
    }
    if(m_pendingAudiblePause.active) {
        return;
    }

    const auto state       = m_playbackState.load(std::memory_order_relaxed);
    const auto pauseAction = reducePlaybackIntent(
        {
            .playbackState  = state,
            .fadeState      = m_fadeController.state(),
            .fadingEnabled  = m_fadingEnabled,
            .pauseFadeInMs  = m_fadingValues.pause.effectiveInMs(),
            .pauseFadeOutMs = m_fadingValues.pause.effectiveOutMs(),
            .stopFadeOutMs  = m_fadingValues.stop.effectiveOutMs(),
        },
        PlaybackIntent::Pause);

    if(pauseAction == PlaybackAction::NoOp) {
        return;
    }

    if(pauseAction == PlaybackAction::BeginFade) {
        const uint64_t transitionId = beginTransportTransition();
        if(m_fadeController.beginPauseFade(m_fadingEnabled, m_fadingValues, m_volume, transitionId)) {
            setPhase(Playback::Phase::FadingToPause, PhaseChangeReason::TransportPauseFadeQueued);
            const auto stream = m_decoder.activeStream();
            if(m_inputBuffering.active || !stream || stream->readLimitReached()
               || (stream->endOfInput() && stream->bufferEmpty())) {
                applyFadeResult(m_fadeController.finishPauseFade());
            }
            return;
        }
        clearTransportTransition();
    }

    if(pauseAction != PlaybackAction::Immediate && pauseAction != PlaybackAction::BeginFade) {
        return;
    }

    clearInputBufferingState(false);
    finalisePausedState();
}

void AudioEngine::stop()
{
    if(m_fileWrite) {
        m_fileWrite->reload = {};
        m_fileWrite->seek   = {};
        m_fileWrite->play   = false;
    }
    clearPendingAudiblePause();

    // Once the next decoder is staged, the outgoing stream has drained,
    // and only the next track could drive a stop fade
    if(hasStagedPreparedGaplessDecoder()) {
        stopImmediate();
        return;
    }

    // An automatic commit during a fade or drain would invalidate the stop
    clearTrackEndAutoTransitions();

    // A transport fade advances only while the pipeline is rendering audio.
    // Remote rebuffering pauses that pipeline, so waiting for a fade callback
    // here would leave the decoder blocked indefinitely on the stalled input.
    if(m_inputBuffering.active) {
        stopImmediate();
        return;
    }

    if(const auto stream = m_decoder.activeStream()) {
        if((stream->endOfInput() && stream->bufferEmpty()) || stream->readLimitReached()) {
            const bool naturalEndStop = m_trackStatus.load(std::memory_order_relaxed) == Engine::TrackStatus::End;
            const uint64_t remainingOutputMs = m_pipeline.playbackDelayMs();

            if(naturalEndStop && remainingOutputMs > 0) {
                // Only stop when output has been drained
                QTimer::singleShot(
                    std::chrono::milliseconds{std::min<uint64_t>(remainingOutputMs, std::numeric_limits<int>::max())},
                    this, [this, generation = m_trackGeneration] {
                        if(generation != m_trackGeneration
                           || m_trackStatus.load(std::memory_order_relaxed) != Engine::TrackStatus::End) {
                            return;
                        }
                        stopImmediate();
                    });
                return;
            }
            stopImmediate();
            return;
        }
    }
    else {
        stopImmediate();
        return;
    }

    const auto state      = m_playbackState.load(std::memory_order_relaxed);
    const auto stopAction = reducePlaybackIntent(
        {
            .playbackState  = state,
            .fadeState      = m_fadeController.state(),
            .fadingEnabled  = m_fadingEnabled,
            .pauseFadeInMs  = m_fadingValues.pause.effectiveInMs(),
            .pauseFadeOutMs = m_fadingValues.pause.effectiveOutMs(),
            .stopFadeOutMs  = m_fadingValues.stop.effectiveOutMs(),
        },
        PlaybackIntent::Stop);

    if(stopAction == PlaybackAction::NoOp) {
        return;
    }

    if(stopAction == PlaybackAction::BeginFade) {
        const uint64_t transitionId = beginTransportTransition();
        if(m_fadeController.beginStopFade(m_fadingEnabled, m_fadingValues, m_volume, state, transitionId)) {
            setPhase(Playback::Phase::FadingToStop, PhaseChangeReason::TransportStopFadeQueued);
            return;
        }
        clearTransportTransition();
    }

    if(stopAction != PlaybackAction::Immediate && stopAction != PlaybackAction::BeginFade) {
        return;
    }

    stopImmediate();
}

void AudioEngine::stopImmediate()
{
    clearPendingAudiblePause();
    m_pausedStreamSuspended = false;
    clearInputBufferingState(false);
    clearAutoCrossfadeTailFadeState();
    clearAutoBoundaryFadeState();
    m_upcomingTrackCandidate       = {};
    m_upcomingTrackCandidateItemId = 0;
    m_pendingManualTrackItemId     = 0;
    clearAutoAdvanceState();
    m_transitions.setSeekInProgress(false);
    m_transitions.clearForStop();

    m_fadeController.invalidateActiveFade();
    cancelAllFades();
    clearTransportTransition();

    m_audioClock.stop();

    m_decoder.stopDecoding();
    m_pipeline.stopPlayback();
    cleanupDecoderActiveStreamFromPipeline(false);
    m_pipeline.cleanupOrphanImmediate();
    m_outputController.uninitOutput();

    clearPreparedNextTrackAndCancelPendingJobs();
    m_decoder.reset();
    resetStreamToTrackOrigin();
    clearTrackEndLatch();
    clearPendingAnalysisData();
    m_positionCoordinator.reset();
    updatePositionContext(m_pipeline.currentStatus().timelineEpoch);

    publishPosition(0, 0, 1.0, AudioClock::UpdateMode::Discontinuity, true);

    updatePlaybackState(Engine::PlaybackState::Stopped);
    updateTrackStatus(Engine::TrackStatus::NoTrack);
    publishBitrate(0);
    Q_EMIT finished();
}

void AudioEngine::restorePosition(uint64_t positionMs, bool pause)
{
    if(writingSource(m_currentTrack)) {
        m_fileWrite->seek = [this, positionMs, pause] {
            restorePosition(positionMs, pause);
        };
        return;
    }
    clearPendingAudiblePause();

    if(!m_currentTrack.isValid()) {
        return;
    }

    const bool initialRestoreApplied = m_initialRestore && m_initialRestore->applied
                                    && m_initialRestore->trackId == m_currentTrack.id()
                                    && m_initialRestore->positionMs == positionMs;

    if(!m_decoder.isValid() || !m_decoder.activeStream()) {
        m_transitions.queueInitialSeek(positionMs, m_currentTrack.id(), 0);
        loadTrack(currentPlaybackItem(), false);
        if(!m_decoder.isValid() || !m_decoder.activeStream()) {
            return;
        }
    }
    else if(!initialRestoreApplied) {
        performSimpleSeek(positionMs, 0);
        if(!m_decoder.isValid() || !m_decoder.activeStream()) {
            return;
        }
    }

    m_initialRestore.reset();

    m_pipeline.pause();
    clearPendingAnalysisData();
    m_audioClock.stop();

    if(pause) {
        updatePlaybackState(Engine::PlaybackState::Paused);
    }
}

void AudioEngine::queueInitialRestore(uint64_t positionMs, int trackId)
{
    m_initialRestore = InitialRestoreState{.positionMs = positionMs, .trackId = trackId, .applied = false};
    m_transitions.queueInitialSeek(positionMs, trackId, 0);
}

void AudioEngine::seek(uint64_t positionMs)
{
    seekWithRequest(positionMs, 0);
}

void AudioEngine::seekWithRequest(uint64_t positionMs, uint64_t requestId)
{
    if(writingSource(m_currentTrack) || (m_fileWrite && m_fileWrite->reload)) {
        m_fileWrite->seek = [this, positionMs, requestId] {
            seekWithRequest(positionMs, requestId);
        };
        return;
    }
    const bool shouldStartPlayback = hasPlaybackState(Engine::PlaybackState::Stopped);

    if(!m_decoder.isValid()) {
        const int trackId = m_currentTrack.isValid() ? m_currentTrack.id() : -1;
        m_transitions.queueInitialSeek(positionMs, trackId, requestId);

        // Stopped seek is expected to begin playback from the requested position.
        // Queue the pending seek first so setupNewTrackStream applies it.
        if(shouldStartPlayback && m_currentTrack.isValid()) {
            loadTrack(currentPlaybackItem(), false);
            play();
        }
        return;
    }

    if(!m_decoder.isSeekable()) {
        return;
    }

    if(hasStagedPreparedGaplessDecoder()) {
        qCDebug(ENGINE) << "Rebuilding current track for seek after prepared gapless decoder adoption:"
                        << "currentTrackId=" << m_currentTrack.id() << "currentItemId=" << m_currentTrackItemId
                        << "preparedTrackId=" << m_preparedGaplessTransition.targetTrack.id()
                        << "preparedItemId=" << m_preparedGaplessTransition.targetItemId
                        << "generation=" << m_trackGeneration << "positionMs=" << positionMs
                        << "requestId=" << requestId;
        if(!rebuildCurrentTrackStreamAt(positionMs, requestId, true, "seek-after-gapless-adoption")) {
            qCWarning(ENGINE) << "Failed to rebuild current track for seek after prepared gapless decoder adoption:"
                              << "currentTrackId=" << m_currentTrack.id() << "currentItemId=" << m_currentTrackItemId
                              << "positionMs=" << positionMs << "requestId=" << requestId;
        }
        return;
    }

    performSeek(positionMs, requestId);
    if(shouldStartPlayback) {
        play();
    }
}

void AudioEngine::setVolume(double volume)
{
    m_requestedVolume = std::clamp(volume, 0.0, 1.0);
    m_volume          = m_volumeControlEnabled ? m_requestedVolume : 1.0;
    m_pipeline.setOutputVolume(m_volume);
    publishPlaybackOutputInfo();
}

void AudioEngine::setVolumeControlEnabled(bool enabled)
{
    if(std::exchange(m_volumeControlEnabled, enabled) != enabled) {
        setVolume(m_requestedVolume);
    }
}

void AudioEngine::handleOutputVolumeChange(double volume)
{
    if(!m_volumeControlEnabled) {
        return;
    }

    volume = std::clamp(volume, 0.0, 1.0);
    if(qFuzzyCompare(m_volume + 1.0, volume + 1.0)) {
        return;
    }

    m_requestedVolume = volume;
    m_volume          = volume;
    Q_EMIT volumeChanged(m_volume);
    publishPlaybackOutputInfo();
}

void AudioEngine::updateCurrentTrackMetadata(const Track& track)
{
    if(!track.isValid() || !sameTrackIdentity(m_currentTrack, track)) {
        return;
    }

    const bool crossfadingChanged
        = TrackPlayback::crossfadingDisabled(track) != TrackPlayback::crossfadingDisabled(m_currentTrack);
    m_currentTrack = track;
    if(crossfadingChanged) {
        clearPreparedCrossfadeTransition();
        clearAutoAdvanceState();
        m_transitions.clearAutoTransitionReadiness();
    }
    updateAutoCrossfadeAlbumMatch();
    publishPlaybackOutputInfo();

    if(auto stream = m_decoder.activeStream(); stream && sameTrackIdentity(stream->track(), track)) {
        stream->setTrack(track);
    }

    if(m_preparedGaplessTransition.preCommitTimingStream
       && sameTrackIdentity(m_preparedGaplessTransition.preCommitTimingStream->track(), track)) {
        m_preparedGaplessTransition.preCommitTimingStream->setTrack(track);
    }

    if(m_preparedNext && sameTrackIdentity(m_preparedNext->item.track, track)) {
        m_preparedNext->item.track = track;
        if(m_preparedNext->preparedStream && sameTrackIdentity(m_preparedNext->preparedStream->track(), track)) {
            m_preparedNext->preparedStream->setTrack(track);
        }
    }
}

void AudioEngine::setAudioOutput(const OutputCreator& output, const QString& device)
{
    qCDebug(ENGINE) << "Setting audio output, device:" << device;

    const bool wasPlaying = m_playbackState.load(std::memory_order_relaxed) == Engine::PlaybackState::Playing;

    if(wasPlaying) {
        cancelFadesForReinit();
        m_outputController.pauseOutputImmediate(true);
    }

    m_outputController.setOutputCreator(output);
    m_outputController.setOutputDevice(device);

    if(m_format.isValid()) {
        m_outputController.uninitOutput();
        const bool initOk = m_outputController.initOutput(m_format, m_volume);
        if(initOk) {
            publishPlaybackOutputInfo();
            if(wasPlaying) {
                if(auto stream = m_decoder.activeStream()) {
                    m_pipeline.sendStreamCommand(stream->id(), AudioStream::Command::Play);
                }
                m_pipeline.play();
            }
        }
    }
}

void AudioEngine::applyOutputProfile(const OutputCreator& output, const QString& device, SampleFormat bitdepth,
                                     bool dither, const Engine::DspChains& chain, const QString& preset)
{
    qCDebug(ENGINE) << "Applying output profile:" << "device=" << device << "bitdepth=" << static_cast<int>(bitdepth)
                    << "dither=" << dither;
    logConfiguredDspChains(chain);

    const bool wasPlaying = m_playbackState.load(std::memory_order_relaxed) == Engine::PlaybackState::Playing;

    if(wasPlaying) {
        cancelFadesForReinit();
        m_outputController.pauseOutputImmediate(true);
    }

    m_outputController.setOutputCreator(output);
    m_outputController.setOutputDevice(device);

    m_pipeline.setOutputBitdepth(bitdepth);
    m_pipeline.setDither(dither);

    const auto buildNodes = [this](const Engine::DspChain& defs) -> std::vector<DspNodePtr> {
        if(!m_dspRegistry) {
            return {};
        }

        std::vector<DspNodePtr> nodes;
        nodes.reserve(defs.size());

        for(const auto& entry : defs) {
            auto node = m_dspRegistry->create(entry.id);
            if(!node) {
                continue;
            }

            node->setInstanceId(entry.instanceId);
            node->setEnabled(entry.enabled);
            if(!entry.settings.isEmpty()) {
                node->loadSettings(entry.settings);
            }

            nodes.push_back(std::move(node));
        }

        return nodes;
    };

    std::vector<DspNodePtr> masterNodes = buildNodes(chain.masterChain);

    m_activeDspNames.clear();
    for(const auto& entry : chain.perTrackChain) {
        if(entry.enabled) {
            m_activeDspNames.push_back(entry.name.isEmpty() ? entry.id : entry.name);
        }
    }
    for(const auto& entry : chain.masterChain) {
        if(entry.enabled) {
            m_activeDspNames.push_back(entry.name.isEmpty() ? entry.id : entry.name);
        }
    }
    m_activeDspPreset = preset;

    m_pipeline.setDspChain(std::move(masterNodes), chain.perTrackChain, m_format);

    if(m_format.isValid()) {
        m_outputController.uninitOutput();
        const bool initOk = m_outputController.initOutput(m_format, m_volume);
        if(initOk && wasPlaying) {
            if(auto stream = m_decoder.activeStream()) {
                m_pipeline.sendStreamCommand(stream->id(), AudioStream::Command::Play);
            }
            m_pipeline.play();
        }
        if(initOk) {
            publishPlaybackOutputInfo();
        }
    }
}

void AudioEngine::setOutputDevice(const QString& device)
{
    if(device == m_outputController.outputDevice()) {
        return;
    }

    qCDebug(ENGINE) << "Changing output device to:" << device;

    m_outputController.setOutputDevice(device);

    if(!m_format.isValid()) {
        m_pipeline.setOutputDevice(device);
        return;
    }

    const bool wasPlaying = m_playbackState.load(std::memory_order_relaxed) == Engine::PlaybackState::Playing;
    if(wasPlaying) {
        cancelFadesForReinit();
        m_outputController.pauseOutputImmediate(true);
    }

    m_outputController.uninitOutput();
    const bool initOk = m_outputController.initOutput(m_format, m_volume);
    if(initOk && wasPlaying) {
        if(auto stream = m_decoder.activeStream()) {
            m_pipeline.sendStreamCommand(stream->id(), AudioStream::Command::Play);
        }
        m_pipeline.play();
    }
    if(initOk) {
        publishPlaybackOutputInfo();
    }
}

void AudioEngine::setAutomaticResampling(const bool enabled, const QStringList& preferredDspNames)
{
    m_pipeline.setAutomaticResampling(enabled, preferredDspNames);

    if(m_format.isValid() && m_pipeline.hasOutput()) {
        reinitOutputForCurrentFormat();
    }
}

void AudioEngine::setAnalysisDataSubscriptions(const Engine::AnalysisDataTypes subscriptions)
{
    if(!m_analysisBus) {
        return;
    }

    m_analysisBus->setSubscriptions(subscriptions);
}

void AudioEngine::setVisualisationAnalysisEnabled(bool enabled)
{
    if(!m_visualisationAnalysisBus) {
        return;
    }

    Engine::AnalysisDataTypes subscriptions;
    subscriptions.setFlag(Engine::AnalysisDataType::PcmFrameData, enabled);
    m_visualisationAnalysisBus->setSubscriptions(subscriptions);
}

void AudioEngine::updateLiveDspSettings(const Engine::LiveDspSettingsUpdate& update)
{
    m_activeDspPreset.clear();
    m_pipeline.updateLiveDspSettings(update);
    publishPlaybackOutputInfo();
}

bool AudioEngine::event(QEvent* event)
{
    if(!event) {
        return false;
    }

    if(m_engineTaskQueue.isShuttingDown()) {
        if(event->type() == engineTaskEventType() || event->type() == pipelineWakeEventType()) {
            return true;
        }
    }

    if(event->type() == engineTaskEventType()) {
        m_engineTaskQueue.drain();
        return true;
    }

    if(event->type() == pipelineWakeEventType()) {
        if(!m_engineTaskQueue.isBarrierActive() && !m_engineTaskQueue.isDraining()) {
            handlePipelineWakeSignals(m_pipeline.drainPendingSignals());
        }
        else {
            schedulePipelineWakeDrainTask();
        }
        return true;
    }

    return QObject::event(event);
}

void AudioEngine::timerEvent(QTimerEvent* event)
{
    if(!event) {
        return;
    }

    const int timerId = event->timerId();
    if(QThread::currentThread() == thread() && !m_engineTaskQueue.isDraining()) {
        handleTimerTick(timerId);
        return;
    }

    m_engineTaskQueue.enqueue(
        EngineTaskType::Timer, [engine = this, timerId] { engine->handleTimerTick(timerId); }, timerId);
}

void AudioEngine::beginShutdown()
{
    if(m_vbrUpdateTimerId != 0) {
        killTimer(m_vbrUpdateTimerId);
        m_vbrUpdateTimerId = 0;
    }
    if(m_levelFramePresentationTimerId != 0) {
        killTimer(m_levelFramePresentationTimerId);
        m_levelFramePresentationTimerId = 0;
    }
    m_pipelineWakeTaskQueued.store(false, std::memory_order_relaxed);
    m_engineTaskQueue.beginShutdown();
}

bool AudioEngine::ensureCrossfadePrepared(const Engine::PlaybackItem& item, bool isManualChange)
{
    if(isManualChange && (m_currentTrack.isRemote() || item.track.isRemote())) {
        if(hasPreparedManualRemoteCrossfadeTarget(item)) {
            return true;
        }
        return enqueueManualRemoteCrossfadePrepare(item);
    }

    if(!m_preparedNext || !samePlaybackItem(item, m_preparedNext->item)) {
        if(isManualChange) {
            // Manual crossfades need prepared state immediately
            cancelPendingPrepareJobs();
            if(!prepareNextTrackImmediate(item)) {
                return false;
            }
        }
        else {
            prepareNextTrack(item);
        }
    }

    return true;
}

bool AudioEngine::handleManualChangeFade(const Engine::PlaybackItem& item)
{
    if(TrackPlayback::crossfadingDisabled(m_currentTrack) || TrackPlayback::crossfadingDisabled(item.track)) {
        return false;
    }

    const bool manualCrossfadeConfigured = m_crossfadeEnabled && m_crossfadingValues.manualChange.isConfigured();

    if(manualCrossfadeConfigured) {
        return startTrackCrossfade(item, true);
    }

    const uint64_t transitionId = nextTransitionId();
    if(m_fadeController.handleManualChangeFade(item.track, m_crossfadeEnabled, m_crossfadingValues,
                                               hasPlaybackState(Engine::PlaybackState::Playing), m_volume,
                                               transitionId)) {
        m_pendingManualTrackItemId = item.itemId;
        setPhase(Playback::Phase::FadingToManualChange, PhaseChangeReason::ManualChangeFadeQueued);
        return true;
    }

    return false;
}

bool AudioEngine::startTrackCrossfade(const Engine::PlaybackItem& item, bool isManualChange)
{
    const Track& track = item.track;
    if(!track.isValid()) {
        return false;
    }

    if(isManualChange
       && (TrackPlayback::crossfadingDisabled(m_currentTrack) || TrackPlayback::crossfadingDisabled(track))) {
        return false;
    }

    if(!isManualChange && m_fadeController.hasPendingFade()) {
        return false;
    }

    if(!isManualChange && isMultiTrackFileTransition(m_currentTrack, track)) {
        return false;
    }

    if(!ensureCrossfadePrepared(item, isManualChange)) {
        return false;
    }
    if(isManualChange && (m_currentTrack.isRemote() || track.isRemote())
       && !hasPreparedManualRemoteCrossfadeTarget(item)) {
        return true;
    }

    const auto eligibility = evaluateAutoTransitionEligibility(track, isManualChange);
    if(!eligibility.has_value()) {
        return false;
    }

    const bool crossfadeMix       = eligibility->crossfadeMix;
    const bool gaplessHandoff     = eligibility->gaplessHandoff;
    const bool autoGaplessHandoff = !isManualChange && gaplessHandoff && !crossfadeMix;
    const bool directManualRemoteCrossfade
        = isManualChange && crossfadeMix && (m_currentTrack.isRemote() || track.isRemote());
    const AudioFormat preTransitionInputFormat = m_pipeline.inputFormat();

    const uint64_t activeGeneration{m_trackGeneration};
    const auto activeStream                    = m_decoder.activeStream();
    const StreamId activeStreamId              = (activeStream ? activeStream->id() : InvalidStreamId);
    const StreamId preTransitionActiveStreamId = activeStreamId;
    const bool hasEarlyAutoTailFade            = crossfadeMix && !isManualChange && m_autoCrossfadeTailFadeActive
                                              && m_autoCrossfadeTailFadeGeneration == activeGeneration
                                              && m_autoCrossfadeTailFadeStreamId == activeStreamId
                                              && activeStreamId != InvalidStreamId;

    int fadeOutDurationMs      = eligibility->fadeOutDurationMs;
    const int fadeInDurationMs = eligibility->fadeInDurationMs;

    qCDebug(ENGINE) << "Starting crossfade:"
                    << "currentTrackId=" << m_currentTrack.id() << "currentItemId=" << m_currentTrackItemId
                    << "currentRemote=" << m_currentTrack.isRemote() << "targetTrackId=" << track.id()
                    << "targetItemId=" << item.itemId << "targetRemote=" << track.isRemote()
                    << "activeStreamId=" << preTransitionActiveStreamId
                    << "inputRate=" << preTransitionInputFormat.sampleRate()
                    << "inputChannels=" << preTransitionInputFormat.channelCount()
                    << "inputFormat=" << preTransitionInputFormat.prettyFormat() << "fadeOutMs=" << fadeOutDurationMs
                    << "fadeInMs=" << fadeInDurationMs;

    const auto cleanupPreTransitionStreamAfterFailedCrossfade = [&](const char* reason) {
        if(preTransitionActiveStreamId == InvalidStreamId) {
            return;
        }

        qCWarning(ENGINE) << "Crossfade failed after decoder handoff; removing previous stream:"
                          << "reason=" << reason << "streamId=" << preTransitionActiveStreamId
                          << "currentTrackId=" << m_currentTrack.id() << "currentItemId=" << m_currentTrackItemId
                          << "targetTrackId=" << track.id() << "targetItemId=" << item.itemId
                          << "target=" << track.filenameExt();
        m_pipeline.removeStream(preTransitionActiveStreamId);
        m_pipeline.unregisterStream(preTransitionActiveStreamId);
        m_pipeline.cleanupOrphanImmediate();
    };

    if(crossfadeMix && fadeOutDurationMs > 0) {
        prefillActiveStream(std::min(fadeOutDurationMs, m_playbackBufferLengthMs));

        if(const auto currentStream = m_decoder.activeStream()) {
            fadeOutDurationMs = std::min(fadeOutDurationMs, static_cast<int>(currentStream->bufferedDurationMs()));
        }
        else {
            return false;
        }
    }

    const int overlapDurationMs
        = crossfadeMix ? std::min(std::max(0, fadeOutDurationMs), std::max(0, fadeInDurationMs)) : 0;
    const bool skipFadeOutStart = hasEarlyAutoTailFade && overlapDurationMs <= 0;

    clearAutoCrossfadeTailFadeState();
    clearAutoBoundaryFadeState(true);

    setCurrentTrackContext(item);
    updateTrackStatus(Engine::TrackStatus::Loading);
    m_streamToTrackOriginMs = track.offset();
    clearTrackEndLatch();
    m_transitions.clearTrackEnding();

    const bool wasDecoding = m_decoder.isDecodeTimerActive();
    if(wasDecoding) {
        m_decoder.stopDecodeTimer();
    }

    if(!initDecoder(item, true)) {
        qCWarning(ENGINE) << "Crossfade decoder initialisation failed:"
                          << "manualChange=" << isManualChange << "directManualRemote=" << directManualRemoteCrossfade
                          << "targetTrackId=" << track.id() << "targetItemId=" << item.itemId
                          << "target=" << track.filenameExt();
        cleanupPreTransitionStreamAfterFailedCrossfade("init-decoder-failed");
        updateTrackStatus(Engine::TrackStatus::Invalid);
        return true;
    }

    syncDecoderTrackMetadata();
    m_format = m_decoder.format();

    if(directManualRemoteCrossfade && preTransitionInputFormat.isValid()) {
        const AudioFormat currentMixFormat = m_pipeline.predictPerTrackFormat(preTransitionInputFormat);
        const AudioFormat nextMixFormat    = m_pipeline.predictPerTrackFormat(m_format);
        if(!gaplessFormatsMatch(currentMixFormat, nextMixFormat)) {
            qCWarning(ENGINE) << "Manual remote crossfade format mismatch; falling back to direct load:"
                              << "currentRate=" << currentMixFormat.sampleRate()
                              << "currentChannels=" << currentMixFormat.channelCount()
                              << "currentFormat=" << currentMixFormat.prettyFormat()
                              << "targetRate=" << nextMixFormat.sampleRate()
                              << "targetChannels=" << nextMixFormat.channelCount()
                              << "targetFormat=" << nextMixFormat.prettyFormat() << "track=" << track.filenameExt();
            cleanupPreTransitionStreamAfterFailedCrossfade("format-mismatch");
            return false;
        }
    }

    const auto newStream = m_decoder.setupCrossfadeStream(streamBufferLengthMs(track), Engine::FadeCurve::Sine);
    if(!newStream) {
        qCWarning(ENGINE) << "Crossfade stream setup failed:"
                          << "manualChange=" << isManualChange << "directManualRemote=" << directManualRemoteCrossfade
                          << "targetTrackId=" << track.id() << "targetItemId=" << item.itemId
                          << "target=" << track.filenameExt();
        cleanupPreTransitionStreamAfterFailedCrossfade("setup-crossfade-stream-failed");
        updateTrackStatus(Engine::TrackStatus::Invalid);
        return true;
    }

    updateCurrentStreamReadLimit();

    const int basePrefillMs = std::min(m_playbackBufferLengthMs / 4, MaxCrossfadePrefillMs);
    const int requestedPrefillMs
        = gaplessHandoff ? std::min(basePrefillMs, GaplessHandoffPrefillMs)
                         : ((fadeInDurationMs > 0) ? std::min(fadeInDurationMs, basePrefillMs) : basePrefillMs);
    int prefillTargetMs            = crossfadeMix ? adjustedCrossfadePrefillMs(requestedPrefillMs) : requestedPrefillMs;
    int remoteCrossfadePrebufferMs = 0;
    if(crossfadeMix && isManualChange && track.isRemote()) {
        remoteCrossfadePrebufferMs = remotePrebufferTargetMs(newStream);
        prefillTargetMs            = std::max(prefillTargetMs, remoteCrossfadePrebufferMs);
    }

    prefillActiveStream(prefillTargetMs);

    if(directManualRemoteCrossfade) {
        qCDebug(ENGINE) << "Manual remote crossfade prebuffered target stream:"
                        << "previousStreamId=" << preTransitionActiveStreamId << "newStreamId=" << newStream->id()
                        << "targetTrackId=" << track.id() << "targetItemId=" << item.itemId
                        << "bufferedMs=" << newStream->bufferedDurationMs() << "prefillTargetMs=" << prefillTargetMs
                        << "remotePrebufferTargetMs=" << remoteCrossfadePrebufferMs;
    }

    if(crossfadeMix && isManualChange && track.isRemote()
       && std::cmp_less(newStream->bufferedDurationMs(), remoteCrossfadePrebufferMs)) {
        qCWarning(ENGINE) << "Manual remote crossfade prebuffer shortfall; falling back to direct load:"
                          << "bufferedMs=" << newStream->bufferedDurationMs()
                          << "targetMs=" << remoteCrossfadePrebufferMs << "track=" << track.filenameExt();
        cleanupPreTransitionStreamAfterFailedCrossfade("prebuffer-shortfall");
        return false;
    }

    AudioPipeline::TransitionRequest request;
    request.type   = crossfadeMix ? AudioPipeline::TransitionType::Crossfade : AudioPipeline::TransitionType::Gapless;
    request.stream = newStream;
    request.fadeOutMs        = fadeOutDurationMs;
    request.fadeInMs         = fadeInDurationMs;
    request.skipFadeOutStart = skipFadeOutStart;

    const auto transitionType = crossfadeMix ? "crossfade" : "gapless";

    qCDebug(ENGINE) << "Executing pipeline transition:"
                    << "type=" << transitionType << "manualChange=" << isManualChange
                    << "previousStreamId=" << preTransitionActiveStreamId << "newStreamId=" << newStream->id()
                    << "targetTrackId=" << track.id() << "targetItemId=" << item.itemId
                    << "fadeOutMs=" << request.fadeOutMs << "fadeInMs=" << request.fadeInMs
                    << "skipFadeOutStart=" << request.skipFadeOutStart;

    const auto result = m_pipeline.executeTransition(request);
    if(!result.success || result.streamId == InvalidStreamId) {
        qCWarning(ENGINE) << "Crossfade pipeline transition failed:"
                          << "manualChange=" << isManualChange << "directManualRemote=" << directManualRemoteCrossfade
                          << "previousStreamId=" << preTransitionActiveStreamId << "newStreamId=" << newStream->id()
                          << "resultStreamId=" << result.streamId << "targetTrackId=" << track.id()
                          << "targetItemId=" << item.itemId << "target=" << track.filenameExt();
        cleanupPreTransitionStreamAfterFailedCrossfade("pipeline-transition-failed");
        updateTrackStatus(Engine::TrackStatus::Invalid);
        return true;
    }

    qCDebug(ENGINE) << "Pipeline transition started:"
                    << "type=" << transitionType << "manualChange=" << isManualChange
                    << "previousStreamId=" << preTransitionActiveStreamId << "newStreamId=" << result.streamId
                    << "hasOrphanStream=" << m_pipeline.hasOrphanStream() << "targetTrackId=" << track.id()
                    << "targetItemId=" << item.itemId;

    const bool crossfadeInProgress = crossfadeMix && m_pipeline.hasOrphanStream();
    if(!crossfadeInProgress) {
        m_pipeline.unregisterStream(preTransitionActiveStreamId);
    }

    if(autoGaplessHandoff) {
        m_positionCoordinator.setGaplessHold(result.streamId);
    }
    else {
        m_positionCoordinator.clearGaplessHold();
    }

    if(crossfadeInProgress) {
        setPhase(Playback::Phase::TrackCrossfading, PhaseChangeReason::AutoTransitionCrossfadeActive);
    }
    else if(hasPlaybackState(Engine::PlaybackState::Playing)) {
        setPhase(Playback::Phase::Playing, PhaseChangeReason::AutoTransitionPlayingNoOrphan);
    }

    if(wasDecoding || hasPlaybackState(Engine::PlaybackState::Playing)) {
        m_decoder.ensureDecodeTimerRunning();
    }

    updateTrackStatus(Engine::TrackStatus::Loaded);
    updateTrackStatus(Engine::TrackStatus::Buffered);
    if(isManualChange) {
        updatePositionContext(m_pipeline.currentStatus().timelineEpoch);
        publishPosition(0, 0, 1.0, AudioClock::UpdateMode::Discontinuity, true);
    }

    const auto committedMode = crossfadeMix ? Engine::TransitionMode::Crossfade
                                            : (m_transitions.autoTransitionMode() == AutoTransitionMode::BoundaryFade
                                                   ? Engine::TransitionMode::BoundaryFade
                                                   : Engine::TransitionMode::Gapless);
    finaliseTrackCommit(committedMode);

    return true;
}

void AudioEngine::performSeek(uint64_t positionMs, uint64_t requestId)
{
    if(!m_decoder.isValid() || !m_decoder.isSeekable()) {
        return;
    }

    m_positionCoordinator.clearGaplessHold();

    clearAutoCrossfadeTailFadeState();
    clearAutoBoundaryFadeState(true);
    clearAutoAdvanceState();
    invalidatePreparedAutoTransitionsForSeek();

    if(m_analysisBus) {
        m_analysisBus->flush();
    }
    if(m_visualisationAnalysisBus) {
        m_visualisationAnalysisBus->flush();
    }

    // Sources with mechanical/network startup latency mustn't begin a seek crossfade with an empty replacement stream
    if(m_decoder.playbackPrebufferMs() > 0) {
        performSimpleSeek(positionMs, requestId);
        return;
    }

    auto currentStream = m_decoder.activeStream();
    const SeekPlanContext context{
        .decoderValid           = m_decoder.isValid(),
        .isPlaying              = hasPlaybackState(Engine::PlaybackState::Playing),
        .crossfadeEnabled       = m_crossfadeEnabled,
        .trackDurationMs        = m_currentTrack.duration(),
        .autoCrossfadeOutMs     = m_crossfadingValues.autoChange.effectiveOutMs(),
        .seekFadeOutMs          = m_crossfadingValues.seek.effectiveOutMs(),
        .seekFadeInMs           = m_crossfadingValues.seek.effectiveInMs(),
        .hasCurrentStream       = static_cast<bool>(currentStream),
        .requestedPositionMs    = positionMs,
        .bufferedDurationMs     = currentStream ? currentStream->bufferedDurationMs() : 0,
        .decoderHighWatermarkMs = m_decoder.highWatermarkMs(),
        .bufferLengthMs         = m_playbackBufferLengthMs,
    };

    SeekPlan plan = planSeek(context);
    if(plan.strategy == SeekStrategy::NoOp) {
        return;
    }

    if(plan.strategy == SeekStrategy::SimpleSeek) {
        performSimpleSeek(positionMs, requestId);
        return;
    }

    if(!currentStream) {
        performSimpleSeek(positionMs, requestId);
        return;
    }

    if(plan.reserveTargetMs > 0) {
        m_decoder.requestDecodeReserveMs(plan.reserveTargetMs);
        if(currentStream->bufferedDurationMs() < static_cast<uint64_t>(plan.reserveTargetMs)) {
            prefillActiveStream(plan.reserveTargetMs);
            if(currentStream->bufferedDurationMs() < static_cast<uint64_t>(plan.reserveTargetMs)) {
                qCWarning(ENGINE) << "Seek reserve prefill shortfall:" << "buffered="
                                  << currentStream->bufferedDurationMs() << "ms reserveTarget=" << plan.reserveTargetMs
                                  << "ms";
            }
        }

        SeekPlanContext postPrefillContext    = context;
        postPrefillContext.bufferedDurationMs = currentStream ? currentStream->bufferedDurationMs() : uint64_t{0};
        plan                                  = planSeek(postPrefillContext);
        if(plan.strategy != SeekStrategy::CrossfadeSeek) {
            performSimpleSeek(positionMs, requestId);
            return;
        }
    }

    startSeekCrossfade(positionMs, plan.fadeOutDurationMs, plan.fadeInDurationMs, requestId);
}

void AudioEngine::startSeekCrossfade(uint64_t positionMs, int fadeOutDurationMs, int fadeInDurationMs,
                                     uint64_t requestId)
{
    m_transitions.setSeekInProgress(true);
    clearPendingAnalysisData();

    const bool wasDecoding = m_decoder.isDecodeTimerActive();
    if(wasDecoding) {
        m_decoder.stopDecodeTimer();
    }

    const uint64_t seekPosMs = absoluteTrackPositionMs(positionMs, m_currentTrack.offset());
    const auto newStream
        = m_decoder.prepareSeekStream(seekPosMs, m_playbackBufferLengthMs, Engine::FadeCurve::Sine, m_currentTrack);
    if(!newStream) {
        m_transitions.setSeekInProgress(false);
        stopImmediate();
        return;
    }

    setStreamToTrackOriginForTrack(m_currentTrack);
    updateCurrentStreamReadLimit();

    const int requestedPrefillMs = std::max(fadeInDurationMs, m_playbackBufferLengthMs / 4);
    const int prefillTargetMs    = adjustedCrossfadePrefillMs(requestedPrefillMs);
    prefillActiveStream(prefillTargetMs);
    if(fadeInDurationMs > 0
       && std::cmp_less(newStream->bufferedDurationMs(), static_cast<uint64_t>(fadeInDurationMs))) {
        qCWarning(ENGINE) << "Seek crossfade prefill below fade-in window:" << "buffered="
                          << newStream->bufferedDurationMs() << "ms fadeIn=" << fadeInDurationMs
                          << "ms target=" << prefillTargetMs << "ms";
    }

    if(newStream->bufferedDurationMs() == 0 && newStream->endOfInput()) {
        qCWarning(ENGINE) << "Seek crossfade failed: no audio after prefill, stopping playback";
        m_transitions.setSeekInProgress(false);
        stopImmediate();
        return;
    }

    AudioPipeline::TransitionRequest request;
    request.type      = AudioPipeline::TransitionType::SeekCrossfade;
    request.stream    = newStream;
    request.fadeOutMs = fadeOutDurationMs;
    request.fadeInMs  = fadeInDurationMs;

    const auto result = m_pipeline.executeTransition(request);
    if(!result.success || result.streamId == InvalidStreamId) {
        m_transitions.setSeekInProgress(false);
        stopImmediate();
        return;
    }

    if(m_pipeline.hasOrphanStream()) {
        setPhase(Playback::Phase::SeekCrossfading, PhaseChangeReason::SeekCrossfadeActive);
    }
    else {
        setPhase(Playback::Phase::Seeking, PhaseChangeReason::SeekSimpleActive);
    }

    m_transitions.clearTrackEnding();
    clearTrackEndLatch();

    if(wasDecoding || hasPlaybackState(Engine::PlaybackState::Playing)) {
        m_decoder.ensureDecodeTimerRunning();
    }

    m_transitions.setSeekInProgress(false);
    const uint64_t pipelineDelayMs  = m_pipeline.playbackDelayMs();
    const double delayToSourceScale = m_pipeline.playbackDelayToTrackScale();

    if(requestId != 0) {
        m_lastAppliedSeekRequestId = requestId;
    }

    updatePositionContext(m_pipeline.currentStatus().timelineEpoch);
    publishPosition(positionMs, pipelineDelayMs, delayToSourceScale, AudioClock::UpdateMode::Discontinuity, true);

    if(requestId != 0) {
        Q_EMIT seekPositionApplied(positionMs, requestId);
    }

    if(!m_pipeline.hasOrphanStream() && hasPlaybackState(Engine::PlaybackState::Playing)) {
        setPhase(Playback::Phase::Playing, PhaseChangeReason::SeekRestorePlaying);
    }
}

void AudioEngine::performSimpleSeek(uint64_t positionMs, uint64_t requestId, int prefillTargetMs)
{
    if(!m_decoder.isValid() || !m_decoder.isSeekable()) {
        return;
    }

    m_decoder.clearDecodeReserve();

    const bool wasPlaying  = hasPlaybackState(Engine::PlaybackState::Playing);
    const bool wasDecoding = m_decoder.isDecodeTimerActive();
    setPhase(Playback::Phase::Seeking, PhaseChangeReason::SeekSimpleActive);

    const auto restorePhaseFromTransport = [this] {
        if(hasPlaybackState(Engine::PlaybackState::Playing)) {
            setPhase(Playback::Phase::Playing, PhaseChangeReason::SeekRestorePlaying);
            return;
        }
        if(hasPlaybackState(Engine::PlaybackState::Paused)) {
            setPhase(Playback::Phase::Paused, PhaseChangeReason::SeekRestorePaused);
            return;
        }
        if(hasPlaybackState(Engine::PlaybackState::Stopped)) {
            setPhase(Playback::Phase::Stopped, PhaseChangeReason::SeekRestoreStopped);
        }
    };

    m_transitions.setSeekInProgress(true);
    m_transitions.clearTrackEnding();
    clearTrackEndLatch();
    clearPendingAnalysisData();

    if(wasDecoding) {
        m_decoder.stopDecodeTimer();
    }

    if(isCrossfading(m_phase) || m_pipeline.hasOrphanStream()) {
        m_fadeController.invalidateActiveFade();
        m_pipeline.cleanupOrphanImmediate();
    }

    const auto stream = m_decoder.activeStream();
    if(!stream) {
        m_transitions.setSeekInProgress(false);
        restorePhaseFromTransport();
        return;
    }

    if(wasPlaying) {
        m_pipeline.pause();
    }

    const uint64_t seekPosMs = absoluteTrackPositionMs(positionMs, m_currentTrack.offset());
    if(stream->state() == AudioStream::State::Stopped) {
        m_pipeline.switchToStream(stream->id());
    }
    m_pipeline.resetStreamForSeek(stream->id(), seekPosMs);

    m_decoder.seek(seekPosMs);
    m_decoder.syncStreamPosition();
    setStreamToTrackOriginForTrack(m_currentTrack);
    updateCurrentStreamReadLimit();

    if(!m_decoder.isDecoding()) {
        m_decoder.start();
    }

    const int seekPrefillMs = prefillTargetMs > 0 ? prefillTargetMs : (m_playbackBufferLengthMs / 4);
    prefillActiveStream(seekPrefillMs);

    if(stream->bufferedDurationMs() == 0 && stream->endOfInput()) {
        qCWarning(ENGINE) << "Simple seek failed: no audio after prefill, stopping playback";
        m_transitions.setSeekInProgress(false);
        stopImmediate();
        return;
    }

    if(wasPlaying) {
        m_pipeline.sendStreamCommand(stream->id(), AudioStream::Command::Play);
        m_pipeline.play();
        maybeUpdateInputBuffering("seek");
    }

    if(wasDecoding || wasPlaying) {
        m_decoder.ensureDecodeTimerRunning();
    }

    m_transitions.setSeekInProgress(false);
    const uint64_t pipelineDelayMs  = m_pipeline.playbackDelayMs();
    const double delayToSourceScale = m_pipeline.playbackDelayToTrackScale();
    if(requestId != 0) {
        m_lastAppliedSeekRequestId = requestId;
    }
    updatePositionContext(m_pipeline.currentStatus().timelineEpoch);
    publishPosition(positionMs, pipelineDelayMs, delayToSourceScale, AudioClock::UpdateMode::Discontinuity, true);
    if(requestId != 0) {
        Q_EMIT seekPositionApplied(positionMs, requestId);
    }
    restorePhaseFromTransport();
}

void AudioEngine::prefillActiveStream(int targetMs)
{
    int sampleRate = m_format.sampleRate();
    if(const auto stream = m_decoder.activeStream()) {
        sampleRate = stream->sampleRate();
    }

    const int chunksDecoded = m_decoder.prefillActiveStreamMs(targetMs, 0, prefillFramesPerChunk(sampleRate));
    if(chunksDecoded > 0) {
        syncDecoderBitrate();
    }
}

int AudioEngine::adjustedCrossfadePrefillMs(int requestedMs) const
{
    if(requestedMs <= 0) {
        requestedMs = m_playbackBufferLengthMs / 4;
    }

    const int maxPrefillMs
        = m_currentTrack.isRemote() ? RemoteCrossfadePrefillMaxMs : std::max(1, m_playbackBufferLengthMs);
    return std::clamp(requestedMs, 1, std::max(1, maxPrefillMs));
}

void AudioEngine::cancelAllFades()
{
    m_fadeController.cancelAll(m_fadingValues.pause.curve);
}

void AudioEngine::cancelFadesForReinit()
{
    m_fadeController.cancelForReinit(m_fadingValues.pause.curve);
}

void AudioEngine::interruptTransportFade()
{
    const FadeState fadeState = m_fadeController.state();
    if(!isFadingTransport(m_phase) && fadeState != FadeState::FadingToPause && fadeState != FadeState::FadingToStop) {
        return;
    }

    const Engine::FadeSpec& fadeSpec
        = fadeState == FadeState::FadingToStop ? m_fadingValues.stop : m_fadingValues.pause;
    const bool canFadeIn = m_fadingEnabled && fadeSpec.effectiveInMs() > 0;

    clearTransportTransition();

    if(canFadeIn) {
        m_fadeController.invalidateActiveFade();
    }
    else {
        cancelAllFades();
    }

    if(hasPlaybackState(Engine::PlaybackState::Playing)) {
        setPhase(Playback::Phase::Playing, PhaseChangeReason::PlaybackStatePlaying);
    }
}

void AudioEngine::reconfigureActiveStreamBuffering(uint64_t positionMs)
{
    if(writingSource(m_currentTrack)) {
        m_fileWrite->reconfigure = true;
        return;
    }
    if(!rebuildCurrentTrackStreamAt(positionMs, 0, false, "buffering-reconfiguration")) {
        qCWarning(ENGINE) << "Failed to rebuild current stream after playback buffering reconfiguration:"
                          << "currentTrackId=" << m_currentTrack.id() << "currentItemId=" << m_currentTrackItemId
                          << "positionMs=" << positionMs;
    }
}

bool AudioEngine::rebuildCurrentTrackStreamAt(uint64_t positionMs, uint64_t requestId, bool preserveUpcomingCandidate,
                                              const char* reason)
{
    if(!m_currentTrack.isValid()) {
        return false;
    }

    const auto barrier = m_engineTaskQueue.barrierScope();

    const auto prevTrackStatus = m_trackStatus.load(std::memory_order_relaxed);
    const Track upcomingTrack  = preserveUpcomingCandidate ? m_upcomingTrackCandidate : Track{};
    const uint64_t upcomingId  = preserveUpcomingCandidate ? m_upcomingTrackCandidateItemId : 0;
    const bool pausePending    = m_phase == Playback::Phase::FadingToPause
                              || m_fadeController.state() == FadeState::FadingToPause || m_pendingAudiblePause.active;

    if(m_pipeline.hasOrphanStream()) {
        qCDebug(ENGINE) << "Rebuilding current stream during active transition:"
                        << "reason=" << reason << "currentTrackId=" << m_currentTrack.id()
                        << "currentItemId=" << m_currentTrackItemId;
    }

    if(isCrossfading(m_phase)) {
        qCDebug(ENGINE) << "Rebuilding current stream while crossfade state is active:"
                        << "reason=" << reason << "phase=" << Utils::Enum::toString(m_phase);
    }

    clearPendingAudiblePause();
    cancelFadesForReinit();
    if(pausePending) {
        qCDebug(ENGINE) << "Completing pending pause before current stream reconstruction:"
                        << "reason=" << reason << "currentTrackId=" << m_currentTrack.id()
                        << "currentItemId=" << m_currentTrackItemId;
        finalisePausedState();
    }
    clearPendingAudibleTrackCommit();
    clearAutoCrossfadeTailFadeState();
    clearAutoBoundaryFadeState(true);
    m_upcomingTrackCandidate       = {};
    m_upcomingTrackCandidateItemId = 0;
    clearAutoAdvanceState();
    clearPreparedCrossfadeTransition();
    discardPreparedGaplessTransition(true);
    clearPreparedNextTrackAndCancelPendingJobs();
    clearPendingAnalysisData();
    clearTrackEndLatch();
    m_transitions.setSeekInProgress(false);
    m_transitions.clearTrackEnding();
    m_positionCoordinator.clearGaplessHold();

    m_decoder.stopDecoding();
    cleanupActiveStream();

    if(!initDecoder(currentPlaybackItem(), false)) {
        updateTrackStatus(Engine::TrackStatus::Invalid);
        return false;
    }

    syncDecoderTrackMetadata();
    m_format = m_decoder.format();

    const AudioFormat oldInputFormat = m_pipeline.inputFormat();
    AudioFormat desiredOutput        = m_pipeline.predictOutputFormat(m_format);
    if(!desiredOutput.isValid()) {
        desiredOutput = m_format;
    }

    const AudioFormat currentOutput = m_pipeline.outputFormat();
    const bool inputFormatChanged   = oldInputFormat.isValid() && !Audio::inputFormatsMatch(oldInputFormat, m_format);
    const bool outputFormatChanged  = outputReinitRequired(currentOutput, desiredOutput);
    const bool hasOutput            = m_pipeline.hasOutput();

    if(!hasOutput || outputFormatChanged) {
        if(outputFormatChanged && hasOutput) {
            qCDebug(ENGINE) << "Current stream reconstruction requires output reinit:"
                            << "reason=" << reason;
            m_outputController.uninitOutput();
        }
        if(!m_outputController.initOutput(m_format, m_volume)) {
            updateTrackStatus(Engine::TrackStatus::Invalid);
            return false;
        }
    }
    else if(inputFormatChanged) {
        m_pipeline.applyInputFormat(m_format);
    }
    publishPlaybackOutputInfo();

    uint64_t clampedPositionMs{positionMs};
    if(m_currentTrack.duration() > 0) {
        clampedPositionMs = std::min<uint64_t>(clampedPositionMs, m_currentTrack.duration());
    }
    m_transitions.queueInitialSeek(clampedPositionMs, m_currentTrack.id(), requestId);

    if(!setupNewTrackStream(m_currentTrack, true)) {
        updateTrackStatus(Engine::TrackStatus::Invalid);
        return false;
    }

    m_upcomingTrackCandidate       = upcomingTrack;
    m_upcomingTrackCandidateItemId = upcomingId;
    updateAutoCrossfadeAlbumMatch();

    if(prevTrackStatus == Engine::TrackStatus::End) {
        updateTrackStatus(Engine::TrackStatus::Buffered);
    }

    return true;
}

void AudioEngine::reinitOutputForCurrentFormat()
{
    if(!m_format.isValid()) {
        return;
    }

    const auto barrier = m_engineTaskQueue.barrierScope();

    m_fadeController.invalidateActiveFade();

    if(m_pipeline.hasOrphanStream()) {
        qCWarning(ENGINE) << "Reinitializing output during active transition; forcing orphan cleanup";
        m_pipeline.cleanupOrphanImmediate();
    }

    if(isCrossfading(m_phase)) {
        qCWarning(ENGINE) << "Reinitializing output while crossfade state is active; forcing idle state";
    }

    clearAutoCrossfadeTailFadeState();
    clearAutoBoundaryFadeState();
    m_transitions.setSeekInProgress(false);
    clearPendingAnalysisData();

    const auto prevState   = playbackState();
    const bool wasPlaying  = prevState == Engine::PlaybackState::Playing;
    const bool wasPaused   = prevState == Engine::PlaybackState::Paused;
    const bool wasDecoding = m_decoder.isDecodeTimerActive();

    if(wasDecoding) {
        m_decoder.stopDecodeTimer();
    }

    if(wasPlaying || wasPaused) {
        cancelFadesForReinit();
        m_outputController.pauseOutputImmediate(false);
    }

    m_outputController.uninitOutput();
    if(!m_outputController.initOutput(m_format, m_volume)) {
        // An unavailable output shouldn't invalidate the decoded track
        clearPendingAudiblePause();
        clearTransportTransition();
        clearInputBufferingState(false);
        m_pipeline.pause();
        m_audioClock.setPaused();
        m_audioClock.stop();
        if(wasPlaying || wasPaused) {
            updatePlaybackState(Engine::PlaybackState::Paused);
        }
        return;
    }
    publishPlaybackOutputInfo();

    if(wasPlaying) {
        if(auto stream = m_decoder.activeStream()) {
            m_pipeline.sendStreamCommand(stream->id(), AudioStream::Command::Play);
        }
        m_pipeline.play();
    }

    if(wasDecoding || wasPlaying) {
        m_decoder.ensureDecodeTimerRunning();
    }
}

void AudioEngine::applyFadeResult(const FadeController::FadeResult& result)
{
    if((result.pauseNow || result.stopImmediateNow) && result.transportTransitionId != 0
       && result.transportTransitionId != m_activeTransportTransitionId) {
        return;
    }

    if(result.setPauseCurve) {
        m_pipeline.setFaderCurve(m_fadingValues.pause.curve);
    }
    if(result.stopImmediateNow) {
        clearTransportTransition();
        stopImmediate();
    }
    else if(result.pauseNow) {
        beginAudiblePauseCompletion(result.transportTransitionId);
    }
    if(result.loadTrack) {
        loadTrack({.track = *result.loadTrack, .itemId = std::exchange(m_pendingManualTrackItemId, uint64_t{0})},
                  false);
    }
}

void AudioEngine::beginAudiblePauseCompletion(const uint64_t transportTransitionId)
{
    clearInputBufferingState(false);
    const auto outputSnapshot = m_pipeline.outputQueueSnapshot();
    const auto outputFormat   = m_pipeline.outputFormat();

    m_decoder.stopDecodeTimer();
    m_pipeline.beginPauseDrain();
    clearPendingAnalysisData(true);
    Q_EMIT audiblePauseDrainStarted();
    updatePlaybackState(Engine::PlaybackState::Paused);

    m_pendingAudiblePause.active       = true;
    m_pendingAudiblePause.transitionId = transportTransitionId;
    m_pendingAudiblePause.serial       = ++m_nextPendingAudiblePauseSerial;
    m_pendingAudiblePause.startedAt    = std::chrono::steady_clock::now();
    m_pendingAudiblePause.watchdogMs   = audiblePauseWatchdogMs(m_playbackBufferLengthMs, outputSnapshot, outputFormat);

    maybeCompletePendingAudiblePause(m_pendingAudiblePause.serial);
}

void AudioEngine::maybeCompletePendingAudiblePause(const uint64_t serial)
{
    if(!m_pendingAudiblePause.active || m_pendingAudiblePause.serial != serial) {
        return;
    }

    if(m_pendingAudiblePause.transitionId != 0 && m_pendingAudiblePause.transitionId != m_activeTransportTransitionId) {
        clearPendingAudiblePause();
        return;
    }

    const auto outputSnapshot = m_pipeline.outputQueueSnapshot();
    const auto outputFormat   = m_pipeline.outputFormat();
    const bool drainComplete  = audiblePauseDrainComplete(outputSnapshot, outputFormat);
    const auto elapsedMs      = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()
                                                                                      - m_pendingAudiblePause.startedAt)
                                    .count();
    const bool watchdogExpired = m_pendingAudiblePause.watchdogMs > 0 && elapsedMs >= m_pendingAudiblePause.watchdogMs;

    updatePosition();

    if(!drainComplete && !watchdogExpired) {
        QTimer::singleShot(std::chrono::milliseconds{AudiblePauseDrainPollMs}, this,
                           [this, serial] { maybeCompletePendingAudiblePause(serial); });
        return;
    }

    if(!drainComplete && watchdogExpired) {
        const int queuedFrames = outputSnapshot.valid ? std::max(0, outputSnapshot.state.queuedFrames) : -1;
        const int delayMs = outputSnapshot.valid && std::isfinite(outputSnapshot.state.delay)
                              ? std::max(0, static_cast<int>(std::llround(outputSnapshot.state.delay
                                                                          * static_cast<double>(Time::MsPerSecond))))
                              : -1;
        qCWarning(ENGINE) << "Audible pause drain watchdog expired:"
                          << "watchdogMs=" << m_pendingAudiblePause.watchdogMs << "elapsedMs=" << elapsedMs
                          << "queuedFrames=" << queuedFrames << "delayMs=" << delayMs;
    }

    clearPendingAudiblePause();
    finalisePausedState();
}

void AudioEngine::finalisePausedState()
{
    updatePosition();
    clearTransportTransition();

    if(shouldSuspendPausedStream()) {
        suspendPausedStream();
        return;
    }

    m_pipeline.pause();
    m_fadeController.setState(FadeState::Idle);
    m_fadeController.setFadeOnNext(false);
    m_audioClock.setPaused();
    m_audioClock.stop();
    updatePlaybackState(Engine::PlaybackState::Paused);
    setPhase(Playback::Phase::Paused, PhaseChangeReason::PlaybackStatePaused);
    Q_EMIT audiblePauseDrainCompleted();
}

bool AudioEngine::shouldSuspendPausedStream() const
{
    return m_currentTrack.isRemote() && m_decoder.isValid() && !m_decoder.isSeekable();
}

void AudioEngine::suspendPausedStream()
{
    qCInfo(ENGINE) << "Suspending paused remote stream:"
                   << "trackId=" << m_currentTrack.id() << "itemId=" << m_currentTrackItemId
                   << "generation=" << m_trackGeneration;

    clearInputBufferingState(false);
    clearAutoCrossfadeTailFadeState();
    clearAutoBoundaryFadeState();
    clearAutoAdvanceState();
    clearPendingManualRemoteCrossfade(true);
    m_pendingManualTrackItemId = 0;
    clearPendingAnalysisData();
    clearPendingAudibleTrackCommit();
    m_transitions.setSeekInProgress(false);
    m_transitions.clearTrackEnding();

    m_decoder.stopDecoding();
    m_pipeline.stopPlayback();
    cleanupDecoderActiveStreamFromPipeline(false);
    m_pipeline.cleanupOrphanImmediate();
    m_outputController.uninitOutput();

    clearPreparedNextTrackAndCancelPendingJobs();
    m_decoder.reset();
    resetStreamToTrackOrigin();

    m_pausedStreamSuspended = true;
    m_fadeController.setState(FadeState::Idle);
    m_fadeController.setFadeOnNext(false);
    m_audioClock.setPaused();
    m_audioClock.stop();
    updatePlaybackState(Engine::PlaybackState::Paused);
    Q_EMIT audiblePauseDrainCompleted();
}

void AudioEngine::clearPendingAudiblePause()
{
    m_pendingAudiblePause.active       = false;
    m_pendingAudiblePause.transitionId = 0;
    m_pendingAudiblePause.watchdogMs   = 0;
}

bool AudioEngine::cancelPendingAudiblePause()
{
    if(!m_pendingAudiblePause.active) {
        return false;
    }

    clearPendingAudiblePause();
    clearTransportTransition();

    m_fadeController.applyPlayFade(Engine::PlaybackState::Paused, m_fadingEnabled, m_fadingValues, m_volume);
    m_decoder.startDecoding();
    m_pipeline.play();

    updatePosition();
    m_audioClock.start();
    updatePlaybackState(Engine::PlaybackState::Playing);
    return true;
}

void AudioEngine::handlePipelineFadeEvent(const AudioPipeline::FadeEvent& event)
{
    const bool fadeOut = event.type == OutputFader::CompletionType::FadeOutComplete;
    applyFadeResult(m_fadeController.handlePipelineFadeEvent(fadeOut, event.token));
}

void AudioEngine::syncDecoderTrackMetadata()
{
    if(hasStagedPreparedGaplessDecoder()) {
        return;
    }
    if(!m_decoder.refreshTrackMetadata()) {
        return;
    }

    const Track changedTrack = m_decoder.track();
    if(!changedTrack.isValid()) {
        return;
    }

    m_currentTrack = changedTrack;
    updateAutoCrossfadeAlbumMatch();
    setStreamToTrackOriginForTrack(changedTrack);
    updateCurrentStreamReadLimit();
    if(changedTrack.bitrate() >= MinLiveBitrateKbps) {
        publishBitrate(changedTrack.bitrate());
    }
    Q_EMIT trackChanged(changedTrack);
}

void AudioEngine::syncTimedTrackMetadata(const AudioStreamPtr& stream, uint64_t sourcePositionMs)
{
    const auto changed = stream->takeTimedTrackChange(sourcePositionMs);
    if(!changed || !changed->isValid() || !sameTrackIdentity(m_currentTrack, *changed)
       || changed->sameDataAs(m_currentTrack)) {
        return;
    }

    m_currentTrack = *changed;
    updateAutoCrossfadeAlbumMatch();
    stream->setTrack(*changed);
    if(changed->bitrate() >= MinLiveBitrateKbps) {
        publishBitrate(changed->bitrate());
    }
    Q_EMIT trackChanged(*changed);
}

void AudioEngine::publishBitrate(int bitrate)
{
    const int clampedBitrate = std::max(0, bitrate);
    if(m_lastReportedBitrate == clampedBitrate) {
        return;
    }

    m_lastReportedBitrate = clampedBitrate;
    Q_EMIT bitrateChanged(clampedBitrate);
}

void AudioEngine::syncDecoderBitrate()
{
    if(!m_decoder.isValid()) {
        return;
    }

    if(m_vbrUpdateIntervalMs <= 0) {
        return;
    }

    int bitrate{0};
    if(const auto stream = m_decoder.activeStream()) {
        bitrate = stream->audibleWindowBitrate(LiveBitrateWindowMs);
    }

    if(bitrate >= MinLiveBitrateKbps) {
        const auto now = std::chrono::steady_clock::now();
        if(m_lastVbrUpdateAt != std::chrono::steady_clock::time_point{}
           && (now - m_lastVbrUpdateAt) < std::chrono::milliseconds{m_vbrUpdateIntervalMs}) {
            return;
        }

        m_lastVbrUpdateAt = now;
        publishBitrate(bitrate);
    }
}

AudioStreamPtr AudioEngine::currentTrackTimingStream() const
{
    const bool stagedPreparedGaplessDecoder
        = m_preparedGaplessTransition.active && m_preparedGaplessTransition.sourceGeneration == m_trackGeneration
       && m_preparedGaplessTransition.decoderAdopted && m_preparedGaplessTransition.preCommitTimingStream;
    if(stagedPreparedGaplessDecoder) {
        return m_preparedGaplessTransition.preCommitTimingStream;
    }

    return m_decoder.activeStream();
}

void AudioEngine::scheduleGaplessBoundaryStallDiagnostic(uint64_t generation, StreamId currentStreamId,
                                                         StreamId preparedStreamId)
{
    const auto delay = std::chrono::milliseconds{gaplessBoundaryWatchdogDelayMs(m_playbackBufferLengthMs)};
    QTimer::singleShot(delay, this, [this, generation, currentStreamId, preparedStreamId] {
        if(generation != m_trackGeneration || !m_preparedGaplessTransition.active
           || m_preparedGaplessTransition.sourceGeneration != generation
           || m_preparedGaplessTransition.streamId != preparedStreamId
           || !m_autoAdvanceState.boundaryPendingUntilAudible) {
            return;
        }

        if(!hasPlaybackState(Engine::PlaybackState::Playing)) {
            qCDebug(ENGINE) << "Gapless handoff diagnostic suppressed while transport is not playing:"
                            << "trackId=" << m_currentTrack.id() << "generation=" << generation
                            << "preparedStreamId=" << preparedStreamId;
            return;
        }

        logGaplessBoundaryDiagnostic("boundary watchdog expired", currentStreamId, preparedStreamId);
    });
}

void AudioEngine::logGaplessBoundaryDiagnostic(const char* reason, StreamId triggerCurrentStreamId,
                                               StreamId triggerPreparedStreamId) const
{
    const auto pipelineStatus = m_pipeline.currentStatus();
    const auto outputSnapshot = m_pipeline.outputQueueSnapshot();
    const auto activeStream   = m_decoder.activeStream();
    const auto timingStream   = currentTrackTimingStream();

    const StreamId activeStreamId = activeStream ? activeStream->id() : InvalidStreamId;
    const StreamId timingStreamId = timingStream ? timingStream->id() : InvalidStreamId;
    const StreamId preparedStreamId
        = m_preparedGaplessTransition.active ? m_preparedGaplessTransition.streamId : InvalidStreamId;
    const StreamId audibleOutputStreamId = m_pipeline.audibleOutputStreamId();

    AudioStreamPtr preparedStream;
    if(preparedStreamId != InvalidStreamId) {
        if(activeStream && activeStream->id() == preparedStreamId) {
            preparedStream = activeStream;
        }
        else if(m_preparedNext && m_preparedNext->preparedStream
                && m_preparedNext->preparedStream->id() == preparedStreamId) {
            preparedStream = m_preparedNext->preparedStream;
        }
    }

    const int backendQueuedFrames = outputSnapshot.valid ? std::max(0, outputSnapshot.state.queuedFrames) : -1;
    const int backendFreeFrames   = outputSnapshot.valid ? std::max(0, outputSnapshot.state.freeFrames) : -1;
    const int backendBufferFrames = outputSnapshot.valid ? std::max(0, outputSnapshot.bufferFrames) : -1;
    const double backendDelayS    = outputSnapshot.valid ? outputSnapshot.state.delay : -1.0;

    qCWarning(ENGINE) << "Gapless handoff diagnostic:" << reason << "trackId=" << m_currentTrack.id()
                      << "generation=" << m_trackGeneration
                      << "mode=" << static_cast<int>(effectiveAutoTransitionMode())
                      << "boundarySeen=" << m_autoAdvanceState.boundaryAnchorSeen
                      << "boundaryPending=" << m_autoAdvanceState.boundaryPendingUntilAudible
                      << "preparedActive=" << m_preparedGaplessTransition.active
                      << "decoderAdopted=" << m_preparedGaplessTransition.decoderAdopted
                      << "triggerCurrentStreamId=" << triggerCurrentStreamId
                      << "triggerPreparedStreamId=" << triggerPreparedStreamId << "activeStreamId=" << activeStreamId
                      << "timingStreamId=" << timingStreamId << "preparedStreamId=" << preparedStreamId
                      << "audibleOutputStreamId=" << audibleOutputStreamId
                      << "renderedStreamId=" << pipelineStatus.renderedSegment.streamId
                      << "renderedFrames=" << pipelineStatus.renderedSegment.outputFrames
                      << "positionMs=" << pipelineStatus.position
                      << "positionMapped=" << pipelineStatus.positionIsMapped
                      << "backendQueuedFrames=" << backendQueuedFrames << "backendFreeFrames=" << backendFreeFrames
                      << "backendBufferFrames=" << backendBufferFrames << "backendDelayS=" << backendDelayS
                      << "currentBufferedMs=" << (activeStream ? activeStream->bufferedDurationMs() : 0)
                      << "currentEndOfInput=" << (activeStream ? activeStream->endOfInput() : false)
                      << "currentBufferEmpty=" << (activeStream ? activeStream->bufferEmpty() : true) << "currentState="
                      << static_cast<int>(activeStream ? activeStream->state() : AudioStream::State::Stopped)
                      << "preparedBufferedMs=" << (preparedStream ? preparedStream->bufferedDurationMs() : 0)
                      << "preparedState="
                      << static_cast<int>(preparedStream ? preparedStream->state() : AudioStream::State::Stopped);
}

void AudioEngine::publishPosition(uint64_t sourcePositionMs, uint64_t outputDelayMs, double delayToSourceScale,
                                  AudioClock::UpdateMode mode, bool emitNow)
{
    m_audioClock.applyPosition(sourcePositionMs, outputDelayMs, delayToSourceScale, m_trackGeneration, mode, emitNow);
    if(mode == AudioClock::UpdateMode::Discontinuity) {
        m_positionCoordinator.notePublishedDiscontinuity(sourcePositionMs);
    }
}

void AudioEngine::updatePositionContext(uint64_t timelineEpoch)
{
    const uint64_t trackGeneration = m_trackGeneration;
    const uint64_t seekRequestId   = m_lastAppliedSeekRequestId;

    if(trackGeneration == m_positionContextTrackGeneration && timelineEpoch == m_positionContextTimelineEpoch
       && seekRequestId == m_positionContextSeekRequestId) {
        return;
    }

    m_positionContextTrackGeneration = trackGeneration;
    m_positionContextTimelineEpoch   = timelineEpoch;
    m_positionContextSeekRequestId   = seekRequestId;

    Q_EMIT positionContextChanged(trackGeneration, timelineEpoch, seekRequestId);
}

void AudioEngine::maybeBeginAutoCrossfadeTailFadeOut(const AudioStreamPtr& stream, uint64_t relativePosMs)
{
    if(!stream || !hasPlaybackState(Engine::PlaybackState::Playing)) {
        return;
    }

    if(m_transitions.autoTransitionMode() != AutoTransitionMode::Crossfade) {
        return;
    }

    const int fadeOutMs    = std::max(0, m_crossfadingValues.autoChange.effectiveOutMs());
    const int fadeInMs     = std::max(0, m_crossfadingValues.autoChange.effectiveInMs());
    const int overlapMs    = std::min(fadeOutMs, fadeInMs);
    const int preOverlapMs = std::max(0, fadeOutMs - overlapMs);

    if(preOverlapMs <= 0) {
        return;
    }

    if(m_fadeController.hasPendingFade() || m_pipeline.hasOrphanStream()) {
        return;
    }

    const StreamId streamId = stream->id();
    if(m_autoCrossfadeTailFadeActive && m_autoCrossfadeTailFadeGeneration == m_trackGeneration
       && m_autoCrossfadeTailFadeStreamId == streamId) {
        return;
    }

    if(m_currentTrack.duration() == 0 || relativePosMs >= m_currentTrack.duration()) {
        return;
    }

    const uint64_t remainingTrackMs = m_currentTrack.duration() - relativePosMs;
    const int remainingWindowMs
        = static_cast<int>(std::min<uint64_t>(remainingTrackMs, std::numeric_limits<int>::max()));

    const int tailFadeOutMs = std::min(fadeOutMs, remainingWindowMs);
    if(tailFadeOutMs <= 0) {
        return;
    }

    // Use a solo tail fade so the fade is audible before the next track starts
    // Overlap fade is started at switch time
    stream->setFadeCurve(Engine::FadeCurve::Linear);
    m_pipeline.sendStreamCommand(streamId, AudioStream::Command::StartFadeOut, tailFadeOutMs);

    m_autoCrossfadeTailFadeActive     = true;
    m_autoCrossfadeTailFadeStreamId   = streamId;
    m_autoCrossfadeTailFadeGeneration = m_trackGeneration;
}

void AudioEngine::maybeBeginAutoBoundaryFadeOut(uint64_t relativePosMs)
{
    if(!hasPlaybackState(Engine::PlaybackState::Playing)) {
        return;
    }

    if(effectiveAutoTransitionMode() != AutoTransitionMode::BoundaryFade) {
        return;
    }

    const auto& boundarySpec = m_fadingValues.boundary;
    if(!boundarySpec.enabled) {
        return;
    }

    const int fadeOutMs = std::max(0, boundarySpec.effectiveOutMs());
    if(fadeOutMs <= 0) {
        return;
    }

    if(m_fadeController.hasPendingFade()) {
        return;
    }

    if(m_autoBoundaryFadeActive && m_autoBoundaryFadeGeneration == m_trackGeneration) {
        return;
    }

    if(m_currentTrack.duration() == 0 || relativePosMs >= m_currentTrack.duration()) {
        return;
    }

    const uint64_t remainingTrackMs = m_currentTrack.duration() - relativePosMs;
    const int remainingWindowMs
        = static_cast<int>(std::min<uint64_t>(remainingTrackMs, std::numeric_limits<int>::max()));
    if(remainingWindowMs > fadeOutMs) {
        return;
    }

    const int tailFadeOutMs = std::min(fadeOutMs, remainingWindowMs);

    if(tailFadeOutMs <= 0) {
        return;
    }

    m_pipeline.setFaderCurve(boundarySpec.curve);
    m_pipeline.faderFadeOut(tailFadeOutMs, 1.0, 0);
    m_autoBoundaryFadeActive     = true;
    m_autoBoundaryFadeGeneration = m_trackGeneration;
}

void AudioEngine::applyAutoBoundaryFadeIn(const bool allowFadeInOnly)
{
    if(!allowFadeInOnly && !m_autoBoundaryFadeActive) {
        return;
    }

    const int fadeInMs = std::max(0, m_fadingValues.boundary.effectiveInMs());
    m_pipeline.setFaderCurve(m_fadingValues.boundary.curve);
    m_pipeline.faderFadeIn(fadeInMs, 1.0, 0);
    clearAutoBoundaryFadeState();
}

void AudioEngine::clearAutoCrossfadeTailFadeState()
{
    m_autoCrossfadeTailFadeActive     = false;
    m_autoCrossfadeTailFadeStreamId   = InvalidStreamId;
    m_autoCrossfadeTailFadeGeneration = 0;
}

void AudioEngine::clearAutoBoundaryFadeState(bool restoreOutput)
{
    if(restoreOutput && m_autoBoundaryFadeActive) {
        m_pipeline.faderFadeIn(0, 1.0, 0);
    }

    m_autoBoundaryFadeActive     = false;
    m_autoBoundaryFadeGeneration = 0;
}

void AudioEngine::clearAutoAdvanceState()
{
    m_autoAdvanceState = AutoAdvanceState{
        .generation                  = m_trackGeneration,
        .boundedSegmentDrainDeadline = std::nullopt,
    };
    m_drainFillPrepareDiagnostic = {};
}

void AudioEngine::rememberAutoTransitionMode(const AutoTransitionMode mode)
{
    if(mode == AutoTransitionMode::None) {
        return;
    }

    m_autoAdvanceState.generation = m_trackGeneration;
    m_autoAdvanceState.mode       = mode;
}

AudioEngine::AutoTransitionMode AudioEngine::effectiveAutoTransitionMode() const
{
    const auto liveMode = m_transitions.autoTransitionMode();
    if(liveMode != AutoTransitionMode::None) {
        return liveMode;
    }

    if(m_autoAdvanceState.generation != m_trackGeneration) {
        return AutoTransitionMode::None;
    }

    return m_autoAdvanceState.mode;
}

AudioEngine::AutoTransitionMode AudioEngine::configuredTrackEndAutoTransitionMode() const
{
    const auto configuredMode = configuredTrackEndAutoTransitionMode(m_currentTrack);
    if(configuredMode == AutoTransitionMode::Crossfade
       && (TrackPlayback::crossfadingDisabled(m_upcomingTrackCandidate)
           || (m_skipAutoCrossfadeSameAlbum && m_upcomingTrackCandidate.isValid() && m_autoCrossfadeAlbumMatches))) {
        return AutoTransitionMode::Gapless;
    }

    return configuredMode;
}

AudioEngine::AutoTransitionMode AudioEngine::configuredTrackEndAutoTransitionMode(const Track& track) const
{
    if(!m_trackEndAutoTransitionEnabled) {
        return AutoTransitionMode::None;
    }

    const bool crossfadeConfigured   = m_crossfadeEnabled && !TrackPlayback::crossfadingDisabled(track)
                                    && m_crossfadingValues.autoChange.isConfigured();
    const uint64_t trackDurationMs   = track.duration();
    const bool trackDurationKnown    = trackDurationMs > 0;
    const uint64_t crossfadeWindowMs = static_cast<uint64_t>(std::max(
        {0, m_crossfadingValues.autoChange.effectiveOutMs(), 0, m_crossfadingValues.autoChange.effectiveInMs()}));
    if(crossfadeConfigured && (!trackDurationKnown || trackDurationMs >= crossfadeWindowMs)) {
        return AutoTransitionMode::Crossfade;
    }

    const bool boundaryFadeConfigured   = m_fadingEnabled && m_fadingValues.boundary.isConfigured();
    const uint64_t boundaryFadeWindowMs = static_cast<uint64_t>(std::max(0, m_fadingValues.boundary.effectiveOutMs()));
    if(boundaryFadeConfigured && (!trackDurationKnown || trackDurationMs >= boundaryFadeWindowMs)) {
        return AutoTransitionMode::BoundaryFade;
    }

    return AutoTransitionMode::Gapless;
}

void AudioEngine::updateAutoCrossfadeAlbumMatch()
{
    m_autoCrossfadeAlbumMatches = false;

    if(!m_currentTrack.isValid() || !m_upcomingTrackCandidate.isValid() || !m_autoCrossfadeAlbumGroupScript.isValid()) {
        return;
    }

    const QString currentGroup
        = m_autoCrossfadeAlbumGroupParser.evaluate(m_autoCrossfadeAlbumGroupScript, m_currentTrack);
    if(currentGroup.isEmpty()) {
        return;
    }

    const QString upcomingGroup
        = m_autoCrossfadeAlbumGroupParser.evaluate(m_autoCrossfadeAlbumGroupScript, m_upcomingTrackCandidate);
    m_autoCrossfadeAlbumMatches = !upcomingGroup.isEmpty() && currentGroup == upcomingGroup;
}

uint64_t AudioEngine::scaledPlaybackDelayMs() const
{
    return scaledDelayMs(m_pipeline.playbackDelayMs(), m_pipeline.playbackDelayToTrackScale());
}

uint64_t AudioEngine::scaledTransitionDelayMs() const
{
    return scaledDelayMs(m_pipeline.transitionPlaybackDelayMs(), m_pipeline.playbackDelayToTrackScale());
}

uint64_t AudioEngine::boundaryCrossfadeOverlapMs() const
{
    if(m_crossfadeSwitchPolicy != Engine::CrossfadeSwitchPolicy::Boundary
       || configuredTrackEndAutoTransitionMode() != AutoTransitionMode::Crossfade) {
        return 0;
    }

    const uint64_t fadeOutMs = static_cast<uint64_t>(std::max(0, m_crossfadingValues.autoChange.effectiveOutMs()));
    const uint64_t fadeInMs  = static_cast<uint64_t>(std::max(0, m_crossfadingValues.autoChange.effectiveInMs()));
    return std::min(fadeOutMs, fadeInMs);
}

uint64_t AudioEngine::transitionReserveMs() const
{
    const auto reserveMs             = static_cast<uint64_t>(std::max(1, m_playbackBufferLengthMs));
    const uint64_t boundaryOverlapMs = boundaryCrossfadeOverlapMs();
    if(boundaryOverlapMs == 0) {
        return reserveMs;
    }

    const uint64_t outputDelayMs = std::max(scaledPlaybackDelayMs(), scaledTransitionDelayMs());
    const auto requiredReserveMs
        = saturatingAdd(saturatingAdd(boundaryOverlapMs, outputDelayMs), PrefillSafetyMarginMs);
    return std::max(reserveMs, requiredReserveMs);
}

uint64_t AudioEngine::aggressivePreparedPrefillMs() const
{
    return std::max(preferredPreparedPrefillMs(), transitionReserveMs());
}

Engine::PlaybackItem AudioEngine::autoAdvanceTargetTrack() const
{
    const auto currentItem = currentPlaybackItem();

    if(m_upcomingTrackCandidate.isValid() && !samePlaybackItem(upcomingTrackCandidateItem(), currentItem)) {
        return upcomingTrackCandidateItem();
    }

    if(m_preparedCrossfadeTransition.active && m_preparedCrossfadeTransition.sourceGeneration == m_trackGeneration
       && m_preparedCrossfadeTransition.targetTrack.isValid()
       && !samePlaybackItem(preparedCrossfadeTargetItem(), currentItem)) {
        return preparedCrossfadeTargetItem();
    }

    if(m_preparedGaplessTransition.active && m_preparedGaplessTransition.sourceGeneration == m_trackGeneration
       && m_preparedGaplessTransition.targetTrack.isValid()
       && !samePlaybackItem(preparedGaplessTargetItem(), currentItem)) {
        return preparedGaplessTargetItem();
    }

    if(m_preparedNext && m_preparedNext->item.track.isValid() && !samePlaybackItem(m_preparedNext->item, currentItem)) {
        return m_preparedNext->item;
    }

    return {};
}

void AudioEngine::maybeLogDrainFillPrepareGate(const AudioStreamPtr& stream, const TrackEndingResult& result)
{
    if(!stream) {
        return;
    }

    if(!result.aboutToFinish && !result.readyToSwitch && !result.boundaryReached && !result.endReached) {
        return;
    }

    if(!m_upcomingTrackCandidate.isValid() || !supportsAutomaticPreparation(m_currentTrack)
       || !supportsAutomaticPreparation(m_upcomingTrackCandidate)) {
        logDrainFillPrepareDiagnostic(DrainFillPrepareDiagnosticReason::NoUpcomingCandidate, stream);
        return;
    }

    if(samePlaybackItem(upcomingTrackCandidateItem(), currentPlaybackItem())) {
        logDrainFillPrepareDiagnostic(DrainFillPrepareDiagnosticReason::CandidateMatchesCurrent, stream);
        return;
    }

    if(isMultiTrackFileTransition(m_currentTrack, m_upcomingTrackCandidate)) {
        logDrainFillPrepareDiagnostic(DrainFillPrepareDiagnosticReason::MultiTrackFileTransition, stream);
        return;
    }

    if(configuredTrackEndAutoTransitionMode() == AutoTransitionMode::None) {
        logDrainFillPrepareDiagnostic(DrainFillPrepareDiagnosticReason::AutoTransitionDisabled, stream);
        return;
    }

    if(!stream->endOfInput()) {
        logDrainFillPrepareDiagnostic(DrainFillPrepareDiagnosticReason::WaitingForEndOfInput, stream,
                                      aggressivePreparedPrefillMs());
    }
}

void AudioEngine::logDrainFillPrepareDiagnostic(DrainFillPrepareDiagnosticReason reason, const AudioStreamPtr& stream,
                                                uint64_t prefillTargetMs)
{
    const int candidateTrackId = m_upcomingTrackCandidate.id();
    if(m_drainFillPrepareDiagnostic.generation == m_trackGeneration && m_drainFillPrepareDiagnostic.reason == reason
       && m_drainFillPrepareDiagnostic.candidateTrackId == candidateTrackId) {
        return;
    }

    m_drainFillPrepareDiagnostic = {
        .generation       = m_trackGeneration,
        .reason           = reason,
        .candidateTrackId = candidateTrackId,
    };

    const auto preparedStream = (m_preparedNext ? m_preparedNext->preparedStream : AudioStreamPtr{});
    const auto relativePosMs
        = stream ? relativeTrackPositionMs(stream->positionMs(), m_streamToTrackOriginMs, m_currentTrack.offset()) : 0;

    qCDebug(ENGINE) << "Gapless drain-fill preparation state:"
                    << "reason=" << Utils::Enum::toString(reason) << "trackId=" << m_currentTrack.id()
                    << "generation=" << m_trackGeneration << "trackPosMs=" << relativePosMs
                    << "trackDurationMs=" << m_currentTrack.duration()
                    << "currentStreamId=" << (stream ? stream->id() : InvalidStreamId)
                    << "streamEndOfInput=" << (stream ? stream->endOfInput() : false)
                    << "streamBufferEmpty=" << (stream ? stream->bufferEmpty() : true)
                    << "streamBufferedMs=" << (stream ? stream->bufferedDurationMs() : 0)
                    << "candidateTrackId=" << candidateTrackId << "candidateItemId=" << m_upcomingTrackCandidateItemId
                    << "preparedTrackId=" << (m_preparedNext ? m_preparedNext->item.track.id() : 0)
                    << "preparedItemId=" << (m_preparedNext ? m_preparedNext->item.itemId : 0)
                    << "preparedStreamBufferedMs=" << (preparedStream ? preparedStream->bufferedDurationMs() : 0)
                    << "drainPrepareRequested=" << m_autoAdvanceState.drainPrepareRequested
                    << "configuredMode=" << Utils::Enum::toString(configuredTrackEndAutoTransitionMode())
                    << "effectiveMode=" << Utils::Enum::toString(effectiveAutoTransitionMode())
                    << "prefillTargetMs=" << prefillTargetMs;
}

void AudioEngine::maybePrepareUpcomingTrackForDrainFill(const AudioStreamPtr& stream)
{
    if(!stream || !stream->endOfInput()) {
        return;
    }

    if(!m_upcomingTrackCandidate.isValid() || !supportsAutomaticPreparation(m_currentTrack)
       || !supportsAutomaticPreparation(m_upcomingTrackCandidate)) {
        logDrainFillPrepareDiagnostic(DrainFillPrepareDiagnosticReason::NoUpcomingCandidate, stream);
        return;
    }

    if(samePlaybackItem(upcomingTrackCandidateItem(), currentPlaybackItem())) {
        logDrainFillPrepareDiagnostic(DrainFillPrepareDiagnosticReason::CandidateMatchesCurrent, stream);
        return;
    }

    const auto configuredMode = configuredTrackEndAutoTransitionMode();
    if(configuredMode == AutoTransitionMode::None) {
        logDrainFillPrepareDiagnostic(DrainFillPrepareDiagnosticReason::AutoTransitionDisabled, stream);
        return;
    }

    if(m_autoAdvanceState.generation != m_trackGeneration) {
        clearAutoAdvanceState();
    }

    if(m_autoAdvanceState.mode == AutoTransitionMode::None) {
        rememberAutoTransitionMode(configuredMode);
    }

    if(isMultiTrackFileTransition(m_currentTrack, m_upcomingTrackCandidate)) {
        logDrainFillPrepareDiagnostic(DrainFillPrepareDiagnosticReason::MultiTrackFileTransition, stream);
        return;
    }

    if(m_preparedCrossfadeTransition.active && m_preparedCrossfadeTransition.sourceGeneration == m_trackGeneration
       && samePlaybackItem(preparedCrossfadeTargetItem(), upcomingTrackCandidateItem())) {
        logDrainFillPrepareDiagnostic(DrainFillPrepareDiagnosticReason::PreparedCrossfadeAlreadyActive, stream);
        return;
    }

    if(m_preparedGaplessTransition.active && m_preparedGaplessTransition.sourceGeneration == m_trackGeneration
       && samePlaybackItem(preparedGaplessTargetItem(), upcomingTrackCandidateItem())) {
        logDrainFillPrepareDiagnostic(DrainFillPrepareDiagnosticReason::PreparedGaplessAlreadyActive, stream);
        return;
    }

    const uint64_t aggressivePrefillMs = aggressivePreparedPrefillMs();
    if(m_preparedNext && samePlaybackItem(m_preparedNext->item, upcomingTrackCandidateItem())
       && m_preparedNext->format.isValid() && m_preparedNext->preparedStream) {
        // Early preparation can finish before the transition mode is known
        logDrainFillPrepareDiagnostic(DrainFillPrepareDiagnosticReason::AlreadyBuffered, stream, aggressivePrefillMs);
        if(configuredMode == AutoTransitionMode::Gapless || configuredMode == AutoTransitionMode::BoundaryFade) {
            armPreparedGaplessTransition(upcomingTrackCandidateItem(), m_trackGeneration);
        }
        return;
    }

    if(m_autoAdvanceState.drainPrepareRequested || m_autoAdvanceState.drainPrepareAttempted) {
        logDrainFillPrepareDiagnostic(DrainFillPrepareDiagnosticReason::AlreadyRequested, stream, aggressivePrefillMs);
        return;
    }

    m_autoAdvanceState.generation            = m_trackGeneration;
    m_autoAdvanceState.drainPrepareRequested = true;
    m_autoAdvanceState.drainPrepareAttempted = true;

    clearPreparedNextTrack();
    enqueuePrepareNextTrack(upcomingTrackCandidateItem(), 0, aggressivePrefillMs);
    logDrainFillPrepareDiagnostic(DrainFillPrepareDiagnosticReason::Enqueued, stream, aggressivePrefillMs);
}

void AudioEngine::noteOverlapStartAnchor()
{
    m_autoAdvanceState.generation             = m_trackGeneration;
    m_autoAdvanceState.overlapStartAnchorSeen = true;
}

void AudioEngine::noteOverlapMidpointAnchor()
{
    m_autoAdvanceState.generation                = m_trackGeneration;
    m_autoAdvanceState.overlapMidpointAnchorSeen = true;
}

void AudioEngine::noteBoundaryAnchor()
{
    m_autoAdvanceState.generation         = m_trackGeneration;
    m_autoAdvanceState.boundaryAnchorSeen = true;
}

Engine::TrackCommitContext AudioEngine::makeTrackCommitContext(const Engine::TransitionMode mode,
                                                               const uint64_t audibleDelayMs) const
{
    return Engine::TrackCommitContext{
        .track          = m_currentTrack,
        .decoder        = m_decoderName,
        .itemId         = m_currentTrackItemId,
        .generation     = m_trackGeneration,
        .mode           = mode,
        .audibleDelayMs = audibleDelayMs,
    };
}

void AudioEngine::clearPendingAudibleTrackCommit()
{
    m_pendingAudibleTrackCommit = {};
}

void AudioEngine::finaliseTrackCommitCleanup()
{
    if(samePlaybackItem(upcomingTrackCandidateItem(), currentPlaybackItem())) {
        m_upcomingTrackCandidate       = {};
        m_upcomingTrackCandidateItemId = 0;
    }

    clearAutoAdvanceState();
}

void AudioEngine::finaliseTrackCommit(const Engine::TransitionMode mode, const uint64_t audibleDelayMs)
{
    finaliseTrackCommitCleanup();
    publishPlaybackOutputInfo();
    Q_EMIT trackCommitted(makeTrackCommitContext(mode, audibleDelayMs));
}

bool AudioEngine::finaliseTrackCommitWhenAudible(const Engine::TransitionMode mode, const StreamId streamId)
{
    if(streamId == InvalidStreamId) {
        finaliseTrackCommit(mode);
        return true;
    }

    finaliseTrackCommitCleanup();
    m_pendingAudibleTrackCommit = {
        .active   = true,
        .context  = makeTrackCommitContext(mode),
        .streamId = streamId,
    };

    qCDebug(ENGINE) << "Deferring track commit until prepared stream becomes audible:"
                    << "trackId=" << m_currentTrack.id() << "itemId=" << m_currentTrackItemId
                    << "generation=" << m_trackGeneration << "streamId=" << streamId;
    return false;
}

void AudioEngine::maybeEmitPendingAudibleTrackCommit(const StreamId audibleOutputStreamId)
{
    if(!m_pendingAudibleTrackCommit.active || audibleOutputStreamId == InvalidStreamId
       || audibleOutputStreamId != m_pendingAudibleTrackCommit.streamId) {
        return;
    }

    const auto context = m_pendingAudibleTrackCommit.context;
    clearPendingAudibleTrackCommit();

    qCDebug(ENGINE) << "Deferred track commit released after prepared stream became audible:"
                    << "trackId=" << context.track.id() << "itemId=" << context.itemId
                    << "generation=" << context.generation << "streamId=" << audibleOutputStreamId;
    publishPlaybackOutputInfo();
    Q_EMIT trackCommitted(context);
}

void AudioEngine::tryAutoAdvanceCommit()
{
    const Engine::PlaybackItem target = autoAdvanceTargetTrack();
    if(!target.isValid() || m_autoAdvanceState.generation != m_trackGeneration) {
        return;
    }

    const bool waitingForDrainPrepare = m_autoAdvanceState.drainPrepareRequested;

    switch(effectiveAutoTransitionMode()) {
        case AutoTransitionMode::Crossfade: {
            const bool overlapStartAnchorSeen    = m_autoAdvanceState.overlapStartAnchorSeen;
            const bool overlapMidpointAnchorSeen = m_autoAdvanceState.overlapMidpointAnchorSeen;
            const bool boundarySeen              = m_autoAdvanceState.boundaryAnchorSeen;

            if(!boundarySeen && !overlapStartAnchorSeen && !overlapMidpointAnchorSeen) {
                return;
            }

            const bool armedPreparedCrossfade = armPreparedCrossfadeTransition(target, m_trackGeneration);
            const bool commitAnchorSeen
                = (m_crossfadeSwitchPolicy == Engine::CrossfadeSwitchPolicy::OverlapStart && overlapStartAnchorSeen)
               || (m_crossfadeSwitchPolicy == Engine::CrossfadeSwitchPolicy::OverlapMidpoint
                   && overlapMidpointAnchorSeen);

            if(commitAnchorSeen && armedPreparedCrossfade && commitPreparedCrossfadeTransition(target)) {
                return;
            }

            if(!boundarySeen) {
                return;
            }

            if(armedPreparedCrossfade && commitPreparedCrossfadeTransition(target)) {
                return;
            }

            if(waitingForDrainPrepare) {
                if(target.track.isRemote()) {
                    return;
                }
                cancelPendingPrepareJobs();
            }

            const bool preparedImmediately = prepareNextTrackImmediate(target, aggressivePreparedPrefillMs());
            const bool armedImmediately
                = preparedImmediately && armPreparedCrossfadeTransition(target, m_trackGeneration);

            if(armedImmediately && commitPreparedCrossfadeTransition(target)) {
                return;
            }

            loadTrack(target, false);
            return;
        }
        case AutoTransitionMode::Gapless:
        case AutoTransitionMode::BoundaryFade: {
            const bool armedPreparedGapless = armPreparedGaplessTransition(target, m_trackGeneration);

            if(!m_autoAdvanceState.boundaryAnchorSeen) {
                return;
            }

            if(armedPreparedGapless && commitPreparedGaplessTransition(target)) {
                return;
            }

            if(waitingForDrainPrepare) {
                if(target.track.isRemote()) {
                    return;
                }
                cancelPendingPrepareJobs();
            }

            if(prepareNextTrackImmediate(target, aggressivePreparedPrefillMs())
               && armPreparedGaplessTransition(target, m_trackGeneration) && commitPreparedGaplessTransition(target)) {
                return;
            }

            loadTrack(target, false);
            return;
        }
        case AutoTransitionMode::None:
            return;
    }
}

void AudioEngine::handleTrackEndingSignals(const AudioStreamPtr& stream, uint64_t trackEndingPosMs,
                                           uint64_t publishedAudiblePosMs, uint64_t boundaryAudiblePosMs,
                                           bool preparedCrossfadeArmed, bool boundaryFallbackReached,
                                           bool preparedGaplessRendered)
{
    const uint64_t initialGeneration = m_trackGeneration;
    const auto transitionModeBefore  = m_transitions.autoTransitionMode();
    const auto result                = checkTrackEnding(stream, trackEndingPosMs, boundaryAudiblePosMs);
    const auto transitionMode        = m_transitions.autoTransitionMode();

    rememberAutoTransitionMode(transitionModeBefore);
    rememberAutoTransitionMode(transitionMode);
    maybeLogDrainFillPrepareGate(stream, result);
    maybePrepareUpcomingTrackForDrainFill(stream);

    const bool crossfadeUsesAudibleTimeline = transitionMode == AutoTransitionMode::Crossfade
                                           && m_crossfadeSwitchPolicy != Engine::CrossfadeSwitchPolicy::Boundary;

    if(result.aboutToFinish) {
        const uint64_t crossfadeAnchorPosMs = crossfadeUsesAudibleTimeline ? publishedAudiblePosMs : trackEndingPosMs;
        maybeBeginAutoCrossfadeTailFadeOut(stream, crossfadeAnchorPosMs);
        maybeBeginAutoBoundaryFadeOut(trackEndingPosMs);
        Q_EMIT trackAboutToFinish(m_currentTrack, m_trackGeneration);
    }

    if(effectiveAutoTransitionMode() == AutoTransitionMode::BoundaryFade && !m_autoBoundaryFadeActive) {
        maybeBeginAutoBoundaryFadeOut(trackEndingPosMs);
    }

    if(result.readyToSwitch && transitionMode == AutoTransitionMode::Crossfade) {
        noteOverlapStartAnchor();
        tryAutoAdvanceCommit();
        Q_EMIT trackReadyToSwitch(m_currentTrack, m_trackGeneration);
    }

    const bool preparedCrossfadeMatchesCurrentTrack
        = m_preparedCrossfadeTransition.active && m_preparedCrossfadeTransition.sourceGeneration == m_trackGeneration;

    if(crossfadeUsesAudibleTimeline && m_crossfadeSwitchPolicy == Engine::CrossfadeSwitchPolicy::OverlapMidpoint
       && m_autoAdvanceState.overlapStartAnchorSeen && !m_autoAdvanceState.overlapMidpointAnchorSeen
       && preparedCrossfadeMatchesCurrentTrack) {
        const uint64_t currentCrossfadePosMs{publishedAudiblePosMs};
        const uint64_t remainingToBoundaryMs = (m_currentTrack.duration() > currentCrossfadePosMs)
                                                 ? (m_currentTrack.duration() - currentCrossfadePosMs)
                                                 : 0;
        if(remainingToBoundaryMs <= m_preparedCrossfadeTransition.overlapMidpointLeadMs) {
            noteOverlapMidpointAnchor();
            tryAutoAdvanceCommit();
        }
    }

    if(effectiveAutoTransitionMode() == AutoTransitionMode::Crossfade && m_autoAdvanceState.overlapStartAnchorSeen
       && !m_autoAdvanceState.boundaryAnchorSeen && !m_preparedCrossfadeTransition.active) {
        tryAutoAdvanceCommit();
    }

    const auto effectiveMode = effectiveAutoTransitionMode();
    const bool gaplessBoundaryMode
        = effectiveMode == AutoTransitionMode::Gapless || effectiveMode == AutoTransitionMode::BoundaryFade;
    const bool preparedGaplessActive
        = m_preparedGaplessTransition.active && m_preparedGaplessTransition.sourceGeneration == m_trackGeneration;
    const StreamId audibleOutputStreamId = m_pipeline.audibleOutputStreamId();
    const bool preparedGaplessRenderedSafe
        = preparedGaplessRendered && audibleOutputStreamId == m_preparedGaplessTransition.streamId;
    const bool currentStreamFullyDrained
        = stream && (stream->readLimitReached() || (stream->endOfInput() && stream->bufferEmpty()));
    const bool preparedGaplessReleaseReady = preparedGaplessRenderedSafe;
    const bool deferPreparedGaplessCommit  = gaplessBoundaryMode && preparedGaplessActive && !preparedGaplessRendered;
    const bool deferRenderedGaplessCommit
        = gaplessBoundaryMode && preparedGaplessActive && preparedGaplessRendered && !preparedGaplessReleaseReady;
    const bool releasePreparedGaplessCommit = gaplessBoundaryMode && preparedGaplessActive
                                           && m_autoAdvanceState.boundaryAnchorSeen && preparedGaplessReleaseReady;

    // DSPs may consume the prepared reserve without producing output.
    // Adopt the decoder so they can receive more input before the audible handoff.
    if(preparedGaplessActive && currentStreamFullyDrained && !m_preparedGaplessTransition.decoderAdopted) {
        if(!stagePreparedGaplessDecoder(preparedGaplessTargetItem())) {
            return;
        }
    }

    if(releasePreparedGaplessCommit) {
        qCDebug(ENGINE) << "Prepared gapless commit released after prepared stream became audible:"
                        << "trackId=" << m_currentTrack.id() << "generation=" << m_trackGeneration
                        << "preparedStreamId=" << m_preparedGaplessTransition.streamId
                        << "audibleOutputStreamId=" << audibleOutputStreamId;
        tryAutoAdvanceCommit();
        if(m_trackGeneration != initialGeneration) {
            return;
        }
    }

    const bool pendingBoundaryRenderedGaplessReached
        = m_autoAdvanceState.boundaryPendingUntilAudible && preparedGaplessActive && preparedGaplessReleaseReady;
    const bool cueBoundaryMode = isBoundedSegmentTrack(m_currentTrack);
    bool boundedSegmentDrainDeadlineReached{false};

    if(cueBoundaryMode && currentStreamFullyDrained && m_currentTrack.duration() > boundaryAudiblePosMs) {
        if(!m_autoAdvanceState.boundedSegmentDrainDeadline) {
            const auto outputSnapshot          = m_pipeline.outputQueueSnapshot();
            const uint64_t boundaryRemainderMs = m_currentTrack.duration() - boundaryAudiblePosMs;
            const uint64_t drainDelayMs        = std::min<uint64_t>(
                std::max(boundaryRemainderMs, m_pipeline.playbackDelayMs()), GaplessBoundaryWatchdogMaxMs);
            m_autoAdvanceState.boundedSegmentDrainDeadline
                = std::chrono::steady_clock::now() + std::chrono::milliseconds{drainDelayMs};

            qCDebug(ENGINE) << "Waiting for drained bounded-segment output latency:"
                            << "trackId=" << m_currentTrack.id() << "generation=" << m_trackGeneration
                            << "boundaryAudiblePosMs=" << boundaryAudiblePosMs
                            << "trackDurationMs=" << m_currentTrack.duration() << "drainDelayMs=" << drainDelayMs
                            << "backendQueuedFrames="
                            << (outputSnapshot.valid ? std::max(0, outputSnapshot.state.queuedFrames) : -1)
                            << "backendDelayMs="
                            << (outputSnapshot.valid
                                    ? static_cast<int64_t>(std::llround(std::max(0.0, outputSnapshot.state.delay)
                                                                        * static_cast<double>(Time::MsPerSecond)))
                                    : int64_t{-1});
        }

        boundedSegmentDrainDeadlineReached
            = m_autoAdvanceState.boundedSegmentDrainDeadline
           && std::chrono::steady_clock::now() >= *m_autoAdvanceState.boundedSegmentDrainDeadline;
    }

    const bool audibleBoundaryReached = m_currentTrack.duration() == 0
                                     || boundaryAudiblePosMs >= m_currentTrack.duration()
                                     || boundedSegmentDrainDeadlineReached || pendingBoundaryRenderedGaplessReached;

    if(boundedSegmentDrainDeadlineReached) {
        qCDebug(ENGINE) << "Treating fully drained bounded-segment output as audible boundary:"
                        << "trackId=" << m_currentTrack.id() << "generation=" << m_trackGeneration
                        << "boundaryAudiblePosMs=" << boundaryAudiblePosMs
                        << "trackDurationMs=" << m_currentTrack.duration();
    }

    const bool deferBoundaryUntilAudible = preparedGaplessActive || cueBoundaryMode;
    const bool boundaryWasPending        = m_autoAdvanceState.boundaryPendingUntilAudible;
    if(result.boundaryReached && !audibleBoundaryReached && deferBoundaryUntilAudible) {
        m_autoAdvanceState.boundaryPendingUntilAudible = true;
        if(!boundaryWasPending && preparedGaplessActive) {
            const StreamId currentStreamId = stream ? stream->id() : InvalidStreamId;
            qCDebug(ENGINE) << "Gapless boundary waiting for prepared stream to become audible:"
                            << "trackId=" << m_currentTrack.id() << "generation=" << m_trackGeneration
                            << "currentStreamId=" << currentStreamId
                            << "preparedStreamId=" << m_preparedGaplessTransition.streamId
                            << "audibleOutputStreamId=" << audibleOutputStreamId
                            << "preparedRendered=" << preparedGaplessRendered
                            << "decoderAdopted=" << m_preparedGaplessTransition.decoderAdopted;
            scheduleGaplessBoundaryStallDiagnostic(m_trackGeneration, currentStreamId,
                                                   m_preparedGaplessTransition.streamId);
        }
    }

    const bool boundaryReachedNow = (result.boundaryReached && (audibleBoundaryReached || !deferBoundaryUntilAudible))
                                 || (m_autoAdvanceState.boundaryPendingUntilAudible && audibleBoundaryReached);

    const auto emitBoundarySignal = [&] -> bool {
        m_autoAdvanceState.boundaryPendingUntilAudible = false;
        uint64_t boundaryRemainingOutputMs{0};

        if(stream) {
            const uint64_t playbackDelayMs = m_pipeline.playbackDelayMs();

            boundaryRemainingOutputMs = stream->readLimitReached() ? 0 : stream->bufferedDurationMs();
            if(boundaryRemainingOutputMs > std::numeric_limits<uint64_t>::max() - playbackDelayMs) {
                boundaryRemainingOutputMs = std::numeric_limits<uint64_t>::max();
            }
            else {
                boundaryRemainingOutputMs += playbackDelayMs;
            }
        }

        const Track boundaryTrack{m_currentTrack};
        const uint64_t boundaryGeneration{m_trackGeneration};
        const bool boundaryEngineOwnsTransition
            = preparedCrossfadeArmed || (gaplessBoundaryMode && preparedGaplessActive);
        const bool cueLogicalBoundary = cueBoundaryMode && audibleBoundaryReached;

        if(boundaryEngineOwnsTransition || cueLogicalBoundary || preparedGaplessReleaseReady) {
            if(preparedGaplessReleaseReady && boundaryRemainingOutputMs > 0) {
                qCWarning(ENGINE) << "Prepared gapless boundary delay suppressed:"
                                  << "trackId=" << boundaryTrack.id() << "generation=" << boundaryGeneration
                                  << "suppressedRemainingOutputMs=" << boundaryRemainingOutputMs
                                  << "preparedStreamId=" << m_preparedGaplessTransition.streamId
                                  << "audibleOutputStreamId=" << audibleOutputStreamId
                                  << "boundaryAudiblePosMs=" << boundaryAudiblePosMs
                                  << "trackDurationMs=" << m_currentTrack.duration()
                                  << "streamId=" << (stream ? stream->id() : InvalidStreamId)
                                  << "streamBufferedMs=" << (stream ? stream->bufferedDurationMs() : 0)
                                  << "pipelineDelayMs=" << m_pipeline.playbackDelayMs();
            }
            boundaryRemainingOutputMs = 0;
        }
        // A truncated remote file can end before its advertised duration
        else if(!(m_currentTrack.isRemote() && stream && stream->endOfInput())
                && m_currentTrack.duration() > boundaryAudiblePosMs) {
            boundaryRemainingOutputMs
                = std::max(boundaryRemainingOutputMs, m_currentTrack.duration() - boundaryAudiblePosMs);
        }

        m_preparedCrossfadeTransition.boundarySignalled = true;
        noteBoundaryAnchor();
        qCDebug(ENGINE) << "Track boundary emitted:" << "trackId=" << boundaryTrack.id()
                        << "generation=" << boundaryGeneration << "remainingOutputMs=" << boundaryRemainingOutputMs
                        << "engineOwnsTransition=" << boundaryEngineOwnsTransition
                        << "candidateTrackId=" << m_upcomingTrackCandidate.id()
                        << "effectiveMode=" << Utils::Enum::toString(effectiveAutoTransitionMode())
                        << "currentStreamId=" << (stream ? stream->id() : InvalidStreamId)
                        << "streamEndOfInput=" << (stream ? stream->endOfInput() : false)
                        << "streamBufferEmpty=" << (stream ? stream->bufferEmpty() : true)
                        << "streamBufferedMs=" << (stream ? stream->bufferedDurationMs() : 0)
                        << "cueBoundaryMode=" << cueBoundaryMode << "boundaryAudiblePosMs=" << boundaryAudiblePosMs;

        Q_EMIT trackBoundaryReached(boundaryTrack, boundaryGeneration, boundaryRemainingOutputMs,
                                    boundaryEngineOwnsTransition);

        if(deferPreparedGaplessCommit || deferRenderedGaplessCommit) {
            return true;
        }

        tryAutoAdvanceCommit();
        return m_trackGeneration == boundaryGeneration && sameTrackIdentity(m_currentTrack, boundaryTrack);
    };

    if(boundaryReachedNow || (preparedCrossfadeArmed && boundaryFallbackReached)) {
        if(!emitBoundarySignal()) {
            return;
        }
    }
    if(result.endReached) {
        if(m_trackGeneration != initialGeneration) {
            return;
        }

        if(!m_autoAdvanceState.boundaryAnchorSeen && !m_autoAdvanceState.boundaryPendingUntilAudible) {
            qCWarning(ENGINE) << "Track reached end without prior boundary signal:"
                              << "trackId=" << m_currentTrack.id() << "generation=" << m_trackGeneration
                              << "candidateTrackId=" << m_upcomingTrackCandidate.id()
                              << "effectiveMode=" << Utils::Enum::toString(effectiveAutoTransitionMode())
                              << "configuredMode=" << Utils::Enum::toString(configuredTrackEndAutoTransitionMode())
                              << "resultBoundaryReached=" << result.boundaryReached
                              << "currentStreamId=" << (stream ? stream->id() : InvalidStreamId)
                              << "streamEndOfInput=" << (stream ? stream->endOfInput() : false)
                              << "streamBufferEmpty=" << (stream ? stream->bufferEmpty() : true)
                              << "streamBufferedMs=" << (stream ? stream->bufferedDurationMs() : 0)
                              << "trackEndingPosMs=" << trackEndingPosMs
                              << "boundaryAudiblePosMs=" << boundaryAudiblePosMs;
        }

        const bool deferTrackEndStatusForPendingGaplessBoundary
            = ((gaplessBoundaryMode && preparedGaplessActive) || cueBoundaryMode)
           && (!m_autoAdvanceState.boundaryAnchorSeen || m_autoAdvanceState.boundaryPendingUntilAudible);
        if(deferTrackEndStatusForPendingGaplessBoundary) {
            qCDebug(ENGINE) << "Deferring track-end status until pending boundary resolves:"
                            << "trackId=" << m_currentTrack.id() << "generation=" << m_trackGeneration
                            << "candidateTrackId=" << m_upcomingTrackCandidate.id()
                            << "preparedStreamId=" << m_preparedGaplessTransition.streamId
                            << "currentStreamId=" << (stream ? stream->id() : InvalidStreamId)
                            << "cueBoundaryMode=" << cueBoundaryMode
                            << "boundaryAnchorSeen=" << m_autoAdvanceState.boundaryAnchorSeen
                            << "boundaryPendingUntilAudible=" << m_autoAdvanceState.boundaryPendingUntilAudible
                            << "preparedGaplessRendered=" << preparedGaplessRendered
                            << "boundaryAudiblePosMs=" << boundaryAudiblePosMs
                            << "trackDurationMs=" << m_currentTrack.duration()
                            << "streamEndOfInput=" << (stream ? stream->endOfInput() : false)
                            << "streamBufferEmpty=" << (stream ? stream->bufferEmpty() : true)
                            << "streamBufferedMs=" << (stream ? stream->bufferedDurationMs() : 0)
                            << "pipelineDelayMs=" << m_pipeline.playbackDelayMs()
                            << "audibleOutputStreamId=" << audibleOutputStreamId
                            << "pipelineUnderrun=" << m_pipeline.currentStatus().bufferUnderrun;
            return;
        }

        // Same-file logical segment transitions can reach "track end" before
        // the underlying stream is actually drained. In that case, avoid
        // flushing DSP state.
        const bool engineOwnedGaplessEnd
            = gaplessBoundaryMode && preparedGaplessActive && m_autoAdvanceState.boundaryAnchorSeen;
        const bool shouldFlushDspOnEnd = stream->endOfInput() && stream->bufferEmpty() && !engineOwnedGaplessEnd;
        if(signalTrackEndOnce(shouldFlushDspOnEnd) && currentStreamFullyDrained) {
            // The remaining audio may be too short to complete a fade, so finish through the normal drain
            // path instead of waiting for its callback
            if(m_fadeController.state() == FadeState::FadingToStop) {
                stop();
            }
            else {
                applyFadeResult(m_fadeController.finishPauseFade());
            }
        }
    }
}

void AudioEngine::updatePosition()
{
    auto stream = currentTrackTimingStream();
    if(!stream) {
        return;
    }

    const uint64_t pipelineDelayMs  = m_pipeline.playbackDelayMs();
    const double delayToSourceScale = m_pipeline.playbackDelayToTrackScale();
    const auto pipelineStatus       = m_pipeline.currentStatus();
    const bool preparedCrossfadeArmed
        = m_preparedCrossfadeTransition.active && m_preparedCrossfadeTransition.sourceGeneration == m_trackGeneration;

    PositionCoordinator::Input input;
    input.playbackState                       = playbackState();
    input.seekInProgress                      = m_transitions.isSeekInProgress();
    input.decoderTimerActive                  = m_decoder.isDecodeTimerActive();
    input.decoderLowWatermarkMs               = m_decoder.lowWatermarkMs();
    input.streamId                            = stream->id();
    input.streamState                         = stream->state();
    input.streamEndOfInput                    = stream->endOfInput() || stream->readLimitReached();
    input.streamBufferedDurationMs            = stream->bufferedDurationMs();
    input.streamPositionMs                    = stream->positionMs();
    input.streamToTrackOriginMs               = m_streamToTrackOriginMs;
    input.trackOffsetMs                       = m_currentTrack.offset();
    input.pipelineDelayMs                     = pipelineDelayMs;
    input.delayToSourceScale                  = delayToSourceScale;
    input.pipelineStatus                      = pipelineStatus;
    input.preparedCrossfade.armed             = preparedCrossfadeArmed;
    input.preparedCrossfade.streamId          = m_preparedCrossfadeTransition.streamId;
    input.preparedCrossfade.bufferedAtArmMs   = m_preparedCrossfadeTransition.bufferedAtArmMs;
    input.preparedCrossfade.boundaryLeadMs    = m_preparedCrossfadeTransition.boundaryLeadMs;
    input.preparedCrossfade.boundarySignalled = m_preparedCrossfadeTransition.boundarySignalled;

    const auto output = m_positionCoordinator.evaluate(input);

    if(output.shouldEnsureDecodeTimer && (!m_fileWrite || m_fileWrite->streamId != stream->id())) {
        m_decoder.ensureDecodeTimerRunning();
    }

    if(!output.positionAvailable) {
        return;
    }

    if(pipelineStatus.renderedSegment.valid && pipelineStatus.renderedSegment.streamId == stream->id()) {
        const uint64_t sourceDelayMs       = scaledDelayMs(pipelineDelayMs, delayToSourceScale);
        const uint64_t renderedSourceEndMs = pipelineStatus.renderedSegment.sourceEndMs;
        const uint64_t audibleSourcePositionMs
            = renderedSourceEndMs > sourceDelayMs ? renderedSourceEndMs - sourceDelayMs : 0;
        syncTimedTrackMetadata(stream, audibleSourcePositionMs);
    }

    const bool preparedGaplessRendered = m_preparedGaplessTransition.active
                                      && m_preparedGaplessTransition.sourceGeneration == m_trackGeneration
                                      && pipelineStatus.renderedSegment.valid
                                      && pipelineStatus.renderedSegment.streamId == m_preparedGaplessTransition.streamId
                                      && pipelineStatus.renderedSegment.outputFrames > 0;
    const bool preparedGaplessAudible
        = preparedGaplessRendered && m_pipeline.audibleOutputStreamId() == m_preparedGaplessTransition.streamId;

    updatePositionContext(pipelineStatus.timelineEpoch);

    auto updateMode = output.discontinuity ? AudioClock::UpdateMode::Discontinuity : AudioClock::UpdateMode::Continuous;
    uint64_t publishedPositionMs{output.relativePosMs};
    uint64_t publishedDelayMs{pipelineDelayMs};
    double publishedDelayToSourceScale{delayToSourceScale};
    bool emitPositionNow{output.emitNow};

    if(preparedGaplessAudible && m_currentTrack.duration() > 0) {
        publishedPositionMs         = std::max(publishedPositionMs, m_currentTrack.duration());
        publishedDelayMs            = 0;
        publishedDelayToSourceScale = 1.0;
        updateMode                  = AudioClock::UpdateMode::Discontinuity;
        emitPositionNow             = true;
    }

    publishPosition(publishedPositionMs, publishedDelayMs, publishedDelayToSourceScale, updateMode, emitPositionNow);

    bool boundaryFallbackReached = output.boundaryFallbackReached;
    if(!boundaryFallbackReached && output.preparedCrossfadeArmed && !m_preparedCrossfadeTransition.boundarySignalled
       && m_preparedNext && m_preparedNext->preparedStream
       && m_preparedNext->preparedStream->id() == m_preparedCrossfadeTransition.streamId) {
        const uint64_t preparedBufferedMs = m_preparedNext->preparedStream->bufferedDurationMs();
        const uint64_t consumedMs         = (m_preparedCrossfadeTransition.bufferedAtArmMs > preparedBufferedMs)
                                              ? (m_preparedCrossfadeTransition.bufferedAtArmMs - preparedBufferedMs)
                                              : 0;
        boundaryFallbackReached           = consumedMs >= m_preparedCrossfadeTransition.boundaryLeadMs;
    }

    // play() can drain a short track before the direct load has published its track commit
    if(output.evaluateTrackEnding && m_phase != Playback::Phase::Loading) {
        uint64_t boundaryAudiblePosMs  = output.relativePosMs;
        const bool hasMappedAudiblePos = pipelineStatus.positionIsMapped || output.hasRenderedSegment;

        if(preparedGaplessAudible && m_currentTrack.duration() > 0) {
            boundaryAudiblePosMs = std::max(boundaryAudiblePosMs, m_currentTrack.duration());
        }
        else if(!hasMappedAudiblePos || isBoundedSegmentTrack(m_currentTrack)) {
            uint64_t timelineDelayMs{pipelineDelayMs};
            if(timelineDelayMs > 0) {
                timelineDelayMs = scaledDelayMs(timelineDelayMs, delayToSourceScale);
            }

            const uint64_t estimatedAudiblePosMs
                = output.trackEndingPosMs > timelineDelayMs ? (output.trackEndingPosMs - timelineDelayMs) : 0;
            boundaryAudiblePosMs = isBoundedSegmentTrack(m_currentTrack)
                                     ? estimatedAudiblePosMs
                                     : std::max(estimatedAudiblePosMs, boundaryAudiblePosMs);
        }

        handleTrackEndingSignals(stream, output.trackEndingPosMs, output.relativePosMs, boundaryAudiblePosMs,
                                 output.preparedCrossfadeArmed, boundaryFallbackReached, preparedGaplessRendered);
    }
}

void AudioEngine::handleTimerTick(int timerId)
{
    if(timerId == m_vbrUpdateTimerId) {
        syncDecoderBitrate();
        return;
    }

    if(timerId == m_levelFramePresentationTimerId) {
        killTimer(m_levelFramePresentationTimerId);
        m_levelFramePresentationTimerId = 0;
        dispatchPendingLevelFrames();
        return;
    }

    if(m_fileWrite && m_fileWrite->streamId == m_decoder.activeStreamId()) {
        return;
    }

    if(auto decodeResult = m_decoder.handleTimer(timerId, m_transitions.isSeekInProgress())) {
        syncDecoderTrackMetadata();
        syncDecoderBitrate();
        cleanupOrphanedStream();
        maybeUpdateInputBuffering("decode-timer");

        if(decodeResult->stopDecodeTimer && !m_inputBuffering.active) {
            m_decoder.stopDecodeTimer();
        }
    }
}

void AudioEngine::clearPendingAnalysisData(bool preserveVisualisationHistory)
{
    if(m_analysisBus) {
        m_analysisBus->flush();
    }
    if(m_visualisationAnalysisBus) {
        m_visualisationAnalysisBus->flush();
    }
    if(m_visualisationBackend && !preserveVisualisationHistory) {
        m_visualisationBackend->reset();
    }

    m_levelFrameMailbox.requestReset();
    m_pcmFrameMailbox.requestReset();
    m_pendingLevelFrames.clear();
    if(m_levelFramePresentationTimerId != 0) {
        killTimer(m_levelFramePresentationTimerId);
        m_levelFramePresentationTimerId = 0;
    }
    m_levelFrameDispatchQueued.store(false, std::memory_order_relaxed);
    m_pcmFrameDispatchQueued.store(false, std::memory_order_relaxed);
}

void AudioEngine::onLevelFrameReady(const LevelFrame& frame)
{
    auto writer              = m_levelFrameMailbox.writer();
    const size_t framesWrote = writer.write(&frame, 1, RingBufferOverflowPolicy::OverwriteOldest);

    if(framesWrote == 0) {
        return;
    }

    if(!m_levelFrameDispatchQueued.exchange(true, std::memory_order_relaxed)) {
        QMetaObject::invokeMethod(this, &AudioEngine::dispatchPendingLevelFrames, Qt::QueuedConnection);
    }
}

void AudioEngine::onPcmFrameReady(const PcmFrame& frame)
{
    auto writer              = m_pcmFrameMailbox.writer();
    const size_t framesWrote = writer.write(&frame, 1, RingBufferOverflowPolicy::OverwriteOldest);

    if(framesWrote == 0) {
        return;
    }

    if(!m_pcmFrameDispatchQueued.exchange(true, std::memory_order_relaxed)) {
        QMetaObject::invokeMethod(this, &AudioEngine::dispatchPendingPcmFrames, Qt::QueuedConnection);
    }
}

void AudioEngine::onVisualisationPcmFrameReady(const PcmFrame& frame)
{
    m_visualisationBackend->appendFrame(frame);
    if(frame.streamId != InvalidStreamId && frame.format.sampleRate() > 0 && frame.frameCount > 0) {
        const auto frameDurationMs = frame.format.durationForFrames(frame.frameCount);
        m_visualisationBackend->setCurrentTimeMs(frame.streamId, frame.streamTimeMs + frameDurationMs,
                                                 frame.presentationTime + std::chrono::milliseconds{frameDurationMs});
    }
}

void AudioEngine::handleOutputStateChange(const AudioOutput::State state)
{
    if(state != AudioOutput::State::Disconnected || !m_format.isValid() || !m_pipeline.hasOutput()) {
        return;
    }

    qCInfo(ENGINE) << "Audio output disconnected; attempting to reinit current output";
    reinitOutputForCurrentFormat();
}

void AudioEngine::dispatchPendingLevelFrames()
{
    const auto latestPresentationTime = std::chrono::steady_clock::now() + Audio::MaxPresentationDelay;
    auto reader                       = m_levelFrameMailbox.reader();

    LevelFrame frame;
    while(reader.read(&frame, 1) == 1) {
        if(frame.presentationTime > latestPresentationTime) {
            continue;
        }
        m_pendingLevelFrames.push_back(frame);
    }

    const auto now = std::chrono::steady_clock::now();

    LevelFrame latestDueFrame;
    bool hasDueFrame{false};
    // Retain future frames for their full output latency
    std::erase_if(m_pendingLevelFrames, [&](const LevelFrame& pendingFrame) {
        if(pendingFrame.presentationTime > now) {
            return false;
        }
        latestDueFrame = pendingFrame;
        hasDueFrame    = true;
        return true;
    });

    if(hasDueFrame) {
        Q_EMIT levelReady(latestDueFrame);
    }

    m_levelFrameDispatchQueued.store(false, std::memory_order_relaxed);

    if(m_levelFrameMailbox.readAvailable() > 0
       && !m_levelFrameDispatchQueued.exchange(true, std::memory_order_relaxed)) {
        QMetaObject::invokeMethod(this, [this] { dispatchPendingLevelFrames(); }, Qt::QueuedConnection);
    }

    scheduleLevelFramePresentationTimer();
}

void AudioEngine::scheduleLevelFramePresentationTimer()
{
    if(m_levelFramePresentationTimerId != 0) {
        killTimer(m_levelFramePresentationTimerId);
        m_levelFramePresentationTimerId = 0;
    }

    if(m_pendingLevelFrames.empty()) {
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    auto earliest  = m_pendingLevelFrames.front().presentationTime;

    for(const auto& frame : m_pendingLevelFrames) {
        if(frame.presentationTime < earliest) {
            earliest = frame.presentationTime;
        }
    }

    if(earliest <= now) {
        if(!m_levelFrameDispatchQueued.exchange(true, std::memory_order_relaxed)) {
            QMetaObject::invokeMethod(this, &AudioEngine::dispatchPendingLevelFrames, Qt::QueuedConnection);
        }
        return;
    }

    const auto delayMs              = std::chrono::duration_cast<std::chrono::milliseconds>(earliest - now).count();
    const int timerMs               = std::clamp<int64_t>(delayMs, 1, std::numeric_limits<int>::max());
    m_levelFramePresentationTimerId = startTimer(timerMs, Qt::PreciseTimer);
}

void AudioEngine::dispatchPendingPcmFrames()
{
    auto reader = m_pcmFrameMailbox.reader();

    PcmFrame latestFrame;
    bool hasFrame{false};

    while(reader.read(&latestFrame, 1) == 1) {
        hasFrame = true;
    }

    if(hasFrame) {
        Q_EMIT pcmReady(latestFrame);
    }

    m_pcmFrameDispatchQueued.store(false, std::memory_order_relaxed);

    if(m_pcmFrameMailbox.readAvailable() > 0 && !m_pcmFrameDispatchQueued.exchange(true, std::memory_order_relaxed)) {
        QMetaObject::invokeMethod(this, [this] { dispatchPendingPcmFrames(); }, Qt::QueuedConnection);
    }
}

void AudioEngine::handlePipelineWakeSignals(const AudioPipeline::PendingSignals& pendingSignals)
{
    if(pendingSignals.fadeEventsPending) {
        constexpr size_t FadeDrainBatchSize = 16;
        std::array<AudioPipeline::FadeEvent, FadeDrainBatchSize> fadeEvents{};

        while(true) {
            const size_t drained = m_pipeline.drainFadeEvents(fadeEvents.data(), fadeEvents.size());

            for(size_t i{0}; i < drained; ++i) {
                handlePipelineFadeEvent(fadeEvents[i]);
            }

            if(drained < fadeEvents.size()) {
                break;
            }
        }
    }

    if(pendingSignals.needsData) {
        m_decoder.ensureDecodeTimerRunning();
        maybeUpdateInputBuffering("pipeline-needs-data");
    }
}

int AudioEngine::streamBufferLengthMs(const Track& track) const
{
    if(!track.isRemote()) {
        return m_playbackBufferLengthMs;
    }

    return m_remoteDecodedBufferMs;
}

int AudioEngine::remotePrebufferTargetMs(int capacityMs) const
{
    const int configuredTargetMs = m_remotePrebufferMs > 0 ? m_remotePrebufferMs : m_remoteDecodedBufferMs / 4;
    const int targetMs           = std::clamp(configuredTargetMs, RemotePrebufferMinMs, RemotePrebufferMaxMs);
    capacityMs                   = std::max(0, capacityMs);
    if(capacityMs <= 0) {
        return targetMs;
    }

    return std::clamp(targetMs, 1, capacityMs);
}

int AudioEngine::remotePrebufferTargetMs(const AudioStreamPtr& stream) const
{
    if(!stream || stream->sampleRate() <= 0 || stream->channelCount() <= 0) {
        return remotePrebufferTargetMs(0);
    }

    const auto capacityFrames
        = stream->writer().capacity() / static_cast<uint64_t>(std::max(1, stream->channelCount()));
    const auto capacityMs64 = (capacityFrames * Time::MsPerSecond) / static_cast<uint64_t>(stream->sampleRate());
    const int capacityMs    = static_cast<int>(std::min<uint64_t>(capacityMs64, std::numeric_limits<int>::max()));
    return remotePrebufferTargetMs(capacityMs);
}

int AudioEngine::inputPrebufferTargetMs(const AudioStreamPtr& stream) const
{
    if(m_currentTrack.isRemote()) {
        return remotePrebufferTargetMs(stream);
    }

    const int preferredMs = std::max(0, m_decoder.playbackPrebufferMs());
    if(!stream || stream->sampleRate() <= 0 || stream->channelCount() <= 0) {
        return preferredMs;
    }

    const auto capacityFrames
        = stream->writer().capacity() / static_cast<uint64_t>(std::max(1, stream->channelCount()));
    const auto capacityMs64 = (capacityFrames * Time::MsPerSecond) / static_cast<uint64_t>(stream->sampleRate());
    const int capacityMs    = static_cast<int>(std::min<uint64_t>(capacityMs64, std::numeric_limits<int>::max()));
    return std::clamp(preferredMs, 0, std::max(0, capacityMs));
}

void AudioEngine::clearInputBufferingState(bool resumePipeline)
{
    if(!m_inputBuffering.active) {
        return;
    }

    qCDebug(ENGINE) << "Input buffering cleared:" << "trackId=" << m_currentTrack.id()
                    << "generation=" << m_trackGeneration << "streamId=" << m_inputBuffering.streamId;

    m_inputBuffering.active = false;
    if(resumePipeline) {
        m_pipeline.setBufferingPaused(false);
    }
}

void AudioEngine::maybeUpdateInputBuffering(const char* reason, bool startingPlayback)
{
    if((!m_currentTrack.isRemote() && m_decoder.playbackPrebufferMs() <= 0) || !m_decoder.isValid()) {
        clearInputBufferingState(false);
        return;
    }

    const auto stream = m_decoder.activeStream();
    if(!stream || !hasPlaybackState(Engine::PlaybackState::Playing)) {
        clearInputBufferingState();
        return;
    }

    const uint64_t bufferedMs = stream->bufferedDurationMs();
    const int targetMs        = inputPrebufferTargetMs(stream);

    if(m_inputBuffering.active
       && (m_inputBuffering.generation != m_trackGeneration || m_inputBuffering.streamId != stream->id())) {
        clearInputBufferingState();
        return;
    }

    if(stream->endOfInput() || std::cmp_greater_equal(bufferedMs, targetMs)) {
        if(m_inputBuffering.active) {
            qCInfo(ENGINE) << "Input stream recovered:" << "trackId=" << m_currentTrack.id()
                           << "generation=" << m_trackGeneration << "streamId=" << stream->id()
                           << "bufferedMs=" << bufferedMs << "targetMs=" << targetMs
                           << "rebufferCount=" << m_inputBuffering.rebufferCount;
            clearInputBufferingState();
            m_audioClock.setPlaying(m_audioClock.position());
            m_audioClock.start();
            updateTrackStatus(Engine::TrackStatus::Buffered);
        }
        return;
    }

    m_decoder.requestDecodeReserveMs(targetMs);
    m_decoder.ensureDecodeTimerRunning();

    // A non-blocking prefill can stop short, so wait for the full reserve before starting the output
    if(m_inputBuffering.active || (!startingPlayback && std::cmp_greater(bufferedMs, InputRebufferFloorMs))) {
        return;
    }

    if(!startingPlayback) {
        ++m_inputBuffering.rebufferCount;
        m_pipeline.setBufferingPaused(true);
    }
    m_inputBuffering.active     = true;
    m_inputBuffering.generation = m_trackGeneration;
    m_inputBuffering.streamId   = stream->id();

    const bool inputNeedsMoreData = m_decoder.inputNeedsMoreData();
    const uint64_t neededMs
        = bufferedMs < static_cast<uint64_t>(targetMs) ? static_cast<uint64_t>(targetMs) - bufferedMs : 0;

    qCInfo(ENGINE) << "Input stream buffering:" << "reason=" << reason << "trackId=" << m_currentTrack.id()
                   << "generation=" << m_trackGeneration << "streamId=" << stream->id() << "bufferedMs=" << bufferedMs
                   << "neededMs=" << neededMs << "floorMs=" << InputRebufferFloorMs << "targetMs=" << targetMs
                   << "inputNeedsMoreData=" << inputNeedsMoreData << "rebufferCount=" << m_inputBuffering.rebufferCount;

    m_audioClock.setPaused();
    updateTrackStatus(Engine::TrackStatus::Buffering);
    applyFadeResult(m_fadeController.finishPauseFade());
}

void AudioEngine::schedulePipelineWakeDrainTask()
{
    if(m_engineTaskQueue.isShuttingDown()) {
        return;
    }

    if(m_pipelineWakeTaskQueued.exchange(true, std::memory_order_relaxed)) {
        return;
    }

    const bool enqueued = m_engineTaskQueue.enqueue(EngineTaskType::PipelineWake, [engine = this] {
        engine->m_pipelineWakeTaskQueued.store(false, std::memory_order_relaxed);
        if(engine->m_engineTaskQueue.isShuttingDown()) {
            return;
        }

        engine->handlePipelineWakeSignals(engine->m_pipeline.drainPendingSignals());
    });

    if(!enqueued) {
        m_pipelineWakeTaskQueued.store(false, std::memory_order_relaxed);
    }
}

uint64_t AudioEngine::beginTransportTransition()
{
    m_activeTransportTransitionId = nextTransitionId();
    return m_activeTransportTransitionId;
}

void AudioEngine::clearTransportTransition()
{
    m_activeTransportTransitionId = 0;
}

uint64_t AudioEngine::nextTransitionId()
{
    uint64_t id = m_nextTransitionId++;

    if(id == 0) {
        id = m_nextTransitionId++;
    }

    if(m_nextTransitionId == 0) {
        m_nextTransitionId = 1;
    }

    return id;
}

void AudioEngine::refreshVbrUpdateTimer()
{
    const bool shouldRun = m_vbrUpdateIntervalMs > 0 && playbackState() == Engine::PlaybackState::Playing
                        && m_decoder.isValid() && m_decoder.activeStream();

    if(!shouldRun) {
        if(m_vbrUpdateTimerId != 0) {
            killTimer(m_vbrUpdateTimerId);
            m_vbrUpdateTimerId = 0;
        }
        return;
    }

    if(m_vbrUpdateTimerId != 0) {
        killTimer(m_vbrUpdateTimerId);
    }

    m_vbrUpdateTimerId = startTimer(m_vbrUpdateIntervalMs, Qt::PreciseTimer);
}

void AudioEngine::setupSettings()
{
    const auto updateFadeDurations = [this] {
        m_fadingValues = m_settings->value<Settings::Core::Internal::FadingValues>().value<Engine::FadingValues>();

        if(m_pipeline.isRunning()) {
            m_pipeline.setFaderCurve(m_fadingValues.pause.curve);
        }

        m_crossfadingValues
            = m_settings->value<Settings::Core::Internal::CrossfadingValues>().value<Engine::CrossfadingValues>();
    };

    const auto updateDecodeWatermarks = [this] {
        const auto [safeLowRatio, safeHighRatio]
            = sanitiseWatermarkRatios(m_decodeLowWatermarkRatio, m_decodeHighWatermarkRatio);
        const auto [lowWatermarkMs, highWatermarkMs]
            = decodeWatermarksForBufferMs(m_playbackBufferLengthMs, safeLowRatio, safeHighRatio);

        const int clampedBufferMs = std::max(200, m_playbackBufferLengthMs);
        const int requestedLowMs  = std::clamp(
            static_cast<int>(std::lround(static_cast<double>(clampedBufferMs) * safeLowRatio)), 1, clampedBufferMs);
        const int requestedHighMs
            = std::clamp(static_cast<int>(std::lround(static_cast<double>(clampedBufferMs) * safeHighRatio)),
                         requestedLowMs, clampedBufferMs);

        if(lowWatermarkMs != requestedLowMs || highWatermarkMs != requestedHighMs) {
            qCWarning(ENGINE) << "Decode watermarks safety-clamped:" << "requestedLow=" << requestedLowMs
                              << "ms requestedHigh=" << requestedHighMs << "ms appliedLow=" << lowWatermarkMs
                              << "ms appliedHigh=" << highWatermarkMs << "ms bufferMs=" << clampedBufferMs;
        }
        m_decoder.setBufferWatermarksMs(lowWatermarkMs, highWatermarkMs);
    };

    const auto updateAutoCrossfadeAlbumGrouping = [this] {
        const QString script            = m_settings->value<Settings::Core::Internal::AutoCrossfadeAlbumScript>();
        m_autoCrossfadeAlbumGroupScript = m_autoCrossfadeAlbumGroupParser.parse(script);
        updateAutoCrossfadeAlbumMatch();
    };

    updateFadeDurations();
    updateDecodeWatermarks();
    updateAutoCrossfadeAlbumGrouping();

    m_settings->subscribe<Settings::Core::Internal::FadingValues>(this, updateFadeDurations);
    m_settings->subscribe<Settings::Core::Internal::EngineFading>(this,
                                                                  [this](bool enabled) { m_fadingEnabled = enabled; });
    m_settings->subscribe<Settings::Core::Internal::EngineCrossfading>(
        this, [this](bool enabled) { m_crossfadeEnabled = enabled; });
    m_settings->subscribe<Settings::Core::Internal::CrossfadeSwitchPolicy>(
        this, [this](int policy) { m_crossfadeSwitchPolicy = static_cast<Engine::CrossfadeSwitchPolicy>(policy); });
    m_settings->subscribe<Settings::Core::Internal::SkipSameAlbumCrossfade>(
        this, [this](bool enabled) { m_skipAutoCrossfadeSameAlbum = enabled; });
    m_settings->subscribe<Settings::Core::Internal::AutoCrossfadeAlbumScript>(this, updateAutoCrossfadeAlbumGrouping);
    m_settings->subscribe<Settings::Core::Internal::CrossfadingValues>(this, updateFadeDurations);
    m_settings->subscribe<Settings::Core::BufferLength>(this, [this, updateDecodeWatermarks](int bufferLengthMs) {
        const int clampedBufferLengthMs  = std::max(200, bufferLengthMs);
        const bool bufferLengthChanged   = m_playbackBufferLengthMs != clampedBufferLengthMs;
        const uint64_t currentPositionMs = position();

        m_playbackBufferLengthMs = clampedBufferLengthMs;
        updateDecodeWatermarks();

        if(bufferLengthChanged && m_currentTrack.isValid()) {
            reconfigureActiveStreamBuffering(currentPositionMs);
        }
    });
    m_settings->subscribe<Settings::Core::Internal::RemoteBufferLengthMs>(this, [this](int bufferLengthMs) {
        const int clampedBufferLengthMs = std::max(RemoteDecodedBufferMinMs, bufferLengthMs);
        const bool bufferLengthChanged
            = std::exchange(m_remoteDecodedBufferMs, clampedBufferLengthMs) != clampedBufferLengthMs;

        if(bufferLengthChanged && m_currentTrack.isRemote()) {
            const uint64_t currentPositionMs = position();
            reconfigureActiveStreamBuffering(currentPositionMs);
        }
    });
    m_settings->subscribe<Settings::Core::Internal::RemotePrebufferMs>(this, [this](int prebufferMs) {
        m_remotePrebufferMs = std::max(0, prebufferMs);
        if(m_currentTrack.isRemote()) {
            maybeUpdateInputBuffering("prebuffer-setting-changed");
        }
    });
    m_settings->subscribe<Settings::Core::Internal::DecodeLowWatermarkRatio>(
        this, [this, updateDecodeWatermarks](double ratio) {
            m_decodeLowWatermarkRatio = ratio;
            updateDecodeWatermarks();
        });
    m_settings->subscribe<Settings::Core::Internal::DecodeHighWatermarkRatio>(
        this, [this, updateDecodeWatermarks](double ratio) {
            m_decodeHighWatermarkRatio = ratio;
            updateDecodeWatermarks();
        });
    m_settings->subscribe<Settings::Core::Internal::VBRUpdateInterval>(this, [this](int intervalMs) {
        m_vbrUpdateIntervalMs = std::max(0, intervalMs);
        m_lastVbrUpdateAt     = {};
        refreshVbrUpdateTimer();
        if(m_vbrUpdateIntervalMs <= 0) {
            publishBitrate(m_currentTrack.bitrate());
        }
    });

    m_replayGainSharedSettings           = ReplayGainProcessor::makeSharedSettings();
    const auto refreshReplayGainSettings = [this] {
        ReplayGainProcessor::refreshSharedSettings(*m_settings, *m_replayGainSharedSettings);
        publishPlaybackOutputInfo();
    };

    const auto refreshDecoderPlaybackHints = [this](bool invalidatePreparedState) {
        const auto playMode = static_cast<Playlist::PlayModes>(m_settings->value<Settings::Core::PlayMode>());
        const auto hints    = decoderPlaybackHintsForPlayMode(playMode);

        if(hints == m_decoderPlaybackHints) {
            return;
        }

        m_decoderPlaybackHints = hints;
        m_decoder.setPlaybackHints(m_decoderPlaybackHints);

        // A staged decoder received the new hints above and already owns the active stream
        if(invalidatePreparedState && !hasStagedPreparedGaplessDecoder()) {
            clearPreparedCrossfadeTransition();
            discardPreparedGaplessTransition(false);
            clearPreparedNextTrackAndCancelPendingJobs();

            // The controller may have already submitted the new candidate with the previous hints
            if(m_upcomingTrackCandidate.isValid()) {
                prepareUpcomingTrackCandidate();
            }
        }
    };

    refreshReplayGainSettings();
    refreshDecoderPlaybackHints(false);

    m_settings->subscribe<Settings::Core::PlayMode>(this, refreshReplayGainSettings);
    m_settings->subscribe<Settings::Core::PlayMode>(
        this, [refreshDecoderPlaybackHints] { refreshDecoderPlaybackHints(true); });
    m_settings->subscribe<Settings::Core::RGMode>(this, refreshReplayGainSettings);
    m_settings->subscribe<Settings::Core::RGType>(this, refreshReplayGainSettings);
    m_settings->subscribe<Settings::Core::RGPreAmp>(this, refreshReplayGainSettings);
    m_settings->subscribe<Settings::Core::NonRGPreAmp>(this, refreshReplayGainSettings);

    m_pipeline.setOutputBitdepth(static_cast<SampleFormat>(m_settings->value<Settings::Core::OutputBitDepth>()));
    m_pipeline.setDither(m_settings->value<Settings::Core::OutputDither>());
    m_settings->subscribe<Settings::Core::OutputBitDepth>(this, [this](int bitdepth) {
        const AudioFormat inputFormat   = m_format;
        const AudioFormat currentOutput = m_pipeline.outputFormat();
        AudioFormat desiredOutput       = m_pipeline.setOutputBitdepth(static_cast<SampleFormat>(bitdepth));

        if(!desiredOutput.isValid() && inputFormat.isValid()) {
            desiredOutput = inputFormat;
        }

        const bool outputFormatChanged
            = inputFormat.isValid() && m_pipeline.hasOutput() && outputReinitRequired(currentOutput, desiredOutput);

        if(outputFormatChanged) {
            reinitOutputForCurrentFormat();
        }
    });
    m_settings->subscribe<Settings::Core::OutputDither>(this, [this](bool dither) { m_pipeline.setDither(dither); });
}

void AudioEngine::updatePlaybackState(Engine::PlaybackState state)
{
    const auto prevState = m_playbackState.exchange(state, std::memory_order_relaxed);
    if(prevState != state) {
        switch(state) {
            case Engine::PlaybackState::Playing:
                m_audioClock.setPlaying(m_audioClock.position());
                if(!isCrossfading(m_phase) && !isFadingTransport(m_phase) && m_phase != Playback::Phase::Seeking) {
                    setPhase(Playback::Phase::Playing, PhaseChangeReason::PlaybackStatePlaying);
                }
                break;
            case Engine::PlaybackState::Paused:
                m_audioClock.setPaused();
                setPhase(Playback::Phase::Paused, PhaseChangeReason::PlaybackStatePaused);
                break;
            case Engine::PlaybackState::Stopped:
                setPhase(Playback::Phase::Stopped, PhaseChangeReason::PlaybackStateStopped);
                m_visualisationBackend->setStopped();
                m_audioClock.setStopped();
                break;
            case Engine::PlaybackState::Error:
                setPhase(Playback::Phase::Error, PhaseChangeReason::PlaybackStateError);
                m_visualisationBackend->setStopped();
                m_audioClock.setStopped();
                break;
        }
        Q_EMIT stateChanged(state);
    }

    refreshVbrUpdateTimer();
}

void AudioEngine::updateTrackStatus(Engine::TrackStatus status, bool flushDspOnEnd)
{
    const auto prevStatus = m_trackStatus.exchange(status, std::memory_order_relaxed);
    const bool seekable   = m_decoder.isValid() && m_decoder.isSeekable();
    if(prevStatus != status) {
        Q_EMIT trackStatusContextChanged(status, m_currentTrack, m_trackGeneration, seekable);
    }

    if(status == Engine::TrackStatus::Loading) {
        setPhase(Playback::Phase::Loading, PhaseChangeReason::TrackStatusLoading);
    }

    if(status == Engine::TrackStatus::End && flushDspOnEnd) {
        m_pipeline.flushDsp(DspNode::FlushMode::EndOfTrack);
    }
}

void AudioEngine::setPhase(const Playback::Phase phase, const PhaseChangeReason reason)
{
    if(m_phase == phase) {
        return;
    }

    const QString previousPhaseName = Utils::Enum::toString(m_phase);
    const QString nextPhaseName     = Utils::Enum::toString(phase);
    const QString reasonName        = Utils::Enum::toString(reason);

    qCDebug(ENGINE) << "Playback phase changed:" << (previousPhaseName.isEmpty() ? u"Unknown"_s : previousPhaseName)
                    << "->" << (nextPhaseName.isEmpty() ? u"Unknown"_s : nextPhaseName)
                    << "reason=" << (reasonName.isEmpty() ? u"Unknown"_s : reasonName);
    m_phase = phase;
}

bool AudioEngine::hasPlaybackState(Engine::PlaybackState state) const
{
    return m_playbackState.load(std::memory_order_relaxed) == state;
}

bool AudioEngine::signalTrackEndOnce(bool flushDspOnEnd)
{
    if(!shouldEmitTrackEndOnce(m_lastEndedTrack, m_currentTrack)) {
        return false;
    }

    qCDebug(ENGINE) << "Emitting track-end status:" << "trackId=" << m_currentTrack.id()
                    << "generation=" << m_trackGeneration << "flushDspOnEnd=" << flushDspOnEnd;
    updateTrackStatus(Engine::TrackStatus::End, flushDspOnEnd);
    return true;
}

void AudioEngine::clearTrackEndLatch()
{
    m_lastEndedTrack = {};
}

AudioEngine::TrackEndingResult AudioEngine::checkTrackEnding(const AudioStreamPtr& stream, const uint64_t relativePosMs,
                                                             const uint64_t audiblePosMs)
{
    if(!stream) {
        return {};
    }

    const uint64_t bufferedMs        = stream->bufferedDurationMs();
    const uint64_t playbackDelayMs   = m_pipeline.playbackDelayMs();
    const uint64_t transitionDelayMs = m_pipeline.transitionPlaybackDelayMs();
    const double delayToTrackScale   = std::clamp(m_pipeline.playbackDelayToTrackScale(), 0.05, 8.0);

    uint64_t timelineDelayMs{playbackDelayMs};
    if(playbackDelayMs > 0) {
        const auto scaledDelay = std::llround(static_cast<long double>(playbackDelayMs) * delayToTrackScale);
        timelineDelayMs        = static_cast<uint64_t>(
            std::clamp<long double>(scaledDelay, 0.0L, static_cast<long double>(std::numeric_limits<uint64_t>::max())));
    }

    uint64_t drainDelayMs{transitionDelayMs};
    if(transitionDelayMs > 0) {
        const auto scaledDelay = std::llround(static_cast<long double>(transitionDelayMs) * delayToTrackScale);
        drainDelayMs           = static_cast<uint64_t>(
            std::clamp<long double>(scaledDelay, 0.0L, static_cast<long double>(std::numeric_limits<uint64_t>::max())));
    }

    uint64_t remainingOutputMs{bufferedMs};
    if(remainingOutputMs > std::numeric_limits<uint64_t>::max() - drainDelayMs) {
        remainingOutputMs = std::numeric_limits<uint64_t>::max();
    }
    else {
        remainingOutputMs += drainDelayMs;
    }

    PlaybackTransitionCoordinator::TrackEndingInput input;
    const auto configuredMode               = configuredTrackEndAutoTransitionMode();
    const bool crossfadeUsesAudibleBoundary = configuredMode == AutoTransitionMode::Crossfade
                                           && m_crossfadeSwitchPolicy != Engine::CrossfadeSwitchPolicy::Boundary;

    input.positionMs              = crossfadeUsesAudibleBoundary ? audiblePosMs : relativePosMs;
    input.durationMs              = m_currentTrack.duration();
    input.durationBoundaryEnabled = isBoundedSegmentTrack(m_currentTrack);
    input.predictiveTimelineHintsEnabled
        = shouldEnableTimelineTransitionHints(m_currentTrack, m_decoderPlaybackHints, m_decoder.repeatHandling());
    input.timelineDelayMs        = crossfadeUsesAudibleBoundary ? 0 : timelineDelayMs;
    input.remainingOutputMs      = remainingOutputMs;
    input.endOfInput             = stream->endOfInput() || stream->readLimitReached();
    input.bufferEmpty            = stream->bufferEmpty() || stream->readLimitReached();
    input.autoCrossfadeEnabled   = configuredMode == AutoTransitionMode::Crossfade;
    input.gaplessEnabled         = configuredMode == AutoTransitionMode::Gapless;
    input.autoFadeOutMs          = input.autoCrossfadeEnabled ? m_crossfadingValues.autoChange.effectiveOutMs() : 0;
    input.autoFadeInMs           = input.autoCrossfadeEnabled ? m_crossfadingValues.autoChange.effectiveInMs() : 0;
    input.boundaryFadeEnabled    = configuredMode == AutoTransitionMode::BoundaryFade;
    input.boundaryFadeOutMs      = input.boundaryFadeEnabled ? m_fadingValues.boundary.effectiveOutMs() : 0;
    input.gaplessPrepareWindowMs = GaplessPrepareLeadMs;

    auto result = m_transitions.evaluateTrackEnding(input);
    return result;
}

uint64_t AudioEngine::preferredPreparedPrefillMs() const
{
    const uint64_t scaledDelayMs = scaledTransitionDelayMs();

    uint64_t overlapLeadMs{0};
    if(configuredTrackEndAutoTransitionMode() == AutoTransitionMode::Crossfade) {
        const uint64_t fadeOutMs = static_cast<uint64_t>(std::max(0, m_crossfadingValues.autoChange.effectiveOutMs()));
        const uint64_t fadeInMs  = static_cast<uint64_t>(std::max(0, m_crossfadingValues.autoChange.effectiveInMs()));
        overlapLeadMs            = std::min(fadeOutMs, fadeInMs);
    }

    const auto preferredPrefillMs = saturatingAdd(saturatingAdd(scaledDelayMs, overlapLeadMs), PrefillSafetyMarginMs);
    if(boundaryCrossfadeOverlapMs() == 0) {
        return preferredPrefillMs;
    }

    return std::max(preferredPrefillMs, transitionReserveMs());
}

Engine::PlaybackItem AudioEngine::currentPlaybackItem() const
{
    return {.track = m_currentTrack, .itemId = m_currentTrackItemId};
}

Engine::PlaybackItem AudioEngine::upcomingTrackCandidateItem() const
{
    return {.track = m_upcomingTrackCandidate, .itemId = m_upcomingTrackCandidateItemId};
}

Engine::PlaybackItem AudioEngine::preparedCrossfadeTargetItem() const
{
    return {.track = m_preparedCrossfadeTransition.targetTrack, .itemId = m_preparedCrossfadeTransition.targetItemId};
}

Engine::PlaybackItem AudioEngine::preparedGaplessTargetItem() const
{
    return {.track = m_preparedGaplessTransition.targetTrack, .itemId = m_preparedGaplessTransition.targetItemId};
}

bool AudioEngine::hasStagedPreparedGaplessDecoder() const
{
    if(!m_preparedGaplessTransition.active || !m_preparedGaplessTransition.decoderAdopted
       || m_preparedGaplessTransition.sourceGeneration != m_trackGeneration) {
        return false;
    }

    const auto activeStream = m_decoder.activeStream();
    return activeStream && activeStream->id() == m_preparedGaplessTransition.streamId
        && m_preparedGaplessTransition.preCommitTimingStream;
}

std::optional<AudioEngine::AutoTransitionEligibility>
AudioEngine::evaluateAutoTransitionEligibility(const Track& track, bool isManualChange, bool requireTransitionReady,
                                               const char** rejectionReason) const
{
    const auto reject = [rejectionReason](const char* reason) -> std::optional<AutoTransitionEligibility> {
        if(rejectionReason) {
            *rejectionReason = reason;
        }
        return {};
    };

    if(rejectionReason) {
        *rejectionReason = "eligible";
    }

    if(!isManualChange && (!supportsAutomaticPreparation(m_currentTrack) || !supportsAutomaticPreparation(track))) {
        return reject("remote-stream");
    }

    if(!isManualChange && m_fadeController.hasPendingFade()) {
        return reject("pending-fade");
    }

    if(!track.isValid()) {
        return reject("invalid-track");
    }

    if(!isManualChange && isMultiTrackFileTransition(m_currentTrack, track)) {
        // Keep multi-track same-file transitions on the non-crossfade path
        return reject("same-file-segment");
    }

    const auto& transitionSpec = !isManualChange ? m_crossfadingValues.autoChange : m_crossfadingValues.manualChange;
    const int baseFadeOutMs    = transitionSpec.effectiveOutMs();
    const int baseFadeInMs     = transitionSpec.effectiveInMs();

    const auto configuredMode = !isManualChange ? configuredTrackEndAutoTransitionMode() : AutoTransitionMode::None;
    const bool crossfadeMix
        = isManualChange
            ? (m_crossfadeEnabled && !TrackPlayback::crossfadingDisabled(m_currentTrack)
               && !TrackPlayback::crossfadingDisabled(track) && (baseFadeInMs > 0 || baseFadeOutMs > 0))
            : (configuredMode == AutoTransitionMode::Crossfade && !TrackPlayback::crossfadingDisabled(track));
    const bool boundaryFadeEnabled = !isManualChange && configuredMode == AutoTransitionMode::BoundaryFade;
    const bool gaplessHandoff
        = !isManualChange && (configuredMode == AutoTransitionMode::Gapless || boundaryFadeEnabled);

    if(!crossfadeMix && !gaplessHandoff) {
        return reject("auto-transition-disabled");
    }

    if(!isManualChange && requireTransitionReady) {
        if(!m_transitions.isReadyForAutoTransition()) {
            return reject("transition-not-ready");
        }
        const auto readyMode = m_transitions.autoTransitionMode();
        if(crossfadeMix && readyMode != AutoTransitionMode::Crossfade) {
            return reject("transition-mode-not-crossfade");
        }
        if(!crossfadeMix && gaplessHandoff && boundaryFadeEnabled && readyMode != AutoTransitionMode::BoundaryFade) {
            return reject("transition-mode-not-boundary-fade");
        }
        if(!crossfadeMix && gaplessHandoff && !boundaryFadeEnabled && readyMode != AutoTransitionMode::Gapless) {
            return reject("transition-mode-not-gapless");
        }
    }

    if(!hasPlaybackState(Engine::PlaybackState::Playing)) {
        return reject("playback-not-playing");
    }

    if(!m_decoder.isValid()) {
        return reject("decoder-invalid");
    }

    if(!m_decoder.allowsConcurrentDecoding()) {
        return reject("current-decoder-exclusive");
    }

    if(m_transitions.isSeekInProgress()) {
        return reject("seek-in-progress");
    }

    const bool directManualRemoteCrossfade = isManualChange && (m_currentTrack.isRemote() || track.isRemote());

    if(m_preparedNext && samePlaybackItem(Engine::PlaybackItem{.track = track}, m_preparedNext->item)
       && !m_preparedNext->allowsConcurrentDecoding) {
        return reject("target-decoder-exclusive");
    }

    if(!directManualRemoteCrossfade) {
        if(!m_preparedNext || !samePlaybackItem(Engine::PlaybackItem{.track = track}, m_preparedNext->item)
           || !m_preparedNext->format.isValid()) {
            return reject("prepared-track-missing");
        }
    }

    const auto inputFormat = m_pipeline.inputFormat();
    if(!inputFormat.isValid()) {
        return reject("pipeline-input-format-invalid");
    }

    if(!directManualRemoteCrossfade) {
        const AudioFormat currentMixFormat = m_pipeline.predictPerTrackFormat(inputFormat);
        const AudioFormat nextMixFormat    = m_pipeline.predictPerTrackFormat(m_preparedNext->format);
        if(!gaplessFormatsMatch(currentMixFormat, nextMixFormat)) {
            return reject("format-mismatch");
        }
    }

    auto currentStream = m_decoder.activeStream();
    if(!currentStream) {
        return reject("current-stream-missing");
    }

    int fadeOutDurationMs      = crossfadeMix ? std::max(0, baseFadeOutMs) : 0;
    const int fadeInDurationMs = crossfadeMix ? std::max(0, baseFadeInMs) : 0;

    if(crossfadeMix && !isManualChange && m_currentTrack.duration() > 0) {
        const uint64_t relativePosMs
            = relativeTrackPositionMs(currentStream->positionMs(), m_streamToTrackOriginMs, m_currentTrack.offset());
        const uint64_t remainingTrackMs
            = relativePosMs < m_currentTrack.duration() ? (m_currentTrack.duration() - relativePosMs) : 0;
        const int remainingWindowMs
            = static_cast<int>(std::min<uint64_t>(remainingTrackMs, std::numeric_limits<int>::max()));
        fadeOutDurationMs = std::min(fadeOutDurationMs, remainingWindowMs);
    }

    if(crossfadeMix && fadeOutDurationMs <= 0 && fadeInDurationMs <= 0) {
        return reject("zero-crossfade-window");
    }

    return AutoTransitionEligibility{
        .crossfadeMix      = crossfadeMix,
        .gaplessHandoff    = gaplessHandoff,
        .fadeOutDurationMs = fadeOutDurationMs,
        .fadeInDurationMs  = fadeInDurationMs,
    };
}

bool AudioEngine::isAutoTransitionEligible(const Track& track) const
{
    return evaluateAutoTransitionEligibility(track, false, false).has_value();
}

void AudioEngine::setCurrentTrackContext(const Engine::PlaybackItem& item)
{
    m_currentTrack       = item.track;
    m_currentTrackItemId = item.itemId;
    updateAutoCrossfadeAlbumMatch();
    ++m_trackGeneration;
    m_lastAppliedSeekRequestId = 0;
    m_lastVbrUpdateAt          = {};
    m_positionCoordinator.resetContinuity();
    clearAutoAdvanceState();
    clearPendingAudibleTrackCommit();

    updatePositionContext(m_pipeline.currentStatus().timelineEpoch);
    publishBitrate(item.track.bitrate());
    refreshVbrUpdateTimer();
}

void AudioEngine::setStreamToTrackOriginForTrack(const Track& track)
{
    m_streamToTrackOriginMs = track.offset();
}

void AudioEngine::updateCurrentStreamReadLimit()
{
    const auto stream = m_decoder.activeStream();
    if(!stream) {
        return;
    }

    // Only an adjacent segment can consume audio beyond the current logical boundary
    const bool contiguousHandoff
        = m_trackEndAutoTransitionEnabled && isContiguousSameFileSegment(m_currentTrack, m_upcomingTrackCandidate);
    if(contiguousHandoff || !isBoundedSegmentTrack(m_currentTrack) || m_currentTrack.duration() == 0) {
        stream->clearReadLimit();
        return;
    }

    const uint64_t absoluteEndMs = saturatingAdd(m_currentTrack.offset(), m_currentTrack.duration());
    const uint64_t streamEndMs  = absoluteEndMs > m_streamToTrackOriginMs ? absoluteEndMs - m_streamToTrackOriginMs : 0;
    const AudioFormat format    = stream->format();
    const auto sampleRate       = static_cast<uint64_t>(format.isValid() ? format.sampleRate() : 0);
    const auto channels         = static_cast<uint64_t>(std::max(1, format.channelCount()));
    const uint64_t maxFrames    = (std::numeric_limits<uint64_t>::max() - 1) / channels;
    const uint64_t wholeSeconds = streamEndMs / Time::MsPerSecond;

    uint64_t frames{maxFrames};
    if(sampleRate == 0 || wholeSeconds <= maxFrames / sampleRate) {
        const uint64_t wholeFrames   = wholeSeconds * sampleRate;
        const uint64_t partialFrames = ((streamEndMs % Time::MsPerSecond) * sampleRate) / Time::MsPerSecond;
        frames                       = std::min(maxFrames, saturatingAdd(wholeFrames, partialFrames));
    }

    stream->setReadLimitSamples(frames * channels);
}

bool AudioEngine::initDecoder(const Engine::PlaybackItem& item, bool allowPreparedStream)
{
    const Track& track = item.track;
    m_decoder.reset();
    m_decoderName.clear();

    if(!track.isValid()) {
        return false;
    }

    if(m_preparedNext && samePlaybackItem(item, m_preparedNext->item)) {
        auto& prepared               = *m_preparedNext;
        const bool hasPreparedStream = prepared.preparedStream != nullptr;
        const bool decoderAdvanced   = prepared.preparedDecodePositionMs > track.offset();
        const QString decoderName    = prepared.loadedDecoder.name;

        if(!m_decoder.adoptPreparedDecoder(std::move(prepared.loadedDecoder), track)) {
            qCWarning(ENGINE) << "Failed to adopt prepared decoder";
            clearPreparedNextTrack();
            return false;
        }

        if(hasPreparedStream) {
            if(allowPreparedStream) {
                m_decoder.setActiveStream(prepared.preparedStream);
                m_decoder.setPreparedDecodePosition(prepared.preparedDecodePositionMs);
            }
            else {
                m_decoder.seek(m_decoder.startPosition());
            }
        }
        else if(decoderAdvanced) {
            m_decoder.seek(m_decoder.startPosition());
        }

        m_decoderName = decoderName;
        clearPreparedNextTrack();
        return true;
    }

    auto decoder = m_audioLoader->loadDecoderForTrack(track, AudioDecoder::UpdateTracks, m_decoderPlaybackHints);
    if(!decoder.decoder) {
        qCWarning(ENGINE) << "No decoder available for track:" << track.filepath();
        return false;
    }

    const QString decoderName = decoder.name;
    if(!m_decoder.init(std::move(decoder), track)) {
        qCWarning(ENGINE) << "Failed to initialse decoder context";
        return false;
    }

    m_decoderName = decoderName;

    return true;
}

bool AudioEngine::setupNewTrackStream(const Track& track, bool applyPendingSeek)
{
    const int streamBufferLength = streamBufferLengthMs(track);
    const auto outputSnapshot    = m_pipeline.outputQueueSnapshot();
    const int outputDemandMs     = startupPrefillFromOutputQueueMs(outputSnapshot, m_pipeline.outputFormat());

    int targetMs{0};

    if(track.isRemote()) {
        targetMs = std::max(remotePrebufferTargetMs(streamBufferLength), outputDemandMs);
    }
    else {
        const int baseMs       = m_playbackBufferLengthMs / 4;
        const int decodeHighMs = std::max(1, m_decoder.highWatermarkMs());
        targetMs               = std::max({baseMs, decodeHighMs, outputDemandMs, m_decoder.playbackPrebufferMs()});
    }

    const auto startupPrefillMs = std::clamp(targetMs, 1, std::max(1, streamBufferLength));

    const size_t bufferSamples
        = Audio::bufferSamplesFromMs(streamBufferLength, m_format.sampleRate(), m_format.channelCount());

    auto stream = m_decoder.createStream(bufferSamples, Engine::FadeCurve::Linear);
    if(!stream) {
        qCWarning(ENGINE) << "Failed to create track stream";
        return false;
    }

    stream->setTrack(track);
    m_decoder.setActiveStream(stream);

    if(m_decoder.startPosition() > 0) {
        m_decoder.seek(m_decoder.startPosition());
        m_decoder.syncStreamPosition();
    }

    updateCurrentStreamReadLimit();
    m_decoder.start();

    if(applyPendingSeek) {
        if(!registerAndSwitchStream(stream, "Failed to register stream for pending seek")) {
            return false;
        }

        const auto pendingSeek = m_transitions.takePendingInitialSeekForTrack(track.id());
        if(!pendingSeek.has_value() || !m_decoder.isSeekable()) {
            prefillActiveStream(startupPrefillMs);
            return true;
        }

        performSimpleSeek(pendingSeek->positionMs, pendingSeek->requestId, startupPrefillMs);

        if(m_initialRestore && m_initialRestore->trackId == track.id()
           && m_initialRestore->positionMs == pendingSeek->positionMs) {
            m_initialRestore->applied = true;
        }

        if(!m_decoder.isValid()) {
            qCWarning(ENGINE) << "Pending-seek stream setup left decoder invalid";
            return false;
        }
    }
    else {
        prefillActiveStream(startupPrefillMs);

        if(!registerAndSwitchStream(stream, "Failed to register stream")) {
            return false;
        }
    }

    return true;
}

bool AudioEngine::registerAndSwitchStream(const AudioStreamPtr& stream, const char* failureMessage)
{
    const StreamId streamId = m_pipeline.registerStream(stream);
    if(streamId == InvalidStreamId) {
        qCWarning(ENGINE) << failureMessage;
        return false;
    }

    m_pipeline.switchToStream(streamId);
    return true;
}

void AudioEngine::cleanupDecoderActiveStreamFromPipeline(bool removeFromMixer)
{
    if(auto stream = m_decoder.activeStream()) {
        const StreamId streamId = stream->id();

        if(removeFromMixer) {
            m_pipeline.removeStream(streamId);
        }

        m_pipeline.unregisterStream(streamId);
    }
}

void AudioEngine::clearPreparedNextTrack()
{
    if(m_preparedNext.has_value() && m_preparedNext->isValid() && m_preparedNext->loadedDecoder.decoder) {
        m_preparedNext->loadedDecoder.decoder->stop();
    }
    m_preparedNext.reset();

    clearPreparedCrossfadeTransition();
    clearPreparedGaplessTransition();
}

void AudioEngine::clearPreparedCrossfadeTransition()
{
    m_preparedCrossfadeTransition = {};
}

void AudioEngine::clearPreparedGaplessTransition()
{
    if(const auto& previousStream = m_preparedGaplessTransition.preCommitTimingStream) {
        // The mixer retains the outgoing stream until its buffered audio has drained
        m_pipeline.unregisterStream(previousStream->id());
    }
    m_preparedGaplessTransition = {};
}

void AudioEngine::discardPreparedGaplessTransition(bool preserveDecoderOwnedStream)
{
    if(!m_preparedGaplessTransition.active) {
        return;
    }

    const StreamId preparedStreamId{m_preparedGaplessTransition.streamId};
    const auto activeStream = m_decoder.activeStream();
    const bool decoderOwnsPreparedStream
        = activeStream && preparedStreamId != InvalidStreamId && activeStream->id() == preparedStreamId;

    if(preparedStreamId != InvalidStreamId && (!preserveDecoderOwnedStream || !decoderOwnsPreparedStream)) {
        qCDebug(ENGINE) << "Discarding prepared gapless transition stream:"
                        << "trackId=" << m_preparedGaplessTransition.targetTrack.id()
                        << "itemId=" << m_preparedGaplessTransition.targetItemId
                        << "generation=" << m_preparedGaplessTransition.sourceGeneration
                        << "preparedStreamId=" << preparedStreamId << "decoderOwned=" << decoderOwnsPreparedStream;
        m_pipeline.removeStream(preparedStreamId);
        m_pipeline.unregisterStream(preparedStreamId);

        if(m_preparedNext && m_preparedNext->preparedStream
           && m_preparedNext->preparedStream->id() == preparedStreamId) {
            m_preparedNext.reset();
        }
    }

    clearPreparedGaplessTransition();
}

void AudioEngine::disarmStalePreparedTransitions(const Track& contextTrack, uint64_t contextGeneration)
{
    const auto clearStaleCrossfade = [&] {
        if(!m_preparedCrossfadeTransition.active) {
            return;
        }

        const bool generationMismatch = m_preparedCrossfadeTransition.sourceGeneration != contextGeneration;
        const bool trackMismatch      = !sameTrackIdentity(m_preparedCrossfadeTransition.targetTrack, contextTrack);
        if(!generationMismatch && !trackMismatch) {
            return;
        }

        qCDebug(ENGINE) << "Disarming stale prepared crossfade transition:"
                        << "contextTrackId=" << contextTrack.id() << "contextGeneration=" << contextGeneration
                        << "preparedTrackId=" << m_preparedCrossfadeTransition.targetTrack.id()
                        << "preparedGeneration=" << m_preparedCrossfadeTransition.sourceGeneration
                        << "trackMismatch=" << trackMismatch << "generationMismatch=" << generationMismatch;
        clearPreparedCrossfadeTransition();
    };

    const auto clearStaleGapless = [&] {
        if(!m_preparedGaplessTransition.active) {
            return;
        }

        const bool generationMismatch = m_preparedGaplessTransition.sourceGeneration != contextGeneration;
        const bool trackMismatch      = !sameTrackIdentity(m_preparedGaplessTransition.targetTrack, contextTrack);
        if(!generationMismatch && !trackMismatch) {
            return;
        }

        qCDebug(ENGINE) << "Disarming stale prepared gapless transition:"
                        << "contextTrackId=" << contextTrack.id() << "contextGeneration=" << contextGeneration
                        << "preparedTrackId=" << m_preparedGaplessTransition.targetTrack.id()
                        << "preparedGeneration=" << m_preparedGaplessTransition.sourceGeneration
                        << "trackMismatch=" << trackMismatch << "generationMismatch=" << generationMismatch;
        discardPreparedGaplessTransition(false);
    };

    clearStaleCrossfade();
    clearStaleGapless();
}

void AudioEngine::clearPreparedNextTrackAndCancelPendingJobs()
{
    m_pendingManualRemoteCrossfade.reset();
    cancelPendingPrepareJobs();
    clearPreparedNextTrack();
}

bool AudioEngine::prepareNextTrackImmediate(const Engine::PlaybackItem& item, const uint64_t prefillTargetMs)
{
    if(writingSource(item.track)) {
        return false;
    }
    const Track& track = item.track;
    if(!track.isValid()) {
        return false;
    }
    if(m_currentTrack.isRemote() || track.isRemote()) {
        clearPreparedNextTrack();
        return false;
    }

    const uint64_t preparedBufferMs = transitionReserveMs();
    NextTrackPreparer::Context context;
    context.audioLoader                     = m_audioLoader;
    context.currentTrack                    = m_currentTrack;
    context.playbackState                   = m_playbackState.load(std::memory_order_relaxed);
    context.playbackHints                   = m_decoderPlaybackHints;
    context.currentAllowsConcurrentDecoding = m_decoder.allowsConcurrentDecoding();
    context.bufferLengthMs                  = preparedBufferMs;
    context.preferredPrefillMs              = (prefillTargetMs > 0) ? prefillTargetMs : preferredPreparedPrefillMs();

    auto prepared = NextTrackPreparer::prepare(track, context);
    if(!prepared.isValid()) {
        clearPreparedNextTrack();
        return false;
    }

    prepared.item  = item;
    m_preparedNext = std::move(prepared);

    const char* readinessReason = "eligible";
    (void)evaluateAutoTransitionEligibility(track, false, false, &readinessReason);
    if(isFormatMismatchReadinessReason(readinessReason) && m_preparedNext->preparedStream) {
        qCDebug(ENGINE) << "Discarding prepared next-track stream after format mismatch:"
                        << "trackId=" << track.id() << "itemId=" << item.itemId
                        << "preparedBufferedMs=" << m_preparedNext->preparedStream->bufferedDurationMs()
                        << "preparedDecodePosMs=" << m_preparedNext->preparedDecodePositionMs;
        m_preparedNext->preparedStream.reset();
    }

    return true;
}

bool AudioEngine::hasPreparedManualRemoteCrossfadeTarget(const Engine::PlaybackItem& item) const
{
    return m_preparedNext && samePlaybackItem(item, m_preparedNext->item) && m_preparedNext->format.isValid()
        && m_preparedNext->preparedStream;
}

bool AudioEngine::enqueueManualRemoteCrossfadePrepare(const Engine::PlaybackItem& item)
{
    if(!item.track.isValid() || writingSource(item.track) || !(m_currentTrack.isRemote() || item.track.isRemote())) {
        return false;
    }

    const char* readinessReason = "eligible";
    if(!evaluateAutoTransitionEligibility(item.track, true, false, &readinessReason).has_value()) {
        qCDebug(ENGINE) << "Manual remote crossfade target will not be prepared:"
                        << "currentTrackId=" << m_currentTrack.id() << "currentItemId=" << m_currentTrackItemId
                        << "targetTrackId=" << item.track.id() << "targetItemId=" << item.itemId
                        << "reason=" << readinessReason;
        return false;
    }

    if(m_pendingManualRemoteCrossfade && samePlaybackItem(item, m_pendingManualRemoteCrossfade->item)) {
        qCDebug(ENGINE) << "Manual remote crossfade target preparation already pending:"
                        << "currentTrackId=" << m_currentTrack.id() << "currentItemId=" << m_currentTrackItemId
                        << "targetTrackId=" << item.track.id() << "targetItemId=" << item.itemId;
        return true;
    }

    clearPreparedNextTrackAndCancelPendingJobs();

    const auto requestId = m_nextManualRemoteCrossfadeRequestId++;
    m_pendingManualRemoteCrossfade
        = PendingManualRemoteCrossfade{.item = item, .requestId = requestId, .sourceGeneration = m_trackGeneration};

    const int streamBufferMs = streamBufferLengthMs(item.track);
    const auto prefillMs     = static_cast<uint64_t>(remotePrebufferTargetMs(streamBufferMs));

    NextTrackPrepareWorker::Request request;
    request.requestId                               = requestId;
    request.purpose                                 = NextTrackPrepareWorker::Purpose::ManualRemoteCrossfade;
    request.item                                    = item;
    request.context.audioLoader                     = m_audioLoader;
    request.context.currentTrack                    = m_currentTrack;
    request.context.playbackState                   = m_playbackState.load(std::memory_order_relaxed);
    request.context.playbackHints                   = m_decoderPlaybackHints;
    request.context.currentAllowsConcurrentDecoding = m_decoder.allowsConcurrentDecoding();
    request.context.bufferLengthMs                  = static_cast<uint64_t>(std::max(1, streamBufferMs));
    request.context.preferredPrefillMs              = prefillMs;

    qCDebug(ENGINE) << "Queued manual remote crossfade target preparation:"
                    << "currentTrackId=" << m_currentTrack.id() << "currentItemId=" << m_currentTrackItemId
                    << "targetTrackId=" << item.track.id() << "targetItemId=" << item.itemId
                    << "requestId=" << requestId << "preferredPrefillMs=" << request.context.preferredPrefillMs
                    << "bufferLengthMs=" << request.context.bufferLengthMs;

    m_nextTrackPrepareWorker.replacePending(std::move(request));
    return true;
}

void AudioEngine::handleManualRemoteCrossfadePreparationResult(uint64_t requestId, const Engine::PlaybackItem& item,
                                                               NextTrackPreparationState prepared)
{
    if(!m_pendingManualRemoteCrossfade || m_pendingManualRemoteCrossfade->requestId != requestId
       || !samePlaybackItem(item, m_pendingManualRemoteCrossfade->item)
       || m_pendingManualRemoteCrossfade->sourceGeneration != m_trackGeneration) {
        qCDebug(ENGINE) << "Dropping stale manual remote crossfade preparation result:"
                        << "targetTrackId=" << item.track.id() << "targetItemId=" << item.itemId
                        << "requestId=" << requestId << "currentGeneration=" << m_trackGeneration;
        return;
    }

    m_pendingManualRemoteCrossfade.reset();

    const bool preparedValid           = prepared.isValid();
    const bool preparedStreamAvailable = preparedValid && prepared.preparedStream != nullptr;
    const uint64_t preparedBufferedMs  = preparedStreamAvailable ? prepared.preparedStream->bufferedDurationMs() : 0;
    const int remoteTargetMs
        = preparedStreamAvailable ? remotePrebufferTargetMs(prepared.preparedStream) : remotePrebufferTargetMs(0);

    if(!preparedValid || !preparedStreamAvailable || std::cmp_less(preparedBufferedMs, remoteTargetMs)) {
        qCWarning(ENGINE) << "Manual remote crossfade target preparation failed; keeping current stream:"
                          << "targetTrackId=" << item.track.id() << "targetItemId=" << item.itemId
                          << "target=" << item.track.filenameExt() << "prepared=" << preparedValid
                          << "preparedStream=" << preparedStreamAvailable << "preparedBufferedMs=" << preparedBufferedMs
                          << "targetMs=" << remoteTargetMs;
        clearPreparedNextTrack();
        Q_EMIT trackChangeRejected(item);
        return;
    }

    prepared.item  = item;
    m_preparedNext = std::move(prepared);

    qCDebug(ENGINE) << "Manual remote crossfade target prepared:"
                    << "currentTrackId=" << m_currentTrack.id() << "currentItemId=" << m_currentTrackItemId
                    << "targetTrackId=" << item.track.id() << "targetItemId=" << item.itemId
                    << "preparedBufferedMs=" << preparedBufferedMs << "targetMs=" << remoteTargetMs;

    const AudioFormat currentInputFormat = m_pipeline.inputFormat();
    if(currentInputFormat.isValid()) {
        const AudioFormat currentMixFormat = m_pipeline.predictPerTrackFormat(currentInputFormat);
        const AudioFormat targetMixFormat  = m_pipeline.predictPerTrackFormat(m_preparedNext->format);
        if(!gaplessFormatsMatch(currentMixFormat, targetMixFormat)) {
            qCWarning(ENGINE) << "Prepared manual remote crossfade format mismatch; loading target directly:"
                              << "currentRate=" << currentMixFormat.sampleRate()
                              << "currentChannels=" << currentMixFormat.channelCount()
                              << "currentFormat=" << currentMixFormat.prettyFormat()
                              << "targetRate=" << targetMixFormat.sampleRate()
                              << "targetChannels=" << targetMixFormat.channelCount()
                              << "targetFormat=" << targetMixFormat.prettyFormat()
                              << "track=" << item.track.filenameExt();
            executeFullReinitLoad(item, false, false);
            return;
        }
    }

    if(!startTrackCrossfade(item, true)) {
        qCWarning(ENGINE) << "Prepared manual remote crossfade could not be committed; keeping current stream:"
                          << "targetTrackId=" << item.track.id() << "targetItemId=" << item.itemId
                          << "target=" << item.track.filenameExt();
        clearPreparedNextTrack();
        Q_EMIT trackChangeRejected(item);
        return;
    }

    if(m_trackStatus.load(std::memory_order_relaxed) == Engine::TrackStatus::Buffered) {
        prepareUpcomingTrackCandidate();
    }
}

void AudioEngine::clearPendingManualRemoteCrossfade(bool cancelJobs)
{
    m_pendingManualRemoteCrossfade.reset();
    if(cancelJobs) {
        cancelPendingPrepareJobs();
    }
}

void AudioEngine::cancelPendingPrepareJobs()
{
    m_nextTrackPrepareWorker.cancelPendingJobs();
    m_autoAdvanceState.drainPrepareRequested = false;
    m_autoAdvanceState.drainPrepareAttempted = false;
}

void AudioEngine::enqueuePrepareNextTrack(const Engine::PlaybackItem& item, uint64_t requestId,
                                          uint64_t prefillTargetMs)
{
    const Track& track    = item.track;
    const uint64_t itemId = item.itemId;
    if(writingSource(track)) {
        Q_EMIT nextTrackReadiness(item, false, requestId);
        return;
    }
    const uint64_t preparedBufferMs = track.isRemote()
                                        ? std::max<uint64_t>(transitionReserveMs(), streamBufferLengthMs(track))
                                        : transitionReserveMs();
    NextTrackPrepareWorker::Request request;
    request.requestId                               = requestId;
    request.item                                    = item;
    request.context.audioLoader                     = m_audioLoader;
    request.context.currentTrack                    = m_currentTrack;
    request.context.playbackState                   = m_playbackState.load(std::memory_order_relaxed);
    request.context.playbackHints                   = m_decoderPlaybackHints;
    request.context.currentAllowsConcurrentDecoding = m_decoder.allowsConcurrentDecoding();
    request.context.bufferLengthMs                  = preparedBufferMs;
    request.context.preferredPrefillMs = (prefillTargetMs > 0) ? prefillTargetMs : preferredPreparedPrefillMs();
    if(track.isRemote()) {
        request.context.preferredPrefillMs = std::max<uint64_t>(request.context.preferredPrefillMs,
                                                                remotePrebufferTargetMs(streamBufferLengthMs(track)));
        m_autoAdvanceState.generation      = m_trackGeneration;
        m_autoAdvanceState.drainPrepareRequested = true;
    }

    qCDebug(ENGINE) << "Queued next-track preparation:" << "currentTrackId=" << m_currentTrack.id()
                    << "currentItemId=" << m_currentTrackItemId << "trackId=" << track.id() << "itemId=" << itemId
                    << "requestId=" << requestId << "preferredPrefillMs=" << request.context.preferredPrefillMs
                    << "bufferLengthMs=" << request.context.bufferLengthMs
                    << "configuredMode=" << Utils::Enum::toString(configuredTrackEndAutoTransitionMode());

    m_nextTrackPrepareWorker.replacePending(std::move(request));
}

void AudioEngine::applyPreparedNextTrackResult(uint64_t jobToken, uint64_t requestId,
                                               NextTrackPrepareWorker::Purpose purpose,
                                               const Engine::PlaybackItem& item, NextTrackPreparationState prepared)
{
    const Track& track    = item.track;
    const uint64_t itemId = item.itemId;
    if(writingSource(track) || jobToken != m_nextTrackPrepareWorker.activeJobToken()) {
        qCDebug(ENGINE) << "Dropping stale next-track preparation result:" << "trackId=" << track.id()
                        << "itemId=" << itemId << "requestId=" << requestId << "jobToken=" << jobToken
                        << "activeJobToken=" << m_nextTrackPrepareWorker.activeJobToken();
        return;
    }

    if(purpose == NextTrackPrepareWorker::Purpose::ManualRemoteCrossfade) {
        handleManualRemoteCrossfadePreparationResult(requestId, item, std::move(prepared));
        return;
    }

    bool ready{false};
    const bool preparedValid           = prepared.isValid();
    const bool preparedStreamAvailable = preparedValid && prepared.preparedStream != nullptr;
    const uint64_t preparedBufferedMs  = preparedStreamAvailable ? prepared.preparedStream->bufferedDurationMs() : 0;
    const uint64_t preparedDecodePosMs = preparedValid ? prepared.preparedDecodePositionMs : 0;
    const char* readinessReason        = preparedValid ? "eligible" : "prepare-failed";

    if(preparedValid) {
        m_preparedNext = std::move(prepared);
        ready          = evaluateAutoTransitionEligibility(track, false, false, &readinessReason).has_value();

        if(isFormatMismatchReadinessReason(readinessReason) && m_preparedNext->preparedStream) {
            qCDebug(ENGINE) << "Discarding prepared next-track stream after format mismatch:"
                            << "trackId=" << track.id() << "itemId=" << itemId
                            << "preparedBufferedMs=" << preparedBufferedMs
                            << "preparedDecodePosMs=" << preparedDecodePosMs;
            if(m_preparedNext->loadedDecoder.decoder->isSeekable()) {
                m_preparedNext->preparedStream.reset();
            }
            else {
                clearPreparedNextTrack();
            }
        }
    }
    else {
        clearPreparedNextTrack();
    }

    if(samePlaybackItem(item, upcomingTrackCandidateItem())) {
        m_autoAdvanceState.generation            = m_trackGeneration;
        m_autoAdvanceState.drainPrepareRequested = false;
    }

    qCDebug(ENGINE) << "Next-track preparation completed:" << "trackId=" << track.id() << "requestId=" << requestId
                    << "itemId=" << itemId << "prepared=" << preparedValid
                    << "preparedStream=" << preparedStreamAvailable << "preparedBufferedMs=" << preparedBufferedMs
                    << "preparedDecodePosMs=" << preparedDecodePosMs << "ready=" << ready
                    << "readyReason=" << readinessReason
                    << "matchesUpcomingCandidate=" << samePlaybackItem(item, upcomingTrackCandidateItem());

    Q_EMIT nextTrackReadiness(item, ready, requestId);

    if(samePlaybackItem(item, upcomingTrackCandidateItem())) {
        tryAutoAdvanceCommit();
    }
}

void AudioEngine::cleanupActiveStream()
{
    m_pipeline.cleanupOrphanImmediate();
    cleanupDecoderActiveStreamFromPipeline(true);
}

void AudioEngine::cleanupOrphanedStream()
{
    if(!m_pipeline.hasOrphanStream()) {
        const bool hadCrossfadePhase = isCrossfading(m_phase);

        if(hadCrossfadePhase && hasPlaybackState(Engine::PlaybackState::Playing)) {
            updateTrackStatus(Engine::TrackStatus::Buffered);
            setPhase(Playback::Phase::Playing, PhaseChangeReason::CrossfadeCleanupResumePlaying);
        }
        return;
    }

    if(!isCrossfading(m_phase)) {
        qCWarning(ENGINE) << "Orphaned stream exists while crossfade state is idle; cleaning up immediately";
        m_pipeline.cleanupOrphanImmediate();
    }
}

void AudioEngine::resetStreamToTrackOrigin()
{
    m_streamToTrackOriginMs = 0;
}

TrackLoadContext AudioEngine::buildLoadContext(const Track& track, bool manualChange) const
{
    return TrackLoadContext{
        .manualChange                = manualChange,
        .isPlaying                   = hasPlaybackState(Engine::PlaybackState::Playing),
        .decoderValid                = m_decoder.isValid(),
        .hasPendingTransportFade     = m_fadeController.hasPendingFade(),
        .involvesRemoteStream        = m_currentTrack.isRemote() || track.isRemote(),
        .isContiguousSameFileSegment = isContiguousSameFileSegment(m_currentTrack, track),
        .supportsRemoteTransitions
        = supportsAutomaticPreparation(m_currentTrack) && supportsAutomaticPreparation(track),
    };
}

bool AudioEngine::executeSegmentSwitchLoad(const Engine::PlaybackItem& item, bool preserveTransportFade)
{
    const Track& track = item.track;
    clearAutoCrossfadeTailFadeState();
    clearAutoBoundaryFadeState(true);

    // The active stream keeps its source timeline across logical segment changes
    qCDebug(ENGINE) << "Switching contiguous segment on active stream:" << track.filenameExt();

    const auto previousTrackStatus = m_trackStatus.load(std::memory_order_relaxed);

    if(!m_decoder.switchContiguousTrack(track)) {
        qCWarning(ENGINE) << "Contiguous segment switch could not retarget decoder state; falling back:"
                          << track.filenameExt();
        return false;
    }

    clearPreparedNextTrack();
    setCurrentTrackContext(item);
    updateCurrentStreamReadLimit();
    clearTrackEndLatch();
    m_transitions.clearTrackEnding();

    if(!preserveTransportFade) {
        m_fadeController.invalidateActiveFade();
    }

    if(previousTrackStatus == Engine::TrackStatus::End) {
        updateTrackStatus(Engine::TrackStatus::Buffered);
    }

    const auto stream           = m_decoder.activeStream();
    const bool streamWasStopped = stream && stream->state() == AudioStream::State::Stopped;

    if(stream && streamWasStopped) {
        m_pipeline.switchToStream(stream->id());
    }

    if(hasPlaybackState(Engine::PlaybackState::Playing)) {
        if(streamWasStopped) {
            const int restartPrefillMs = std::max(20, m_decoder.lowWatermarkMs());
            prefillActiveStream(restartPrefillMs);
        }

        if(const auto activeStream = m_decoder.activeStream()) {
            m_pipeline.sendStreamCommand(activeStream->id(), AudioStream::Command::Play);
        }
        m_pipeline.play();
        m_decoder.ensureDecodeTimerRunning();
    }

    updatePositionContext(m_pipeline.currentStatus().timelineEpoch);
    publishPosition(0, 0, 1.0, AudioClock::UpdateMode::Discontinuity, true);
    finaliseTrackCommit(Engine::TransitionMode::SegmentSwitch);
    return true;
}

bool AudioEngine::executeManualFadeDeferredLoad(const Engine::PlaybackItem& item)
{
    if(!handleManualChangeFade(item)) {
        return false;
    }

    if(m_pendingManualRemoteCrossfade && samePlaybackItem(item, m_pendingManualRemoteCrossfade->item)) {
        qCDebug(ENGINE) << "Deferring manual remote track load until target stream is prepared:"
                        << item.track.filenameExt();
    }
    else {
        qCDebug(ENGINE) << "Deferring manual track load until fade transition completes:" << item.track.filenameExt();
    }
    return true;
}

bool AudioEngine::executeAutoTransitionLoad(const Engine::PlaybackItem& item)
{
    if(!startTrackCrossfade(item, false)) {
        return false;
    }

    qCDebug(ENGINE) << "Starting automatic transition to:" << item.track.filenameExt();
    return true;
}

void AudioEngine::executeFullReinitLoad(const Engine::PlaybackItem& item, bool manualChange, bool preserveTransportFade)
{
    const Track& track = item.track;
    qCDebug(ENGINE) << "Loading track:" << track.filenameExt();

    clearAutoCrossfadeTailFadeState();
    clearAutoBoundaryFadeState(true);
    clearPendingAnalysisData();
    m_decoder.stopDecoding();
    clearInputBufferingState();
    cleanupActiveStream();

    const auto prevState = m_playbackState.load(std::memory_order_relaxed);

    setCurrentTrackContext(item);
    updateTrackStatus(Engine::TrackStatus::Loading);
    setStreamToTrackOriginForTrack(track);
    clearTrackEndLatch();
    if(!preserveTransportFade) {
        m_fadeController.invalidateActiveFade();
    }

    const bool preparedNextMatchesItem
        = !manualChange && m_preparedNext && samePlaybackItem(item, m_preparedNext->item);
    const AudioFormat oldInputFormat = m_pipeline.inputFormat();
    const AudioFormat currentOutput  = m_pipeline.outputFormat();
    const bool hasOutput             = m_pipeline.hasOutput();

    const auto desiredOutputForFormat = [this](const AudioFormat& format) {
        AudioFormat desiredOutput = m_pipeline.predictOutputFormat(format);
        if(!desiredOutput.isValid()) {
            desiredOutput = format;
        }
        return desiredOutput;
    };

    if(preparedNextMatchesItem && hasOutput && m_preparedNext->format.isValid()) {
        const AudioFormat preparedDesiredOutput = desiredOutputForFormat(m_preparedNext->format);
        const bool outputFormatChanged          = outputReinitRequired(currentOutput, preparedDesiredOutput);

        if(outputFormatChanged) {
            qCDebug(ENGINE) << "Format change bypasses prepared decoder reuse; reopening decoder at track start";
            clearPreparedNextTrack();
        }
    }

    const auto initDecoderForLoad = [this, &item](bool allowPreparedStream) {
        if(!initDecoder(item, allowPreparedStream)) {
            return false;
        }

        syncDecoderTrackMetadata();
        m_format = m_decoder.format();
        return true;
    };

    if(!initDecoderForLoad(!manualChange)) {
        updateTrackStatus(Engine::TrackStatus::Invalid);
        return;
    }

    m_transitions.clearTrackEnding();
    const AudioFormat desiredOutput = desiredOutputForFormat(m_format);
    const bool inputFormatChanged   = oldInputFormat.isValid() && !Audio::inputFormatsMatch(oldInputFormat, m_format);
    const bool outputFormatChanged  = outputReinitRequired(currentOutput, desiredOutput);

    if(!hasOutput || outputFormatChanged) {
        if(outputFormatChanged && hasOutput) {
            qCDebug(ENGINE) << "Format changed, reinitializing output";
            m_outputController.uninitOutput();
        }
        if(!m_outputController.initOutput(m_format, m_volume)) {
            updateTrackStatus(Engine::TrackStatus::Invalid);
            return;
        }
    }
    else if(inputFormatChanged) {
        m_pipeline.applyInputFormat(m_format);
    }
    publishPlaybackOutputInfo();

    const Track& activeTrack    = m_currentTrack;
    const bool applyPendingSeek = m_transitions.hasPendingInitialSeekForTrack(activeTrack.id());

    if(!setupNewTrackStream(activeTrack, applyPendingSeek)) {
        updateTrackStatus(Engine::TrackStatus::Invalid);
        return;
    }

    updateTrackStatus(Engine::TrackStatus::Loaded);

    const bool manualTransportFadeInterrupted = manualChange && preserveTransportFade;

    if(prevState == Engine::PlaybackState::Playing && !manualTransportFadeInterrupted
       && (m_pipeline.faderIsFading() || m_fadeController.hasPendingFade())) {
        m_fadeController.setFadeOnNext(true);
    }
    else if(prevState != Engine::PlaybackState::Playing) {
        m_fadeController.setFadeOnNext(false);
    }

    if(prevState == Engine::PlaybackState::Playing) {
        play();
    }

    if(!applyPendingSeek) {
        updatePositionContext(m_pipeline.currentStatus().timelineEpoch);
        publishPosition(0, 0, 1.0, AudioClock::UpdateMode::Discontinuity, true);
    }

    finaliseTrackCommit(Engine::TransitionMode::Direct);
}

void AudioEngine::executeLoadPlan(const Engine::PlaybackItem& item, bool manualChange, const TrackLoadContext& context,
                                  const LoadPlan& plan)
{
    const bool preserveTransportFade = context.hasPendingTransportFade;

    switch(plan.firstStrategy) {
        case LoadStrategy::SegmentSwitch:
            if(executeSegmentSwitchLoad(item, preserveTransportFade)) {
                return;
            }
            if(plan.tryAutoTransition && executeAutoTransitionLoad(item)) {
                return;
            }
            executeFullReinitLoad(item, manualChange, preserveTransportFade);
            return;
        case LoadStrategy::ManualFadeDefer:
            if(executeManualFadeDeferredLoad(item)) {
                return;
            }
            executeFullReinitLoad(item, manualChange, preserveTransportFade);
            return;
        case LoadStrategy::AutoTransition:
            if(executeAutoTransitionLoad(item)) {
                return;
            }
            executeFullReinitLoad(item, manualChange, preserveTransportFade);
            return;
        case LoadStrategy::FullReinit:
            executeFullReinitLoad(item, manualChange, preserveTransportFade);
            return;
    }
}

void AudioEngine::clearTrackEndAutoTransitions()
{
    m_upcomingTrackCandidate       = {};
    m_upcomingTrackCandidateItemId = 0;
    clearAutoAdvanceState();
    clearPreparedCrossfadeTransition();
    discardPreparedGaplessTransition(false);
    clearPreparedNextTrackAndCancelPendingJobs();
}

void AudioEngine::invalidatePreparedAutoTransitionsForSeek()
{
    const StreamId preparedCrossfadeStreamId{m_preparedCrossfadeTransition.streamId};

    if(m_preparedCrossfadeTransition.active) {
        qCDebug(ENGINE) << "Invalidating prepared crossfade transition due to seek:"
                        << "currentTrackId=" << m_currentTrack.id() << "currentItemId=" << m_currentTrackItemId
                        << "preparedTrackId=" << m_preparedCrossfadeTransition.targetTrack.id()
                        << "preparedItemId=" << m_preparedCrossfadeTransition.targetItemId
                        << "preparedStreamId=" << preparedCrossfadeStreamId
                        << "generation=" << m_preparedCrossfadeTransition.sourceGeneration;
        clearPreparedCrossfadeTransition();
    }

    if(preparedCrossfadeStreamId != InvalidStreamId && m_preparedNext && m_preparedNext->preparedStream
       && m_preparedNext->preparedStream->id() == preparedCrossfadeStreamId) {
        qCDebug(ENGINE) << "Discarding prepared next-track state after seek invalidated armed crossfade:"
                        << "trackId=" << m_preparedNext->item.track.id() << "itemId=" << m_preparedNext->item.itemId
                        << "preparedStreamId=" << preparedCrossfadeStreamId;
        m_preparedNext.reset();
    }

    if(m_preparedGaplessTransition.active) {
        qCDebug(ENGINE) << "Discarding prepared gapless transition due to seek:"
                        << "currentTrackId=" << m_currentTrack.id() << "currentItemId=" << m_currentTrackItemId
                        << "preparedTrackId=" << m_preparedGaplessTransition.targetTrack.id()
                        << "preparedItemId=" << m_preparedGaplessTransition.targetItemId
                        << "preparedStreamId=" << m_preparedGaplessTransition.streamId
                        << "generation=" << m_preparedGaplessTransition.sourceGeneration;
        discardPreparedGaplessTransition(false);
    }
}

bool AudioEngine::stagePreparedGaplessDecoder(const Engine::PlaybackItem& item)
{
    const Track& track = item.track;
    disarmStalePreparedTransitions(track, m_trackGeneration);

    const bool boundaryFadeMode     = m_preparedGaplessTransition.boundaryFadeMode;
    const auto previousActiveStream = m_decoder.activeStream();

    if(!track.isValid() || !m_preparedGaplessTransition.active
       || !samePlaybackItem(item, preparedGaplessTargetItem())) {
        if(boundaryFadeMode) {
            clearAutoBoundaryFadeState(true);
        }
        return false;
    }

    const StreamId preparedStreamId = m_preparedGaplessTransition.streamId;

    auto preparedStream = m_decoder.activeStream();
    if(!m_preparedGaplessTransition.decoderAdopted) {
        const auto preservedPreparedGaplessTransition = m_preparedGaplessTransition;
        if(!initDecoder(item, true)) {
            if(boundaryFadeMode) {
                clearAutoBoundaryFadeState(true);
            }
            discardPreparedGaplessTransition(false);
            return false;
        }

        if(!m_preparedGaplessTransition.active && preservedPreparedGaplessTransition.active
           && samePlaybackItem(Engine::PlaybackItem{.track  = preservedPreparedGaplessTransition.targetTrack,
                                                    .itemId = preservedPreparedGaplessTransition.targetItemId},
                               item)) {
            m_preparedGaplessTransition = preservedPreparedGaplessTransition;
        }

        preparedStream = m_decoder.activeStream();
        if(!preparedStream || preparedStream->id() != preparedStreamId) {
            if(boundaryFadeMode) {
                clearAutoBoundaryFadeState(true);
            }
            discardPreparedGaplessTransition(false);
            return false;
        }

        if(previousActiveStream && previousActiveStream->id() != preparedStreamId) {
            m_preparedGaplessTransition.preCommitTimingStream = previousActiveStream;
            previousActiveStream->setEndOfInput();
        }
        else {
            m_preparedGaplessTransition.preCommitTimingStream.reset();
        }

        m_format = m_decoder.format();

        const uint64_t bufferedBeforePrefillMs = preparedStream->bufferedDurationMs();

        m_decoder.startDecoding();

        const int gaplessCommitPrefillMs = std::max(20, m_decoder.lowWatermarkMs());
        if(std::cmp_less(bufferedBeforePrefillMs, gaplessCommitPrefillMs)) {
            prefillActiveStream(gaplessCommitPrefillMs);
        }

        if(m_decoder.isDecodeTimerActive() || hasPlaybackState(Engine::PlaybackState::Playing)) {
            m_decoder.ensureDecodeTimerRunning();
        }

        m_preparedGaplessTransition.decoderAdopted = true;

        qCDebug(ENGINE) << "Prepared gapless decoder staged:" << "trackId=" << track.id()
                        << "generation=" << m_trackGeneration
                        << "previousStreamId=" << (previousActiveStream ? previousActiveStream->id() : InvalidStreamId)
                        << "preparedStreamId=" << preparedStreamId
                        << "preparedBufferedMs=" << preparedStream->bufferedDurationMs() << "timingStreamId="
                        << (m_preparedGaplessTransition.preCommitTimingStream
                                ? m_preparedGaplessTransition.preCommitTimingStream->id()
                                : InvalidStreamId);
    }

    return preparedStream && preparedStream->id() == preparedStreamId;
}

bool AudioEngine::writingSource(const Track& track) const
{
    return m_fileWrite && Utils::physicalSourceKey(track) == m_fileWrite->sourceKey;
}

void AudioEngine::completeFileWrite(bool restored)
{
    const auto write = std::move(*m_fileWrite);
    m_fileWrite.reset();
    Q_EMIT fileWriteReleased();

    if(write.generation == m_trackGeneration && write.streamId == m_decoder.activeStreamId()) {
        if(!restored) {
            qCWarning(ENGINE) << "Failed to reopen decoder after tag write:" << write.sourceKey;
            stopImmediate();
            updateTrackStatus(Engine::TrackStatus::Invalid);
            return;
        }
        if(write.reconfigure && !write.reload) {
            reconfigureActiveStreamBuffering(m_audioClock.position());
        }
        if(hasPlaybackState(Engine::PlaybackState::Playing)) {
            m_decoder.ensureDecodeTimerRunning();
        }
    }
    if(!write.reload && Utils::physicalSourceKey(m_upcomingTrackCandidate) == write.sourceKey) {
        prepareUpcomingTrackCandidate();
    }
    if(write.reload) {
        write.reload();
    }
    if(write.seek) {
        write.seek();
    }
    if(write.play) {
        play();
    }
}
} // namespace Fooyin
