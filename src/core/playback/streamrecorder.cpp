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

#include "streamrecorder.h"

#include "core/engine/pipeline/audiostream.h"
#include "internalcoresettings.h"

#include <core/engine/audioencoderregistry.h>
#include <core/engine/audioloader.h>
#include <core/engine/conversion/conversionpathresolver.h>
#include <core/scripting/scriptcontextservice.h>
#include <core/scripting/scriptregistry.h>
#include <utils/fypaths.h>
#include <utils/settings/settingsmanager.h>
#include <utils/stringutils.h>

#include <QBasicTimer>
#include <QDateTime>
#include <QDir>
#include <QLocale>
#include <QLockFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTimerEvent>

using namespace Qt::StringLiterals;
namespace Fooyin {
namespace Internal = Settings::Core::Internal;

QString RecordingSettings::defaultFolder()
{
    return QDir{QStandardPaths::writableLocation(QStandardPaths::MusicLocation)}.filePath(u"Recordings"_s);
}

std::optional<AudioEncoderInfo> RecordingSettings::resolveEncoder(const AudioEncoderRegistry& registry) const
{
    if(encoder.id.isEmpty()) {
        if(auto opus = registry.encoderInfo(u"opus"_s)) {
            return opus;
        }
        return registry.encoderInfo(u"vorbis"_s);
    }

    auto info = registry.encoderInfo(encoder.id);
    if(info && !encoder.codecName.isEmpty()) {
        info->profile.mode             = encoder.mode;
        info->profile.bitrateKbps      = encoder.bitrateKbps;
        info->profile.quality          = encoder.quality;
        info->profile.compressionLevel = encoder.compressionLevel;
    }
    return info;
}

bool RecordingSettings::operator==(const RecordingSettings& other) const
{
    return mode == other.mode && keepPartial == other.keepPartial && writeTags == other.writeTags
        && limit == other.limit && storageMiB == other.storageMiB && minimumSeconds == other.minimumSeconds
        && maximumMinutes == other.maximumMinutes && folder == other.folder && pattern == other.pattern
        && encoder.id == other.encoder.id && encoder.codecName == other.encoder.codecName
        && encoder.mode == other.encoder.mode && encoder.quality == other.encoder.quality
        && encoder.bitrateKbps == other.encoder.bitrateKbps
        && encoder.compressionLevel == other.encoder.compressionLevel;
}

class RecordingWorker : public QObject
{
    Q_OBJECT

public:
    RecordingWorker(AudioEncoderRegistry* registry, std::shared_ptr<AudioLoader> loader);

    void start(std::shared_ptr<AudioStream> stream, RecordingSettings options, bool continuous);
    void stop();
    void shutdown();

    void save(uint64_t id, const QString& path);
    void discard(uint64_t id);

Q_SIGNALS:
    void aborted(const std::shared_ptr<Fooyin::AudioStream>& stream);
    void updated(const Fooyin::StreamRecording& recording);
    void removed(uint64_t id);
    void saved(const QString& path);
    void failed(const QString& message);

protected:
    void timerEvent(QTimerEvent* event) override;

private:
    [[nodiscard]] uint64_t samplesPerSecond() const;

    [[nodiscard]] bool inCache(const StreamRecording& row) const;
    bool prepareCache();
    bool begin();
    bool drain();
    bool fail(const QString& error);
    bool finish(bool partial);
    void persist(StreamRecording& row);
    bool prune();

    AudioEncoderRegistry* m_registry;
    std::shared_ptr<AudioLoader> m_loader;

