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

#include "networkstreamdevice.h"

#include "internalcoresettings.h"
#include "streamdeviceutils.h"

#include <core/network/networkutils.h>

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QMetaObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QRegularExpression>
#include <QThread>

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <utility>

using namespace Qt::StringLiterals;

Q_LOGGING_CATEGORY(NETWORK_STREAM, "fy.networkstream")

constexpr auto MaxCleanFinishReconnectAttempts = 5;
constexpr auto MaxFileResumeAttempts           = 3;

namespace Fooyin {
namespace {
struct NetworkStreamReconnectState
{
    bool reconnectOnFinished{false};
    int cleanFinishReconnectAttempts{0};
    int fileResumeAttempts{0};

    void reset()
    {
        reconnectOnFinished          = false;
        cleanFinishReconnectAttempts = 0;
        fileResumeAttempts           = 0;
    }
};

struct IcyMetadataState
{
    NetworkStreamMetadata metadata;
    std::deque<std::pair<quint64, NetworkStreamMetadata>> changes;
    QString stationUrl;
    int metaInterval{0};
    int bytesUntilMetadata{0};
    int metadataBytesRemaining{-1};
    QByteArray metadataBlock;

    void reset()
    {
        metadata = {};
        changes.clear();
        stationUrl.clear();
        metaInterval           = 0;
        bytesUntilMetadata     = 0;
        metadataBytesRemaining = -1;
        metadataBlock.clear();
    }
};
} // namespace

struct NetworkStreamDeviceState
{
    QPointer<QNetworkReply> reply;
    std::mutex mutex;
    std::condition_variable_any ready;
    QString error;
    bool finished{false};
    bool aborted{false};
    qint64 contentLength{-1};
    quint64 modifiedTime{0};
    qint64 requestOffset{0};
    quint64 requestId{0};
    bool acceptsRanges{false};
    bool rangeRequest{false};
    bool headersReady{false};
    StreamUtils::MediaSource source;
    bool fileModeEnabled{false};
    bool refreshRequired{false};
    bool refreshed{false};
    std::chrono::milliseconds openTimeout{Settings::Core::Internal::DefaultRemoteOpenTimeoutMs};
    std::stop_token readCancellationToken;
    std::function<void(QString)> openCallback;
    StreamUtils::BufferState streamBuffer;
    StreamUtils::ReadModeState readMode;
    NetworkStreamReconnectState reconnect;
    IcyMetadataState icy;

