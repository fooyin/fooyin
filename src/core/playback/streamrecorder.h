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

#include "fycore_export.h"

#include <core/engine/audioencoder.h>
#include <core/track.h>

#include <QObject>
#include <QThread>

#include <memory>
#include <optional>
#include <vector>

namespace Fooyin {
class AudioStream;
class AudioEncoderRegistry;
class AudioLoader;
class RecordingWorker;
class SettingsManager;
class ScriptContextService;

enum class RecordingMode : uint8_t
{
    Off = 0,
    Temporary,
    Automatic,
};

struct FYCORE_EXPORT RecordingSettings
{
    RecordingMode mode{RecordingMode::Off};
    bool keepPartial{true};
    bool writeTags{true};
    int limit{20};
    int storageMiB{1024};
    int minimumSeconds{30};
    int maximumMinutes{60};
    QString folder{defaultFolder()};
    QString pattern{QStringLiteral("%station%/[%artist% - ]%title%")};
    EncoderProfile encoder;

    bool operator==(const RecordingSettings& other) const;

    static QString defaultFolder();
    [[nodiscard]] std::optional<AudioEncoderInfo> resolveEncoder(const AudioEncoderRegistry& registry) const;
};

struct FYCORE_EXPORT StreamRecording
{
    uint64_t id{0};
    Track track;
    QString path;
    QString destination;
    QString error;
    uint64_t seconds{0};
    bool partial{false};
    bool active{false};
    bool saveRequested{false};
    bool saved{false};
};
using StreamRecordings = std::vector<StreamRecording>;

class FYCORE_EXPORT StreamRecorder : public QObject
{
    Q_OBJECT

public:
    StreamRecorder(AudioEncoderRegistry* registry, std::shared_ptr<AudioLoader> loader, SettingsManager* settings);
    ~StreamRecorder() override;

    void registerScripts(ScriptContextService* context);
    void setSource(const std::shared_ptr<AudioStream>& stream);

    void configure(const RecordingSettings& settings);

    void recordContinuously(bool enabled);
    void save(uint64_t id, const QString& path = {});
    void discard(uint64_t id);
    void shutdown();

    [[nodiscard]] const RecordingSettings& settings() const;
    [[nodiscard]] const StreamRecordings& recordings() const;

    [[nodiscard]] bool available() const;
    [[nodiscard]] bool continuous() const;
    [[nodiscard]] bool recording() const;

Q_SIGNALS:
    void changed();
    void recordingAdded(const Fooyin::StreamRecording& recording);
    void recordingUpdated(int row, const Fooyin::StreamRecording& recording);
    void recordingRemoved(int row);
    void saved(const QString& path);
    void failed(const QString& message);

private:
    void updateWorker();

    AudioEncoderRegistry* m_registry;
    std::shared_ptr<AudioLoader> m_loader;
    SettingsManager* m_settings;
    RecordingSettings m_options;
    std::shared_ptr<AudioStream> m_source;
    StreamRecordings m_recordings;
    QThread m_thread;
    RecordingWorker* m_worker;
    bool m_continuous;
    bool m_shutdown;
};
} // namespace Fooyin
