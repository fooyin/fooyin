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

#include "core/constants.h"
#include "internalcoresettings.h"

#include <core/coresettings.h>
#include <core/engine/input/ratingtagpolicy.h>
#include <core/library/librarysource.h>
#include <core/network/remotetrackregistry.h>
#include <core/stringpool.h>
#include <core/track.h>
#include <core/trackmetadatastore.h>
#include <utils/ratingsymbols.h>

#include <utils/crypto.h>
#include <utils/stringutils.h>

#include <QDir>
#include <QFileInfo>
#include <QIODevice>
#include <QRegularExpression>
#include <QUrl>

#include <chrono>
#include <cmath>
#include <limits>
#include <set>
#include <variant>

using namespace Qt::StringLiterals;

constexpr auto MaxStarCount                     = 10;
constexpr auto YearRegex                        = R"lit(\b\d{4}\b)lit";
constexpr auto YearMonthRegex                   = R"lit(\b(\d{4})-(\d{2})\b)lit";
constexpr auto FullDateRegex                    = R"lit(\b(\d{4})-(\d{2})-(\d{2})\b)lit";
constexpr auto ChapterProperty                  = "_CHAPTER"_L1;
constexpr auto ChapterValue                     = "1"_L1;
constexpr auto PreservedExtraPropertiesProperty = "_FY_PRESERVED_EXTRA_PROPERTIES"_L1;

namespace Fooyin {
namespace {
bool isWindowsAbsolutePath(const QString& path)
{
    return (path.size() >= 3 && path.at(0).isLetter() && path.at(1) == u':'
            && (path.at(2) == u'/' || path.at(2) == u'\\'))
        || path.startsWith(uR"(\\)"_s) || path.startsWith("//"_L1);
}

enum class RemoteType : uint8_t
{
    None = 0,
    Stream,
    File,
};

RemoteType remoteType(const QString& path)
{
    if(path.isEmpty() || path.startsWith(u'/') || !path.contains(u':') || isWindowsAbsolutePath(path)
       || Track::isArchivePath(path)) {
        return RemoteType::None;
    }

    const QUrl url{path};
    if(!url.isValid() || url.scheme().isEmpty()) {
        return RemoteType::None;
    }
    if(url.scheme() == "http"_L1 || url.scheme() == "https"_L1) {
        return RemoteType::Stream;
    }

    return RemoteTrackRegistry::instance().isRemoteFile(url) ? RemoteType::File : RemoteType::None;
}

bool isRemoteTrackPath(const QString& path)
{
    return remoteType(path) != RemoteType::None;
}

bool isVirtualTrackPath(const QString& path)
{
    if(path.isEmpty() || path.startsWith(u'/') || !path.contains(u':') || isWindowsAbsolutePath(path)
       || Track::isArchivePath(path) || isRemoteTrackPath(path)) {
        return false;
    }

    const QUrl url{path, QUrl::StrictMode};
    return url.isValid() && !url.scheme().isEmpty() && url.scheme().compare(u"file"_s, Qt::CaseInsensitive) != 0;
}

QString virtualUrlName(const QString& path)
{
    const QUrl url{path, QUrl::StrictMode};
    if(const QString name = QFileInfo{url.path()}.fileName(); !name.isEmpty()) {
        return name;
    }

    const qsizetype separator = path.indexOf("://"_L1);
    if(separator < 0) {
        return {};
    }

    const QStringView authority = QStringView{path}.sliced(separator + 3);
    const qsizetype slash       = authority.indexOf(u'/');
    return (slash < 0 ? authority : authority.first(slash)).toString();
}

QString virtualUrlPath(const QString& path)
{
    const qsizetype separator = path.indexOf("://"_L1);
    if(separator < 0) {
        return {};
    }

    const qsizetype prefixEnd = separator + 3;
    const qsizetype lastSlash = path.lastIndexOf(u'/');
    return lastSlash < prefixEnd ? path.first(prefixEnd) : path.first(lastSlash);
}

QString prettyVirtualUrl(const QString& path)
{
    const qsizetype separator = path.indexOf(":///"_L1);
    if(separator < 0) {
        return path;
    }
    return path.first(separator + 3) + path.sliced(separator + 4);
}

QString remoteTrackFilename(const QString& path)
{
    const QUrl url{path};
    const QFileInfo info{url.path()};
    const QString filename = info.completeBaseName();
    return !filename.isEmpty() ? filename : url.host();
}

QString remoteTrackDirectory(const QString& path)
{
    return QUrl{path}.host();
}

QString remoteTrackExtension(const QString& path)
{
    return QFileInfo{QUrl{path}.path()}.suffix().toLower();
}

QString validNum(auto num)
{
    if(num > 0) {
        return QString::number(num);
    }
    return {};
};

QString ratingStarsAsText(int rating)
{
    if(rating <= 0) {
        return {};
    }

    const int clampedRating = std::clamp(rating, 0, MaxStarCount);
    const int fullStars     = clampedRating / 2;
    const bool halfStar     = (clampedRating % 2) != 0;

    QString text;
    text.reserve(5);

    text.append(defaultRatingFullStarSymbol().repeated(fullStars));
    if(halfStar) {
        text.append(defaultRatingHalfStarSymbol());
    }

    return text;
}

QString rawRatingTagProperty(const QString& tag)
{
    return QString::fromLatin1(Constants::RawRatingTagPrefix) + tag.toUpper();
}

using MetaMap     = std::unordered_map<QString, std::function<QString(const Track& track)>>;
using MetaListMap = std::unordered_map<QString, std::function<QStringList(const Track& track)>>;

const MetaListMap& metaListMap()
{
    using namespace Constants::MetaData;
    // clang-format off
    static const MetaListMap metaListMap{
        {QString::fromLatin1(Artist),      [](const Track& track) { return track.artists(); }},
        {QString::fromLatin1(AlbumArtist), [](const Track& track) { return track.albumArtists(); }},
        {QString::fromLatin1(Genre),       [](const Track& track) { return track.genres(); }},
        {QString::fromLatin1(Composer),    [](const Track& track) { return track.composers(); }},
        {QString::fromLatin1(Performer),   [](const Track& track) { return track.performers(); }},
    };
    // clang-format on
    return metaListMap;
}

const MetaMap& metaMap()
{
    using namespace Constants::MetaData;
    // clang-format off
    static const MetaMap metaMap{
        {QString::fromLatin1(Title),            [](const Track& track) { return track.title(); }},
        {QString::fromLatin1(Artist),           [](const Track& track) { return track.artist(); }},
        {QString::fromLatin1(Album),            [](const Track& track) { return track.album(); }},
        {QString::fromLatin1(AlbumArtist),      [](const Track& track) { return track.albumArtist(); }},
        {QString::fromLatin1(TrackNumber),      [](const Track& track) { return track.trackNumber(); }},
        {QString::fromLatin1(TrackTotal),       [](const Track& track) { return track.trackTotal(); }},
        {QString::fromLatin1(Disc),             [](const Track& track) { return track.discNumber(); }},
        {QString::fromLatin1(DiscTotal),        [](const Track& track) { return track.discTotal(); }},
        {QString::fromLatin1(Genre),            [](const Track& track) { return track.genre(); }},
        {QString::fromLatin1(Composer),         [](const Track& track) { return track.composer(); }},
        {QString::fromLatin1(Performer),        [](const Track& track) { return track.performer(); }},
        {QString::fromLatin1(Comment),          [](const Track& track) { return track.comment(); }},
        {QString::fromLatin1(Date),             [](const Track& track) { return track.date(); }},
        {QString::fromLatin1(Year),             [](const Track& track) { return validNum(track.year()); }},
        {QString::fromLatin1(Loved),            [](const Track& track) { return QString::number(track.isLoved()); }},
        {QString::fromLatin1(LoveEditor),       [](const Track& track) { return QString::number(track.isLoved()); }},
        {QString::fromLatin1(Rating),           [](const Track& track) {
            return managedRatingsEnabled() ? validNum(track.rating() * 5.0F) : track.rawRatingTag(u"RATING"_s);
        }},
        {QString::fromLatin1(RatingNormalized), [](const Track& track) { return validNum(track.rating()); }},
        {QString::fromLatin1(Stars),            [](const Track& track) { return validNum(track.rating() * 5.0F); }},
        {QString::fromLatin1(RatingEditor),     [](const Track& track) {
            return managedRatingsEnabled() ? validNum(track.rating()) : track.rawRatingTag(u"RATING"_s);
        }}
    };
    // clang-format on
    return metaMap;
}

std::optional<int> opusHeaderGainQ78Value(const Track& track)
{
    const auto& props         = track.extraProperties();
    const QString* opusHeader = props.find(QString::fromLatin1(Constants::OpusHeaderGainQ78));
    if(!opusHeader) {
        return {};
    }

    bool ok{false};
    const int gain = opusHeader->toInt(&ok);
    return ok ? std::optional{gain} : std::nullopt;
}

float opusHeaderGainDbValue(const Track& track)
{
    if(const auto gainQ78 = opusHeaderGainQ78Value(track); gainQ78.has_value()) {
        return static_cast<float>(*gainQ78) / 256.0F;
    }
    return 0.0F;
}

float q78ToDb(int gainQ78)
{
    return static_cast<float>(gainQ78) / 256.0F;
}

std::optional<int16_t> replayGainToOpusR128Q78(float gainDb)
{
    const auto gainQ78 = std::lround((static_cast<double>(gainDb) - 5.0) * 256.0);
    if(gainQ78 < std::numeric_limits<int16_t>::min() || gainQ78 > std::numeric_limits<int16_t>::max()) {
        return {};
    }

    return static_cast<int16_t>(gainQ78);
}

std::optional<int16_t> adjustCommentGain(std::optional<int16_t> currentGain, int commentDeltaQ78)
{
    if(!currentGain.has_value()) {
        return {};
    }

    const auto adjustedGain = static_cast<long long>(*currentGain) - commentDeltaQ78;
    if(adjustedGain < std::numeric_limits<int16_t>::min() || adjustedGain > std::numeric_limits<int16_t>::max()) {
        return {};
    }

    return static_cast<int16_t>(adjustedGain);
}

struct OpusGainState
{
    int16_t headerGain{0};
    std::optional<int16_t> trackGain;
    std::optional<int16_t> albumGain;
};

float opusHeaderLinearGain(const Track& track)
{
    return std::pow(10.0F, opusHeaderGainDbValue(track) / 20.0F);
}

std::set<QString> preservedExtraPropertyNames(const Track::ExtraProperties& props)
{
    const QString* encodedNames = props.find(PreservedExtraPropertiesProperty);
    if(!encodedNames) {
        return {};
    }

    const QByteArray bytes = QByteArray::fromBase64(encodedNames->toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    QDataStream stream{bytes};
    stream.setVersion(QDataStream::Qt_6_0);

    std::set<QString> names;
    DataStream::readContainer(stream, names);
    if(stream.status() != QDataStream::Ok || !stream.atEnd()) {
        return {};
    }

    std::erase_if(names, [&props](const QString& name) {
        return name == PreservedExtraPropertiesProperty || !props.contains(name);
    });
    return names;
}

void storePreservedExtraPropertyNames(Track::ExtraProperties& props, const std::set<QString>& names)
{
    if(names.empty()) {
        props.erase(PreservedExtraPropertiesProperty);
        return;
    }

    QByteArray bytes;
    QDataStream stream{&bytes, QIODevice::WriteOnly};
    stream.setVersion(QDataStream::Qt_6_0);
    DataStream::writeContainer(stream, names);

    props.insertOrAssign(QString::fromLatin1(PreservedExtraPropertiesProperty), QString::fromLatin1(bytes.toBase64()));
}

void normaliseExtraTrackProperties(Track::ExtraProperties& props)
{
    if(const QString* opusHeader = props.find(QString::fromLatin1(Constants::OpusHeaderGainQ78))) {
        bool ok{false};
        if(const int gain = opusHeader->toInt(&ok); ok && gain == 0) {
            props.erase(QString::fromLatin1(Constants::OpusHeaderGainQ78));
        }
    }

    if(const QString* chapter = props.find(ChapterProperty)) {
        if(*chapter != ChapterValue) {
            props.erase(ChapterProperty);
        }
    }

    if(props.contains(PreservedExtraPropertiesProperty)) {
        storePreservedExtraPropertyNames(props, preservedExtraPropertyNames(props));
    }
}

template <typename Value, typename KeyFn>
bool readFlatStringMap(QDataStream& stream, FlatStringMap<Value>& out, KeyFn&& mapKey)
{
    static constexpr quint32 NullCode = 0xffffffffU;

    out.clear();

    quint32 size{0};
    stream >> size;
    if(stream.status() != QDataStream::Ok || size == NullCode) {
        stream.setStatus(QDataStream::ReadCorruptData);
        return false;
    }

    out.reserve(size);

    for(quint32 i{0}; i < size; ++i) {
        QString key;
        Value value;

        stream >> key >> value;
        if(stream.status() != QDataStream::Ok) {
            out.clear();
            return false;
        }

        out.insertOrAssign(mapKey(std::move(key)), std::move(value));
    }

    return true;
}

struct ExtraTagCompressionSettings
{
    qint64 minBytes;
    int level;
    std::set<QString> alwaysCompress;
    std::set<QString> neverCompress;
};

const ExtraTagCompressionSettings& extraTagCompressionSettings()
{
    static const auto compressionSettings = [] {
        using namespace Settings::Core::Internal;

        const FySettings settings;
        const auto fields = [&settings](const char* key) {
            std::set<QString> result;
            for(const auto& field : settings.value(key).toStringList()) {
                const QString normalised = field.trimmed().toUpper();
                if(!normalised.isEmpty()) {
                    result.insert(normalised);
                }
            }
            return result;
        };

        return ExtraTagCompressionSettings{
            .minBytes = settings.value(ExtraTagCompressionMinSize, DefaultExtraTagCompressionMinSize).toLongLong(),
            .level
            = std::clamp(settings.value(ExtraTagCompressionLevel, DefaultExtraTagCompressionLevel).toInt(), 1, 9),
            .alwaysCompress = fields(ExtraTagCompressionAlways),
            .neverCompress  = fields(ExtraTagCompressionNever),
        };
    }();

    return compressionSettings;
}

class ExtraTagValue
{
public:
    ExtraTagValue() = default;
    ExtraTagValue(const QString& tag, QStringList values)
        : m_data{std::move(values)}
    {
        const auto& settings = extraTagCompressionSettings();
        if(settings.minBytes <= 0 || settings.neverCompress.contains(tag)) {
            return;
        }

        const auto& strings = std::get<QStringList>(m_data);
        qint64 bytes{0};
        for(const auto& string : strings) {
            bytes += static_cast<qint64>(string.size()) * static_cast<qint64>(sizeof(QChar));
        }
        if(bytes < settings.minBytes && !settings.alwaysCompress.contains(tag)
           && !settings.alwaysCompress.contains(u"*"_s)) {
            return;
        }

        QByteArray serialised;
        QDataStream stream{&serialised, QIODevice::WriteOnly};
        stream.setVersion(QDataStream::Qt_6_0);
        stream << strings;

        QByteArray compressed = qCompress(serialised, settings.level);
        if(!compressed.isEmpty() && compressed.size() < serialised.size()) {
            compressed.squeeze();
            m_data = std::move(compressed);
        }
    }

    [[nodiscard]] QStringList values() const
    {
        if(const auto* strings = std::get_if<QStringList>(&m_data)) {
            return *strings;
        }

        // Decode locally so const metadata reads remain safe across shared Track instances
        const QByteArray serialised = qUncompress(std::get<QByteArray>(m_data));
        QDataStream stream{serialised};
        stream.setVersion(QDataStream::Qt_6_0);
        QStringList strings;
        stream >> strings;
        return strings;
    }

    bool operator==(const ExtraTagValue& other) const
    {
        return m_data == other.m_data || values() == other.values();
    }

private:
    std::variant<QStringList, QByteArray> m_data;
};

using StoredExtraTags = FlatStringMap<ExtraTagValue>;
} // namespace

class TrackPrivate : public QSharedData
{
public:
    void splitArchiveUrl();
    [[nodiscard]] QString directory() const;
    [[nodiscard]] QString filename() const;
    [[nodiscard]] QString extension() const;

