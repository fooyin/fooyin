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

#include "settings/wavebarsettings.h"
#include "waveformdata.h"
#include "waveformgenerator.h"
#include "waveformrescaler.h"

#include <QObject>
#include <QThread>

namespace Fooyin {
class AudioBuffer;
class AudioLoader;
class SettingsManager;
class Track;

namespace WaveBar {
class WaveformBuilder : public QObject
{
    Q_OBJECT

public:
    explicit WaveformBuilder(std::shared_ptr<AudioLoader> decoderProvider, std::shared_ptr<WaveBarCache> cache,
                             SettingsManager* settings, QObject* parent = nullptr);
    ~WaveformBuilder() override;

    void generate(const Track& track, bool update = false);
    void generateAndScale(const Track& track, WaveformGenerator::Mode mode);
    void rescale(int width);

    void setSampleWidth(int width);
    void setDownmix(DownmixOption option);
    void setSupersampleFactor(int factor);
    void setPeakDisplayMode(PeakDisplayMode mode);
    void setNormaliseToPeak(bool normalise);
    void setDecibelScale(bool decibelScale);

Q_SIGNALS:
    void generatingWaveform();
    void waveformGenerated(const Fooyin::Track& track);
    void waveformRescaled(const Fooyin::WaveBar::WaveformData<float>& data);

private:
    void updateRescaler();

    SettingsManager* m_settings;
    std::shared_ptr<WaveBarCache> m_cache;

    QThread m_generatorThread;
    QThread m_rescalerThread;

    WaveformGenerator m_generator;
    WaveformRescaler m_rescaler;

    int m_width;
    int m_samplesPerChannel;
    int m_sampleWidth;
    int m_supersampleFactor;
    DownmixOption m_downmix;
    PeakDisplayMode m_peakDisplayMode;
    bool m_normaliseToPeak;
    bool m_decibelScale;
    bool m_rescale;
};
} // namespace WaveBar
} // namespace Fooyin
