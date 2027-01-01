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

#include <core/engine/audioloader.h>

#include "core/fileaccesscoordinator.h"
#include "core/library/librarysourceutils.h"
#include "core/metadataoverrides.h"
#include "input/archiveinput.h"
#include "input/carrierdecoder.h"
#include "playlist/cuemetadata.h"

#include <core/coresettings.h>
#include <core/internalcoresettings.h>
#include <core/library/librarysourceregistry.h>
#include <core/network/remotesourceprovider.h>
#include <core/network/remotestreamdevice.h>
#include <core/network/remotetrackregistry.h>
#include <core/track.h>
#include <utils/helpers.h>

#include <QDir>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <unordered_map>

Q_LOGGING_CATEGORY(AUD_LDR, "fy.audioloader")

using namespace Qt::StringLiterals;

constexpr auto DecoderState = "Engine/DecoderState";
constexpr auto ReaderState  = "Engine/ReaderState";

namespace Fooyin {
namespace {
class MetadataReadCancellation
{
public:
    MetadataReadCancellation(std::stop_token token, std::chrono::milliseconds timeout)
        : m_parentCancellation{token, [source = m_source] mutable { source.request_stop(); }}
        , m_timeoutThread{[source = m_source, timeout](std::stop_token stop) mutable {
            std::mutex mutex;
            std::condition_variable_any ready;
            std::unique_lock lock{mutex};
            ready.wait_for(lock, stop, timeout, [] { return false; });
            if(!stop.stop_requested()) {
                source.request_stop();
            }
        }}
    { }

    [[nodiscard]] std::stop_token token() const
    {
        return m_source.get_token();
    }

private:
    std::stop_source m_source{};
    std::stop_callback<std::function<void()>> m_parentCancellation;
    std::jthread m_timeoutThread;
};

QStringList normaliseExtensions(QStringList extensions)
{
    for(QString& extension : extensions) {
        extension = extension.trimmed().toLower();
    }

    extensions.removeAll(QString{});
    std::ranges::sort(extensions);
    extensions.removeDuplicates();

    return extensions;
}

template <typename T>
void appendLoaderExtensions(QStringList& extensions, const std::vector<T>& loaders)
{
    for(const auto& loader : loaders) {
        extensions.append(loader.extensions);
    }
}

template <typename T>
QStringList archiveExtensionsFromReaders(const std::vector<T>& archiveReaders)
{
    QStringList extensions;
    appendLoaderExtensions(extensions, archiveReaders);
    return normaliseExtensions(std::move(extensions));
}

template <typename T>
void refreshArchiveWrapperExtensions(std::vector<T>& loaders, const QStringList& archiveExtensions)
{
    for(auto& loader : loaders) {
        if(loader.isArchiveWrapper) {
            loader.extensions = archiveExtensions;
        }
    }
}

template <typename T>
void renumberLoaderEntries(std::vector<T>& entries)
{
    std::ranges::for_each(entries, [i = 0](auto& loader) mutable { loader.index = i++; });
}

template <typename T>
void sortLoaderEntriesByIndex(std::vector<T>& entries)
{
    std::ranges::sort(entries, {}, &T::index);
    renumberLoaderEntries(entries);
}

template <typename T>
void sortLoaderEntriesByPriority(std::vector<T>& entries)
{
    std::ranges::stable_sort(entries, std::less{}, &T::priority);
    renumberLoaderEntries(entries);
}

template <typename EntryT, typename CreatorT>
CreatorT selectTrackIoCreator(const std::vector<EntryT>& loaders, const QString& ext, bool isInArchive,
                              bool includeDisabled = false)
{
    CreatorT ret;
    for(const auto& loader : loaders) {
        if(!includeDisabled && !loader.enabled) {
            continue;
        }
        if(isInArchive) {
            if(loader.isArchiveWrapper) {
                ret.push_back(loader.creator);
                break;
            }
            continue;
        }
        if(!loader.isArchiveWrapper && loader.extensions.contains(ext)) {
            ret.push_back(loader.creator);
        }
    }

    return ret;
}

template <typename EntryT, typename CreatorT, typename CapabilityFn>
CreatorT selectRemoteTrackIoCreator(const std::vector<EntryT>& loaders, CapabilityFn&& capabilityFn,
                                    bool includeDisabled = false)
{
    CreatorT ret;

    for(const auto& loader : loaders) {
        if((!includeDisabled && !loader.enabled) || loader.isArchiveWrapper) {
            continue;
        }

        if(const auto io = loader.creator(); io && capabilityFn(*io)) {
            ret.emplace_back(loader.creator);
        }
    }

    return ret;
}

template <typename EntryT, typename CreatorT>
CreatorT selectSchemeTrackIoCreator(const std::vector<EntryT>& loaders, const QString& scheme,
                                    bool includeDisabled = false)
{
    CreatorT ret;
    for(const auto& loader : loaders) {
        if((!includeDisabled && !loader.enabled) || loader.isArchiveWrapper) {
            continue;
        }
        if(loader.schemes.contains(scheme)) {
            ret.push_back(loader.creator);
        }
    }
    return ret;
}

QString sourceScheme(const QString& source)
{
    if(!Track::isVirtualPath(source)) {
        return {};
    }

    const QUrl url{source, QUrl::StrictMode};
    return url.scheme().toLower();
}

void prepareSchemeSource(LoadedSource& input, const QString& filepath)
{
    input.device.reset();
    input.archiveReader.reset();
    input.source          = {};
    input.source.filepath = filepath;
    input.rebind();
}

template <typename T>
void prioritisePreferredLoaders(std::vector<std::unique_ptr<T>>& loaders, const QString& ext)
{
    std::ranges::stable_partition(loaders, [&ext](const auto& loader) {
        return loader && normaliseExtensions(loader->preferredExtensions()).contains(ext);
    });
}

using Access = FileAccessCoordinator::Access;

class LockedFile : public QFile
{
public:
    LockedFile(std::shared_ptr<FileAccessCoordinator> coordinator, const QString& path, Access access,
               std::stop_token token = {})
        : QFile{path}
        , m_coordinator{std::move(coordinator)}
        , m_key{QDir::cleanPath(QFileInfo{path}.absoluteFilePath())}
        , m_access{access}
        , m_token{token}
    { }

