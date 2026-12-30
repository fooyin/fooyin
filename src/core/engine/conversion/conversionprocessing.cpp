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

#include "conversionprocessing.h"

#include "output/postprocessor/replaygainprocessor.h"

#include <core/engine/audioconverter.h>
#include <core/engine/dsp/dspchain.h>
#include <core/engine/dsp/dspregistry.h>
#include <core/engine/dsp/processingbuffer.h>

#include <cstring>
#include <vector>

using namespace Qt::StringLiterals;

namespace Fooyin::ConversionRunner {
std::unique_ptr<ReplayGainProcessor> createReplayGainProcessor(const ConversionProcessing& processing,
                                                               const Track& track, const AudioFormat& format)
{
    if(processing.replayGainMode == ConversionReplayGainMode::None) {
        return {};
    }

    auto sharedSettings = ReplayGainProcessor::makeSharedSettings();
    sharedSettings->update([&processing](ReplayGainProcessor::RuntimeSettings& settings) {
        settings.mode       = processing.replayGainMode == ConversionReplayGainMode::Track
                                ? ReplayGainProcessor::SelectionMode::Track
                                : ReplayGainProcessor::SelectionMode::Album;
        settings.processing = Engine::RGProcessing{Engine::ApplyGain};
        if(processing.replayGainPreventClipping) {
            settings.processing |= Engine::PreventClipping;
        }
        settings.rgPreampDb    = processing.replayGainPreampDb;
        settings.nonRgPreampDb = processing.replayGainWithoutInfoPreampDb;
    });

    auto processor = std::make_unique<ReplayGainProcessor>(
        std::shared_ptr<const ReplayGainProcessor::SharedSettings>{std::move(sharedSettings)});
    processor->init(track, format);

    return processor;
}

std::expected<std::unique_ptr<DspChain>, QString> createDspChain(const Engine::DspChain& definitions,
                                                                 const DspRegistry* registry)
{
    if(!registry && !definitions.empty()) {
        return std::unexpected{u"DSP processing is unavailable."_s};
    }

    auto chain = std::make_unique<DspChain>();
    for(const auto& definition : definitions) {
        auto node = registry->create(definition.id);
        if(!node) {
            if(!definition.enabled) {
                continue;
            }
            return std::unexpected{
                u"DSP is unavailable: %1"_s.arg(definition.name.isEmpty() ? definition.id : definition.name)};
        }

        node->setEnabled(definition.enabled);
        node->setInstanceId(definition.instanceId);

        if(!definition.settings.isEmpty() && !node->loadSettings(definition.settings)) {
            return std::unexpected{
                u"Failed to load DSP settings: %1"_s.arg(definition.name.isEmpty() ? definition.id : definition.name)};
        }

        chain->addNode(std::move(node));
    }

    return chain;
}

ProcessingBuffer makeProcessingBuffer(const AudioBuffer& input, ReplayGainProcessor* replayGain,
                                      const AudioFormat& processingFormat)
{
    const AudioBuffer converted = Audio::convert(input, processingFormat);
    if(!converted.isValid()) {
        return {};
    }

    std::vector<double> samples(static_cast<size_t>(converted.sampleCount()));
    std::memcpy(samples.data(), converted.data(), static_cast<size_t>(converted.byteCount()));

    if(replayGain) {
        replayGain->process(samples.data(), samples.size());
    }

    ProcessingBuffer result{samples, processingFormat, converted.startTime() * 1'000'000ULL};
    if(processingFormat.sampleRate() > 0) {
        result.setSourceFrameDurationNs(1'000'000'000ULL / static_cast<uint64_t>(processingFormat.sampleRate()));
    }
    return result;
}
} // namespace Fooyin::ConversionRunner
