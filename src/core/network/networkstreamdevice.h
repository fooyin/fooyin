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

#include <core/network/remotestreamdevice.h>

#include <QIODevice>
#include <QNetworkAccessManager>
#include <QUrl>

#include <functional>
#include <memory>
#include <mutex>

namespace Fooyin {
struct NetworkStreamDeviceState;

class FYCORE_EXPORT NetworkStreamDevice : public QIODevice,
                                          public RemoteStreamDevice,
                                          public RemoteFileDevice,
                                          public RemoteMediaControl,
                                          public RemoteStationDevice,
                                          public RemoteTimedMetadataDevice
{
    Q_OBJECT

public:
    NetworkStreamDevice(std::shared_ptr<QNetworkAccessManager> network, QUrl url, qsizetype maxBufferedBytes,
                        QObject* parent = nullptr);
    ~NetworkStreamDevice() override;

    [[nodiscard]] bool isSequential() const override;
    [[nodiscard]] qint64 size() const override;
    [[nodiscard]] bool readWouldBlock() const override;
    [[nodiscard]] qsizetype bufferedByteCount() const override;
    [[nodiscard]] NetworkStreamMetadata metadata() const;
    [[nodiscard]] NetworkStreamMetadata metadataAt(quint64 audioOffset) const override;
    [[nodiscard]] std::optional<RemoteStationMetadata> stationMetadata() const override;
    [[nodiscard]] std::optional<NetworkStreamMetadata> remoteStreamMetadata() const override;
    [[nodiscard]] RemoteFileInfo remoteFileInfo() const override;

    void setNonBlockingReadsEnabled(bool enabled) override;
    void setReconnectOnFinishedEnabled(bool enabled) override;
    void setReadCancellationToken(std::stop_token token) override;
    void setOpenTimeout(std::chrono::milliseconds timeout);
    //! Before opening, select finite-file requests without ICY metadata and probe byte-range support.
    void setFileModeEnabled(bool enabled);
    void setMedia(RemoteMedia media, std::stop_token cancellation, Resolver resolver) override;
    void setOpenCallback(std::function<void(QString)> callback);

    bool open(OpenMode mode) override;
    void close() override;
    bool seek(qint64 pos) override;
    bool waitForReadyRead(int msecs) override;

protected:
    qint64 readData(char* data, qint64 maxSize) override;
    qint64 writeData(const char* data, qint64 maxSize) override;

private:
    bool refreshUrl(std::unique_lock<std::mutex>& lock, std::chrono::milliseconds timeout);

    std::shared_ptr<QNetworkAccessManager> m_network;
    QUrl m_url;
    Resolver m_resolver;
    std::shared_ptr<NetworkStreamDeviceState> m_state;
};
} // namespace Fooyin