    ~LockedFile() override
    {
        LockedFile::close();
    }

    bool open(OpenMode mode) override
    {
        if(!m_lock) {
            m_lock = m_coordinator->acquire(m_key, m_access, m_token);
            // A prepared decoder can be resumed long after the original request has ended
            m_token = {};
        }
        return m_lock && QFile::open(mode);
    }

    void close() override
    {
        QFile::close();
        // Tag writers may close and replace the file before their operation returns
        if(m_access == Access::Playback) {
            m_lock.reset();
        }
    }

private:
    std::shared_ptr<FileAccessCoordinator> m_coordinator;
    QString m_key;
    Access m_access;
    std::stop_token m_token;
    std::unique_ptr<FileAccessCoordinator::Lock> m_lock;
};

bool openFileSource(LoadedSource& input, const QString& filepath, const std::shared_ptr<FileAccessCoordinator>& locks,
                    Access access, std::stop_token token)
{
    if(!input.device) {
        auto file = std::make_unique<LockedFile>(locks, filepath, access, token);
        if(!file->open(QIODevice::ReadOnly)) {
            qCWarning(AUD_LDR) << "Failed to open" << filepath;
            return false;
        }
        input.device = std::move(file);
    }
    else if(!input.device->seek(0)) {
        qCWarning(AUD_LDR) << "Failed to rewind" << filepath;
        return false;
    }

    input.source.filepath           = filepath;
    input.source.remoteStreamDevice = nullptr;
    input.source.remoteOpenTimeout  = std::chrono::milliseconds{0};
    input.rebind();
    return true;
}

bool openRemoteSource(LoadedSource& input, const QString& filepath,
                      const std::shared_ptr<RemoteSourceProvider>& provider,
                      const std::shared_ptr<LibrarySourceRegistry>& registry, std::stop_token token)
{
    if(token.stop_requested()) {
        return false;
    }

    if(!provider) {
        input.device.reset();
        input.source.filepath           = filepath;
        input.source.remoteStreamDevice = nullptr;
        input.source.remoteOpenTimeout  = std::chrono::milliseconds{0};
        input.source.modifiedTime       = 0;
        input.source.size               = 0;
        input.rebind();
        return true;
    }

    input.source.remoteStreamDevice = nullptr;

    QUrl url{filepath};
    auto [resolve, cancellation] = RemoteTrackRegistry::instance().mediaResolver(url, registry.get());
    RemoteMedia media;
    if(resolve) {
        media = resolve(token, std::chrono::seconds{30});
        url   = media.url;
        if(url.isEmpty() || cancellation.stop_requested()) {
            return false;
        }
    }
    auto remoteSource = provider->createStreamSource(url);
    input.device      = std::move(remoteSource.device);
    if(!input.device) {
        qCWarning(AUD_LDR) << "No remote source available for" << filepath;
        return false;
    }

    if(resolve) {
        auto* device = dynamic_cast<RemoteMediaControl*>(remoteSource.remoteDevice);
        if(!device) {
            return false;
        }
        device->setMedia(std::move(media), cancellation, std::move(resolve));
    }

    if(!input.device->isOpen() && !input.device->open(QIODevice::ReadOnly)) {
        qCWarning(AUD_LDR) << "Failed to open remote source" << filepath << input.device->errorString();
        input.device.reset();
        return false;
    }

    input.source.filepath           = filepath;
    input.source.remoteStreamDevice = remoteSource.remoteDevice;
    input.source.remoteOpenTimeout  = remoteSource.openTimeout;
    input.source.modifiedTime       = 0;
    input.source.size               = 0;
    input.rebind();
    return true;
}
} // namespace

class AudioLoaderPrivate
{
public:
    AudioLoaderPrivate(std::shared_ptr<RemoteSourceProvider> provider, std::shared_ptr<LibrarySourceRegistry> registry)
        : m_remoteSourceProvider{std::move(provider)}
        , m_librarySources{std::move(registry)}
    { }

    struct DecoderCandidate
    {
        QString name;
        std::unique_ptr<AudioDecoder> decoder;
    };

    [[nodiscard]] std::vector<DecoderCandidate> decoderCandidatesForFile(const QString& file) const;

    [[nodiscard]] MetadataEditDestination
    metadataEditDestination(const AudioLoader& loader, const Track& track, MetadataEditDestination preferred,
                            std::unordered_map<QString, bool>* writableFormats) const;

    bool openRemote(LoadedSource& input, const QString& filepath, std::stop_token token) const
    {
        return openRemoteSource(input, filepath, m_remoteSourceProvider, m_librarySources, token);
    }

    std::vector<AudioLoader::LoaderEntry<DecoderCreator>> m_defaultDecoders;
    std::vector<AudioLoader::LoaderEntry<ReaderCreator>> m_defaultReaders;

    std::vector<AudioLoader::LoaderEntry<DecoderCreator>> m_decoders;
    std::vector<AudioLoader::LoaderEntry<ReaderCreator>> m_readers;
    std::vector<AudioLoader::LoaderEntry<ArchiveReaderCreator>> m_archiveReaders;

