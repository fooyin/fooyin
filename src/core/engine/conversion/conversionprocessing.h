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

#include <expected>
#include <memory>

namespace Fooyin {
class AudioBuffer;
class DspChain;
class DspRegistry;
class ProcessingBuffer;
class ReplayGainProcessor;

namespace ConversionRunner {
FYCORE_EXPORT std::unique_ptr<ReplayGainProcessor>
createReplayGainProcessor(const ConversionProcessing& processing, const Track& track, const AudioFormat& format);
FYCORE_EXPORT std::expected<std::unique_ptr<DspChain>, QString> createDspChain(const Engine::DspChain& definitions,
                                                                               const DspRegistry* registry);
FYCORE_EXPORT ProcessingBuffer makeProcessingBuffer(const AudioBuffer& input, ReplayGainProcessor* replayGain,
                                                    const AudioFormat& processingFormat);
} // namespace ConversionRunner
} // namespace Fooyin