    bool readExtraTagsToVector(QDataStream& stream, Track::ExtraTags& out) const;
    static bool readPropsToVector(QDataStream& stream, Track::ExtraProperties& out);
    [[nodiscard]] StringPool& stringPool() const;

    int libraryId{-1};

    std::shared_ptr<TrackMetadataStore> metadataStore;
    QString hash;
    QString statisticsKey;
    QString filepath;
    QString title;
    QString comment;

    StoredExtraTags extraTags;
    QStringList removedTags;
    Track::ExtraProperties extraProps;

    QString cuePath;
    QString archivePath;
    QString filepathWithinArchive;

    uint64_t statisticsRevision{0};
    int64_t dateSinceEpoch{0};
    int64_t yearSinceEpoch{0};
    uint64_t offset{0};
    uint64_t duration{0};
    uint64_t filesize{0};
    uint64_t sampleFrames{0};
    uint64_t createdTime{0};
    uint64_t addedTime{0};
    uint64_t modifiedTime{0};
    uint64_t firstPlayed{0};
    uint64_t lastPlayed{0};

    StringPool::StringListRef artists;
    StringPool::StringListRef albumArtists;
    StringPool::StringListRef genres;
    StringPool::StringListRef composers;
    StringPool::StringListRef performers;
    StringPool::StringListRef tagTypes;
    StringPool::StringId codec{StringPool::EmptyStringId};
    StringPool::StringId album{StringPool::EmptyStringId};
    StringPool::StringId encoding{StringPool::EmptyStringId};
    StringPool::StringId trackNumber{StringPool::EmptyStringId};
    StringPool::StringId trackTotal{StringPool::EmptyStringId};
    StringPool::StringId discNumber{StringPool::EmptyStringId};
    StringPool::StringId discTotal{StringPool::EmptyStringId};
    StringPool::StringId date{StringPool::EmptyStringId};
    StringPool::StringId codecProfile{StringPool::EmptyStringId};
    StringPool::StringId tool{StringPool::EmptyStringId};

    int id{-1};
    int year{-1};
    int subsong{0};
    int bitrate{0};
    int sampleRate{0};
    int channels{2};
    int bitDepth{-1};
    int playcount{0};
    float rating{-1};

    float rgTrackGain{Constants::InvalidGain};
    float rgAlbumGain{Constants::InvalidGain};
    float rgTrackPeak{Constants::InvalidPeak};
    float rgAlbumPeak{Constants::InvalidPeak};

