/*
 * Fooyin
 * Copyright © 2024, Luke Taylor <luket@pm.me>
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

#include "waveformdata.h"

#include <core/engine/audioinput.h>
#include <core/engine/audioloader.h>
#include <core/track.h>
#include <utils/worker.h>

#include <QLoggingCategory>

Q_DECLARE_LOGGING_CATEGORY(WAVEBAR)

namespace Fooyin {
class AudioLoader;

namespace WaveBar {
class WaveBarCache;

class WaveformGenerator : public Worker
{
    Q_OBJECT

public:
    enum class Mode : uint8_t
    {
        CacheOnly = 0,
        GenerateMissing,
        Regenerate,
    };

    explicit WaveformGenerator(std::shared_ptr<AudioLoader> audioLoader, std::shared_ptr<WaveBarCache> cache,
                               QObject* parent = nullptr);

Q_SIGNALS:
    void generatingWaveform();
    void waveformGenerated(const Fooyin::Track& track, const Fooyin::WaveBar::WaveformData<float>& data,
                           std::stop_token token);

public Q_SLOTS:
    void generate(const Fooyin::Track& track, int samplesPerChannel, bool render, Mode mode, uint64_t cacheGeneration,
                  std::stop_token token);

private:
    QString setup(LoadedDecoder& loaded, const Track& track, int samplesPerChannel, std::stop_token token);

    std::shared_ptr<AudioLoader> m_audioLoader;
    std::shared_ptr<WaveBarCache> m_cache;

    Track m_track;
    AudioFormat m_format;
    AudioFormat m_requiredFormat;
    WaveformData<float> m_data;
};
} // namespace WaveBar
} // namespace Fooyin