    const std::shared_ptr<RemoteSourceProvider> m_remoteSourceProvider;
    const std::shared_ptr<LibrarySourceRegistry> m_librarySources;
    const std::shared_ptr<FileAccessCoordinator> m_locks{std::make_shared<FileAccessCoordinator>()};
    std::atomic_bool m_databaseOnlyMetadataEdits{false};
    mutable std::shared_mutex m_mutex;
};

std::vector<AudioLoaderPrivate::DecoderCandidate>
AudioLoaderPrivate::decoderCandidatesForFile(const QString& file) const
{
    const QString decoderFile = Track::isArchivePath(file) ? Track{file}.pathInArchive() : file;
    const QString ext         = QFileInfo{decoderFile}.suffix().toLower();
    const QString scheme      = sourceScheme(decoderFile);

    std::vector<std::pair<QString, DecoderCreator>> creators;
    {
        const std::shared_lock lock{m_mutex};
        if(Track::isRemotePath(file)) {
            for(const auto& loader : m_decoders) {
                if(!loader.enabled) {
                    continue;
                }
                if(const auto decoder = loader.creator(); decoder && decoder->supportsRemoteSources()) {
                    creators.emplace_back(loader.name, loader.creator);
                }
            }
        }
        else if(!scheme.isEmpty()) {
            for(const auto& loader : m_decoders) {
                if(loader.enabled && loader.schemes.contains(scheme)) {
                    creators.emplace_back(loader.name, loader.creator);
                }
            }
        }
        else {
            for(const auto& loader : m_decoders) {
                if(loader.enabled && loader.extensions.contains(ext)) {
                    creators.emplace_back(loader.name, loader.creator);
                }
            }
        }
    }

    std::vector<DecoderCandidate> ret;
    ret.reserve(creators.size());

    for(const auto& [name, creator] : creators) {
        ret.push_back({.name = name, .decoder = creator()});
    }
    std::ranges::stable_partition(ret, [&ext](const auto& candidate) {
        return candidate.decoder && normaliseExtensions(candidate.decoder->preferredExtensions()).contains(ext);
    });

    return ret;
}

MetadataEditDestination
AudioLoaderPrivate::metadataEditDestination(const AudioLoader& loader, const Track& track,
                                            MetadataEditDestination preferred,
                                            std::unordered_map<QString, bool>* writableFormats) const
{
    using Destination = MetadataEditDestination;

    const auto local = track.isInDatabase() ? Destination::Database : Destination::Unavailable;
    if(preferred == Destination::Database || track.isInArchive() || track.isDatabaseOnlyMetadata()) {
        return local;
    }

    if(isLibrarySourcePath(track.filepath())) {
        const auto item = m_librarySources ? m_librarySources->item(track) : std::nullopt;
        if(!item) {
            return Destination::Unavailable;
        }
        return !MetadataOverrides::hasOverrides(track) && item->source->canWriteMetadata(item->id)
                 ? Destination::LibrarySource
                 : local;
    }

    if(MetadataOverrides::hasOverrides(track)) {
        return local;
    }

    if(track.hasCue()) {
        const auto target = CueMetadataIO::editDestination(track, preferred);
        if(!CueMetadataIO::canWrite(loader, track, target)) {
            return local;
        }
        if(target == CueEditDestination::CueSheet) {
            return track.hasEmbeddedCue() ? Destination::EmbeddedCueSheet : Destination::CueSheet;
        }
        return Destination::AudioFile;
    }

    if(writableFormats && !track.filepath().contains("://"_L1)) {
        const auto extension      = QFileInfo{track.filepath()}.suffix().toLower();
        const auto [it, inserted] = writableFormats->try_emplace(extension, false);
        if(inserted) {
            it->second = loader.canWriteMetadata(track);
        }
        return it->second ? Destination::AudioFile : local;
    }

    return loader.canWriteMetadata(track) ? Destination::AudioFile : local;
}

AudioLoader::AudioLoader()
    : AudioLoader{nullptr, nullptr}
{ }

AudioLoader::AudioLoader(std::shared_ptr<RemoteSourceProvider> provider,
                         std::shared_ptr<LibrarySourceRegistry> registry)
    : p{std::make_unique<AudioLoaderPrivate>(std::move(provider), std::move(registry))}
{ }

AudioLoader::~AudioLoader() = default;

void AudioLoader::saveState()
{
    FySettings settings;

    const auto saveLoaders = [&settings](auto& loaders, const char* state) {
        QByteArray data;
        QDataStream stream{&data, QIODevice::WriteOnly};

        stream << static_cast<qsizetype>(loaders.size());
        for(const auto& loader : loaders) {
            stream << loader.name << loader.index << loader.enabled;
        }

        settings.setValue(state, data);
    };

    const std::shared_lock lock{p->m_mutex};
    saveLoaders(p->m_decoders, DecoderState);
    saveLoaders(p->m_readers, ReaderState);
    settings.sync();
}

void AudioLoader::restoreState()
{
    const FySettings settings;

    const auto restoreLoaders = [&settings](auto& loaders, auto& defaultLoaders, const char* state) {
        defaultLoaders = loaders;
        sortLoaderEntriesByPriority(defaultLoaders);

        QByteArray data = settings.value(state, {}).toByteArray();
        if(data.isEmpty()) {
            return;
        }

        QDataStream stream{&data, QIODevice::ReadOnly};

        qsizetype size{0};
        stream >> size;
        if(stream.status() != QDataStream::Ok || size < 0) {
            return;
        }

        const auto maxEntries = static_cast<qsizetype>(loaders.size());
        size                  = std::min(size, maxEntries);

        while(size > 0) {
            --size;
            QString name;
            int index{0};
            bool enabled{true};

            stream >> name >> index >> enabled;
            if(stream.status() != QDataStream::Ok) {
                break;
            }

            auto loaderIt = std::ranges::find_if(loaders, [&name](const auto& loader) { return loader.name == name; });
            if(loaderIt != loaders.end()) {
                loaderIt->index   = index;
                loaderIt->enabled = enabled;
            }
        }

        sortLoaderEntriesByIndex(loaders);
    };

    const std::unique_lock lock{p->m_mutex};
    const QStringList archiveExts = archiveExtensionsFromReaders(p->m_archiveReaders);

    refreshArchiveWrapperExtensions(p->m_readers, archiveExts);

    restoreLoaders(p->m_decoders, p->m_defaultDecoders, DecoderState);
    restoreLoaders(p->m_readers, p->m_defaultReaders, ReaderState);
}

QStringList AudioLoader::supportedFileExtensions() const
{
    const std::shared_lock lock{p->m_mutex};

    QStringList extensions;
    appendLoaderExtensions(extensions, p->m_decoders);
    appendLoaderExtensions(extensions, p->m_readers);
    appendLoaderExtensions(extensions, p->m_archiveReaders);
    return normaliseExtensions(std::move(extensions));
}

QStringList AudioLoader::supportedTrackExtensions() const
{
    const std::shared_lock lock{p->m_mutex};

    QStringList extensions;
    appendLoaderExtensions(extensions, p->m_decoders);
    appendLoaderExtensions(extensions, p->m_readers);
    return normaliseExtensions(std::move(extensions));
}

QStringList AudioLoader::supportedArchiveExtensions() const
{
    const std::shared_lock lock{p->m_mutex};
    return archiveExtensionsFromReaders(p->m_archiveReaders);
}

void AudioLoader::setDatabaseOnlyMetadataEdits(bool enabled)
{
    p->m_databaseOnlyMetadataEdits = enabled;
}

MetadataEditDestination AudioLoader::metadataEditDestination(const Track& track) const
{
    return metadataEditDestination(track, p->m_databaseOnlyMetadataEdits.load() ? MetadataEditDestination::Database
                                                                                : MetadataEditDestination::Automatic);
}

MetadataEditDestination AudioLoader::metadataEditDestination(const Track& track,
                                                             MetadataEditDestination preferred) const
{
    return p->metadataEditDestination(*this, track, preferred, nullptr);
}

std::vector<MetadataEditDestination> AudioLoader::metadataEditDestinations(const TrackList& tracks) const
{
    const auto preferred = p->m_databaseOnlyMetadataEdits.load() ? MetadataEditDestination::Database
                                                                 : MetadataEditDestination::Automatic;
    return metadataEditDestinations(tracks, preferred, {});
}

std::vector<MetadataEditDestination> AudioLoader::metadataEditDestinations(const TrackList& tracks,
                                                                           MetadataEditDestination preferred,
                                                                           std::stop_token token) const
{
    std::unordered_map<QString, bool> writableFormats;
    std::vector<MetadataEditDestination> destinations;
    destinations.reserve(tracks.size());
    for(const auto& track : tracks) {
        if(token.stop_requested()) {
            return {};
        }
        destinations.push_back(p->metadataEditDestination(*this, track, preferred, &writableFormats));
    }
    return destinations;
}

bool AudioLoader::canWriteMetadata(const Track& track) const
{
    if(const auto item = p->m_librarySources ? p->m_librarySources->item(track) : std::nullopt) {
        return item->source->canWriteMetadata(item->id);
    }
    if(isLibrarySourcePath(track.filepath())) {
        return false;
    }
    if(track.hasCue()) {
        return CueMetadataIO::canWrite(*this, track, CueMetadataIO::editDestination(track));
    }
    if(track.isRemote() || !sourceScheme(track.filepath()).isEmpty()) {
        return false;
    }

    for(auto& reader : readersForFile(track.filepath(), true)) {
        bool initSuccess{true};
        if(track.isInArchive()) {
            initSuccess = reader->init({.filepath = track.filepath(), .device = nullptr, .archiveReader = nullptr});
        }
        if(initSuccess && reader->canWriteMetaData()) {
            return true;
        }
    }
    return false;
}

bool AudioLoader::isArchive(const QString& file) const
{
    const QString ext = QFileInfo{file}.suffix().toLower();

    const std::shared_lock lock{p->m_mutex};
    return std::ranges::any_of(p->m_archiveReaders,
                               [&ext](const auto& loader) { return loader.extensions.contains(ext); });
}

LoadedDecoder AudioLoader::loadDecoderForTrack(const Track& track, AudioDecoder::DecoderOptions options,
                                               AudioDecoder::PlaybackHints hints) const
{
    return loadDecoderForTrack(track, options, hints, {});
}

LoadedDecoder AudioLoader::loadDecoderForTrack(const Track& track, AudioDecoder::DecoderOptions options,
                                               AudioDecoder::PlaybackHints hints, std::stop_token token) const
{
    if(token.stop_requested()) {
        return {};
    }
    if(track.isInArchive()) {
        return loadDecoderForArchiveTrack(track, options, hints, token);
    }

    auto decoders = p->decoderCandidatesForFile(track.filepath());
    if(decoders.empty()) {
        return {};
    }

    if(track.isRemoteFile()) {
        options.setFlag(AudioDecoder::UpdateTracks, false);
    }
    LoadedDecoder ret;
    const bool isSchemeSource = !sourceScheme(track.filepath()).isEmpty();

    for(auto& candidate : decoders) {
        auto decoder = std::make_unique<CarrierDecoder>(std::move(candidate.decoder));
        std::stop_callback abortDecoder{token, [decoderPtr = decoder.get()] { decoderPtr->requestAbort(); }};
        if(token.stop_requested()) {
            return {};
        }
        if(track.isRemote()) {
            if(!p->openRemote(ret.input, track.filepath(), token)) {
                return {};
            }
        }
        else if(isSchemeSource) {
            prepareSchemeSource(ret.input, track.filepath());
        }
        else {
            const auto access = options.testFlag(AudioDecoder::UpdateTracks) ? Access::Playback : Access::Read;
            if(!openFileSource(ret.input, track.filepath(), p->m_locks, access, token)) {
                return {};
            }
        }

        decoder->setPlaybackHints(hints);
        ret.format = decoder->init(ret.input.source, track, options);
        if(token.stop_requested()) {
            return {};
        }
        if(ret.format) {
            ret.name    = candidate.name;
            ret.decoder = std::move(decoder);
            return ret;
        }
    }

    return {};
}

LoadedReader AudioLoader::loadReaderForTrack(const Track& track) const
{
    return loadReaderForTrack(track, {});
}

LoadedReader AudioLoader::loadReaderForTrack(const Track& track, std::stop_token token) const
{
    if(token.stop_requested()) {
        return {};
    }

    auto readers = readersForTrack(track);
    if(readers.empty()) {
        return {};
    }

    const bool probeAllReaders = Settings::Core::Internal::shouldProbeAllReadersForFile(track.filepath());

    LoadedReader best;
    int bestSubsongCount{0};
    const bool isSchemeSource = !sourceScheme(track.filepath()).isEmpty();

    for(auto& reader : readers) {
        if(token.stop_requested()) {
            return {};
        }

        LoadedReader ret;
        if(track.isRemote()) {
            if(!p->openRemote(ret.input, track.filepath(), token)) {
                return {};
            }
        }
        else if(isSchemeSource) {
            prepareSchemeSource(ret.input, track.filepath());
        }
        else if(!track.isInArchive()) {
            if(!openFileSource(ret.input, track.filepath(), p->m_locks, Access::Read, token)) {
                return {};
            }
        }
        else {
            ret.input.source.filepath = track.filepath();
            ret.input.rebind();
        }

        if(ret.input.source.remoteStreamDevice) {
            ret.input.source.remoteStreamDevice->setReadCancellationToken(token);
        }
        if(auto* cancellable = dynamic_cast<CancellableReader*>(reader.get())) {
            cancellable->setReadCancellationToken(token);
        }
        if(token.stop_requested()) {
            return {};
        }

        const bool initialised = reader->init(ret.input.source);
        if(token.stop_requested()) {
            return {};
        }
        if(initialised) {
            ret.reader = std::move(reader);
            if(!probeAllReaders) {
                return ret;
            }

            const int subsongCount = std::max(ret.reader->subsongCount(), 1);
            if(!best.reader || subsongCount > bestSubsongCount) {
                best             = std::move(ret);
                bestSubsongCount = subsongCount;
            }
        }
    }

    return best;
}

LoadedDecoder AudioLoader::loadDecoderForArchiveTrack(const Track& track, AudioDecoder::DecoderOptions options,
                                                      AudioDecoder::PlaybackHints hints) const
{
    return loadDecoderForArchiveTrack(track, options, hints, {});
}

LoadedDecoder AudioLoader::loadDecoderForArchiveTrack(const Track& track, AudioDecoder::DecoderOptions options,
                                                      AudioDecoder::PlaybackHints hints, std::stop_token token) const
{
    if(token.stop_requested()) {
        return {};
    }
    auto decoders = p->decoderCandidatesForFile(track.pathInArchive());
    if(decoders.empty()) {
        return {};
    }

    LoadedDecoder ret;
    if(!openArchiveSource(ret.input, *this, track.archivePath(), track.pathInArchive())) {
        return {};
    }

    for(auto& candidate : decoders) {
        auto decoder = std::make_unique<CarrierDecoder>(std::move(candidate.decoder));
        std::stop_callback abortDecoder{token, [decoderPtr = decoder.get()] { decoderPtr->requestAbort(); }};
        if(token.stop_requested()) {
            return {};
        }
        if(ret.input.device && !ret.input.device->seek(0)
           && !openArchiveSource(ret.input, *this, track.archivePath(), track.pathInArchive())) {
            return {};
        }

        decoder->setPlaybackHints(hints);
        ret.format = decoder->init(ret.input.source, track, options);
        if(token.stop_requested()) {
            return {};
        }
        if(ret.format) {
            ret.name    = candidate.name;
            ret.decoder = std::move(decoder);
            return ret;
        }
    }

    return {};
}

LoadedReader AudioLoader::loadReaderForArchiveTrack(const Track& track) const
{
    auto readers = readersForFile(track.pathInArchive());
    if(readers.empty()) {
        return {};
    }

    const bool probeAllReaders = Settings::Core::Internal::shouldProbeAllReadersForFile(track.pathInArchive());

    LoadedReader best;
    int bestSubsongCount{0};

    for(auto& reader : readers) {
        LoadedReader ret;
        if(!openArchiveSource(ret.input, *this, track.archivePath(), track.pathInArchive())) {
            return {};
        }

        if(reader->init(ret.input.source)) {
            ret.reader = std::move(reader);
            if(!probeAllReaders) {
                return ret;
            }

            const int subsongCount = std::max(ret.reader->subsongCount(), 1);
            if(!best.reader || subsongCount > bestSubsongCount) {
                best             = std::move(ret);
                bestSubsongCount = subsongCount;
            }
        }
    }

    return best;
}

std::vector<std::unique_ptr<AudioDecoder>> AudioLoader::decodersForFile(const QString& file) const
{
    auto candidates = p->decoderCandidatesForFile(file);

    std::vector<std::unique_ptr<AudioDecoder>> decoders;
    decoders.reserve(candidates.size());

    for(auto& candidate : candidates) {
        decoders.push_back(std::move(candidate.decoder));
    }

    return decoders;
}

std::vector<std::unique_ptr<AudioDecoder>> AudioLoader::decodersForTrack(const Track& track) const
{
    return decodersForFile(track.filepath());
}

std::vector<std::unique_ptr<AudioReader>> AudioLoader::readersForFile(const QString& file) const
{
    return readersForFile(file, false);
}

std::vector<std::unique_ptr<AudioReader>> AudioLoader::readersForFile(const QString& file, bool includeDisabled) const
{
    const QString ext      = QFileInfo{file}.suffix().toLower();
    const bool isInArchive = Track::isArchivePath(file);
    const QString scheme   = sourceScheme(file);

    std::vector<ReaderCreator> creators;
    {
        const std::shared_lock lock{p->m_mutex};
        if(Track::isRemotePath(file)) {
            creators = selectRemoteTrackIoCreator<LoaderEntry<ReaderCreator>, std::vector<ReaderCreator>>(
                p->m_readers, [](const AudioReader& reader) { return reader.supportsRemoteSources(); },
                includeDisabled);
        }
        else if(!scheme.isEmpty()) {
            creators = selectSchemeTrackIoCreator<LoaderEntry<ReaderCreator>, std::vector<ReaderCreator>>(
                p->m_readers, scheme, includeDisabled);
        }
        else {
            creators = selectTrackIoCreator<LoaderEntry<ReaderCreator>, std::vector<ReaderCreator>>(
                p->m_readers, ext, isInArchive, includeDisabled);
        }
    }

    std::vector<std::unique_ptr<AudioReader>> ret;
    ret.reserve(creators.size());

    for(const ReaderCreator& creator : creators) {
        ret.push_back(creator());
    }
    if(!isInArchive) {
        prioritisePreferredLoaders(ret, ext);
    }

    return ret;
}

std::vector<std::unique_ptr<AudioReader>> AudioLoader::readersForTrack(const Track& track) const
{
    return readersForFile(track.filepath());
}

std::unique_ptr<ArchiveReader> AudioLoader::archiveReaderForFile(const QString& file) const
{
    if(!isArchive(file)) {
        return nullptr;
    }

    const QString ext = QFileInfo{file}.suffix().toLower();

    ArchiveReaderCreator creator;
    {
        const std::shared_lock lock{p->m_mutex};
        for(const auto& loader : p->m_archiveReaders) {
            if(!loader.enabled) {
                continue;
            }
            if(loader.extensions.contains(ext)) {
                creator = loader.creator;
                break;
            }
        }
    }

    if(creator) {
        return creator();
    }

    return nullptr;
}

bool AudioLoader::readTrackMetadata(Track& track) const
{
    return readTrackMetadata(track, {});
}

bool AudioLoader::readTrackMetadata(Track& track, std::stop_token token) const
{
    if(const auto metadata = loadTrackMetadata(track, token)) {
        track = metadata->track;
        return true;
    }
    return false;
}

std::optional<LoadedTrackMetadata> AudioLoader::loadTrackMetadata(const Track& track, std::stop_token token) const
{
    if(const auto item = p->m_librarySources ? p->m_librarySources->item(track) : std::nullopt) {
        const LibrarySourceCancellation cancellation{token, item->cancellation};
        const auto readToken = cancellation.token();
        if(readToken.stop_requested()) {
            return {};
        }

        const auto result = waitForLibrarySource(item->source->readTracks({item->id}, readToken), readToken);
        if(!result || readToken.stop_requested() || !result->error.isEmpty() || result->entries.size() != 1
           || result->entries.front().id != item->id) {
            return {};
        }

        const auto& entry = result->entries.front();
        LoadedTrackMetadata metadata{.track = entry.track};
        metadata.track.setFilePath(track.filepath());
        metadata.track.setMetadataStore(track.metadataStore());
        metadata.track.setMetadataWasRead(true);

        const auto statsInfo = item->source->statistics();
        const auto imported  = statsInfo.readable & statsInfo.synchronised;
        if(imported.testFlag(Track::Stat::Loved)) {
            metadata.loved = entry.loved;
        }
        if(imported.testFlag(Track::Stat::Rating)) {
            metadata.rating = entry.rating;
        }
        return metadata;
    }
    if(isLibrarySourcePath(track.filepath())) {
        return {};
    }

    const auto readers = readersForTrack(track);
    std::unique_ptr<MetadataReadCancellation> remoteCancellation;
    for(const auto& reader : readers) {
        if(token.stop_requested() || (remoteCancellation && remoteCancellation->token().stop_requested())) {
            return {};
        }
        LoadedSource loadedSource;
        AudioSource source;
        source.filepath = track.filepath();
        LockedFile file{p->m_locks, track.filepath(), Access::Read, token};

        if(track.isRemote()) {
            if(!p->openRemote(loadedSource, track.filepath(), token)) {
                return {};
            }
            source = loadedSource.source;
            if(source.remoteStreamDevice && !remoteCancellation) {
                const auto timeout
                    = source.remoteOpenTimeout > std::chrono::milliseconds{0}
                        ? source.remoteOpenTimeout
                        : std::chrono::milliseconds{Settings::Core::Internal::DefaultRemoteOpenTimeoutMs};
                remoteCancellation = std::make_unique<MetadataReadCancellation>(token, timeout);
            }
        }
        else if(!sourceScheme(track.filepath()).isEmpty()) {
            source.device = nullptr;
        }
        else if(!track.isInArchive()) {
            if(!file.open(QIODevice::ReadOnly)) {
                qCWarning(AUD_LDR) << "Failed to open file:" << source.filepath;
                return {};
            }
            source.device = &file;
        }

        const auto readToken = remoteCancellation ? remoteCancellation->token() : token;
        if(readToken.stop_requested()) {
            return {};
        }
        if(source.remoteStreamDevice) {
            source.remoteStreamDevice->setReadCancellationToken(readToken);
        }
        if(auto* cancellable = dynamic_cast<CancellableReader*>(reader.get())) {
            cancellable->setReadCancellationToken(readToken);
        }
        if(!reader->init(source) || readToken.stop_requested()) {
            continue;
        }

        Track readTrack{track};
        if(reader->readTrack(source, readTrack) && !readToken.stop_requested()) {
            readTrack.setMetadataWasRead(true);
            return LoadedTrackMetadata{readTrack};
        }
    }

    if(readers.empty()) {
        qCInfo(AUD_LDR) << "Tag reader not available for file:" << track.filepath();
    }
    return {};
}

QByteArray AudioLoader::readTrackCover(const Track& track, Track::Cover cover) const
{
    if(track.isRemote()) {
        return {};
    }

    const auto readers = readersForTrack(track);

    for(const auto& reader : readers) {
        const bool isSchemeSource = !sourceScheme(track.filepath()).isEmpty();
        if(!track.isInArchive() && !isSchemeSource && !reader->canReadCover()) {
            continue;
        }

        AudioSource source;
        source.filepath = track.filepath();
        LockedFile file{p->m_locks, track.filepath(), Access::Read};

        if(!track.isInArchive() && !isSchemeSource) {
            if(!file.open(QIODevice::ReadOnly)) {
                return {};
            }
            source.device = &file;
        }

        if(reader->init(source) && reader->canReadCover()) {
            if(const QByteArray coverData = reader->readCover(source, track, cover); !coverData.isEmpty()) {
                return coverData;
            }
        }
    }

    return {};
}

bool AudioLoader::writeTrackMetadata(const Track& track, AudioReader::WriteOptions options) const
{
    if(const auto item = p->m_librarySources ? p->m_librarySources->item(track) : std::nullopt) {
        if(!options.testFlag(AudioReader::Metadata) || !item->source->canWriteMetadata(item->id)) {
            return false;
        }
        const auto written = waitForLibrarySource(item->source->writeMetadata(item->id, track, item->cancellation),
                                                  item->cancellation);
        return written && written->status == LibrarySourceWriteResult::Status::Success
            && !item->cancellation.stop_requested();
    }
    if(isLibrarySourcePath(track.filepath())) {
        return false;
    }
    if(track.hasCue()) {
        return CueMetadataIO::write(*this, track, options, CueMetadataIO::editDestination(track));
    }
    if(track.isInArchive() || track.isRemote() || !sourceScheme(track.filepath()).isEmpty()) {
        return false;
    }

    const auto readers = readersForFile(track.filepath(), true);
    for(const auto& reader : readers) {
        if(!reader->canWriteMetaData()) {
            continue;
        }

        AudioSource source;
        source.filepath = track.filepath();
        LockedFile file{p->m_locks, track.filepath(), Access::Write};

        if(!file.exists()) {
            qCWarning(AUD_LDR) << "File not found:" << source.filepath;
            return false;
        }

        if(!file.open(QIODeviceBase::ReadWrite)) {
            qCWarning(AUD_LDR) << "Failed to open file:" << source.filepath;
            return false;
        }
        source.device = &file;

        if(reader->init(source) && reader->writeTrack(source, track, options)) {
            return true;
        }
    }

    return false;
}

bool AudioLoader::writeTrackCover(const Track& track, const TrackCovers& coverData,
                                  AudioReader::WriteOptions options) const
{
    if(track.isInArchive() || track.isRemote() || !sourceScheme(track.filepath()).isEmpty()) {
        return false;
    }

    const auto readers = readersForFile(track.filepath(), true);
    for(const auto& reader : readers) {
        if(!reader->canWriteCover()) {
            continue;
        }

        AudioSource source;
        source.filepath = track.filepath();
        LockedFile file{p->m_locks, track.filepath(), Access::Write};

        if(!file.open(QIODeviceBase::ReadWrite)) {
            qCWarning(AUD_LDR) << "Failed to open file:" << source.filepath;
            return false;
        }
        source.device = &file;

        if(reader->init(source) && reader->writeCover(source, track, coverData, options)) {
            return true;
        }
    }

    return false;
}

void AudioLoader::addDecoder(const QString& name, const DecoderCreator& creator, int priority)
{
    if(!creator) {
        qCWarning(AUD_LDR) << "Decoder" << name << "cannot be created";
        return;
    }

    auto decoder = creator();
    if(!decoder) {
        qCWarning(AUD_LDR) << "Decoder" << name << "cannot be instantiated";
        return;
    }

    const auto decoderExtensions = normaliseExtensions(decoder->extensions());
    const auto decoderSchemes    = normaliseExtensions(decoder->supportedSchemes());

    const std::unique_lock lock{p->m_mutex};

    if(std::ranges::any_of(p->m_decoders, [&name](const auto& loader) { return loader.name == name; })) {
        qCWarning(AUD_LDR) << "Decoder" << name << "already registered";
        return;
    }

    LoaderEntry<DecoderCreator> loader;
    loader.name       = name;
    loader.priority   = priority;
    loader.extensions = decoderExtensions;
    loader.schemes    = decoderSchemes;
    loader.creator    = creator;

    p->m_decoders.push_back(loader);
    sortLoaderEntriesByPriority(p->m_decoders);

    p->m_defaultDecoders.push_back(loader);
    sortLoaderEntriesByPriority(p->m_defaultDecoders);
}

void AudioLoader::addReader(const QString& name, const ReaderCreator& creator, int priority, bool isArchiveWrapper)
{
    if(!creator) {
        qCWarning(AUD_LDR) << "Reader" << name << "cannot be created";
        return;
    }

    auto reader = creator();
    if(!reader) {
        qCWarning(AUD_LDR) << "Reader" << name << "cannot be instantiated";
        return;
    }

    const auto readerExtensions = normaliseExtensions(reader->extensions());
    const auto readerSchemes    = normaliseExtensions(reader->supportedSchemes());

    const std::unique_lock lock{p->m_mutex};

    if(std::ranges::any_of(p->m_readers, [&name](const auto& loader) { return loader.name == name; })) {
        qCWarning(AUD_LDR) << "Reader" << name << "already registered";
        return;
    }

    LoaderEntry<ReaderCreator> loader;
    loader.name             = name;
    loader.priority         = priority;
    loader.extensions       = isArchiveWrapper ? archiveExtensionsFromReaders(p->m_archiveReaders) : readerExtensions;
    loader.schemes          = isArchiveWrapper ? QStringList{} : readerSchemes;
    loader.isArchiveWrapper = isArchiveWrapper;
    loader.creator          = creator;

    p->m_readers.push_back(loader);
    sortLoaderEntriesByPriority(p->m_readers);

    p->m_defaultReaders.push_back(loader);
    sortLoaderEntriesByPriority(p->m_defaultReaders);
}

void AudioLoader::addArchiveReader(const QString& name, const ArchiveReaderCreator& creator, int priority)
{
    if(!creator) {
        qCWarning(AUD_LDR) << "Reader" << name << "cannot be created";
        return;
    }

    auto reader = creator();
    if(!reader) {
        qCWarning(AUD_LDR) << "Reader" << name << "cannot be instantiated";
        return;
    }

    const auto readerExtensions = normaliseExtensions(reader->extensions());

    const std::unique_lock lock{p->m_mutex};

    if(std::ranges::any_of(p->m_archiveReaders, [&name](const auto& loader) { return loader.name == name; })) {
        qCWarning(AUD_LDR) << "Reader" << name << "already registered";
        return;
    }

    LoaderEntry<ArchiveReaderCreator> loader;
    loader.name       = name;
    loader.priority   = priority;
    loader.extensions = readerExtensions;
    loader.creator    = creator;

    p->m_archiveReaders.push_back(loader);
    sortLoaderEntriesByPriority(p->m_archiveReaders);

    const QStringList archiveExtensions = archiveExtensionsFromReaders(p->m_archiveReaders);
    refreshArchiveWrapperExtensions(p->m_readers, archiveExtensions);
    refreshArchiveWrapperExtensions(p->m_defaultReaders, archiveExtensions);
}

std::vector<AudioLoader::LoaderEntry<DecoderCreator>> AudioLoader::decoders() const
{
    const std::shared_lock lock{p->m_mutex};
    return p->m_decoders;
}

std::vector<AudioLoader::LoaderEntry<ReaderCreator>> AudioLoader::readers() const
{
    const std::shared_lock lock{p->m_mutex};
    return p->m_readers;
}

std::vector<AudioLoader::LoaderEntry<ArchiveReaderCreator>> AudioLoader::archiveReaders() const
{
    const std::shared_lock lock{p->m_mutex};
    return p->m_archiveReaders;
}

void AudioLoader::setDecoderEnabled(const QString& name, bool enabled)
{
    const std::unique_lock lock{p->m_mutex};
    auto decoder = std::ranges::find_if(p->m_decoders, [&name](const auto& entry) { return entry.name == name; });
    if(decoder != p->m_decoders.end()) {
        decoder->enabled = enabled;
    }
}

void AudioLoader::changeDecoderIndex(const QString& name, int index)
{
    const std::unique_lock lock{p->m_mutex};
    auto decoder = std::ranges::find_if(p->m_decoders, [&name](const auto& entry) { return entry.name == name; });
    if(decoder != p->m_decoders.end()) {
        const auto from = static_cast<int>(std::distance(p->m_decoders.begin(), decoder));
        Utils::move(p->m_decoders, from, index);
        renumberLoaderEntries(p->m_decoders);
    }
}

void AudioLoader::setReaderEnabled(const QString& name, bool enabled)
{
    const std::unique_lock lock{p->m_mutex};
    auto reader = std::ranges::find_if(p->m_readers, [&name](const auto& entry) { return entry.name == name; });
    if(reader != p->m_readers.end()) {
        reader->enabled = enabled;
    }
}

void AudioLoader::changeReaderIndex(const QString& name, int index)
{
    const std::unique_lock lock{p->m_mutex};
    auto reader = std::ranges::find_if(p->m_readers, [&name](const auto& entry) { return entry.name == name; });
    if(reader != p->m_readers.end()) {
        const auto from = static_cast<int>(std::distance(p->m_readers.begin(), reader));
        Utils::move(p->m_readers, from, index);
        renumberLoaderEntries(p->m_readers);
    }
}

void AudioLoader::reloadDecoderExtensions(const QString& name)
{
    DecoderCreator creator;
    {
        const std::shared_lock lock{p->m_mutex};
        auto decoder = std::ranges::find_if(p->m_decoders, [&name](const auto& entry) { return entry.name == name; });
        if(decoder != p->m_decoders.end()) {
            creator = decoder->creator;
        }
    }

    if(!creator) {
        return;
    }

    auto instance = creator();
    if(!instance) {
        return;
    }

    const auto extensions = normaliseExtensions(instance->extensions());

    const std::unique_lock lock{p->m_mutex};
    auto decoder = std::ranges::find_if(p->m_decoders, [&name](const auto& entry) { return entry.name == name; });
    if(decoder != p->m_decoders.end()) {
        decoder->extensions = extensions;
    }
}

void AudioLoader::reloadReaderExtensions(const QString& name)
{
    ReaderCreator creator;
    {
        const std::shared_lock lock{p->m_mutex};
        auto reader = std::ranges::find_if(p->m_readers, [&name](const auto& entry) { return entry.name == name; });
        if(reader != p->m_readers.end()) {
            creator = reader->creator;
        }
    }

    if(!creator) {
        return;
    }

    auto instance = creator();
    if(!instance) {
        return;
    }

    const auto extensions = normaliseExtensions(instance->extensions());

    const std::unique_lock lock{p->m_mutex};
    auto reader = std::ranges::find_if(p->m_readers, [&name](const auto& entry) { return entry.name == name; });
    if(reader != p->m_readers.end()) {
        reader->extensions = extensions;
    }
}

void AudioLoader::reset()
{
    FySettings settings;
    settings.remove(QLatin1String{DecoderState});
    settings.remove(QLatin1String{ReaderState});

    const std::unique_lock lock{p->m_mutex};
    p->m_decoders = p->m_defaultDecoders;
    p->m_readers  = p->m_defaultReaders;
}

FileAccessCoordinator* AudioLoader::fileAccessCoordinator() const
{
    return p->m_locks.get();
}
} // namespace Fooyin