    void resetForOpen()
    {
        error.clear();
        refreshed             = false;
        refreshRequired       = false;
        finished              = false;
        aborted               = false;
        contentLength         = -1;
        modifiedTime          = 0;
        requestOffset         = 0;
        acceptsRanges         = false;
        rangeRequest          = false;
        headersReady          = false;
        readCancellationToken = {};
        streamBuffer.reset();
        readMode.reset();
        reconnect.reset();
        icy.reset();
        reply.clear();
        ++requestId;
    }
};

namespace {
void notifyNetworkStreamState(const std::shared_ptr<NetworkStreamDeviceState>& state)
{
    state->ready.notify_all();

    std::function<void(QString)> callback;
    QString error;
    {
        const std::scoped_lock lock{state->mutex};
        if(!state->openCallback
           || (!state->headersReady && !state->finished && !state->aborted && state->error.isEmpty())) {
            return;
        }

        callback = std::move(state->openCallback);
        error    = state->error;
        if(error.isEmpty() && (state->aborted || !state->headersReady)) {
            error = u"Network stream closed before response headers arrived."_s;
        }
    }
    callback(std::move(error));
}

void startNetworkStreamRequest(const std::shared_ptr<QNetworkAccessManager>& network, const QUrl& url,
                               const std::shared_ptr<NetworkStreamDeviceState>& state, quint64 requestId,
                               qint64 offset = -1);

QString decodeIcyText(QByteArray value)
{
    value = value.trimmed();
    return value.isEmpty() ? QString{} : QString::fromUtf8(value).trimmed();
}

QString icyFieldValue(const QString& metadata, const QString& key)
{
    const QString prefix = key + u"='"_s;

    qsizetype start{-1};
    qsizetype searchFrom{0};

    while(true) {
        const qsizetype candidate = metadata.indexOf(prefix, searchFrom, Qt::CaseInsensitive);
        if(candidate < 0) {
            break;
        }

        qsizetype boundary{candidate};
        while(boundary > 0 && metadata.at(boundary - 1).isSpace()) {
            --boundary;
        }

        if(boundary == 0 || metadata.at(boundary - 1) == ';'_L1) {
            start = candidate;
            break;
        }

        searchFrom = candidate + prefix.size();
    }

    if(start < 0) {
        return {};
    }

    const qsizetype valueStart = start + prefix.size();
    qsizetype valueEnd{valueStart};
    bool foundTerminator{false};

    while(valueEnd < metadata.size()) {
        if(metadata.at(valueEnd) == '\''_L1) {
            qsizetype precedingBackslashes{0};
            for(qsizetype index = valueEnd; index > valueStart && metadata.at(index - 1) == '\\'_L1; --index) {
                ++precedingBackslashes;
            }

            qsizetype next = valueEnd + 1;
            while(next < metadata.size() && metadata.at(next).isSpace()) {
                ++next;
            }

            const bool escaped        = precedingBackslashes % 2 != 0;
            const bool endsFieldValue = next == metadata.size() || metadata.at(next) == ';'_L1;
            if(!escaped && endsFieldValue) {
                foundTerminator = true;
                break;
            }
        }
        ++valueEnd;
    }

    if(!foundTerminator) {
        return {};
    }

    QString value = metadata.mid(valueStart, valueEnd - valueStart);
    value.replace("\\'"_L1, "'"_L1);
    return value.trimmed();
}

void parseIcyStreamTitle(NetworkStreamMetadata& metadata, const QString& value)
{
    metadata.streamTitle = value;
    metadata.title.clear();
    metadata.artist.clear();
    metadata.album.clear();

    if(!value.startsWith('{'_L1) && !value.startsWith('['_L1)) {
        return;
    }

    const auto document = QJsonDocument::fromJson(value.toUtf8());
    if(document.isNull()) {
        return;
    }

    metadata.title = value;
    if(!document.isObject()) {
        return;
    }

    const auto object = document.object();
    QString title     = object.value("title"_L1).toString().trimmed();
    if(title.isEmpty()) {
        title = object.value("name"_L1).toString().trimmed();
    }
    if(title.isEmpty()) {
        return;
    }

    metadata.title       = title;
    metadata.artist      = object.value("artist"_L1).toString().trimmed();
    metadata.album       = object.value("album"_L1).toString().trimmed();
    metadata.streamTitle = metadata.artist.isEmpty() ? title : metadata.artist + " - "_L1 + title;
}

bool updateMetadataRevision(NetworkStreamDeviceState& state, NetworkStreamMetadata metadata)
{
    const bool changed
        = state.icy.metadata.streamName != metadata.streamName || state.icy.metadata.streamGenre != metadata.streamGenre
       || state.icy.metadata.streamTitle != metadata.streamTitle || state.icy.metadata.streamUrl != metadata.streamUrl
       || state.icy.metadata.title != metadata.title || state.icy.metadata.artist != metadata.artist
       || state.icy.metadata.album != metadata.album || state.icy.metadata.bitrateKbps != metadata.bitrateKbps;
    if(!changed) {
        return false;
    }

    if(state.icy.metaInterval > 0 && state.streamBuffer.bytesReceived > 0) {
        // Keep the preceding title until decoding reaches this point in the audio stream
        auto& changes{state.icy.changes};
        changes.emplace_back(state.streamBuffer.bytesReceived, state.icy.metadata);
        // Readers that only query the latest metadata never consume the history
        static constexpr size_t MaxChanges = 256;
        if(changes.size() > MaxChanges) {
            changes.pop_front();
        }
    }
    metadata.revision  = state.icy.metadata.revision + 1;
    state.icy.metadata = std::move(metadata);
    return true;
}

void updateReplyCapabilities(NetworkStreamDeviceState& state, QNetworkReply* reply)
{
    if(state.headersReady) {
        return;
    }

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if(status < 200 || status >= 300) {
        return;
    }

    bool lengthOk{false};
    const qint64 length       = reply->rawHeader("Content-Length").toLongLong(&lengthOk);
    const QByteArray encoding = reply->rawHeader("Content-Encoding").trimmed().toLower();
    const bool plainAudio     = state.icy.metaInterval == 0 && (encoding.isEmpty() || encoding == "identity");

    const bool initialRangeRequest = state.rangeRequest && state.requestOffset == 0 && state.contentLength < 0;
    if(state.rangeRequest && (!initialRangeRequest || status != 200)) {
        static const QRegularExpression rangePattern{u"^bytes ([0-9]+)-([0-9]+)/([0-9]+)$"_s};
        const auto match = rangePattern.match(QString::fromLatin1(reply->rawHeader("Content-Range")));

        bool startOk{false};
        bool endOk{false};
        bool totalOk{false};
        const qint64 start = match.captured(1).toLongLong(&startOk);
        const qint64 end   = match.captured(2).toLongLong(&endOk);
        const qint64 total = match.captured(3).toLongLong(&totalOk);

        if(status != 206 || !plainAudio || !match.hasMatch() || !startOk || !endOk || !totalOk
           || start != state.requestOffset || end < start || total <= end || end != total - 1
           || (state.contentLength >= 0 && total != state.contentLength)
           || (!reply->rawHeader("Content-Length").isEmpty() && (!lengthOk || length != total - start))) {
            state.error    = u"Server returned an invalid byte range."_s;
            state.finished = true;
            QMetaObject::invokeMethod(reply, [reply] { reply->abort(); }, Qt::QueuedConnection);
        }
        else {
            state.refreshed     = false;
            state.contentLength = total;
            state.acceptsRanges = true;
        }
    }
    else {
        state.contentLength = status == 200 && plainAudio && lengthOk && length >= 0 ? length : -1;
        state.acceptsRanges
            = state.contentLength >= 0 && reply->rawHeader("Accept-Ranges").trimmed().toLower() == "bytes";
    }

    const auto modified = reply->header(QNetworkRequest::LastModifiedHeader).toDateTime();
    if(modified.isValid() && modified.toMSecsSinceEpoch() > 0) {
        state.modifiedTime = static_cast<quint64>(modified.toMSecsSinceEpoch());
    }
    state.headersReady = true;
}

void updateReplyMetadata(NetworkStreamDeviceState& state, QNetworkReply* reply)
{
    if(reply != state.reply || state.aborted) {
        return;
    }

    NetworkStreamMetadata metadata{state.icy.metadata};
    metadata.streamName  = decodeIcyText(reply->rawHeader("icy-name"));
    metadata.streamGenre = decodeIcyText(reply->rawHeader("icy-genre"));
    state.icy.stationUrl = decodeIcyText(reply->rawHeader("icy-url"));

    bool bitrateOk{false};
    const int bitrateKbps = decodeIcyText(reply->rawHeader("icy-br")).toInt(&bitrateOk);
    if(bitrateOk && bitrateKbps > 0) {
        metadata.bitrateKbps = bitrateKbps;
    }

    bool metaIntervalOk{false};
    const int metaInterval = decodeIcyText(reply->rawHeader("icy-metaint")).toInt(&metaIntervalOk);
    if(metaIntervalOk && metaInterval > 0 && state.icy.metaInterval != metaInterval) {
        state.icy.metaInterval           = metaInterval;
        state.icy.bytesUntilMetadata     = metaInterval;
        state.icy.metadataBytesRemaining = -1;
        state.icy.metadataBlock.clear();
    }

    updateReplyCapabilities(state, reply);
    updateMetadataRevision(state, metadata);
}

void parseIcyMetadataBlock(NetworkStreamDeviceState& state)
{
    QString metadataText = QString::fromUtf8(state.icy.metadataBlock).trimmed();
    metadataText.remove(QChar::Null);
    if(metadataText.isEmpty()) {
        return;
    }

    NetworkStreamMetadata metadata{state.icy.metadata};
    const QString title = icyFieldValue(metadataText, u"StreamTitle"_s);
    const QString url   = icyFieldValue(metadataText, u"StreamUrl"_s);

    if(!title.isEmpty()) {
        parseIcyStreamTitle(metadata, title);
    }
    if(!url.isEmpty()) {
        metadata.streamUrl = url;
    }

    updateMetadataRevision(state, metadata);
}

void appendAudioBytes(NetworkStreamDeviceState& state, QByteArrayView data)
{
    state.streamBuffer.bytesReceived += static_cast<quint64>(data.size());
    state.streamBuffer.data.append(data.data(), data.size());
}

void appendReplyData(NetworkStreamDeviceState& state, QNetworkReply* reply)
{
    if(reply != state.reply || state.aborted || !state.error.isEmpty()) {
        return;
    }
    // Never pass a HTTP error page to the decoder
    if(state.fileModeEnabled && !state.headersReady) {
        return;
    }

    const size_t availableBytes = state.streamBuffer.maxBytes - state.streamBuffer.data.size();
    if(availableBytes <= 0) {
        return;
    }

    qsizetype offset{0};
    const QByteArray data = reply->read(static_cast<qint64>(availableBytes));

    while(std::cmp_less(offset, data.size())) {
        if(state.icy.metaInterval <= 0) {
            appendAudioBytes(state, QByteArrayView{data}.sliced(offset));
            return;
        }

        if(state.icy.bytesUntilMetadata > 0) {
            const qsizetype audioBytes = std::min<qsizetype>(state.icy.bytesUntilMetadata, data.size() - offset);
            appendAudioBytes(state, QByteArrayView{data}.sliced(offset, audioBytes));
            state.icy.bytesUntilMetadata -= static_cast<int>(audioBytes);
            offset += audioBytes;
            continue;
        }

        static constexpr int IcyMetadataBlockSize = 16;

        if(state.icy.metadataBytesRemaining < 0) {
            const int metadataLength         = static_cast<unsigned char>(data.at(offset)) * IcyMetadataBlockSize;
            state.icy.metadataBytesRemaining = metadataLength;
            state.icy.metadataBlock.clear();
            ++offset;

            if(metadataLength == 0) {
                state.icy.metadataBytesRemaining = -1;
                state.icy.bytesUntilMetadata     = state.icy.metaInterval;
            }
            continue;
        }

        const qsizetype metadataBytes = std::min<qsizetype>(state.icy.metadataBytesRemaining, data.size() - offset);
        state.icy.metadataBlock.append(data.constData() + offset, metadataBytes);
        state.icy.metadataBytesRemaining -= static_cast<int>(metadataBytes);
        offset += metadataBytes;

        if(state.icy.metadataBytesRemaining == 0) {
            parseIcyMetadataBlock(state);
            state.icy.metadataBytesRemaining = -1;
            state.icy.bytesUntilMetadata     = state.icy.metaInterval;
            state.icy.metadataBlock.clear();
        }
    }
}

void readNetworkStreamReply(const std::shared_ptr<QNetworkAccessManager>& network, const QUrl& url,
                            const std::shared_ptr<NetworkStreamDeviceState>& state, QNetworkReply* reply)
{
    bool finished{false};
    bool reconnect{false};
    qint64 resumeOffset{-1};
    quint64 requestId{0};
    {
        const std::scoped_lock lock{state->mutex};
        if(reply != state->reply) {
            return;
        }

        updateReplyMetadata(*state, reply);
        appendReplyData(*state, reply);

        // A finished download may still hold bytes that don't fit in the read-ahead buffer
        finished = reply->isFinished()
                && (reply->bytesAvailable() == 0 || reply->error() != QNetworkReply::NoError || state->aborted
                    || !state->error.isEmpty() || (state->fileModeEnabled && !state->headersReady));
        // Don't reopen a stalled transfer while the next track is still waiting to play
        if(finished && state->fileModeEnabled && state->acceptsRanges && state->error.isEmpty()
           && std::cmp_greater(state->streamBuffer.data.size(), state->streamBuffer.maxBytes / 2)) {
            finished = false;
        }
        if(finished) {
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            state->refreshRequired
                = state->fileModeEnabled && !state->refreshed && !state->aborted
               && (status == 401 || status == 403 || (status == 0 && reply->error() != QNetworkReply::NoError));
            if(state->fileModeEnabled && status >= 400 && state->error.isEmpty()) {
                state->error = u"Remote file request failed (HTTP %1)."_s.arg(status);
            }

            const auto received = state->streamBuffer.bytesReceived - state->streamBuffer.requestStartBytesReceived;
            const bool receivedBytes = received > 0;
            const bool rangeFile     = state->fileModeEnabled && state->acceptsRanges && state->headersReady
                                    && !state->aborted && state->error.isEmpty();
            if(rangeFile && std::cmp_less(received, state->contentLength - state->requestOffset)) {
                // A server can close a throttled response while a prepared track waits to play
                // Resume after buffered bytes, not at the decoder's earlier read position
                if(received >= state->streamBuffer.maxBytes) {
                    state->reconnect.fileResumeAttempts = 0;
                }
                if(state->reconnect.fileResumeAttempts < MaxFileResumeAttempts) {
                    ++state->reconnect.fileResumeAttempts;
                    resumeOffset = state->requestOffset + static_cast<qint64>(received);
                    qCDebug(NETWORK_STREAM) << "Resuming interrupted file at byte" << resumeOffset << "of"
                                            << state->contentLength << "network error" << reply->error();
                }
                else {
                    state->error = u"Network file transfer ended prematurely."_s;
                }
            }
            else if(!rangeFile && reply->error() != QNetworkReply::NoError && state->error.isEmpty()
                    && !state->aborted) {
                state->error = state->fileModeEnabled
                                 ? u"Remote file network error %1."_s.arg(static_cast<int>(reply->error()))
                                 : reply->errorString();
            }

            if(receivedBytes) {
                state->reconnect.cleanFinishReconnectAttempts = 0;
            }
            else if(reply->error() == QNetworkReply::NoError && state->reconnect.reconnectOnFinished && !state->aborted
                    && state->error.isEmpty()) {
                ++state->reconnect.cleanFinishReconnectAttempts;
            }

            reconnect = resumeOffset >= 0
                     || (reply->error() == QNetworkReply::NoError && state->reconnect.reconnectOnFinished
                         && state->contentLength < 0 && !state->aborted && state->error.isEmpty()
                         && (receivedBytes
                             || state->reconnect.cleanFinishReconnectAttempts <= MaxCleanFinishReconnectAttempts));
            requestId = state->requestId;
            state->reply.clear();
            if(reconnect) {
                state->readMode.readWouldBlock = state->readMode.nonBlockingReadsEnabled;
            }
            else {
                state->finished = true;
            }
        }
    }
    notifyNetworkStreamState(state);

    if(!finished) {
        return;
    }

    reply->deleteLater();
    if(reconnect) {
        QMetaObject::invokeMethod(network.get(), [network, url, state, requestId, resumeOffset] {
            startNetworkStreamRequest(network, url, state, requestId, resumeOffset);
        });
    }
}

void startNetworkStreamRequestOnNetworkThread(const std::shared_ptr<QNetworkAccessManager>& network, const QUrl& url,
                                              const std::shared_ptr<NetworkStreamDeviceState>& state, quint64 requestId,
                                              qint64 offset)
{
    bool fileModeEnabled{false};
    QNetworkRequest req;
    {
        const std::scoped_lock lock{state->mutex};
        if(requestId != state->requestId || state->aborted || state->finished || state->reply) {
            return;
        }

        fileModeEnabled = state->fileModeEnabled;
        if(state->source.media) {
            req = StreamUtils::mediaRequest(*state->source.media, NetworkRequestOption::AcceptAny);
        }
        else {
            auto options = NetworkRequestOption::AlwaysNetwork | NetworkRequestOption::AcceptAny
                         | NetworkRequestOption::UserVerifiedRedirects;
            if(!fileModeEnabled) {
                options |= NetworkRequestOption::IcyMetadata;
            }
            req = makeNetworkRequest(url, options);
        }
    }
    if(fileModeEnabled) {
        offset = std::max<qint64>(0, offset);
        req.setTransferTimeout(30000);
    }
    req.setRawHeader("Accept-Encoding", "identity");
    if(offset >= 0) {
        req.setRawHeader("Range", "bytes=" + QByteArray::number(offset) + '-');
    }

    auto* reply = network->get(req);
    reply->setReadBufferSize(static_cast<qint64>(state->streamBuffer.maxBytes));

    {
        const std::scoped_lock lock{state->mutex};
        if(requestId != state->requestId || state->aborted || state->finished || state->reply) {
            reply->abort();
            reply->deleteLater();
            return;
        }

        state->reply                                  = reply;
        state->requestOffset                          = std::max<qint64>(0, offset);
        state->rangeRequest                           = offset >= 0;
        state->headersReady                           = false;
        state->readMode.readWouldBlock                = false;
        state->readMode.readWouldBlockCount           = 0;
        state->streamBuffer.requestStartBytesReceived = state->streamBuffer.bytesReceived;
    }

    // Reply signals may arrive after the device is closed from the decode thread
    // Capture only shared state here; never capture the device object
    QObject::connect(reply, &QNetworkReply::redirected, reply, [state, reply](const QUrl&) {
        {
            const std::scoped_lock lock{state->mutex};
            if(reply == state->reply && !state->aborted && !state->source.media) {
                Q_EMIT reply->redirectAllowed();
            }
        }
    });
    QObject::connect(reply, &QNetworkReply::metaDataChanged, reply, [state, reply] {
        {
            const std::scoped_lock lock{state->mutex};
            updateReplyMetadata(*state, reply);
        }
        notifyNetworkStreamState(state);
    });
    QObject::connect(reply, &QIODevice::readyRead, reply, [state, reply] {
        {
            const std::scoped_lock lock{state->mutex};
            updateReplyMetadata(*state, reply);
            appendReplyData(*state, reply);
        }
        notifyNetworkStreamState(state);
    });
    QObject::connect(reply, &QNetworkReply::finished, reply,
                     [network, url, state, reply] { readNetworkStreamReply(network, url, state, reply); });
    QObject::connect(reply, &QNetworkReply::errorOccurred, reply, [state, reply](QNetworkReply::NetworkError) {
        {
            const std::scoped_lock lock{state->mutex};
            // A finite file may still resume when finished() reports the final byte count
            if(reply == state->reply && !state->fileModeEnabled) {
                if(!state->aborted && state->error.isEmpty()) {
                    state->error = reply->errorString();
                }
                state->finished = true;
            }
        }
        notifyNetworkStreamState(state);
    });
}

void startNetworkStreamRequest(const std::shared_ptr<QNetworkAccessManager>& network, const QUrl& url,
                               const std::shared_ptr<NetworkStreamDeviceState>& state, quint64 requestId, qint64 offset)
{
    const bool invoked = QMetaObject::invokeMethod(network.get(), [network, url, state, requestId, offset] {
        startNetworkStreamRequestOnNetworkThread(network, url, state, requestId, offset);
    });
    if(invoked) {
        return;
    }

    {
        const std::scoped_lock lock{state->mutex};
        if(!state->aborted && state->error.isEmpty()) {
            state->error = u"Failed to queue network request."_s;
        }
        state->finished = true;
    }
    notifyNetworkStreamState(state);
}
} // namespace

NetworkStreamDevice::NetworkStreamDevice(std::shared_ptr<QNetworkAccessManager> network, QUrl url,
                                         qsizetype maxBufferedBytes, QObject* parent)
    : QIODevice{parent}
    , m_network{std::move(network)}
    , m_url{std::move(url)}
    , m_state{std::make_shared<NetworkStreamDeviceState>()}
{
    m_state->streamBuffer.maxBytes = StreamUtils::clampedBufferBytes(maxBufferedBytes);
}

NetworkStreamDevice::~NetworkStreamDevice()
{
    NetworkStreamDevice::close();
}

bool NetworkStreamDevice::isSequential() const
{
    const std::scoped_lock lock{m_state->mutex};
    return !m_state->acceptsRanges;
}

qint64 NetworkStreamDevice::size() const
{
    const std::scoped_lock lock{m_state->mutex};
    return m_state->contentLength;
}

bool NetworkStreamDevice::readWouldBlock() const
{
    const std::scoped_lock lock{m_state->mutex};
    return m_state->readMode.nonBlockingReadsEnabled && m_state->readMode.readWouldBlock;
}

qsizetype NetworkStreamDevice::bufferedByteCount() const
{
    const std::scoped_lock lock{m_state->mutex};
    return m_state->streamBuffer.data.size();
}

NetworkStreamMetadata NetworkStreamDevice::metadata() const
{
    const std::scoped_lock lock{m_state->mutex};
    return m_state->icy.metadata;
}

NetworkStreamMetadata NetworkStreamDevice::metadataAt(quint64 audioOffset) const
{
    const std::scoped_lock lock{m_state->mutex};

    auto& changes{m_state->icy.changes};
    while(!changes.empty() && changes.front().first <= audioOffset) {
        changes.pop_front();
    }
    return changes.empty() ? m_state->icy.metadata : changes.front().second;
}

std::optional<RemoteStationMetadata> NetworkStreamDevice::stationMetadata() const
{
    const std::scoped_lock lock{m_state->mutex};
    const auto& icy = m_state->icy;
    if(m_state->contentLength >= 0
       || (icy.metaInterval == 0 && icy.metadata.streamName.isEmpty() && icy.metadata.streamGenre.isEmpty()
           && icy.stationUrl.isEmpty())) {
        return {};
    }
    return RemoteStationMetadata{
        .name = icy.metadata.streamName, .genre = icy.metadata.streamGenre, .url = icy.stationUrl};
}

std::optional<NetworkStreamMetadata> NetworkStreamDevice::remoteStreamMetadata() const
{
    return metadata();
}

RemoteFileInfo NetworkStreamDevice::remoteFileInfo() const
{
    const std::scoped_lock lock{m_state->mutex};
    return {.size = m_state->contentLength, .modifiedTime = m_state->modifiedTime};
}

void NetworkStreamDevice::setNonBlockingReadsEnabled(bool enabled)
{
    {
        const std::scoped_lock lock{m_state->mutex};
        m_state->readMode.nonBlockingReadsEnabled = enabled;
        if(!enabled) {
            m_state->readMode.readWouldBlock = false;
        }
    }
    m_state->ready.notify_all();
}

void NetworkStreamDevice::setReconnectOnFinishedEnabled(bool enabled)
{
    {
        const std::scoped_lock lock{m_state->mutex};
        m_state->reconnect.reconnectOnFinished = enabled && !m_state->fileModeEnabled;
    }
    m_state->ready.notify_all();
}

void NetworkStreamDevice::setReadCancellationToken(std::stop_token token)
{
    {
        const std::scoped_lock lock{m_state->mutex};
        m_state->readCancellationToken = std::move(token);
    }
    m_state->ready.notify_all();
}

void NetworkStreamDevice::setOpenTimeout(std::chrono::milliseconds timeout)
{
    const std::scoped_lock lock{m_state->mutex};
    m_state->openTimeout = timeout;
}

void NetworkStreamDevice::setFileModeEnabled(bool enabled)
{
    const std::scoped_lock lock{m_state->mutex};
    if(!isOpen()) {
        m_state->fileModeEnabled = enabled;
    }
}

void NetworkStreamDevice::setMedia(RemoteMedia media, std::stop_token cancellation, Resolver resolver)
{
    setFileModeEnabled(true);
    m_state->source.attach(m_state, std::move(media), cancellation);
    m_resolver = std::move(resolver);
}

void NetworkStreamDevice::setOpenCallback(std::function<void(QString)> callback)
{
    {
        const std::scoped_lock lock{m_state->mutex};
        m_state->openCallback = std::move(callback);
    }
    notifyNetworkStreamState(m_state);
}

bool NetworkStreamDevice::open(OpenMode mode)
{
    if(isOpen()) {
        return true;
    }

    if(!m_url.isValid() || !(mode & ReadOnly)) {
        setErrorString(u"Invalid network stream."_s);
        return false;
    }

    {
        const std::scoped_lock lock{m_state->mutex};
        m_state->streamBuffer.maxBytes = StreamUtils::clampedBufferBytes(m_state->streamBuffer.maxBytes);
        if(m_state->source.cancellation.stop_requested()) {
            return false;
        }
        m_state->resetForOpen();
    }

    QIODevice::open(mode | Unbuffered);
    startNetworkStreamRequest(m_network, m_url, m_state, m_state->requestId);
    return true;
}

void NetworkStreamDevice::close()
{
    QPointer<QNetworkReply> reply;
    {
        const std::scoped_lock lock{m_state->mutex};
        if(m_state->aborted && !m_state->reply) {
            QIODevice::close();
            return;
        }

        m_state->aborted  = true;
        m_state->finished = true;
        ++m_state->requestId;
        reply = m_state->reply;
        m_state->reply.clear();
    }
    m_state->ready.notify_all();

    if(reply) {
        const auto stopRequest = [reply] {
            if(reply) {
                reply->abort();
                reply->deleteLater();
            }
        };

        QMetaObject::invokeMethod(m_network.get(), stopRequest);
    }

    QIODevice::close();
}

bool NetworkStreamDevice::seek(qint64 position)
{
    if(QThread::currentThread() == m_network->thread()) {
        setErrorString(u"Network stream seeks cannot be performed on the network thread."_s);
        return false;
    }

    QPointer<QNetworkReply> reply;
    quint64 requestId{0};
    bool atEnd{false};
    {
        const std::scoped_lock lock{m_state->mutex};
        if(!isOpen() || !m_state->acceptsRanges || position < 0 || position > m_state->contentLength || m_state->aborted
           || m_state->readCancellationToken.stop_requested()) {
            return false;
        }
        if(position == pos() && m_state->headersReady && m_state->error.isEmpty()) {
            return true;
        }
        atEnd = position == m_state->contentLength;
    }

    if(!QIODevice::seek(position)) {
        return false;
    }

    {
        const std::scoped_lock lock{m_state->mutex};
        reply = m_state->reply;
        m_state->reply.clear();
        requestId = ++m_state->requestId;
        m_state->streamBuffer.reset();
        m_state->reconnect.fileResumeAttempts = 0;
        m_state->refreshRequired              = false;
        m_state->refreshed                    = false;
        m_state->readMode.readWouldBlock      = false;
        m_state->error.clear();
        m_state->headersReady = atEnd;
        m_state->finished     = atEnd;
    }

    QMetaObject::invokeMethod(m_network.get(),
                              [network = m_network, url = m_url, state = m_state, reply, requestId, position, atEnd] {
                                  if(reply) {
                                      reply->abort();
                                      reply->deleteLater();
                                  }
                                  if(!atEnd) {
                                      startNetworkStreamRequest(network, url, state, requestId, position);
                                  }
                              });

    if(atEnd) {
        return true;
    }

    std::unique_lock lock{m_state->mutex};
    const auto token    = m_state->readCancellationToken;
    const auto deadline = std::chrono::steady_clock::now() + m_state->openTimeout;

    const auto waitForHeaders = [&] {
        return m_state->ready.wait_until(lock, token, deadline, [state = m_state] {
            return state->headersReady || state->finished || state->aborted || !state->error.isEmpty();
        });
    };

    bool ready = waitForHeaders();
    if(ready
       && refreshUrl(
           lock, std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()))) {
        ready = waitForHeaders();
    }

