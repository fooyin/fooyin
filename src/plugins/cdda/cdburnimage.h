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

#include <core/engine/conversion/conversiondefs.h>
#include <core/engine/dsp/dspchain.h>
#include <core/track.h>

#include <QCoreApplication>
#include <QStringList>
#include <QTemporaryDir>

#include <expected>
#include <functional>
#include <memory>
#include <stop_token>
#include <vector>

namespace Fooyin {
class AudioLoader;

namespace Cdda {
struct CdImageOptions
{
    int pauseSectors{0};
    ConversionReplayGainMode replayGain{ConversionReplayGainMode::None};
    std::unique_ptr<DspChain> dsp;
};

struct CdBurnImage
{
    Q_DECLARE_TR_FUNCTIONS(Fooyin::Cdda::CdBurnImage)

public:
    QTemporaryDir directory;
    QString path;
    QStringList warnings;
    // Offsets in the PCM file exclude pregaps supplied by the recorder
    std::vector<int> trackStarts;
    int audioSectors{0};
    int pauseSectors{0};

    [[nodiscard]] int totalSectors() const;
};

using CdBurnResult = std::expected<std::shared_ptr<CdBurnImage>, QString>;
CdBurnResult prepareCdImage(AudioLoader& loader, const TrackList& tracks, const CdImageOptions& options,
                            std::stop_token token, const std::function<void(int)>& progress);
} // namespace Cdda
} // namespace Fooyin