    bool enabled{true};
    bool loved{false};
    bool metadataWasRead{false};
    bool metadataWasModified{false};
    bool isInArchive{false};
};

void TrackPrivate::splitArchiveUrl()
{
    QString path = filepath.mid(filepath.indexOf("://"_L1) + 3);
    path         = path.mid(path.indexOf(u'|') + 1);

    const auto lengthEndIndex   = path.indexOf(u'|');
    const int archivePathLength = path.left(lengthEndIndex).toInt();
    path                        = path.mid(lengthEndIndex + 1);

    const QString filePrefix = u"file://"_s;
    path                     = path.sliced(filePrefix.length());

    archivePath           = path.left(archivePathLength);
    filepathWithinArchive = path.mid(archivePathLength + 1);
}

QString TrackPrivate::directory() const
{
    if(isRemoteTrackPath(filepath)) {
        return remoteTrackDirectory(filepath);
    }
    if(isVirtualTrackPath(filepath)) {
        const QString parent = virtualUrlPath(filepath);
        const QString name   = virtualUrlName(parent);
        return !name.isEmpty() ? name : parent;
    }

    const QFileInfo info{isInArchive ? filepathWithinArchive : filepath};
    QString dir = info.dir().dirName();
    if(isInArchive && dir == "."_L1) {
        dir = QFileInfo{archivePath}.fileName();
    }
    return dir;
}

QString TrackPrivate::filename() const
{
    if(isRemoteTrackPath(filepath)) {
        return remoteTrackFilename(filepath);
    }
    if(isVirtualTrackPath(filepath)) {
        return virtualUrlName(filepath);
    }

    return QFileInfo{isInArchive ? filepathWithinArchive : filepath}.completeBaseName();
}

QString TrackPrivate::extension() const
{
    if(isRemoteTrackPath(filepath)) {
        return remoteTrackExtension(filepath);
    }
    if(isVirtualTrackPath(filepath)) {
        return QUrl{filepath, QUrl::StrictMode}.scheme().toLower();
    }

    return QFileInfo{isInArchive ? filepathWithinArchive : filepath}.suffix().toLower();
}

bool TrackPrivate::readExtraTagsToVector(QDataStream& stream, Track::ExtraTags& out) const
{
    out.clear();

    return readFlatStringMap(stream, out, [this](const QString& key) {
        return stringPool().intern(StringPool::Domain::ExtraTagKey, key.toUpper());
    });
}

bool TrackPrivate::readPropsToVector(QDataStream& stream, Track::ExtraProperties& out)
{
    out.clear();

    return readFlatStringMap(stream, out, [](const QString& key) { return key; });
}

StringPool& TrackPrivate::stringPool() const
{
    return metadataStore->stringPool();
}

QString internString(const TrackPrivate& track, StringPool::Domain domain, const QString& value)
{
    return track.stringPool().intern(domain, value);
}

StringPool::StringId internStringId(const TrackPrivate& track, StringPool::Domain domain, const QString& value)
{
    return track.stringPool().internId(domain, value);
}

StringPool::StringListRef internStrings(const TrackPrivate& track, StringPool::Domain domain, const QStringList& values)
{
    return track.stringPool().internList(domain, values);
}

QString resolveString(const TrackPrivate& track, StringPool::Domain domain, StringPool::StringId id)
{
    return track.stringPool().resolve(domain, id);
}

QStringList resolveStrings(const TrackPrivate& track, StringPool::Domain domain, StringPool::StringListRef ref)
{
    return track.stringPool().resolveList(domain, ref);
}

QString joinStrings(const TrackPrivate& track, StringPool::Domain domain, StringPool::StringListRef ref,
                    const QString& separator)
{
    return track.stringPool().joined(domain, ref, separator);
}

QString stringAt(const TrackPrivate& track, StringPool::Domain domain, StringPool::StringListRef ref, qsizetype index)
{
    return track.stringPool().valueAt(domain, ref, index);
}

bool containsString(const TrackPrivate& track, StringPool::Domain domain, StringPool::StringListRef ref,
                    const QString& value)
{
    return track.stringPool().contains(domain, ref, value);
}

QString internExtraTagKey(const TrackPrivate& track, const QString& tag)
{
    return internString(track, StringPool::Domain::ExtraTagKey, tag.toUpper());
}

StoredExtraTags internExtraTags(const TrackPrivate& track, const StoredExtraTags& tags)
{
    StoredExtraTags interned;
    interned.reserve(tags.size());

    for(const auto& [key, value] : tags) {
        interned.insertOrAssign(internExtraTagKey(track, key), value);
    }

    return interned;
}

template <typename Map>
bool sameFlatStringMap(const Map& lhs, const Map& rhs)
{
    return lhs.size() == rhs.size() && std::ranges::equal(lhs, rhs, [](const auto& lhsItem, const auto& rhsItem) {
               return lhsItem.first == rhsItem.first && lhsItem.second == rhsItem.second;
           });
}

Track::Track()
    : Track{std::shared_ptr<TrackMetadataStore>{}}
{ }

Track::Track(std::shared_ptr<TrackMetadataStore> store)
    : p{new TrackPrivate()}
{
    p->metadataStore = store ? std::move(store) : std::make_shared<TrackMetadataStore>();
}

Track::Track(const QString& filepath)
    : Track{filepath, std::shared_ptr<TrackMetadataStore>{}}
{ }

Track::Track(const QString& filepath, std::shared_ptr<TrackMetadataStore> store)
    : Track{std::move(store)}
{
    setFilePath(filepath);
}

Track::Track(const QString& filepath, int subsong)
    : Track{filepath, subsong, std::shared_ptr<TrackMetadataStore>{}}
{ }

Track::Track(const QString& filepath, int subsong, std::shared_ptr<TrackMetadataStore> store)
    : Track{filepath, std::move(store)}
{
    setSubsong(subsong);
}

Track::~Track()                             = default;
Track::Track(const Track& other)            = default;
Track& Track::operator=(const Track& other) = default;

bool Track::operator==(const Track& other) const
{
    return uniqueFilepath() == other.uniqueFilepath() && duration() == other.duration() && hash() == other.hash();
}

bool Track::operator!=(const Track& other) const
{
    return !(*this == other);
}

bool Track::operator<(const Track& other) const
{
    return uniqueFilepath() < other.uniqueFilepath();
}

bool Track::sameIdentityAs(const Track& other) const
{
    if(!isValid() || !other.isValid()) {
        return false;
    }

    if(id() >= 0 && other.id() >= 0) {
        return id() == other.id();
    }

    return uniqueFilepath() == other.uniqueFilepath() && subsong() == other.subsong() && offset() == other.offset()
        && duration() == other.duration();
}

bool Track::sameDataAs(const Track& other) const
{
    if(p.constData() == other.p.constData()) {
        return true;
    }

    const bool sharedStore = p->metadataStore == other.p->metadataStore;
    const auto sameString  = [&](StringPool::Domain domain, StringPool::StringId lhs, StringPool::StringId rhs) {
        return sharedStore ? lhs == rhs : resolveString(*p, domain, lhs) == resolveString(*other.p, domain, rhs);
    };
    const auto sameList = [&](StringPool::Domain domain, StringPool::StringListRef lhs, StringPool::StringListRef rhs) {
        return sharedStore ? lhs.offset == rhs.offset && lhs.size == rhs.size
                           : resolveStrings(*p, domain, lhs) == resolveStrings(*other.p, domain, rhs);
    };

    return p->libraryId == other.p->libraryId && p->enabled == other.p->enabled && p->id == other.p->id
        && p->hash == other.p->hash && sameString(StringPool::Domain::Codec, p->codec, other.p->codec)
        && p->filepath == other.p->filepath && p->title == other.p->title
        && sameList(StringPool::Domain::Artist, p->artists, other.p->artists)
        && sameString(StringPool::Domain::Album, p->album, other.p->album)
        && sameList(StringPool::Domain::AlbumArtist, p->albumArtists, other.p->albumArtists)
        && sameString(StringPool::Domain::TrackNumber, p->trackNumber, other.p->trackNumber)
        && sameString(StringPool::Domain::TrackNumber, p->trackTotal, other.p->trackTotal)
        && sameString(StringPool::Domain::TrackNumber, p->discNumber, other.p->discNumber)
        && sameString(StringPool::Domain::TrackNumber, p->discTotal, other.p->discTotal)
        && sameList(StringPool::Domain::Genre, p->genres, other.p->genres)
        && sameList(StringPool::Domain::Composer, p->composers, other.p->composers)
        && sameList(StringPool::Domain::Performer, p->performers, other.p->performers) && p->comment == other.p->comment
        && sameString(StringPool::Domain::Date, p->date, other.p->date) && p->year == other.p->year
        && p->dateSinceEpoch == other.p->dateSinceEpoch && p->yearSinceEpoch == other.p->yearSinceEpoch
        && sameFlatStringMap(p->extraTags, other.p->extraTags) && p->removedTags == other.p->removedTags
        && sameFlatStringMap(p->extraProps, other.p->extraProps) && p->cuePath == other.p->cuePath
        && p->subsong == other.p->subsong && p->offset == other.p->offset && p->duration == other.p->duration
        && p->filesize == other.p->filesize && p->bitrate == other.p->bitrate && p->sampleRate == other.p->sampleRate
        && p->sampleFrames == other.p->sampleFrames && p->channels == other.p->channels
        && p->bitDepth == other.p->bitDepth
        && sameString(StringPool::Domain::CodecProfile, p->codecProfile, other.p->codecProfile)
        && sameString(StringPool::Domain::Tool, p->tool, other.p->tool)
        && sameList(StringPool::Domain::TagType, p->tagTypes, other.p->tagTypes)
        && sameString(StringPool::Domain::Encoding, p->encoding, other.p->encoding)
        && p->statisticsKey == other.p->statisticsKey && p->statisticsRevision == other.p->statisticsRevision
        && p->loved == other.p->loved && p->rating == other.p->rating && p->playcount == other.p->playcount
        && p->createdTime == other.p->createdTime && p->addedTime == other.p->addedTime
        && p->modifiedTime == other.p->modifiedTime && p->firstPlayed == other.p->firstPlayed
        && p->lastPlayed == other.p->lastPlayed && p->rgTrackGain == other.p->rgTrackGain
        && p->rgAlbumGain == other.p->rgAlbumGain && p->rgTrackPeak == other.p->rgTrackPeak
        && p->rgAlbumPeak == other.p->rgAlbumPeak && p->metadataWasRead == other.p->metadataWasRead
        && p->metadataWasModified == other.p->metadataWasModified && p->isInArchive == other.p->isInArchive
        && p->archivePath == other.p->archivePath && p->filepathWithinArchive == other.p->filepathWithinArchive;
}

bool Track::sameStatisticsAs(const Track& other) const
{
    return p->addedTime == other.p->addedTime && p->firstPlayed == other.p->firstPlayed
        && p->lastPlayed == other.p->lastPlayed && p->playcount == other.p->playcount && p->rating == other.p->rating
        && p->loved == other.p->loved;
}

QString Track::generateHash()
{
    QString title = p->title;
    if(title.isEmpty()) {
        title = p->directory() + p->filename();
    }

    p->hash = Utils::generateHash(joinStrings(*p, StringPool::Domain::Artist, p->artists, ","_L1),
                                  resolveString(*p, StringPool::Domain::Album, p->album), discNumber(), trackNumber(),
                                  title, QString::number(p->subsong));
    return p->hash;
}

bool Track::isValid() const
{
    return !p->filepath.isEmpty();
}

bool Track::isEnabled() const
{
    return p->enabled;
}

bool Track::isInLibrary() const
{
    return p->libraryId >= 0;
}

bool Track::isInDatabase() const
{
    return p->id >= 0;
}

bool Track::metadataWasRead() const
{
    return p->metadataWasRead;
}

bool Track::metadataWasModified() const
{
    return p->metadataWasModified;
}

bool Track::exists() const
{
    if(isRemote() || isVirtual()) {
        return true;
    }

    if(isInArchive()) {
        return QFileInfo::exists(archivePath());
    }
    return QFileInfo::exists(filepath());
}

int Track::libraryId() const
{
    return p->libraryId;
}

bool Track::isInArchive() const
{
    return p->isInArchive;
}

bool Track::isRemote() const
{
    return isRemotePath(p->filepath);
}

bool Track::isRemoteFile() const
{
    return remoteType(p->filepath) == RemoteType::File;
}

bool Track::isStream() const
{
    return remoteType(p->filepath) == RemoteType::Stream;
}

bool Track::isVirtual() const
{
    return isVirtualPath(p->filepath);
}

bool Track::isDatabaseOnlyMetadata() const
{
    return (isRemote() || isVirtual()) && !isLibrarySourcePath(p->filepath);
}

bool Track::isMetadataEditable(bool sourceWritable) const
{
    return !isInArchive() && ((isInDatabase() && isDatabaseOnlyMetadata()) || sourceWritable);
}

QString Track::archivePath() const
{
    return p->archivePath;
}

QString Track::pathInArchive() const
{
    return p->filepathWithinArchive;
}

QString Track::relativeArchivePath() const
{
    return QFileInfo{p->filepathWithinArchive}.path();
}

QUrl Track::url() const
{
    return isRemote() ? QUrl{p->filepath} : QUrl{};
}

int Track::id() const
{
    return p->id;
}

QString Track::hash() const
{
    return p->hash;
}

QString Track::albumHash() const
{
    QStringList hash;

    const auto albumArtists = this->albumArtists();
    const auto artists      = this->artists();
    const auto album        = this->album();

    if(const auto releaseDate = date(); !releaseDate.isEmpty()) {
        hash.append(releaseDate);
    }
    if(!albumArtists.isEmpty()) {
        hash.append(albumArtists.join(","_L1));
    }
    if(!artists.isEmpty()) {
        hash.append(artists.join(","_L1));
    }

    if(!album.isEmpty()) {
        hash.append(album);
    }
    else {
        hash.append(p->directory());
    }

    return hash.join("|"_L1);
}

QString Track::statisticsKey() const
{
    return p->statisticsKey.isEmpty() ? p->hash : p->statisticsKey;
}

uint64_t Track::statisticsRevision() const
{
    return p->statisticsRevision;
}

QString Track::filepath() const
{
    return p->filepath;
}

QString Track::uniqueFilepath() const
{
    QString path{p->filepath};

    if(hasCue()) {
        path.append(QString::number(p->offset));
    }
    else if(segmentType() == SegmentType::Chapter) {
        path.append(u"#chapter="_s);
        path.append(QString::number(p->subsong));
        path.append(u':');
        path.append(QString::number(p->offset));
    }

    return path;
}

QString Track::identityKey() const
{
    if(id() >= 0) {
        return u"id:%1"_s.arg(id());
    }

    static constexpr QLatin1StringView separator{Constants::UnitSeparator};
    QString key = u"path:"_s + uniqueFilepath();
    key += separator;
    key += QString::number(subsong());
    key += separator;
    key += QString::number(offset());
    key += separator;
    key += QString::number(duration());
    return key;
}

QString Track::prettyFilepath() const
{
    if(isInArchive()) {
        return archivePath() + "/"_L1 + pathInArchive();
    }
    if(isVirtual()) {
        return prettyVirtualUrl(p->filepath);
    }

    return p->filepath;
}

QString Track::filename() const
{
    if(isLibrarySourcePath(p->filepath)) {
        return QFileInfo{filenameExt()}.completeBaseName();
    }
    return p->filename();
}

QString Track::path() const
{
    if(isLibrarySourcePath(p->filepath)) {
        const QString path = extraProperties().value(QLatin1StringView{Constants::PlaybackSource::Path});
        return path.isEmpty() ? QString{} : QFileInfo{path}.path();
    }
    if(isRemote()) {
        return {};
    }

    if(isVirtual()) {
        return virtualUrlPath(p->filepath);
    }

    if(isInArchive()) {
        return QFileInfo{prettyFilepath()}.dir().path();
    }

    return QFileInfo{p->filepath}.absolutePath();
}

QString Track::directory() const
{
    if(isLibrarySourcePath(p->filepath)) {
        const QString path = extraProperties().value(QLatin1StringView{Constants::PlaybackSource::Path});
        return path.isEmpty() ? QString{} : QFileInfo{path}.dir().dirName();
    }
    return p->directory();
}

QString Track::extension() const
{
    if(isLibrarySourcePath(p->filepath)) {
        const auto suffix = extraProperties().value(QLatin1StringView{Constants::PlaybackSource::Suffix});
        return suffix.isEmpty() ? QFileInfo{filenameExt()}.suffix().toLower() : suffix.toLower();
    }
    return p->extension();
}

QString Track::filenameExt() const
{
    if(isLibrarySourcePath(p->filepath)) {
        const QString path = extraProperties().value(QLatin1StringView{Constants::PlaybackSource::Path});
        return QFileInfo{path}.fileName();
    }
    if(isRemote()) {
        const QUrl remoteUrl{p->filepath};
        const QString filename = QFileInfo{remoteUrl.path()}.fileName();
        return !filename.isEmpty() ? filename : remoteUrl.host();
    }
    if(isVirtual()) {
        return virtualUrlName(p->filepath);
    }

    return QFileInfo{p->filepath}.fileName();
}

QString Track::title() const
{
    return p->title;
}

QString Track::effectiveTitle() const
{
    return !p->title.isEmpty() ? p->title : p->filename();
}

bool Track::hasArtists() const
{
    return !p->artists.isEmpty();
}

qsizetype Track::artistCount() const
{
    return p->artists.size;
}

QString Track::artistAt(qsizetype index) const
{
    return stringAt(*p, StringPool::Domain::Artist, p->artists, index);
}

QStringList Track::artists() const
{
    return resolveStrings(*p, StringPool::Domain::Artist, p->artists);
}

QString Track::artistsJoined(const QString& sep) const
{
    return joinStrings(*p, StringPool::Domain::Artist, p->artists, sep);
}

QStringList Track::uniqueArtists() const
{
    if(!hasAlbumArtists()) {
        return {};
    }

    QStringList uniqueArtists;
    uniqueArtists.reserve(artistCount());

    for(qsizetype index{0}; index < artistCount(); ++index) {
        const QString artist = artistAt(index);
        if(!containsString(*p, StringPool::Domain::AlbumArtist, p->albumArtists, artist)) {
            uniqueArtists.emplace_back(artist);
        }
    }
    return uniqueArtists;
}

QString Track::artist() const
{
    return artistsJoined(QLatin1String{Constants::UnitSeparator});
}

QString Track::primaryArtist() const
{
    if(hasArtists()) {
        return artist();
    }
    if(hasAlbumArtists()) {
        return albumArtist();
    }
    if(!composer().isEmpty()) {
        return composer();
    }
    return performer();
}

QString Track::uniqueArtist() const
{
    const auto uniqArtists = uniqueArtists();
    return uniqArtists.isEmpty() ? QString{} : uniqArtists.join(QLatin1String{Constants::UnitSeparator});
}

QString Track::album() const
{
    return resolveString(*p, StringPool::Domain::Album, p->album);
}

bool Track::hasAlbumArtists() const
{
    return !p->albumArtists.isEmpty();
}

qsizetype Track::albumArtistCount() const
{
    return p->albumArtists.size;
}

QString Track::albumArtistAt(qsizetype index) const
{
    return stringAt(*p, StringPool::Domain::AlbumArtist, p->albumArtists, index);
}

QStringList Track::albumArtists() const
{
    return resolveStrings(*p, StringPool::Domain::AlbumArtist, p->albumArtists);
}

QString Track::albumArtistsJoined(const QString& sep) const
{
    return joinStrings(*p, StringPool::Domain::AlbumArtist, p->albumArtists, sep);
}

QString Track::albumArtist() const
{
    return albumArtistsJoined(QLatin1String{Constants::UnitSeparator});
}

QString Track::effectiveAlbumArtist(bool useVarious) const
{
    if(hasAlbumArtists()) {
        return albumArtist();
    }
    if(useVarious && hasExtraTag(u"COMPILATION"_s)) {
        const auto compilation = extraTag(u"COMPILATION"_s);
        if(!compilation.empty() && compilation.front().toInt() == 1) {
            return u"Various Artists"_s;
        }
    }
    if(hasArtists()) {
        return artist();
    }
    if(!composers().isEmpty()) {
        return composer();
    }
    return performer();
}

QString Track::trackNumber() const
{
    return resolveString(*p, StringPool::Domain::TrackNumber, p->trackNumber);
}

QString Track::trackTotal() const
{
    return resolveString(*p, StringPool::Domain::TrackNumber, p->trackTotal);
}

QString Track::discNumber() const
{
    return resolveString(*p, StringPool::Domain::TrackNumber, p->discNumber);
}

QString Track::discTotal() const
{
    return resolveString(*p, StringPool::Domain::TrackNumber, p->discTotal);
}

bool Track::hasGenres() const
{
    return !p->genres.isEmpty();
}

qsizetype Track::genreCount() const
{
    return p->genres.size;
}

QString Track::genreAt(qsizetype index) const
{
    return stringAt(*p, StringPool::Domain::Genre, p->genres, index);
}

QStringList Track::genres() const
{
    return resolveStrings(*p, StringPool::Domain::Genre, p->genres);
}

QString Track::genresJoined(const QString& sep) const
{
    return joinStrings(*p, StringPool::Domain::Genre, p->genres, sep);
}

QString Track::genre() const
{
    return genresJoined(QLatin1String{Constants::UnitSeparator});
}

QStringList Track::composers() const
{
    return resolveStrings(*p, StringPool::Domain::Composer, p->composers);
}

QString Track::composer() const
{
    return joinStrings(*p, StringPool::Domain::Composer, p->composers, QLatin1String{Constants::UnitSeparator});
}

QStringList Track::performers() const
{
    return resolveStrings(*p, StringPool::Domain::Performer, p->performers);
}

QString Track::performer() const
{
    return joinStrings(*p, StringPool::Domain::Performer, p->performers, QLatin1String{Constants::UnitSeparator});
}

QString Track::comment() const
{
    return p->comment;
}

QString Track::date() const
{
    return resolveString(*p, StringPool::Domain::Date, p->date);
}

int Track::year() const
{
    return p->year;
}

float Track::rating() const
{
    return p->rating;
}

int Track::ratingStars() const
{
    // Round the product to binary32 before flooring, otherwise x87 may retain excess precision
    const float scaledRating = std::fma(p->rating, static_cast<float>(MaxStarCount), 0.0F);
    return static_cast<int>(std::floor(scaledRating));
}

QString Track::ratingStarsText() const
{
    return ratingStarsAsText(ratingStars());
}

bool Track::isLoved() const
{
    return p->loved;
}

void Track::setLoved(bool loved)
{
    p->loved = loved;
}

bool Track::hasRGInfo() const
{
    return hasTrackGain() || hasAlbumGain() || hasTrackPeak() || hasAlbumPeak();
}

bool Track::hasTrackGain() const
{
    return std::isfinite(p->rgTrackGain) && p->rgTrackGain != Constants::InvalidGain;
}

bool Track::hasAlbumGain() const
{
    return std::isfinite(p->rgAlbumGain) && p->rgAlbumGain != Constants::InvalidGain;
}

bool Track::hasTrackPeak() const
{
    return std::isfinite(p->rgTrackPeak) && p->rgTrackPeak != Constants::InvalidPeak;
}

bool Track::hasAlbumPeak() const
{
    return std::isfinite(p->rgAlbumPeak) && p->rgAlbumPeak != Constants::InvalidPeak;
}

float Track::rgTrackGain() const
{
    return p->rgTrackGain;
}

float Track::rgAlbumGain() const
{
    return p->rgAlbumGain;
}

float Track::rgTrackPeak() const
{
    return p->rgTrackPeak;
}

float Track::rgAlbumPeak() const
{
    return p->rgAlbumPeak;
}

std::optional<int16_t> Track::opusHeaderGainQ78() const
{
    if(const auto gainQ78 = opusHeaderGainQ78Value(*this); gainQ78.has_value()
                                                           && *gainQ78 >= std::numeric_limits<int16_t>::min()
                                                           && *gainQ78 <= std::numeric_limits<int16_t>::max()) {
        return static_cast<int16_t>(*gainQ78);
    }

    return {};
}

bool Track::hasOpusHeaderGain() const
{
    if(const auto gainQ78 = opusHeaderGainQ78(); gainQ78.has_value()) {
        return *gainQ78 != 0;
    }

    return false;
}

float Track::opusHeaderGainDb() const
{
    if(const auto gainQ78 = opusHeaderGainQ78(); gainQ78.has_value()) {
        return static_cast<float>(*gainQ78) / 256.0F;
    }

    return 0.0F;
}

bool Track::hasEffectiveTrackGain() const
{
    return hasTrackGain() || hasOpusHeaderGain();
}

bool Track::hasEffectiveAlbumGain() const
{
    return hasAlbumGain() || hasOpusHeaderGain();
}

bool Track::hasEffectiveTrackPeak() const
{
    return hasTrackPeak();
}

bool Track::hasEffectiveAlbumPeak() const
{
    return hasAlbumPeak();
}

float Track::effectiveRGTrackGain() const
{
    if(!hasEffectiveTrackGain()) {
        return Constants::InvalidGain;
    }

    return (hasTrackGain() ? rgTrackGain() : 0.0F) + opusHeaderGainDb();
}

float Track::effectiveRGAlbumGain() const
{
    if(!hasEffectiveAlbumGain()) {
        return Constants::InvalidGain;
    }

    return (hasAlbumGain() ? rgAlbumGain() : 0.0F) + opusHeaderGainDb();
}

float Track::effectiveRGTrackPeak() const
{
    if(!hasTrackPeak()) {
        return Constants::InvalidPeak;
    }

    return rgTrackPeak() / opusHeaderLinearGain(*this);
}

float Track::effectiveRGAlbumPeak() const
{
    if(!hasAlbumPeak()) {
        return Constants::InvalidPeak;
    }

    return rgAlbumPeak() / opusHeaderLinearGain(*this);
}

bool Track::isOpus() const
{
    return extension().compare(u"opus"_s, Qt::CaseInsensitive) == 0
        || codec().compare(u"Opus"_s, Qt::CaseInsensitive) == 0;
}

bool Track::hasCue() const
{
    return !p->cuePath.isEmpty();
}

bool Track::hasEmbeddedCue() const
{
    return cuePath() == "Embedded"_L1;
}

QString Track::cuePath() const
{
    return p->cuePath;
}

Track::SegmentType Track::segmentType() const
{
    if(hasCue()) {
        return SegmentType::Cue;
    }

    if(p->extraProps.contains(ChapterProperty)) {
        return SegmentType::Chapter;
    }

    return SegmentType::None;
}

bool Track::isBoundedSegment() const
{
    return segmentType() != SegmentType::None;
}

bool Track::isSameStreamSegment() const
{
    switch(segmentType()) {
        case SegmentType::Cue:
        case SegmentType::Chapter:
            return true;
        case SegmentType::None:
            return false;
    }

    return false;
}

bool Track::isArchivePath(const QString& path)
{
    return path.startsWith("unpack://"_L1);
}

bool Track::isRemotePath(const QString& path)
{
    return isRemoteTrackPath(path);
}

bool Track::isVirtualPath(const QString& path)
{
    return isVirtualTrackPath(path);
}

bool Track::isMultiValueTag(const QString& tag)
{
    const QString trackTag = tag.toUpper();
    return trackTag == QLatin1String{Constants::MetaData::Artist}
        || trackTag == QLatin1String{Constants::MetaData::AlbumArtist}
        || trackTag == QLatin1String{Constants::MetaData::Genre}
        || trackTag == QLatin1String{Constants::MetaData::Composer}
        || trackTag == QLatin1String{Constants::MetaData::Performer};
}

bool Track::isExtraTag(const QString& tag)
{
    const QString trackTag = tag.toUpper();

    const auto& map = metaMap();
    return !map.contains(trackTag);
}

bool Track::hasExtraTag(const QString& tag) const
{
    return p->extraTags.contains(tag.toUpper());
}

QStringList Track::extraTag(const QString& tag) const
{
    const auto* value = p->extraTags.find(tag.toUpper());
    return value ? value->values() : QStringList{};
}

Track::ExtraTags Track::extraTags() const
{
    ExtraTags tags;
    tags.reserve(p->extraTags.size());
    for(const auto& [key, value] : p->extraTags) {
        tags.insertOrAssign(key, value.values());
    }
    return tags;
}

QStringList Track::removedTags() const
{
    return p->removedTags;
}

QByteArray Track::serialiseExtraTags() const
{
    if(p->extraTags.empty()) {
        return {};
    }

    QByteArray out;
    QDataStream stream(&out, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_0);

    stream << static_cast<quint32>(p->extraTags.size());
    for(const auto& [key, value] : p->extraTags) {
        stream << key << value.values();
    }

    return out;
}

QMap<QString, QString> Track::metadata() const
{
    QMap<QString, QString> map;

    const auto addField = [&map]<typename T>(const QString& title, const T& field) {
        if constexpr(std::is_same_v<T, QString>) {
            if(!field.isEmpty()) {
                map[title] = field;
            }
        }
        if constexpr(std::is_same_v<T, QStringList>) {
            if(!field.isEmpty()) {
                map[title] = field.join("; "_L1);
            }
        }
    };

    using namespace Constants;

    static const QString TitleKey       = QString::fromLatin1(MetaData::Title);
    static const QString ArtistKey      = QString::fromLatin1(MetaData::Artist);
    static const QString AlbumKey       = QString::fromLatin1(MetaData::Album);
    static const QString AlbumArtistKey = QString::fromLatin1(MetaData::AlbumArtist);
    static const QString TrackKey       = QString::fromLatin1(MetaData::TrackNumber);
    static const QString TrackTotalKey  = QString::fromLatin1(MetaData::TrackTotal);
    static const QString DiscKey        = QString::fromLatin1(MetaData::Disc);
    static const QString DiscTotalKey   = QString::fromLatin1(MetaData::DiscTotal);
    static const QString GenreKey       = QString::fromLatin1(MetaData::Genre);
    static const QString ComposerKey    = QString::fromLatin1(MetaData::Composer);
    static const QString PerformerKey   = QString::fromLatin1(MetaData::Performer);
    static const QString CommentKey     = QString::fromLatin1(MetaData::Comment);
    static const QString DateKey        = QString::fromLatin1(MetaData::Date);

    addField(TitleKey, p->title);
    addField(ArtistKey, artists());
    addField(AlbumKey, album());
    addField(AlbumArtistKey, albumArtists());
    addField(TrackKey, trackNumber());
    addField(TrackTotalKey, trackTotal());
    addField(DiscKey, discNumber());
    addField(DiscTotalKey, discTotal());
    addField(GenreKey, genres());
    addField(ComposerKey, composers());
    addField(PerformerKey, performers());
    addField(CommentKey, p->comment);
    addField(DateKey, date());

    return map;
}

bool Track::hasExtraProperty(const QString& prop) const
{
    return p->extraProps.contains(prop);
}

Track::ExtraProperties Track::extraProperties() const
{
    return p->extraProps;
}

Track::ExtraPropertyReloadPolicy Track::extraPropertyReloadPolicy(const QString& prop) const
{
    return preservedExtraPropertyNames(p->extraProps).contains(prop) ? ExtraPropertyReloadPolicy::Preserve
                                                                     : ExtraPropertyReloadPolicy::Replace;
}

QByteArray Track::serialiseExtraProperties() const
{
    if(p->extraProps.empty()) {
        return {};
    }

    ExtraProperties props{p->extraProps};
    normaliseExtraTrackProperties(props);
    if(props.empty()) {
        return {};
    }

    QByteArray out;
    QDataStream stream(&out, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_0);

    DataStream::writeContainer(stream, props);

    return out;
}

int Track::subsong() const
{
    return p->subsong;
}

uint64_t Track::offset() const
{
    return p->offset;
}

uint64_t Track::duration() const
{
    return p->duration;
}

uint64_t Track::fileSize() const
{
    return p->filesize;
}

int Track::bitrate() const
{
    return p->bitrate;
}

int Track::sampleRate() const
{
    return p->sampleRate;
}

uint64_t Track::sampleFrames() const
{
    return p->sampleFrames;
}

int Track::channels() const
{
    return p->channels;
}

int Track::bitDepth() const
{
    return p->bitDepth;
}

QString Track::codec() const
{
    return resolveString(*p, StringPool::Domain::Codec, p->codec);
}

QString Track::codecProfile() const
{
    return resolveString(*p, StringPool::Domain::CodecProfile, p->codecProfile);
}

QString Track::tool() const
{
    return resolveString(*p, StringPool::Domain::Tool, p->tool);
}

QString Track::tagType(const QString& sep) const
{
    return joinStrings(*p, StringPool::Domain::TagType, p->tagTypes,
                       !sep.isEmpty() ? sep : QLatin1String{Constants::UnitSeparator});
}

QStringList Track::tagTypes() const
{
    return resolveStrings(*p, StringPool::Domain::TagType, p->tagTypes);
}

QString Track::encoding() const
{
    return resolveString(*p, StringPool::Domain::Encoding, p->encoding);
}

int Track::playCount() const
{
    return p->playcount;
}

uint64_t Track::createdTime() const
{
    return p->createdTime;
}

uint64_t Track::addedTime() const
{
    return p->addedTime;
}

uint64_t Track::modifiedTime() const
{
    return p->modifiedTime;
}

uint64_t Track::lastModified() const
{
    return p->modifiedTime;
}

uint64_t Track::firstPlayed() const
{
    return p->firstPlayed;
}

uint64_t Track::lastPlayed() const
{
    return p->lastPlayed;
}

bool Track::hasMatch(const QString& term, bool wholeWord) const
{
    const QString foldedTerm = Utils::foldForSearch(term);

    const auto contains = [&foldedTerm, wholeWord](const QString& text) {
        const QString foldedText = Utils::foldForSearch(text);
        return wholeWord ? Utils::containsWord(foldedText, foldedTerm) : foldedText.contains(foldedTerm);
    };

    // clang-format off
    return contains(artist()) ||
           contains(title()) ||
           contains(album()) ||
           contains(albumArtist()) ||
           contains(performer()) ||
           contains(composer()) ||
           contains(genre()) ||
           contains(comment()) ||
           contains(filepath());
    // clang-format on
}

std::shared_ptr<TrackMetadataStore> Track::metadataStore() const
{
    return p->metadataStore;
}

void Track::setLibraryId(int id)
{
    p->libraryId = id;
}

void Track::setMetadataStore(std::shared_ptr<TrackMetadataStore> store)
{
    if(!store) {
        store = std::make_shared<TrackMetadataStore>();
    }
    if(p.constData()->metadataStore == store) {
        return;
    }

    p.detach();

    auto& pool               = store->stringPool();
    const auto migrateString = [&](StringPool::Domain domain, StringPool::StringId& id) {
        id = pool.internId(domain, resolveString(*p, domain, id));
    };
    const auto migrateList = [&](StringPool::Domain domain, StringPool::StringListRef& ref) {
        ref = pool.internList(domain, resolveStrings(*p, domain, ref));
    };

    migrateString(StringPool::Domain::Codec, p->codec);
    migrateList(StringPool::Domain::Artist, p->artists);
    migrateString(StringPool::Domain::Album, p->album);
    migrateList(StringPool::Domain::AlbumArtist, p->albumArtists);
    migrateList(StringPool::Domain::Genre, p->genres);
    migrateList(StringPool::Domain::Composer, p->composers);
    migrateList(StringPool::Domain::Performer, p->performers);
    migrateString(StringPool::Domain::Encoding, p->encoding);
    migrateString(StringPool::Domain::TrackNumber, p->trackNumber);
    migrateString(StringPool::Domain::TrackNumber, p->trackTotal);
    migrateString(StringPool::Domain::TrackNumber, p->discNumber);
    migrateString(StringPool::Domain::TrackNumber, p->discTotal);
    migrateString(StringPool::Domain::Date, p->date);
    migrateString(StringPool::Domain::CodecProfile, p->codecProfile);
    migrateString(StringPool::Domain::Tool, p->tool);
    migrateList(StringPool::Domain::TagType, p->tagTypes);

    p->metadataStore = std::move(store);

    if(!p->extraTags.empty()) {
        p->extraTags = internExtraTags(*p, p->extraTags);
    }
}

void Track::setIsEnabled(bool enabled)
{
    p->enabled = enabled;
}

void Track::setMetadataWasRead(bool wasRead)
{
    p->metadataWasRead = wasRead;
}

void Track::setId(int id)
{
    p->id = id;
}

void Track::setHash(const QString& hash)
{
    p->hash = hash;
}

void Track::setStatisticsKey(const QString& key)
{
    p->statisticsKey = key;
}

void Track::setStatisticsRevision(uint64_t revision)
{
    p->statisticsRevision = revision;
}

void Track::replaceStatistics(const Track& track, Stats stats)
{
    if(stats.testFlag(Stat::Playcount)) {
        p->playcount   = track.playCount();
        p->firstPlayed = track.firstPlayed();
        p->lastPlayed  = track.lastPlayed();
    }
    if(stats.testFlag(Stat::Rating)) {
        p->rating = track.rating();
    }
    if(stats.testFlag(Stat::Loved)) {
        p->loved = track.isLoved();
    }
}

void Track::setFilePath(const QString& path)
{
    if(path.isEmpty()) {
        return;
    }

    p->filepath = path;

    if(Track::isArchivePath(path)) {
        p->isInArchive = true;
        p->splitArchiveUrl();
    }
    else {
        p->isInArchive = false;
        p->archivePath.clear();
        p->filepathWithinArchive.clear();
    }
}

void Track::setTitle(const QString& title)
{
    p->title = title;

    if(!p->hash.isEmpty()) {
        generateHash();
    }
}

void Track::setArtists(const QStringList& artists)
{
    if(artists.size() == 1 && artists.front().isEmpty()) {
        p->artists = {};
    }
    else {
        p->artists = internStrings(*p, StringPool::Domain::Artist, artists);
    }

    if(!p->hash.isEmpty()) {
        generateHash();
    }
}

void Track::setAlbum(const QString& title)
{
    p->album = internStringId(*p, StringPool::Domain::Album, title);

    if(!p->hash.isEmpty()) {
        generateHash();
    }
}

void Track::setAlbumArtists(const QStringList& artists)
{
    if(artists.size() == 1 && artists.front().isEmpty()) {
        p->albumArtists = {};
    }
    else {
        p->albumArtists = internStrings(*p, StringPool::Domain::AlbumArtist, artists);
    }
}

void Track::setTrackNumber(const QString& number)
{
    if(number.contains(u'/')) {
        const auto& parts = number.split(u'/', Qt::SkipEmptyParts);
        if(!parts.empty()) {
            p->trackNumber = internStringId(*p, StringPool::Domain::TrackNumber, parts.at(0));
            if(parts.size() > 1) {
                p->trackTotal = internStringId(*p, StringPool::Domain::TrackNumber, parts.at(1));
            }
        }
    }
    else {
        p->trackNumber = internStringId(*p, StringPool::Domain::TrackNumber, number);
    }

    if(!p->hash.isEmpty()) {
        generateHash();
    }
}

void Track::setTrackTotal(const QString& total)
{
    p->trackTotal = internStringId(*p, StringPool::Domain::TrackNumber, total);
}

void Track::setDiscNumber(const QString& number)
{
    if(number.contains(u'/')) {
        const auto& parts = number.split(u'/', Qt::SkipEmptyParts);
        if(!parts.empty()) {
            p->discNumber = internStringId(*p, StringPool::Domain::TrackNumber, parts.at(0));
            if(parts.size() > 1) {
                p->discTotal = internStringId(*p, StringPool::Domain::TrackNumber, parts.at(1));
            }
        }
    }
    else {
        p->discNumber = internStringId(*p, StringPool::Domain::TrackNumber, number);
    }

    if(!p->hash.isEmpty()) {
        generateHash();
    }
}

void Track::setDiscTotal(const QString& total)
{
    p->discTotal = internStringId(*p, StringPool::Domain::TrackNumber, total);
}

void Track::setGenres(const QStringList& genres)
{
    if(genres.size() == 1 && genres.front().isEmpty()) {
        p->genres = {};
    }
    else {
        p->genres = internStrings(*p, StringPool::Domain::Genre, genres);
    }
}

void Track::setComposers(const QStringList& composers)
{
    if(composers.size() == 1 && composers.front().isEmpty()) {
        p->composers = {};
    }
    else {
        p->composers = internStrings(*p, StringPool::Domain::Composer, composers);
    }
}

void Track::setPerformers(const QStringList& performers)
{
    if(performers.size() == 1 && performers.front().isEmpty()) {
        p->performers = {};
    }
    else {
        p->performers = internStrings(*p, StringPool::Domain::Performer, performers);
    }
}

void Track::setComment(const QString& comment)
{
    p->comment = comment;
}

void Track::setDate(const QString& date)
{
    const auto clearDerivedDateFields = [this] {
        p->year           = -1;
        p->dateSinceEpoch = 0;
        p->yearSinceEpoch = 0;
    };

    p->date = internStringId(*p, StringPool::Domain::Date, date);
    if(date.isEmpty()) {
        clearDerivedDateFields();
        return;
    }

    // TODO: Replace with std::chrono::parse once full compiler support is availble

    static const QRegularExpression fullDateRegex{QLatin1String{FullDateRegex}};
    static const QRegularExpression yearMonthRegex{QLatin1String{YearMonthRegex}};
    static const QRegularExpression yearRegex{QLatin1String{YearRegex}};

    const auto processDate = [this](const std::chrono::year_month_day& ymd) {
        const std::chrono::sys_days days{ymd};
        const auto timePoint = std::chrono::time_point_cast<std::chrono::milliseconds>(days);
        p->dateSinceEpoch    = timePoint.time_since_epoch().count();

        const std::chrono::sys_days startOfYear{ymd.year() / 1 / 1};
        const auto yearTimePoint = std::chrono::time_point_cast<std::chrono::milliseconds>(startOfYear);
        p->yearSinceEpoch        = yearTimePoint.time_since_epoch().count();
        p->year                  = static_cast<int>(ymd.year());
    };

    // First try to match the full date
    QRegularExpressionMatch match = fullDateRegex.match(date);
    if(match.hasMatch()) {
        bool yearOk{false};
        bool monthOk{false};
        bool dayOk{false};
        const int year  = match.captured(1).toInt(&yearOk);
        const int month = match.captured(2).toInt(&monthOk);
        const int day   = match.captured(3).toInt(&dayOk);

        if(yearOk && monthOk && dayOk) {
            const std::chrono::year_month_day ymd{std::chrono::year{year} / month / day};
            processDate(ymd);
            return;
        }
    }

    // Then try to match the year and month
    match = yearMonthRegex.match(date);
    if(match.hasMatch()) {
        bool yearOk{false};
        bool monthOk{false};
        const int year  = match.captured(1).toInt(&yearOk);
        const int month = match.captured(2).toInt(&monthOk);

        if(yearOk && monthOk) {
            const std::chrono::year_month_day ymd{std::chrono::year{year} / month / 1};
            processDate(ymd);
            return;
        }
    }

    // Finally, try to match just the year
    match = yearRegex.match(date);
    if(match.hasMatch()) {
        bool yearOk{false};
        const int year = match.captured(0).toInt(&yearOk);

        if(yearOk) {
            const std::chrono::year_month_day ymd{std::chrono::year{year} / 1 / 1};
            processDate(ymd);
            return;
        }
    }

    clearDerivedDateFields();
}

void Track::setYear(int year)
{
    p->year = year;
}

void Track::setRating(float rating)
{
    if(rating > 0 && rating <= 1.0) {
        p->rating = rating;
    }
    else {
        p->rating = -1;
    }
}

void Track::setRatingStars(int rating)
{
    if(rating == 0) {
        p->rating = -1;
    }
    else {
        p->rating = static_cast<float>(rating) / MaxStarCount;
    }
}

void Track::clearWritableTags()
{
    setTitle({});
    setArtists({});
    setAlbum({});
    setAlbumArtists({});
    setTrackNumber({});
    setTrackTotal({});
    setDiscNumber({});
    setDiscTotal({});
    setGenres({});
    setComposers({});
    setPerformers({});
    setComment({});
    setDate({});
    clearExtraTags();
}

void Track::setRGTrackGain(float gain)
{
    p->rgTrackGain = std::isfinite(gain) ? gain : Constants::InvalidGain;
}

void Track::setRGAlbumGain(float gain)
{
    p->rgAlbumGain = std::isfinite(gain) ? gain : Constants::InvalidGain;
}

void Track::setRGTrackPeak(float peak)
{
    p->rgTrackPeak = std::isfinite(peak) ? peak : Constants::InvalidPeak;
}

void Track::setRGAlbumPeak(float peak)
{
    p->rgAlbumPeak = std::isfinite(peak) ? peak : Constants::InvalidPeak;
}

void Track::setOpusHeaderGainQ78(int16_t gainQ78)
{
    p->extraProps.insertOrAssign(QString::fromLatin1(Constants::OpusHeaderGainQ78), QString::number(gainQ78));
}

void Track::clearOpusHeaderGain()
{
    removeExtraProperty(QString::fromLatin1(Constants::OpusHeaderGainQ78));
}

void Track::clearRGInfo()
{
    p->rgTrackGain = Constants::InvalidGain;
    p->rgAlbumGain = Constants::InvalidGain;
    p->rgTrackPeak = Constants::InvalidPeak;
    p->rgAlbumPeak = Constants::InvalidPeak;
}

QStringList Track::metaValues(const QString& name) const
{
    const QString tag = name.toUpper();

    if(const QString rawRating = rawRatingTag(tag); !rawRating.isEmpty()) {
        return {rawRating};
    }

    const auto& listMap = metaListMap();
    if(listMap.contains(tag)) {
        return listMap.at(tag)(*this);
    }

    const auto& map = metaMap();
    if(map.contains(tag)) {
        const QString value = map.at(tag)(*this);
        return value.isEmpty() ? QStringList{} : QStringList{value};
    }

    return extraTag(tag);
}

QString Track::metaValue(const QString& name) const
{
    const QString tag = name.toUpper();

    if(const QString rawRating = rawRatingTag(tag); !rawRating.isEmpty()) {
        return rawRating;
    }

    const auto& map = metaMap();
    if(map.contains(tag)) {
        return map.at(tag)(*this);
    }

    return extraTag(tag).join(QLatin1String{Constants::UnitSeparator});
}

QString Track::techInfo(const QString& name) const
{
    auto validNum = [](auto num) -> QString {
        if(num > 0) {
            return QString::number(num);
        }
        return {};
    };

    const QString prop = name.toUpper();

    using namespace Constants::MetaData;

    // clang-format off
    static const std::unordered_map<QString, std::function<QString(const Track& track)>> infoMap{
        {QString::fromLatin1(Codec),        [](const Track& track) { return track.codec(); }},
        {QString::fromLatin1(CodecProfile), [](const Track& track) { return track.codecProfile(); }},
        {QString::fromLatin1(Tool),         [](const Track& track) { return track.tool(); }},
        {QString::fromLatin1(Encoding),     [](const Track& track) { return track.encoding(); }},
        {QString::fromLatin1(TagType),      [](const Track& track) { return track.tagType(u"|"_s); }},
        {QString::fromLatin1(SampleRate),   [validNum](const Track& track) { return validNum(track.sampleRate()); }},
        {QString::fromLatin1(Bitrate),      [validNum](const Track& track) { return validNum(track.bitrate()); }},
        {QString::fromLatin1(Channels),     [validNum](const Track& track) { return validNum(track.channels()); }},
        {QString::fromLatin1(BitDepth),     [validNum](const Track& track) { return validNum(track.bitDepth()); }},
        {QString::fromLatin1(Duration),     [validNum](const Track& track) { return validNum(track.duration()); }},
        {QString::fromLatin1(RGTrackGain),  [](const Track& track) { return track.hasEffectiveTrackGain() ? QString::number(track.effectiveRGTrackGain()) : QString{}; }},
        {QString::fromLatin1(RGTrackPeak),  [](const Track& track) { return track.hasEffectiveTrackPeak() ? QString::number(track.effectiveRGTrackPeak()) : QString{}; }},
        {QString::fromLatin1(RGAlbumGain),  [](const Track& track) { return track.hasEffectiveAlbumGain() ? QString::number(track.effectiveRGAlbumGain()) : QString{}; }},
        {QString::fromLatin1(RGAlbumPeak),  [](const Track& track) { return track.hasEffectiveAlbumPeak() ? QString::number(track.effectiveRGAlbumPeak()) : QString{}; }},
        {QString::fromLatin1(OpusHeaderGain), [](const Track& track) { return track.hasOpusHeaderGain() ? QString::number(track.opusHeaderGainDb()) : QString{}; }}
    };
    // clang-format on

    if(infoMap.contains(prop)) {
        return infoMap.at(prop)(*this);
    }

    return extraTag(prop).join(QLatin1String{Constants::UnitSeparator});
}

std::optional<int64_t> Track::dateValue(const QString& name) const
{
    const QString prop = name.toUpper();

    using namespace Constants::MetaData;

    // clang-format off
    static const std::unordered_map<QString, std::function<std::optional<int64_t>(const Track& track)>> dateMap{
        {QString::fromLatin1(Date),         [](const Track& track) { return track.p->dateSinceEpoch; }},
        {QString::fromLatin1(Year),         [](const Track& track) { return track.p->yearSinceEpoch; }},
        {QString::fromLatin1(FirstPlayed),  [](const Track& track) { return track.firstPlayed(); }},
        {QString::fromLatin1(LastPlayed),   [](const Track& track) { return track.lastPlayed(); }},
        {QString::fromLatin1(CreatedTime),  [](const Track& track) { return track.createdTime(); }},
        {QString::fromLatin1(AddedTime),    [](const Track& track) { return track.addedTime(); }},
        {QString::fromLatin1(LastModified), [](const Track& track) { return track.lastModified(); }}
    };
    // clang-format on

    if(dateMap.contains(prop)) {
        return dateMap.at(prop)(*this);
    }

    return {};
}

void Track::setCuePath(const QString& path)
{
    p->cuePath = path;
}

void Track::setIsChapter(bool isChapter)
{
    if(isChapter) {
        setExtraProperty(ChapterProperty, ChapterValue);
    }
    else {
        removeExtraProperty(ChapterProperty);
    }
}

QString Track::rawRatingTag(const QString& tag) const
{
    const QString* value = p->extraProps.find(rawRatingTagProperty(tag));
    return value ? *value : QString{};
}

void Track::setRawRatingTag(const QString& tag, const QString& value)
{
    const QString property = rawRatingTagProperty(tag);
    if(tag == "RATING"_L1 && !managedRatingsEnabled()) {
        p->removedTags.removeAll(tag);
        if(value.isEmpty()) {
            p->removedTags.append(tag);
        }
    }
    if(value.isEmpty()) {
        p->extraProps.erase(property);
        return;
    }
    p->extraProps.insertOrAssign(property, value);
}

void Track::removeRawRatingTag(const QString& tag)
{
    p->extraProps.erase(rawRatingTagProperty(tag));
}

void Track::addExtraTag(const QString& tag, const QString& value)
{
    if(tag.isEmpty() || value.isEmpty()) {
        return;
    }

    addExtraTag(tag, QStringList{value});
}

void Track::addExtraTag(const QString& tag, const QStringList& value)
{
    if(tag.isEmpty() || value.isEmpty()) {
        return;
    }

    const QString extraTag = internExtraTagKey(*p, tag);
    auto values            = this->extraTag(extraTag);
    values.append(value);
    p->extraTags.insertOrAssign(extraTag, ExtraTagValue{extraTag, std::move(values)});
}

void Track::removeExtraTag(const QString& tag)
{
    const QString extraTag = tag.toUpper();
    if(p->extraTags.erase(extraTag)) {
        p->removedTags.append(internExtraTagKey(*p, extraTag));
    }
}

void Track::replaceExtraTag(const QString& tag, const QString& value)
{
    const QString extraTag = internExtraTagKey(*p, tag);
    if(value.isEmpty()) {
        removeExtraTag(extraTag);
        return;
    }

    p->extraTags.insertOrAssign(extraTag, ExtraTagValue{extraTag, QStringList{value}});
}

void Track::replaceExtraTag(const QString& tag, const QStringList& value)
{
    const QString extraTag = internExtraTagKey(*p, tag);
    if(value.isEmpty()) {
        removeExtraTag(extraTag);
        return;
    }

    p->extraTags.insertOrAssign(extraTag, ExtraTagValue{extraTag, value});
}

void Track::clearExtraTags()
{
    p->extraTags.clear();
}

void Track::storeExtraTags(const QByteArray& tags)
{
    p->extraTags.clear();

    if(tags.isEmpty()) {
        return;
    }

    QByteArray in{tags};
    QDataStream stream{&in, QIODevice::ReadOnly};
    stream.setVersion(QDataStream::Qt_6_0);

    ExtraTags loaded;
    if(p->readExtraTagsToVector(stream, loaded)) {
        p->extraTags.reserve(loaded.size());
        for(const auto& [key, value] : loaded) {
            p->extraTags.insertOrAssign(key, ExtraTagValue{key, value});
        }
    }
}

void Track::setExtraProperty(const QString& prop, const QString& value)
{
    if(prop == PreservedExtraPropertiesProperty) {
        return;
    }
    if(value.isEmpty()) {
        removeExtraProperty(prop);
        return;
    }

    p->extraProps.insertOrAssign(prop, value);
}

void Track::setExtraProperty(const QString& prop, const QString& value, ExtraPropertyReloadPolicy policy)
{
    if(prop == PreservedExtraPropertiesProperty) {
        return;
    }
    if(value.isEmpty()) {
        removeExtraProperty(prop);
        return;
    }

    p->extraProps.insertOrAssign(prop, value);
    auto names = preservedExtraPropertyNames(p->extraProps);
    if(policy == ExtraPropertyReloadPolicy::Preserve) {
        names.insert(prop);
    }
    else {
        names.erase(prop);
    }
    storePreservedExtraPropertyNames(p->extraProps, names);
}

void Track::mergePreservedExtraProperties(const Track& existingTrack)
{
    const auto& existingProps = existingTrack.p->extraProps;
    const auto existingNames  = preservedExtraPropertyNames(existingProps);
    if(existingNames.empty()) {
        return;
    }

    auto names = preservedExtraPropertyNames(p->extraProps);
    for(const auto& name : existingNames) {
        p->extraProps.insertOrAssign(name, existingProps.value(name));
        names.insert(name);
    }
    storePreservedExtraPropertyNames(p->extraProps, names);
}

void Track::removeExtraProperty(const QString& prop)
{
    if(prop == PreservedExtraPropertiesProperty) {
        return;
    }

    p->extraProps.erase(prop);
    if(p->extraProps.contains(PreservedExtraPropertiesProperty)) {
        storePreservedExtraPropertyNames(p->extraProps, preservedExtraPropertyNames(p->extraProps));
    }
}

void Track::normaliseExtraProperties()
{
    normaliseExtraTrackProperties(p->extraProps);
}

void Track::clearExtraProperties()
{
    p->extraProps.clear();
}

void Track::storeExtraProperties(const QByteArray& props)
{
    p->extraProps.clear();

    if(props.isEmpty()) {
        return;
    }

    QByteArray in{props};
    QDataStream stream(&in, QIODevice::ReadOnly);
    stream.setVersion(QDataStream::Qt_6_0);

    Track::ExtraProperties loaded;
    if(p->readPropsToVector(stream, loaded)) {
        normaliseExtraTrackProperties(loaded);
        p->extraProps = std::move(loaded);
    }
}

void Track::setSubsong(int index)
{
    if(index >= 0) {
        p->subsong = index;
    }
}

void Track::setOffset(uint64_t offset)
{
    p->offset = offset;
}

void Track::setDuration(uint64_t duration)
{
    p->duration = duration;
}

void Track::setFileSize(uint64_t fileSize)
{
    p->filesize = fileSize;
}

void Track::setBitrate(int rate)
{
    p->bitrate = rate;
}

void Track::setSampleRate(int rate)
{
    p->sampleRate = rate;
}

void Track::setSampleFrames(uint64_t frames)
{
    p->sampleFrames = frames;
}

void Track::setChannels(int channels)
{
    if(channels >= 0) {
        p->channels = channels;
    }
}

void Track::setBitDepth(int depth)
{
    p->bitDepth = depth;
}

void Track::setCodec(const QString& codec)
{
    p->codec = internStringId(*p, StringPool::Domain::Codec, codec);
}

void Track::setCodecProfile(const QString& profile)
{
    p->codecProfile = internStringId(*p, StringPool::Domain::CodecProfile, profile);
}

void Track::setTool(const QString& tool)
{
    p->tool = internStringId(*p, StringPool::Domain::Tool, tool);
}

void Track::setTagTypes(const QStringList& tagTypes)
{
    p->tagTypes = internStrings(*p, StringPool::Domain::TagType, tagTypes);
}

void Track::setEncoding(const QString& encoding)
{
    p->encoding = internStringId(*p, StringPool::Domain::Encoding, encoding);
}

void Track::setPlayCount(int count)
{
    p->playcount = count;
}

void Track::setCreatedTime(uint64_t time)
{
    p->createdTime = time;
}

void Track::setAddedTime(uint64_t time)
{
    p->addedTime = time;
}

void Track::setModifiedTime(uint64_t time)
{
    if(p->modifiedTime > 0 && p->modifiedTime != time) {
        p->metadataWasModified = true;
    }
    p->modifiedTime = time;
}

void Track::setFirstPlayed(uint64_t time)
{
    if(p->firstPlayed == 0 || (time > 0 && time < p->firstPlayed)) {
        p->firstPlayed = time;
    }
}

void Track::setLastPlayed(uint64_t time)
{
    if(time > p->lastPlayed) {
        p->lastPlayed = time;
    }
}

void Track::clearWasModified()
{
    p->metadataWasModified = false;
}

QString Track::findCommonField(const TrackList& tracks)
{
    if(tracks.size() < 2) {
        return {};
    }

    const Track& firstTrack = tracks.front();

    QString primaryArtist{firstTrack.effectiveAlbumArtist()};
    QString primaryAlbum{firstTrack.album()};
    QString primaryGenre{firstTrack.genre()};
    QString primaryDir{firstTrack.directory()};

    const auto hasSameField = [&tracks]<typename Func>(const QString& field, const Func& trackFunc) {
        const QString foldedField = Utils::foldForSearch(field);
        return !field.isEmpty() && std::ranges::all_of(tracks, [&foldedField, &trackFunc](const Track& track) {
            if constexpr(std::is_member_function_pointer_v<Func>) {
                return Utils::foldForSearch((track.*trackFunc)()) == foldedField;
            }
            else {
                return Utils::foldForSearch(trackFunc(track)) == foldedField;
            }
        });
    };

    const bool sameArtist
        = hasSameField(primaryArtist, [](const Track& track) { return track.effectiveAlbumArtist(); });
    const bool sameAlbum = hasSameField(primaryAlbum, &Track::album);

    if(sameArtist) {
        primaryArtist.replace(QLatin1String{Constants::UnitSeparator}, ", "_L1);
    }

    if(sameAlbum) {
        if(sameArtist) {
            return u"%1 - %2"_s.arg(primaryArtist, primaryAlbum);
        }
        return primaryAlbum;
    }

    if(sameArtist) {
        return primaryArtist;
    }

    const bool sameGenre = hasSameField(primaryGenre, &Track::genre);
    if(sameGenre) {
        primaryGenre.replace(QLatin1String{Constants::UnitSeparator}, ", "_L1);
        return primaryGenre;
    }

    const bool sameDir = !primaryDir.isEmpty() && std::ranges::all_of(tracks, [&primaryDir](const Track& track) {
        return track.directory() == primaryDir;
    });
    if(sameDir) {
        return primaryDir;
    }

    return {};
}

TrackIds Track::trackIdsForTracks(const TrackList& tracks)
{
    TrackIds trackIds;
    for(const auto& track : tracks) {
        trackIds.emplace_back(track.id());
    }
    return trackIds;
}

QString Track::discTocForTracks(const TrackList& tracks)
{
    if(tracks.empty() || tracks.size() > 99) {
        return {};
    }

    const QString toc = tracks.front().extraProperties().value(u"_CDDA_DISC_TOC"_s);
    return !toc.isEmpty()
                && std::ranges::all_of(
                    tracks,
                    [&toc](const Track& track) { return track.extraProperties().value(u"_CDDA_DISC_TOC"_s) == toc; })
             ? toc
             : QString{};
}

int Track::averageBitrateForTracks(const TrackList& tracks)
{
    double weightedBitrate{0.0};
    double totalDuration{0.0};

    for(const auto& track : tracks) {
        const int bitrate = track.bitrate();
        if(bitrate <= 0 || track.duration() == 0) {
            continue;
        }

        const auto duration = static_cast<double>(track.duration());
        weightedBitrate += bitrate * duration;
        totalDuration += duration;
    }

    return totalDuration > 0.0 ? static_cast<int>(std::llround(weightedBitrate / totalDuration)) : 0;
}

QStringList Track::supportedMimeTypes()
{
    static const QStringList supportedTypes
        = {u"audio/ogg"_s,       u"audio/x-vorbis+ogg"_s, u"audio/mpeg"_s,
           u"audio/mpeg3"_s,     u"audio/x-mpeg"_s,       u"audio/x-aiff"_s,
           u"audio/x-aifc"_s,    u"audio/vnd.wave"_s,     u"audio/wav"_s,
           u"audio/x-wav"_s,     u"audio/x-musepack"_s,   u"audio/x-ape"_s,
           u"audio/x-wavpack"_s, u"audio/mp4"_s,          u"audio/vnd.audible.aax"_s,
           u"audio/flac"_s,      u"audio/ogg"_s,          u"audio/x-vorbis+ogg"_s,
           u"application/ogg"_s, u"audio/opus"_s,         u"audio/x-opus+ogg"_s,
           u"audio/x-ms-wma"_s,  u"video/x-ms-asf"_s,     u"application/vnd.ms-asf"_s};
    return supportedTypes;
}

Track prepareOpusRGWriteTrack(const Track& track, OpusRGWriteMode mode)
{
    if(!track.isOpus()) {
        return track;
    }

    OpusGainState currentState{
        .headerGain = static_cast<int16_t>(opusHeaderGainQ78Value(track).value_or(0)),
        .trackGain  = track.hasTrackGain() ? replayGainToOpusR128Q78(track.rgTrackGain()) : std::optional<int16_t>{},
        .albumGain  = track.hasAlbumGain() ? replayGainToOpusR128Q78(track.rgAlbumGain()) : std::optional<int16_t>{},
    };

    int headerDeltaQ78{0};
    int commentDeltaQ78{0};

    switch(mode) {
        case OpusRGWriteMode::Track:
            if(!currentState.trackGain.has_value()) {
                return track;
            }

            commentDeltaQ78 = *currentState.trackGain;
            headerDeltaQ78  = commentDeltaQ78;
            break;
        case OpusRGWriteMode::Album:
            if(!currentState.albumGain.has_value()) {
                return track;
            }

            commentDeltaQ78 = *currentState.albumGain;
            headerDeltaQ78  = commentDeltaQ78;
            break;
        case OpusRGWriteMode::LeaveNull:
            headerDeltaQ78  = -currentState.headerGain;
            commentDeltaQ78 = headerDeltaQ78;
            break;
    }

    const auto newHeader = static_cast<long long>(currentState.headerGain) + headerDeltaQ78;
    if(newHeader < std::numeric_limits<int16_t>::min() || newHeader > std::numeric_limits<int16_t>::max()) {
        return track;
    }

    Track updatedTrack{track};
    updatedTrack.setRGTrackGain(Constants::InvalidGain);
    updatedTrack.setRGAlbumGain(Constants::InvalidGain);
    updatedTrack.clearOpusHeaderGain();

    if(const auto newTrackGain = adjustCommentGain(currentState.trackGain, commentDeltaQ78); currentState.trackGain) {
        if(!newTrackGain.has_value()) {
            return track;
        }
        updatedTrack.setRGTrackGain(q78ToDb(*newTrackGain) + 5.0F);
    }

    if(const auto newAlbumGain = adjustCommentGain(currentState.albumGain, commentDeltaQ78); currentState.albumGain) {
        if(!newAlbumGain.has_value()) {
            return track;
        }
        updatedTrack.setRGAlbumGain(q78ToDb(*newAlbumGain) + 5.0F);
    }

    if(newHeader != 0) {
        updatedTrack.setOpusHeaderGainQ78(static_cast<int16_t>(newHeader));
    }

    return updatedTrack;
}

size_t qHash(const Track& track)
{
    return qHash(track.uniqueFilepath());
}

void mergeTrackStats(Track& track, const Track& updatedTrack, Track::Stats stats)
{
    if(stats.testFlag(Track::Stat::Loved)) {
        track.setLoved(updatedTrack.isLoved());
    }
    if(stats.testFlag(Track::Stat::Rating)) {
        track.setRating(updatedTrack.rating());
    }
    if(stats.testFlag(Track::Stat::Playcount)) {
        track.replaceStatistics(updatedTrack, Track::Stat::Playcount);
    }
}
} // namespace Fooyin