    if(!ready && !token.stop_requested() && !m_state->aborted && m_state->error.isEmpty()) {
        m_state->error    = u"Timed out seeking network stream."_s;
        m_state->finished = true;
    }

    const QString error = m_state->error;
    const bool success
        = ready && m_state->headersReady && error.isEmpty() && !m_state->aborted && !token.stop_requested();
    lock.unlock();

    if(!error.isEmpty()) {
        setErrorString(error);
    }
    return success;
}

bool NetworkStreamDevice::waitForReadyRead(int msecs)
{
    std::unique_lock lock{m_state->mutex};
    const auto token = m_state->readCancellationToken;
    const auto ready = [state = m_state] {
        return !state->streamBuffer.data.isEmpty() || state->finished || state->aborted || !state->error.isEmpty();
    };

    if(QThread::currentThread() != m_network->thread()) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{msecs};

        const auto wait = [&] {
            return msecs < 0 ? m_state->ready.wait(lock, token, ready)
                             : m_state->ready.wait_until(lock, token, deadline, ready);
        };
        // FFmpeg selects its seek callback immediately after this initial probe
        if(wait() && m_state->streamBuffer.data.isEmpty()
           && refreshUrl(lock, msecs < 0 ? m_state->openTimeout
                                         : std::chrono::duration_cast<std::chrono::milliseconds>(
                                               deadline - std::chrono::steady_clock::now()))) {
            wait();
        }
    }

    return !token.stop_requested() && (m_state->error.isEmpty() || m_state->fileModeEnabled) && !m_state->aborted
        && !m_state->streamBuffer.data.isEmpty();
}

