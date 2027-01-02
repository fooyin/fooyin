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

#include <QString>
#include <QUrl>

#include <chrono>
#include <functional>
#include <optional>
#include <stop_token>

namespace Fooyin {
struct RemoteMedia;

struct NetworkStreamMetadata
{
    QString streamName;
    QString streamGenre;
    QString streamTitle;
    QString streamUrl;
    QString title;
    QString artist;
    QString album;
    int bitrateKbps{0};
    quint64 revision{0};
};

struct RemoteStationMetadata
{
    QString name;
    QString genre;
    QString url;
};

struct RemoteFileInfo
{
    qint64 size{-1};
    //! Modification time in milliseconds since epoch, or zero when unknown.
    quint64 modifiedTime{0};
};

//! Optional file properties
// TODO (1.0): Add to RemoteStreamDevice
class FYCORE_EXPORT RemoteFileDevice
{
public:
    virtual ~RemoteFileDevice() = default;

    [[nodiscard]] virtual RemoteFileInfo remoteFileInfo() const = 0;
};

//! Optional controls for plugin-resolved streams, configured before opening.
class FYCORE_EXPORT RemoteMediaControl
{
public:
    using Resolver = std::function<RemoteMedia(std::stop_token, std::chrono::milliseconds)>;

    virtual ~RemoteMediaControl() = default;

    virtual void setMedia(RemoteMedia media, std::stop_token cancellation, Resolver resolver) = 0;
};

//! Optional radio station metadata
// TODO (1.0): Add to RemoteStreamDevice
class FYCORE_EXPORT RemoteStationDevice
{
public:
    virtual ~RemoteStationDevice() = default;

    [[nodiscard]] virtual std::optional<RemoteStationMetadata> stationMetadata() const = 0;
};

//! Optional stream metadata synchronised with audio byte positions.
// TODO (1.0): Add to RemoteStreamDevice
class FYCORE_EXPORT RemoteTimedMetadataDevice
{
public:
    virtual ~RemoteTimedMetadataDevice() = default;

    //! Query offsets in the byte stream supplied to the decoder in ascending order.
    //! Implementations may discard earlier metadata changes.
    [[nodiscard]] virtual NetworkStreamMetadata metadataAt(quint64 audioOffset) const = 0;
};

class FYCORE_EXPORT RemoteStreamDevice
{
public:
    static constexpr auto ReadWaitTimeout = std::chrono::milliseconds{50};

    virtual ~RemoteStreamDevice() = default;

    [[nodiscard]] virtual bool readWouldBlock() const         = 0;
    [[nodiscard]] virtual qsizetype bufferedByteCount() const = 0;
    virtual void setNonBlockingReadsEnabled(bool enabled)     = 0;
    virtual void setReconnectOnFinishedEnabled(bool enabled);

    virtual void setReadCancellationToken(std::stop_token token) = 0;

    [[nodiscard]] virtual bool shouldExposePathToDecoder() const;
    [[nodiscard]] virtual std::optional<NetworkStreamMetadata> remoteStreamMetadata() const;
};
} // namespace Fooyin