    RecordingSettings m_options;
    std::shared_ptr<AudioStream> m_stream;
    std::unique_ptr<AudioStream::Capture> m_capture;
    std::optional<std::pair<uint64_t, Track>> m_boundary;
    AudioFormat m_format;
    Track m_track;
    std::unique_ptr<AudioEncoder> m_encoder;
    std::vector<double> m_scratch;
    StreamRecordings m_rows;
    std::unique_ptr<QLockFile> m_owner;
    std::unique_ptr<QTemporaryDir> m_cache;
    QBasicTimer m_timer;
    uint64_t m_id{0};
    uint64_t m_storageStoppedId{0};
    uint64_t m_written{0};
    uint64_t m_consumed{0};
    bool m_partial{false};
    bool m_continuous{false};
};

RecordingWorker::RecordingWorker(AudioEncoderRegistry* registry, std::shared_ptr<AudioLoader> loader)
    : m_registry{registry}
    , m_loader{std::move(loader)}
{ }

void RecordingWorker::start(std::shared_ptr<AudioStream> stream, RecordingSettings options, bool continuous)
{
    stop();
    m_options = std::move(options);
    prune();

    if(!stream) {
        return;
    }

    m_continuous = continuous;
    m_format     = stream->format();
    m_format.setSampleFormat(SampleFormat::F64);
    m_stream = std::move(stream);

    static constexpr int QueueSeconds = 4;

    m_capture = std::make_unique<AudioStream::Capture>(samplesPerSecond() * QueueSeconds, !continuous);

    m_boundary.reset();
    m_consumed = 0;

    m_partial = m_capture->split;
    m_track   = m_stream->startCapture(*m_capture);

    m_timer.start(50, this);
}

void RecordingWorker::stop()
{
    if(!m_stream) {
        return;
    }

    m_timer.stop();
    m_stream->stopCapture();
    drain();

    if(m_encoder) {
        finish(m_capture->split);
    }

    m_stream.reset();
    m_capture.reset();
}

void RecordingWorker::shutdown()
{
    stop();

    for(const auto& row : m_rows) {
        if(row.saved) {
            continue;
        }
        if(!row.saveRequested) {
            QFile::remove(row.path);
            continue;
        }

        // Releasing the owner lock leaves this session unmarked, so the next
        // startup will skip it during stale session cleanup
        if(inCache(row)) {
            m_cache->setAutoRemove(false);
        }
        qWarning() << "Unsaved recording retained at" << row.path;
    }
}

void RecordingWorker::save(uint64_t id, const QString& path)
{
    const auto it = std::ranges::find(m_rows, id, &StreamRecording::id);
    if(it == m_rows.end() || it->saved || it->path.isEmpty()) {
        return;
    }

    if(!path.isEmpty()) {
        it->destination = path;
    }
    it->saveRequested = true;

    if(!it->active) {
        persist(*it);
    }
    Q_EMIT updated(*it);
    prune();
}

void RecordingWorker::discard(uint64_t id)
{
    const auto it = std::ranges::find(m_rows, id, &StreamRecording::id);
    if(it == m_rows.end() || it->active) {
        return;
    }

    if(!it->saved) {
        QFile::remove(it->path);
    }
    m_rows.erase(it);
    Q_EMIT removed(id);
}

void RecordingWorker::timerEvent(QTimerEvent* /*event*/)
{
    if(!drain()) {
        m_timer.stop();
        m_stream->stopCapture();
        Q_EMIT aborted(m_stream);
        m_stream.reset();
        m_capture.reset();
    }
}

uint64_t RecordingWorker::samplesPerSecond() const
{
    return static_cast<uint64_t>(m_format.sampleRate()) * m_format.channelCount();
}

bool RecordingWorker::inCache(const StreamRecording& row) const
{
    return m_cache && QFileInfo{row.path}.absolutePath() == m_cache->path();
}

bool RecordingWorker::prepareCache()
{
    if(m_cache) {
        return m_cache->isValid();
    }

    const QDir root{Utils::cachePath(u"recordings"_s)};
    // Multiple instances are possible by passing the undocumented '-x' or '--skip-single', so account for that here
    QLockFile lock{root.filePath(u"cleanup.lock"_s)};
    if(!lock.tryLock(1000)) {
        return false;
    }

    const auto sessions = root.entryInfoList({u"session-*"_s}, QDir::Dirs | QDir::NoSymLinks);
    for(const auto& session : sessions) {
        const QString marker = session.absoluteFilePath() + u".lock"_s;
        if(!QFileInfo::exists(marker)) {
            continue;
        }

        QLockFile owner{marker};
        owner.setStaleLockTime(0);
        if(owner.tryLock()) {
            QDir{session.absoluteFilePath()}.removeRecursively();
        }
    }

    auto cache = std::make_unique<QTemporaryDir>(root.filePath(u"session-XXXXXX"_s));
    if(!cache->isValid()) {
        return false;
    }

    m_owner = std::make_unique<QLockFile>(cache->path() + u".lock"_s);
    if(!m_owner->tryLock()) {
        return false;
    }

    m_cache = std::move(cache);
    return true;
}

bool RecordingWorker::begin()
{
    const auto info = m_options.resolveEncoder(*m_registry);
    if(!info) {
        Q_EMIT failed(tr("The recording encoder is unavailable."));
        return false;
    }

    const auto& profile = info->profile;
    auto encoder        = m_registry->createEncoder(info->id);
    if(!encoder) {
        Q_EMIT failed(tr("Could not create the recording encoder."));
        return false;
    }

    StreamRecording row;
    row.id            = ++m_id;
    row.active        = true;
    row.partial       = m_partial;
    row.saveRequested = m_continuous;
    row.track         = m_track;

    const auto started = QDateTime::currentDateTime();
    if(m_continuous || row.track.title().isEmpty()) {
        row.track.setTitle(started.toString(u"yyyy-MM-dd HHmmss"_s));
        row.track.setArtists({});
    }

    row.destination = ConversionPathResolver::previewPath(
        row.track,
        {.mode = DestinationMode::FixedFolder, .fixedFolder = m_options.folder, .filenamePattern = m_options.pattern},
        profile.extension, {});

    if(m_continuous) {
        // Keep the filename timestamp independent of the localised title
        const auto station = row.track.extraTag(u"STATION"_s).value(0);
        if(!station.isEmpty()) {
            row.track.setArtists({station});
        }
        row.track.setTitle(QLocale{}.toString(started, tr("d MMMM yyyy, HH:mm")));
        row.track.setDate(started.date().toString(Qt::ISODate));
        row.track.setAlbum({});
    }

    // Continuous recordings can be arbitrarily long
    // Stage them on the destination filesystem so saving normally only requires a rename
    const QFileInfo target{row.destination};
    if(m_continuous && target.isAbsolute() && QDir{}.mkpath(target.absolutePath())) {
        QTemporaryFile file{target.dir().filePath(u".fooyin-XXXXXX."_s + profile.extension)};
        if(file.open()) {
            row.path = file.fileName();
            file.setAutoRemove(false);
        }
    }
    if(row.path.isEmpty()) {
        if(!prepareCache()) {
            Q_EMIT failed(tr("The temporary recording folder is unavailable."));
            return false;
        }
        row.path = m_cache->filePath(QString::number(row.id) + u'.' + profile.extension);
    }

    const auto result = encoder->init(row.path, m_format, {.profile = profile});
    if(!result.ok) {
        encoder.reset();
        QFile::remove(row.path);
        Q_EMIT failed(result.error);
        return false;
    }

    m_encoder = std::move(encoder);
    m_written = 0;
    m_rows.insert(m_rows.begin(), std::move(row));
    Q_EMIT updated(m_rows.front());
    return true;
}

bool RecordingWorker::drain()
{
    auto reader    = m_capture->samples.reader();
    auto remaining = reader.readAvailable();
    while(remaining > 0) {
        const auto start = m_capture->startSample + m_consumed;
        auto count       = std::min(remaining, static_cast<size_t>(8192 * m_format.channelCount()));
        if(m_capture->split && !m_boundary) {
            m_boundary = m_stream->nextCaptureChange(*m_capture, start + count);
        }
        if(m_boundary && m_boundary->first <= start) {
            const auto& next = m_boundary->second;
            if(next.title() != m_track.title() || next.artists() != m_track.artists()) {
                if(m_encoder && !finish(false)) {
                    return false;
                }
                m_partial = false;
            }
            m_track = next;
            m_boundary.reset();
            continue;
        }
        if(m_boundary) {
            count = std::min<uint64_t>(count, m_boundary->first - start);
        }

        // Process a title change at the exact limit before deciding this is a partial track
        const auto maximum = samplesPerSecond() * 60 * m_options.maximumMinutes;
        if(!m_continuous && m_encoder && m_written >= maximum) {
            if(!finish(true)) {
                return false;
            }
            m_partial = true;
        }

        if(!m_encoder && !begin()) {
            return false;
        }

        if(!m_continuous) {
            count = std::min<uint64_t>(count, maximum - m_written);
        }
        m_scratch.resize(count);

        reader.read(m_scratch.data(), count);
        const auto result = m_encoder->write(
            AudioBuffer{std::as_bytes(std::span{m_scratch}), m_format, m_written * 1000 / samplesPerSecond()});
        if(!result.ok) {
            return fail(result.error);
        }

        m_written += count;
        remaining -= count;
        m_consumed += count;

        auto& row = m_rows.front();
        if(row.seconds != m_written / samplesPerSecond()) {
            row.seconds = m_written / samplesPerSecond();
            Q_EMIT updated(row);

            if(inCache(row) && !prune()) {
                m_storageStoppedId = row.id;
                finish(true);
                Q_EMIT failed(tr("Recording stopped because the temporary storage limit was reached."));
                return false;
            }
        }
    }

    if(m_capture->overflow.load()) {
        if(m_encoder) {
            finish(true);
        }
        Q_EMIT failed(tr("Recording stopped because the encoder could not keep up."));
        return false;
    }

    return true;
}

bool RecordingWorker::fail(const QString& error)
{
    m_encoder.reset();

    auto& row  = m_rows.front();
    row.active = false;

    if((row.saveRequested || m_options.mode == RecordingMode::Automatic) && QFileInfo{row.path}.size() > 0) {
        row.partial       = true;
        row.saveRequested = true;
        row.error         = tr("%1\nIncomplete recording retained at ‘%2’.").arg(error, row.path);
        Q_EMIT updated(row);
        Q_EMIT failed(row.error);
    }
    else {
        discard(row.id);
        Q_EMIT failed(error);
    }

    return false;
}

bool RecordingWorker::finish(bool partial)
{
    const auto result = m_encoder->finish();
    if(!result.ok) {
        return fail(result.error);
    }

    m_encoder.reset();

    auto& row  = m_rows.front();
    row.active = false;
    row.partial |= partial;

    if(!row.saveRequested
       && ((row.partial && !m_options.keepPartial)
           || std::cmp_less(row.seconds, static_cast<uint64_t>(m_options.minimumSeconds)))) {
        discard(row.id);
        return true;
    }

    if(m_options.writeTags && m_loader) {
        Track output{row.path};
        output.setTitle(row.track.title());
        output.setArtists(row.track.artists());
        output.setAlbum(row.track.album());

        if(m_continuous) {
            output.setDate(row.track.date());
            if(!row.track.artist().isEmpty()) {
                output.setTitle(tr("%1 — %2").arg(row.track.artist(), row.track.title()));
            }
        }
        if(!m_loader->writeTrackMetadata(output, AudioReader::Metadata)) {
            row.error = tr("Could not write recording metadata.");
            Q_EMIT failed(row.error);
        }
    }

    if(row.saveRequested || m_options.mode == RecordingMode::Automatic) {
        persist(row);
        if(!row.saved) {
            // Keep the failed file available for retry without filling the cache with further failures
            Q_EMIT updated(row);
            return false;
        }
    }

    Q_EMIT updated(row);
    prune();
    return true;
}

void RecordingWorker::persist(StreamRecording& row)
{
    const QFileInfo target{row.destination};
    if(!row.destination.isEmpty() && target.isAbsolute() && QDir{}.mkpath(target.absolutePath())) {
        QString path{row.destination};
        int suffix{1};
        while(QFileInfo::exists(path)) {
            path = target.dir().filePath(
                u"%1 (%2).%3"_s.arg(target.completeBaseName(), QString::number(++suffix), target.suffix()));
        }

        QFile file{row.path};
        if(file.rename(path)) {
            row.path  = path;
            row.saved = true;
            row.error.clear();
            Q_EMIT saved(path);
            return;
        }
    }

    row.saveRequested = true;
    row.error         = tr("Could not save ‘%1’. The recording is available at ‘%2’.").arg(row.destination, row.path);
    Q_EMIT failed(row.error);
}

bool RecordingWorker::prune()
{
    qint64 size{0};
    for(const auto& row : m_rows) {
        if(!row.saved && (row.active || row.saveRequested) && inCache(row)) {
            size += QFileInfo{row.path}.size();
        }
    }

    const auto limit     = m_options.storageMiB * 1024LL * 1024;
    const bool available = size < limit;

    int count{0};
    int saved{0};
    std::erase_if(m_rows, [&](const StreamRecording& row) {
        if(row.active) {
            return false;
        }
        if(row.saved) {
            if(++saved <= m_options.limit) {
                return false;
            }
            Q_EMIT removed(row.id);
            return true;
        }
        if(row.saveRequested) {
            return false;
        }

        size += QFileInfo{row.path}.size();
        // Keep the interrupted track available for manual saving until the next recording starts
        const bool interrupted = row.id == m_storageStoppedId && row.id == m_id;
        if(++count <= m_options.limit && (size <= limit || interrupted)) {
            return false;
        }

        QFile::remove(row.path);
        Q_EMIT removed(row.id);
        return true;
    });

    return available;
}

StreamRecorder::StreamRecorder(AudioEncoderRegistry* registry, std::shared_ptr<AudioLoader> loader,
                               SettingsManager* settings)
    : m_registry{registry}
    , m_loader{std::move(loader)}
    , m_settings{settings}
    , m_worker{nullptr}
    , m_continuous{false}
    , m_shutdown{false}
{
    if(!settings) {
        return;
    }

    m_options.mode           = static_cast<RecordingMode>(std::clamp(settings->value<Internal::RecordingMode>(), 0, 2));
    m_options.keepPartial    = settings->value<Internal::RecordingKeepPartial>();
    m_options.writeTags      = settings->value<Internal::RecordingWriteTags>();
    m_options.limit          = std::max(1, settings->value<Internal::RecordingTrackLimit>());
    m_options.storageMiB     = std::max(1, settings->value<Internal::RecordingStorageLimitMiB>());
    m_options.minimumSeconds = std::max(0, settings->value<Internal::RecordingMinimumSeconds>());
    m_options.maximumMinutes = std::max(1, settings->value<Internal::RecordingMaximumMinutes>());
    m_options.folder         = settings->value<Internal::RecordingFolder>();
    m_options.pattern        = settings->value<Internal::RecordingPattern>();

    auto& encoder            = m_options.encoder;
    encoder.id               = settings->value<Internal::RecordingEncoder>();
    encoder.codecName        = settings->value<Internal::RecordingEncoderCodec>();
    encoder.mode             = static_cast<EncoderMode>(settings->value<Internal::RecordingEncoderMode>());
    encoder.quality          = settings->value<Internal::RecordingEncoderQuality>();
    encoder.bitrateKbps      = settings->value<Internal::RecordingEncoderBitrateKbps>();
    encoder.compressionLevel = settings->value<Internal::RecordingEncoderCompressionLevel>();
}

StreamRecorder::~StreamRecorder()
{
    shutdown();
}

void StreamRecorder::registerScripts(ScriptContextService* context)
{
    auto& registry    = ScriptRegistry::instance();
    const auto source = registry.registerDataSource(u"playback.recording"_s);

    const auto add = [&](const QString& name, const QString& description) {
        registry.registerVariable(
            {.name           = name,
             .category       = tr("Playback"),
             .description    = description,
             .dependencies   = {.sources = {source, ScriptSources::PlaybackTrack}, .unclassified = false},
             .contextual     = true,
             .playbackScoped = true});
    };

    add(u"ISRECORDING"_s, tr("Returns 1 while recording a stream"));
    add(u"RECORDINGTIME"_s, tr("Elapsed recording time"));
    add(u"RECORDINGCOUNT"_s, tr("Number of recordings in the list"));
    add(u"RECORDINGMODE"_s, tr("Current stream recording mode"));

    context->registerProvider(source, this, [this](ScriptContextData& data) {
        const auto value = [&](const QString& name, const QString& text) {
            data.values.push_back(
                {.name = name, .result = {.value = text, .cond = !text.isEmpty()}, .track = data.playback.track});
        };

        value(u"ISRECORDING"_s, recording() ? u"1"_s : QString{});
        value(u"RECORDINGTIME"_s, recording() ? Utils::msToString(m_recordings.front().seconds * 1000) : QString{});
        value(u"RECORDINGCOUNT"_s, QString::number(m_recordings.size()));
        value(u"RECORDINGMODE"_s, m_continuous                                 ? u"continuous"_s
                                  : m_options.mode == RecordingMode::Temporary ? u"temporary"_s
                                  : m_options.mode == RecordingMode::Automatic ? u"automatic"_s
                                                                               : u"off"_s);
    });

    QObject::connect(this, &StreamRecorder::changed, context, [context, source] { context->publish(source); });
}

void StreamRecorder::setSource(const std::shared_ptr<AudioStream>& stream)
{
    if(m_source == stream || m_shutdown) {
        return;
    }

    m_source     = stream;
    m_continuous = false;
    updateWorker();
}

void StreamRecorder::configure(const RecordingSettings& options)
{
    if(options.maximumMinutes <= 0 || m_options == options) {
        return;
    }

    m_options = options;

    if(m_settings) {
        m_settings->set<Internal::RecordingMode>(static_cast<int>(options.mode));
        m_settings->set<Internal::RecordingKeepPartial>(options.keepPartial);
        m_settings->set<Internal::RecordingWriteTags>(options.writeTags);
        m_settings->set<Internal::RecordingTrackLimit>(options.limit);
        m_settings->set<Internal::RecordingStorageLimitMiB>(options.storageMiB);
        m_settings->set<Internal::RecordingMinimumSeconds>(options.minimumSeconds);
        m_settings->set<Internal::RecordingMaximumMinutes>(options.maximumMinutes);
        m_settings->set<Internal::RecordingFolder>(options.folder);
        m_settings->set<Internal::RecordingPattern>(options.pattern);
        m_settings->set<Internal::RecordingEncoder>(options.encoder.id);
        m_settings->set<Internal::RecordingEncoderCodec>(options.encoder.codecName);
        m_settings->set<Internal::RecordingEncoderMode>(static_cast<int>(options.encoder.mode));
        m_settings->set<Internal::RecordingEncoderQuality>(options.encoder.quality);
        m_settings->set<Internal::RecordingEncoderBitrateKbps>(options.encoder.bitrateKbps);
        m_settings->set<Internal::RecordingEncoderCompressionLevel>(options.encoder.compressionLevel);
    }

    m_continuous = false;
    updateWorker();
}

void StreamRecorder::recordContinuously(bool enabled)
{
    if(!m_source || enabled == m_continuous) {
        return;
    }
    m_continuous = enabled;
    updateWorker();
}

void StreamRecorder::save(uint64_t id, const QString& path)
{
    if(m_worker) {
        QMetaObject::invokeMethod(m_worker, [worker = m_worker, id, path] { worker->save(id, path); });
    }
}

void StreamRecorder::discard(uint64_t id)
{
    if(m_worker) {
        QMetaObject::invokeMethod(m_worker, [worker = m_worker, id] { worker->discard(id); });
    }
}

void StreamRecorder::shutdown()
{
    m_shutdown = true;

    if(m_worker) {
        QMetaObject::invokeMethod(m_worker, &RecordingWorker::shutdown, Qt::BlockingQueuedConnection);
        m_thread.quit();
        m_thread.wait();
        m_worker = nullptr;
    }

    m_source.reset();
    m_recordings.clear();
    m_continuous = false;
}

const RecordingSettings& StreamRecorder::settings() const
{
    return m_options;
}

const StreamRecordings& StreamRecorder::recordings() const
{
    return m_recordings;
}

bool StreamRecorder::available() const
{
    return static_cast<bool>(m_source);
}

bool StreamRecorder::continuous() const
{
    return m_continuous;
}

bool StreamRecorder::recording() const
{
    return !m_recordings.empty() && m_recordings.front().active;
}

void StreamRecorder::updateWorker()
{
    if(m_shutdown) {
        return;
    }

    const auto stream = m_continuous || m_options.mode != RecordingMode::Off ? m_source : nullptr;
    if(!m_worker && stream) {
        m_worker = new RecordingWorker(m_registry, m_loader);
        m_worker->moveToThread(&m_thread);

        QObject::connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
        QObject::connect(m_worker, &RecordingWorker::updated, this, [this](const StreamRecording& recording) {
            if(m_shutdown) {
                return;
            }

            const auto it = std::ranges::find(m_recordings, recording.id, &StreamRecording::id);
            if(it == m_recordings.end()) {
                m_recordings.insert(m_recordings.begin(), recording);
                Q_EMIT recordingAdded(recording);
            }
            else {
                *it = recording;
                Q_EMIT recordingUpdated(static_cast<int>(it - m_recordings.begin()), recording);
            }

            Q_EMIT changed();
        });
        QObject::connect(m_worker, &RecordingWorker::removed, this, [this](uint64_t id) {
            const auto it = std::ranges::find(m_recordings, id, &StreamRecording::id);
            if(it == m_recordings.end()) {
                return;
            }

            const int row = static_cast<int>(it - m_recordings.begin());
            m_recordings.erase(it);
            Q_EMIT recordingRemoved(row);
            Q_EMIT changed();
        });
        QObject::connect(m_worker, &RecordingWorker::aborted, this,
                         [this](const std::shared_ptr<AudioStream>& abortedStream) {
                             if(abortedStream == m_source) {
                                 m_continuous = false;
                                 Q_EMIT changed();
                             }
                         });
        QObject::connect(m_worker, &RecordingWorker::saved, this, &StreamRecorder::saved);
        QObject::connect(m_worker, &RecordingWorker::failed, this, &StreamRecorder::failed);

        m_thread.start();
    }
    if(m_worker) {
        QMetaObject::invokeMethod(m_worker,
                                  [worker = m_worker, stream, options = m_options, continuous = m_continuous] {
                                      worker->start(stream, options, continuous);
                                  });
    }

    Q_EMIT changed();
}
} // namespace Fooyin

#include "moc_streamrecorder.cpp"
#include "streamrecorder.moc"