qint64 NetworkStreamDevice::readData(char* data, qint64 maxSize)
{
    if(maxSize <= 0) {
        return 0;
    }

    if(QThread::currentThread() == m_network->thread()) {
        setErrorString(u"Network stream cannot be read from the network thread."_s);
        return -1;
    }

    std::unique_lock lock{m_state->mutex};

    const std::stop_token cancellationToken = m_state->readCancellationToken;
    const auto hasReadableState             = [state = m_state, cancellationToken] {
        return cancellationToken.stop_requested() || !state->streamBuffer.data.isEmpty() || state->finished
            || state->aborted || !state->error.isEmpty();
    };

    bool hasData{true};
    if(m_state->readMode.nonBlockingReadsEnabled) {
        hasData = m_state->ready.wait_for(lock, cancellationToken, ReadWaitTimeout, hasReadableState);
    }
    else {
        hasData = m_state->ready.wait(lock, cancellationToken, hasReadableState);
    }

    if(cancellationToken.stop_requested() || m_state->aborted) {
        return -1;
    }

    if(!hasData && m_state->streamBuffer.data.isEmpty() && !m_state->finished && !m_state->aborted
       && m_state->error.isEmpty()) {
        m_state->readMode.readWouldBlock = true;
        ++m_state->readMode.readWouldBlockCount;

        return -1;
    }

    m_state->readMode.readWouldBlock = false;
    if(m_state->streamBuffer.data.isEmpty() && refreshUrl(lock, m_state->openTimeout)) {
        lock.unlock();
        return readData(data, maxSize);
    }

    // Previously validated bytes remain usable even if the next range fails
    if(!m_state->error.isEmpty() && (!m_state->fileModeEnabled || m_state->streamBuffer.data.isEmpty())) {
        const QString error = m_state->error;
        lock.unlock();
        setErrorString(error);
        return -1;
    }

    if(m_state->streamBuffer.data.isEmpty()) {
        return 0;
    }

    const qsizetype bytesRead = std::min<qsizetype>(m_state->streamBuffer.data.size(), maxSize);
    std::memcpy(data, m_state->streamBuffer.data.constData(), bytesRead);
    m_state->streamBuffer.data.remove(0, bytesRead);
    m_state->streamBuffer.bytesRead += static_cast<quint64>(bytesRead);

    const QPointer<QNetworkReply> reply = m_state->reply;
    if(reply && std::cmp_less(m_state->streamBuffer.data.size(), m_state->streamBuffer.maxBytes)) {
        QMetaObject::invokeMethod(
            m_network.get(),
            [network = m_network, url = m_url, state = m_state, reply] {
                if(reply) {
                    readNetworkStreamReply(network, url, state, reply);
                }
            },
            Qt::QueuedConnection);
    }

    return bytesRead;
}

qint64 NetworkStreamDevice::writeData(const char* /*data*/, qint64 /*maxSize*/)
{
    return -1;
}

bool NetworkStreamDevice::refreshUrl(std::unique_lock<std::mutex>& lock, std::chrono::milliseconds timeout)
{
    if(timeout.count() <= 0 || !m_state->refreshRequired || !m_resolver || m_state->aborted) {
        return false;
    }

    m_state->refreshRequired = false;
    const auto requestId     = m_state->requestId;
    const auto token         = m_state->readCancellationToken;

    // Resolve on the decoder worker, outside the lock
    lock.unlock();
    auto media = m_resolver(token, timeout);
    lock.lock();
    if(media.url.isEmpty() || token.stop_requested() || m_state->aborted || m_state->requestId != requestId) {
        return false;
    }

    m_url                 = media.url;
    m_state->source.media = std::move(media);
    m_state->refreshed    = true;
    m_state->finished     = false;
    m_state->error.clear();

    const auto offset = m_state->requestOffset;
    lock.unlock();
    startNetworkStreamRequest(m_network, m_url, m_state, requestId, offset);
    lock.lock();
    return true;
}
} // namespace Fooyin
