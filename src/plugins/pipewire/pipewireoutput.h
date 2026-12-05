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

#pragma once

#include <core/coresettings.h>
#include <core/engine/audiooutput.h>
#include <utils/lockfreeringbuffer.h>

#include "pipewirecontext.h"
#include "pipewirecore.h"
#include "pipewireregistry.h"
#include "pipewirestream.h"
#include "pipewirethreadloop.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace Fooyin::Pipewire {
class PipeWireOutput : public AudioOutput
{
public:
    PipeWireOutput();

    bool init(const AudioFormat& format) override;
    void uninit() override;
    void reset() override;
    void start() override;
    void drain() override;

    [[nodiscard]] bool initialised() const override;
    [[nodiscard]] QString device() const override;
    [[nodiscard]] OutputDevices getAllDevices(bool isCurrentOutput) override;

    OutputState currentState() override;
    [[nodiscard]] int bufferSize() const override;
    int write(std::span<const std::byte> data, int frameCount) override;
    void setPaused(bool pause) override;

    void setVolume(double volume) override;
    [[nodiscard]] bool supportsVolumeControl() const override;
    void setDevice(const QString& device) override;
    [[nodiscard]] AudioFormat negotiateFormat(const AudioFormat& requested) const override;

    [[nodiscard]] QString error() const override;
    [[nodiscard]] AudioFormat format() const override;

private:
    bool initCore();
    bool initStream();
    void uninitCore();
    void updateTiming();
    static void process(void* userData);
    static void handleStateChanged(void* userdata, pw_stream_state old, pw_stream_state state, const char* error);
    static void drained(void* userdata);

    QString m_device;
    float m_volume;
    AudioFormat m_format;
    FySettings m_settings;

    std::unique_ptr<LockFreeRingBuffer<std::byte>> m_buffer;
    int m_targetBufferFrames;
    std::atomic<int64_t> m_backendDeadlineNsec;
    bool m_invalidTimingLogActive;

    bool m_loopStarted;
    std::unique_ptr<PipewireThreadLoop> m_loop;
    std::unique_ptr<PipewireContext> m_context;
    std::unique_ptr<PipewireCore> m_core;
    std::unique_ptr<PipewireStream> m_stream;
    std::unique_ptr<PipewireRegistry> m_registry;
};
} // namespace Fooyin::Pipewire
