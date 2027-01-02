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

#include "ffmpeginput.h"

#include "ffmpegcodec.h"
#include "ffmpegframe.h"
#include "ffmpegstream.h"
#include "ffmpegutils.h"
#include "input/metadata/id3.h"
#include "input/metadata/mpegproperties.h"
#include "input/tagpolicy.h"
#include "internalcoresettings.h"

#include <core/constants.h>
#include <core/coresettings.h>
#include <core/engine/audiobuffer.h>
#include <core/engine/tagdefs.h>
#include <core/network/remotestreamdevice.h>

#include <taglib/id3v2header.h>

#include <QDebug>
#include <QFile>
#include <QIODevice>
#include <QtEndian>

#include <chrono>
#include <cstring>
#include <deque>
#include <limits>
#include <stop_token>
#include <utility>

#ifdef Q_OS_WINDOWS
#define snprintf _snprintf
#define vsnprintf _vsnprintf
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#endif

using namespace Qt::StringLiterals;

constexpr AVRational TimeBaseAv           = {.num = 1, .den = AV_TIME_BASE};
constexpr AVRational TimeBaseMs           = {.num = 1, .den = 1000};
constexpr auto MaxConsecutiveDecodeErrors = 8;
constexpr auto ApeTagFooterSize           = 32;

using namespace std::chrono_literals;

namespace Fooyin {
namespace {
enum class TagType : uint8_t
{
    Unknown,
    APE,
    ID3v1_1,
    ID3v1_2,
    ID3v2_2,
    ID3v2_3,
    ID3v2_4,
};

bool isRecoverableDecodeError(int error)
{
    return error == AVERROR_INVALIDDATA;
}

QStringList fileExtensions(bool allSupported)
{
    QStringList extensions{u"mp1"_s,  u"mp2"_s, u"mp3"_s,  u"ogg"_s, u"opus"_s, u"oga"_s, u"m4a"_s,  u"m4b"_s,
                           u"wav"_s,  u"wv"_s,  u"flac"_s, u"wma"_s, u"asf"_s,  u"mpc"_s, u"aiff"_s, u"ape"_s,
                           u"webm"_s, u"mp4"_s, u"mka"_s,  u"dsf"_s, u"dff"_s,  u"tak"_s, u"tta"_s};

    if(!allSupported) {
        return extensions;
    }

    const AVInputFormat* format{nullptr};
    void* i{nullptr};

    while((format = av_demuxer_iterate(&i))) {
        if(format->extensions) {
            const QString exts{QString::fromLatin1(format->extensions)};
            const QStringList extList = exts.split(u',', Qt::SkipEmptyParts);
            extensions.append(extList);
        }
    }

    static constexpr std::array extensionBlacklist{
        "ans", "apc",      "aqt",   "aqtitle",  "art",        "asc",      "ass",       "bin",       "bmp_pipe",
        "bmp", "dds_pipe", "diz",   "dpx_pipe", "dss",        "dvbsub",   "exr_pipe",  "exr",       "ffmetadata",
        "gif", "ice",      "ico",   "ilbc",     "image2pipe", "jacosub",  "jpeg_pipe", "jpeg",      "jpg",
        "jxl", "mpl2",     "mpsub", "nfo",      "pjs",        "png_pipe", "png",       "sami",      "smi",
        "srt", "stl",      "sub",   "sub",      "subviewer1", "sup",      "tif",       "tiff_pipe", "tiff",
        "txt", "vt",       "vtt",   "webvtt"};

    for(const auto* ext : extensionBlacklist) {
        extensions.removeAll(QLatin1String{ext});
    }
    extensions.removeDuplicates();

    return extensions;
}

QString getCodec(AVCodecID codec)
{
    switch(codec) {
        case AV_CODEC_ID_AAC:
            return u"AAC"_s;
        case AV_CODEC_ID_ALAC:
            return u"ALAC"_s;
        case AV_CODEC_ID_MP2:
            return u"MP2"_s;
        case AV_CODEC_ID_MP3:
            return u"MP3"_s;
        case AV_CODEC_ID_WAVPACK:
            return u"WavPack"_s;
        case AV_CODEC_ID_FLAC:
            return u"FLAC"_s;
        case AV_CODEC_ID_TAK:
            return u"TAK"_s;
        case AV_CODEC_ID_TTA:
            return u"TTA"_s;
        case AV_CODEC_ID_OPUS:
            return u"Opus"_s;
        case AV_CODEC_ID_VORBIS:
            return u"Vorbis"_s;
        case AV_CODEC_ID_WMAV2:
            return u"WMA"_s;
        case AV_CODEC_ID_DTS:
            return u"DTS"_s;
        default:
            return {};
    }
}

bool isLossless(AVCodecID codec)
{
    switch(codec) {
        case AV_CODEC_ID_ALAC:
        case AV_CODEC_ID_WAVPACK:
        case AV_CODEC_ID_FLAC:
        case AV_CODEC_ID_TAK:
        case AV_CODEC_ID_TTA:
            return true;
        default:
            return false;
    }
}

bool canBeVBR(const Track& track, AVCodecID codec)
{
    if(track.codecProfile().contains("VBR"_L1) || track.codecProfile().contains("ABR"_L1)) {
        return true;
    }

    switch(codec) {
        case AV_CODEC_ID_AAC: // Assume AAC is always VBR
        case AV_CODEC_ID_ALAC:
        case AV_CODEC_ID_FLAC:
        case AV_CODEC_ID_OPUS:
        case AV_CODEC_ID_VORBIS:
        case AV_CODEC_ID_WAVPACK:
            return true;
        default:
            return false;
    }
}

void readTrackTotalPair(const QString& trackNumbers, Track& track)
{
    const qsizetype splitIdx = trackNumbers.indexOf(u'/');
    if(splitIdx >= 0) {
        track.setTrackNumber(trackNumbers.first(splitIdx));
        track.setTrackTotal(trackNumbers.sliced(splitIdx + 1));
    }
    else if(trackNumbers.size() > 0) {
        track.setTrackNumber(trackNumbers);
    }
}

void readDiscTotalPair(const QString& discNumbers, Track& track)
{
    const qsizetype splitIdx = discNumbers.indexOf(u'/');
    if(splitIdx >= 0) {
        track.setDiscNumber(discNumbers.first(splitIdx));
        track.setDiscTotal(discNumbers.sliced(splitIdx + 1));
    }
    else if(discNumbers.size() > 0) {
        track.setDiscNumber(discNumbers);
    }
}

QString convertString(const char* str)
{
    return QString::fromUtf8(str);
};

float parseReplayGain(const QString& gainStr)
{
    QString string = gainStr.trimmed();
    if(string.endsWith("dB"_L1, Qt::CaseInsensitive)) {
        string.chop(2);
        string = string.trimmed();
    }

    bool ok{false};
    const float gain = string.toFloat(&ok);
    return (ok && std::isfinite(gain)) ? gain : Constants::InvalidGain;
}

float parseReplayPeak(const QString& peakStr)
{
    bool ok{false};
    const float peak = peakStr.toFloat(&ok);
    return (ok && std::isfinite(peak)) ? peak : Constants::InvalidPeak;
}

enum class TagScope : uint8_t
{
    Global,
    Track
};

struct ApeTextItem
{
    QString key;
    QStringList values;
};

struct ApeItem
{
    QString key;
    uint32_t flags{0};
    QByteArray value;
};

uint32_t readLe32(const QByteArray& data, qsizetype offset)
{
    return qFromLittleEndian<uint32_t>(data.constData() + offset);
}

bool isApeBinaryItem(uint32_t flags)
{
    const uint32_t itemType = (flags >> 1) & 0x3;
    return itemType == 1 || itemType == 2;
}

QString normaliseTagKey(const QString& key)
{
    QString normalised = key.toUpper();
    normalised.replace(u' ', u'_');
    return normalised;
}

bool isAnyTag(const QString& key, std::initializer_list<QLatin1StringView> tags)
{
    return std::ranges::any_of(tags, [&key](QLatin1StringView tag) { return key == tag; });
}

TagType getTagType(QIODevice* device)
{
    TagType tagType{TagType::Unknown};

    if(!device || !device->isOpen() || device->isSequential()) {
        return tagType;
    }

    //
    // ID3 1.x
    //

    auto apeOffset = device->size();

    if(device->size() >= 128 && device->seek(device->size() - 128)) {
        auto footer = device->read(8);
        if(footer.startsWith("TAG")) {
            if(device->size() >= 256 && device->seek(device->size() - 256)) {
                auto extFooter = device->read(8);
                // We may have both v1 and v2. Don't return here to let v2 take precedence.
                if(extFooter.startsWith("EXT")) {
                    tagType   = TagType::ID3v1_2;
                    apeOffset = device->size() - 256;
                }
                else {
                    tagType   = TagType::ID3v1_1;
                    apeOffset = device->size() - 128;
                }
            }
        }
    }

    //
    // APE
    //

    if(device->size() >= apeOffset && device->seek(apeOffset - 32)) {
        auto footer = device->read(32);
        if(footer.startsWith("APETAGEX")) {
            return TagType::APE;
        }
    }

    //
    // ID3 2.x
    //

    if(device->seek(0)) {
        auto header = device->read(8);
        if(header.startsWith("ID3")) {
            auto major = static_cast<int>(static_cast<unsigned char>(header.at(3)));
            if(major == 2) {
                return TagType::ID3v2_2;
            }
            if(major == 3) {
                return TagType::ID3v2_3;
            }
            if(major == 4) {
                return TagType::ID3v2_4;
            }
        }
    }

    return tagType;
}

bool supportsSlashSeparatedTextFields(TagType tagType)
{
    using enum TagType;
    return tagType == ID3v1_1 || tagType == ID3v1_2 || tagType == ID3v2_2 || tagType == ID3v2_3;
}

std::pair<QString, QString> splitIcyStreamTitle(const QString& streamTitle)
{
    static constexpr std::array separators{" - "_L1, " – "_L1, " — "_L1};

    for(const auto separator : separators) {
        const qsizetype index = streamTitle.indexOf(separator);
        if(index <= 0) {
            continue;
        }

        const QString artist = streamTitle.left(index).trimmed();
        const QString title  = streamTitle.mid(index + separator.size()).trimmed();
        if(!artist.isEmpty() && !title.isEmpty()) {
            return {artist, title};
        }
    }

    return {{}, streamTitle.trimmed()};
}

std::optional<std::vector<ApeItem>> readApeItems(QIODevice* device)
{
    if(!device || !device->isOpen() || device->isSequential()) {
        return {};
    }

    if(device->size() < ApeTagFooterSize) {
        return {};
    }

    auto apeOffset = device->size();

    if(device->size() >= 128 && device->seek(device->size() - 128)) {
        const auto footer = device->read(8);

        if(footer.startsWith("TAG")) {
            apeOffset = device->size() - 128;

            if(device->size() >= 256 && device->seek(device->size() - 256)) {
                const auto extFooter = device->read(8);

                if(extFooter.startsWith("EXT")) {
                    apeOffset = device->size() - 256;
                }
            }
        }
    }

    if(apeOffset < ApeTagFooterSize || !device->seek(apeOffset - ApeTagFooterSize)) {
        return {};
    }

    const QByteArray footer = device->read(ApeTagFooterSize);
    if(footer.size() != ApeTagFooterSize || !footer.startsWith("APETAGEX"_L1)) {
        return {};
    }

    static constexpr uint32_t ApeTagFlagIsHeader = 1 << 29;
    static constexpr uint32_t ApeTagMaxSize      = 1024 * 1024 * 16;
    static constexpr uint32_t ApeTagMaxFields    = 65536;

    const uint32_t tagBytes = readLe32(footer, 12);
    const uint32_t fields   = readLe32(footer, 16);
    const uint32_t flags    = readLe32(footer, 20);
    if((flags & ApeTagFlagIsHeader) != 0 || tagBytes < ApeTagFooterSize || tagBytes > ApeTagMaxSize
       || fields > ApeTagMaxFields || std::cmp_greater(tagBytes, apeOffset)) {
        return {};
    }

    const qint64 itemPos = apeOffset - tagBytes;
    const qint64 itemEnd = apeOffset - ApeTagFooterSize;
    if(itemPos < 0 || itemPos > itemEnd || !device->seek(itemPos)) {
        return {};
    }

    std::vector<ApeItem> items;
    for(uint32_t i{0}; i < fields && device->pos() < itemEnd; ++i) {
        const QByteArray header = device->read(8);
        if(header.size() != 8) {
            return {};
        }

        const uint32_t valueSize = readLe32(header, 0);
        const uint32_t itemFlags = readLe32(header, 4);

        QByteArray key;
        while(device->pos() < itemEnd) {
            char c{'\0'};
            if(device->read(&c, 1) != 1) {
                return {};
            }
            if(c == '\0'_L1) {
                break;
            }
            if(static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7e || key.size() >= 1023) {
                return {};
            }
            key.append(c);
        }

        if(key.isEmpty() || std::cmp_greater(valueSize, itemEnd - device->pos())) {
            return {};
        }

        const QByteArray value = device->read(valueSize);
        if(std::cmp_not_equal(value.size(), valueSize)) {
            return {};
        }

        items.emplace_back(QString::fromLatin1(key), itemFlags, value);
    }

    return items;
}

std::optional<std::vector<ApeTextItem>> readApeTextItems(QIODevice* device)
{
    const auto items = readApeItems(device);
    if(!items) {
        return {};
    }

    std::vector<ApeTextItem> textItems;
    for(const ApeItem& item : *items) {
        if(isApeBinaryItem(item.flags)) {
            continue;
        }

        QStringList values;
        const auto parts = item.value.split('\0');
        for(const QByteArray& part : parts) {
            const QString text = QString::fromUtf8(part).trimmed();
            if(!text.isEmpty()) {
                values.emplace_back(text);
            }
        }

        if(!values.empty()) {
            textItems.emplace_back(item.key, values);
        }
    }

    return textItems;
}

QByteArray readApeCover(QIODevice* device, Track::Cover cover)
{
    const auto items = readApeItems(device);
    if(!items) {
        return {};
    }

    QString targetKey;
    switch(cover) {
        case Track::Cover::Front:
            targetKey = u"COVER ART (FRONT)"_s;
            break;
        case Track::Cover::Back:
            targetKey = u"COVER ART (BACK)"_s;
            break;
        case Track::Cover::Artist:
            targetKey = u"COVER ART (ARTIST)"_s;
            break;
        case Track::Cover::Other:
            return {};
    }

    for(const ApeItem& item : *items) {
        if(!isApeBinaryItem(item.flags) || item.key.compare(targetKey, Qt::CaseInsensitive) != 0) {
            continue;
        }

        const auto separator = item.value.indexOf('\0');
        if(separator >= 0 && separator + 1 < item.value.size()) {
            return item.value.sliced(separator + 1);
        }
    }

    return {};
}

QStringList splitStandardField(TagType tagType, const TagPolicy& policy, const QString& field,
                               const QStringList& values)
{
    if(!supportsSlashSeparatedTextFields(tagType)) {
        return values;
    }
    return Metadata::splitId3StandardField(field, values,
                                           tagType == TagType::ID3v2_3 && policy.splitId3v23SemicolonSeparatedTags);
}

QStringList splitExtraField(TagType tagType, const TagPolicy& policy, const QString& field, const QStringList& values)
{
    return tagType == TagType::ID3v2_3
             ? Metadata::splitId3ExtraField(field, values, policy.splitId3v23SemicolonSeparatedTags)
             : values;
}

bool parseStandardTag(Track& track, TagType tagType, const TagPolicy& policy, const QString& key,
                      const QStringList& values, TagScope scope, int chapterCount)
{
    const QString& firstValue = values.front();

    if(key == "ALBUM"_L1) {
        track.setAlbum(firstValue);
        return true;
    }
    if(key == "ARTIST"_L1) {
        track.setArtists(splitStandardField(tagType, policy, QString::fromLatin1(Tag::Artist), values));
        return true;
    }
    if(isAnyTag(key, {"ALBUM_ARTIST"_L1, "ALBUMARTIST"_L1})) {
        track.setAlbumArtists(splitStandardField(tagType, policy, QString::fromLatin1(Tag::AlbumArtist), values));
        return true;
    }
    if(key == "TITLE"_L1) {
        if(scope == TagScope::Global && chapterCount > 1 && track.album().isEmpty()) {
            track.setAlbum(firstValue);
        }
        else {
            track.setTitle(firstValue);
        }
        return true;
    }
    if(key == "GENRE"_L1) {
        track.setGenres(splitStandardField(tagType, policy, QString::fromLatin1(Fooyin::Tag::Genre), values));
        return true;
    }
    if(isAnyTag(key, {"COMPOSER"_L1, "TCOM"_L1})) {
        track.setComposers(splitStandardField(tagType, policy, QString::fromLatin1(Fooyin::Tag::Composer), values));
        return true;
    }
    if(key == "PERFORMER"_L1) {
        track.setPerformers(splitStandardField(tagType, policy, QString::fromLatin1(Fooyin::Tag::Performer), values));
        return true;
    }
    if(key == "COMMENT"_L1) {
        track.setComment(firstValue);
        return true;
    }

    return false;
}

bool parseNumberOrDateTag(Track& track, const QString& key, const QString& value)
{
    if(isAnyTag(key, {"PART_NUMBER"_L1, "TRACK"_L1, "TRACKNUMBER"_L1})) {
        readTrackTotalPair(value, track);
        return true;
    }
    if(isAnyTag(key, {"TRACKTOTAL"_L1, "TOTALTRACKS"_L1})) {
        track.setTrackTotal(value);
        return true;
    }
    if(isAnyTag(key, {"DISC"_L1, "DISCNUMBER"_L1})) {
        readDiscTotalPair(value, track);
        return true;
    }
    if(isAnyTag(key, {"DISCTOTAL"_L1, "TOTALDISCS"_L1})) {
        track.setDiscTotal(value);
        return true;
    }
    if(isAnyTag(key, {"DATE"_L1, "TDRC"_L1, "TDRL"_L1})) {
        track.setDate(value);
        return true;
    }
    if(key == "YEAR"_L1) {
        track.setYear(value.toInt());
        if(track.date().isEmpty()) {
            track.setDate(value);
        }
        return true;
    }

    return false;
}

bool parseId3ExtraTag(Track& track, TagType tagType, const TagPolicy& policy, const QString& key,
                      const QStringList& values)
{
    const QString& firstValue = values.front();

    if(key == "TFLT"_L1) {
        track.addExtraTag(u"FILETYPE"_s, firstValue);
        return true;
    }
    if(key == "TOLY"_L1) {
        const auto splitValues = splitExtraField(tagType, policy, u"ORIGINALLYRICIST"_s, values);
        for(const QString& value : splitValues) {
            track.addExtraTag(u"ORIGINALLYRICIST"_s, value);
        }
        return true;
    }
    if(key == "TLEN"_L1) {
        track.addExtraTag(u"LENGTH"_s, firstValue);
        track.setDuration(firstValue.toULongLong());
        return true;
    }
    if(key == "TGID"_L1) {
        track.addExtraTag(u"PODCASTDID"_s, firstValue);
        return true;
    }
    if(key == "TDES"_L1) {
        track.addExtraTag(u"PODCASTDESC"_s, firstValue);
        return true;
    }
    if(key == "TCAT"_L1) {
        track.addExtraTag(u"PODCASTCATEGORY"_s, firstValue);
        return true;
    }
    if(key.startsWith("ID3V2_PRIV"_L1)) {
        return true;
    }

    return false;
}

bool parseReplayGainTag(Track& track, const QString& key, const QString& value, TagScope scope)
{
    if(key == "REPLAYGAIN_TRACK_GAIN"_L1) {
        track.setRGTrackGain(parseReplayGain(value));
        return true;
    }
    if(key == "REPLAYGAIN_TRACK_PEAK"_L1) {
        track.setRGTrackPeak(parseReplayPeak(value));
        return true;
    }
    if(key == "REPLAYGAIN_ALBUM_GAIN"_L1) {
        track.setRGAlbumGain(parseReplayGain(value));
        return true;
    }
    if(key == "REPLAYGAIN_ALBUM_PEAK"_L1) {
        track.setRGAlbumPeak(parseReplayPeak(value));
        return true;
    }
    if(key == "REPLAYGAIN_GAIN"_L1) {
        const float gain = parseReplayGain(value);
        if(scope == TagScope::Global) {
            track.setRGAlbumGain(gain);
        }
        else {
            track.setRGTrackGain(gain);
        }
        return true;
    }
    if(key == "REPLAYGAIN_PEAK"_L1) {
        const float peak = parseReplayPeak(value);
        if(scope == TagScope::Global) {
            track.setRGAlbumPeak(peak);
        }
        else {
            track.setRGTrackPeak(peak);
        }
        return true;
    }

    return false;
}

void addExtraTagValues(Track& track, TagType tagType, const TagPolicy& policy, const QString& key,
                       const QStringList& values)
{
    const auto splitValues = splitExtraField(tagType, policy, key, values);
    for(const QString& value : splitValues) {
        track.addExtraTag(key, value);
    }
}

void parseTagValues(Track& track, TagType tagType, const QString& rawKey, const QStringList& values, TagScope scope,
                    int chapterCount, const TagPolicy& policy)
{
    if(rawKey.isEmpty() || values.empty()) {
        return;
    }

    const QString key         = normaliseTagKey(rawKey);
    const QString& firstValue = values.front();

    if(parseStandardTag(track, tagType, policy, key, values, scope, chapterCount)) {
        return;
    }
    if(parseNumberOrDateTag(track, key, firstValue)) {
        return;
    }
    if(parseId3ExtraTag(track, tagType, policy, key, values)) {
        return;
    }
    if(parseReplayGainTag(track, key, firstValue, scope)) {
        return;
    }

    if(key == "ENCODER"_L1) {
        track.setTool(firstValue);
    }
    else if(!managedRatingsEnabled() && (key == "RATING"_L1 || key == "FMPS_RATING"_L1)) {
        track.setRawRatingTag(key, firstValue);
    }
    else if(key == "FMPS_RATING"_L1) {
        track.setRating(firstValue.toFloat());
    }
    else {
        addExtraTagValues(track, tagType, policy, rawKey, values);
    }
}

void parseTag(Track& track, TagType tagType, const AVDictionaryEntry* tag, TagScope scope, int chapterCount,
              const TagPolicy& policy)
{
    parseTagValues(track, tagType, QString::fromUtf8(tag->key), {convertString(tag->value)}, scope, chapterCount,
                   policy);
}

bool interleaveSamples(uint8_t* const* in, AudioBuffer& buffer)
{
    const auto format  = buffer.format();
    const int channels = format.channelCount();
    const int samples  = buffer.frameCount();
    const int bps      = format.bytesPerSample();
    auto* out          = buffer.data();

    for(int channel{0}; channel < channels; ++channel) {
        if(!in[channel]) {
            return false;
        }
    }

    const int totalSamples = samples * channels;

    for(int i{0}; i < totalSamples; ++i) {
        const int sampleIndex  = i / channels;
        const int channelIndex = i % channels;

        const auto inOffset  = sampleIndex * bps;
        const auto outOffset = i * bps;
        std::memmove(out + outOffset, in[channelIndex] + inOffset, bps);
    }

    return true;
}

bool interleave(uint8_t* const* in, AudioBuffer& buffer)
{
    if(!in || !buffer.isValid()) {
        return false;
    }

    return interleaveSamples(in, buffer);
}

struct FFmpegOpenProbeDeadline
{
    std::chrono::steady_clock::time_point deadline;

    [[nodiscard]] bool expired() const
    {
        return std::chrono::steady_clock::now() >= deadline;
    }
};

struct FFmpegIoContext
{
    QIODevice* device{nullptr};
    RemoteStreamDevice* remoteDevice{nullptr};
    const FFmpegOpenProbeDeadline* openProbeDeadline{nullptr};
    std::stop_token abortToken;
    QByteArray probeHeader;
    qint64 probeHeaderOffset{0};
    qint64 probeReadOffset{0};
    bool headerOffsetKnown{false};

    void captureProbeHeader(qint64 offset, QByteArrayView data)
    {
        if(!remoteDevice || !openProbeDeadline || offset < 0) {
            return;
        }

        const auto append = [&](qsizetype limit) {
            const qint64 skip = probeHeaderOffset + probeHeader.size() - offset;
            if(skip >= 0 && skip < data.size() && probeHeader.size() < limit) {
                const auto bytes = data.sliced(skip);
                probeHeader.append(bytes.data(), std::min(bytes.size(), limit - probeHeader.size()));
            }
        };

        if(!headerOffsetKnown) {
            append(10);
            if(probeHeader.size() < 10) {
                return;
            }
            if(probeHeader.startsWith("ID3")) {
                const TagLib::ID3v2::Header header{TagLib::ByteVector{probeHeader.constData(), 10}};
                probeHeaderOffset = header.completeTagSize();
                probeHeader.clear();
            }
            headerOffsetKnown = true;
        }

        append(4096);
    }
};

struct FormatContext
{
    std::unique_ptr<FFmpegIoContext> ioContextData;
    IOContextPtr ioContext;
    FormatContextPtr formatContext;
};

int ffmpegInterruptCallback(void* data)
{
    const auto* ioContext = static_cast<const FFmpegIoContext*>(data);
    if(!ioContext) {
        return 0;
    }

    const auto* deadline = ioContext->openProbeDeadline;
    return ioContext->abortToken.stop_requested() || (deadline && deadline->expired());
}

int ffRead(void* data, uint8_t* buffer, int size)
{
    auto* ioContext    = static_cast<FFmpegIoContext*>(data);
    auto* device       = ioContext ? ioContext->device : nullptr;
    auto* remoteDevice = ioContext ? ioContext->remoteDevice : nullptr;
    if(!device || !device->isOpen() || !device->isReadable()) {
        return AVERROR_EOF;
    }

    while(true) {
        if(ioContext->abortToken.stop_requested()) {
            return AVERROR_EXIT;
        }

        const auto sizeRead = device->read(reinterpret_cast<char*>(buffer), size);
        if(sizeRead < 0) {
            if(ioContext->abortToken.stop_requested()) {
                return AVERROR_EXIT;
            }
            if(remoteDevice && remoteDevice->readWouldBlock()) {
                const auto* deadline = ioContext->openProbeDeadline;
                if(deadline && !deadline->expired()) {
                    continue;
                }
                return AVERROR(EAGAIN);
            }
            if(remoteDevice) {
                qCWarning(FFMPEG) << "Remote input read failed:" << device->errorString();
            }
            return AVERROR(EIO);
        }
        if(sizeRead == 0) {
            return AVERROR_EOF;
        }

        if(ioContext->openProbeDeadline) {
            ioContext->captureProbeHeader(ioContext->probeReadOffset,
                                          QByteArrayView{reinterpret_cast<const char*>(buffer), sizeRead});
            ioContext->probeReadOffset += sizeRead;
        }
        return static_cast<int>(sizeRead);
    }
}

int64_t ffSeek(void* data, int64_t offset, int whence)
{
    auto* ioContext = static_cast<FFmpegIoContext*>(data);
    auto* device    = ioContext ? ioContext->device : nullptr;
    if(!device || !device->isOpen()) {
        return -1;
    }

    const qint64 size = device->size();
    if(whence == AVSEEK_SIZE) {
        return size;
    }
    if(device->isSequential() || size < 0) {
        return -1;
    }

    qint64 seekPos{0};
    switch(whence) {
        case SEEK_SET:
            break;
        case SEEK_CUR:
            seekPos = device->pos();
            break;
        case SEEK_END:
            seekPos = size;
            break;
        default:
            return -1;
    }

    if(seekPos < 0 || seekPos > size || offset < -seekPos || offset > size - seekPos) {
        return -1;
    }
    if(!device->seek(seekPos + offset)) {
        if(ioContext->remoteDevice && !ioContext->abortToken.stop_requested()) {
            qCWarning(FFMPEG) << "Remote input seek failed:"
                              << "position=" << seekPos + offset << "error=" << device->errorString();
        }
        return -1;
    }
    if(ioContext->openProbeDeadline) {
        ioContext->probeReadOffset = device->pos();
    }
    return device->pos();
}

uint64_t streamDurationMs(const AVFormatContext* context, const AVStream* stream)
{
    AVRational timeBase{stream->time_base};
    auto duration{stream->duration};
    if(duration <= 0 || duration == AV_NOPTS_VALUE) {
        duration = context->duration;
        timeBase = TimeBaseAv;
    }
    if(duration <= 0 || duration == AV_NOPTS_VALUE) {
        return 0;
    }
    return static_cast<uint64_t>(std::max<int64_t>(0, av_rescale_q(duration, timeBase, TimeBaseMs)));
}

void applyFileProperties(QIODevice* device, RemoteStreamDevice* remoteDevice, Track& track)
{
    if(!track.isRemote()) {
        return;
    }

    RemoteFileInfo info;
    if(const auto* fileDevice = dynamic_cast<const RemoteFileDevice*>(remoteDevice)) {
        info = fileDevice->remoteFileInfo();
    }
    else if(device) {
        info.size = device->size();
    }
    if(info.size >= 0) {
        track.setFileSize(info.size);
    }
    if(info.modifiedTime > 0) {
        track.setModifiedTime(info.modifiedTime);
    }
}

void applyLiveStreamTags(const AVFormatContext* context, const AVStream* stream, Track& track)
{
    const auto tag = [&](const char* key) {
        for(const auto* tags : {stream->metadata, context->metadata}) {
            if(const auto* entry = av_dict_get(tags, key, nullptr, 0)) {
                return QString::fromUtf8(entry->value).trimmed();
            }
        }
        return QString{};
    };

    const QString title = tag("title");
    if(title.isEmpty()) {
        return;
    }

    const QString artist = tag("artist");
    track.setTitle(title);
    track.setArtists(artist.isEmpty() ? QStringList{} : QStringList{artist});
    track.setAlbum(tag("album"));
    track.replaceExtraTag(u"STREAMTITLE"_s, artist.isEmpty() ? title : u"%1 - %2"_s.arg(artist, title));
}

void applyCodecMetadata(AVFormatContext* context, AVStream* stream, QByteArrayView header, Track& track)
{
    for(const auto* metadata : {context->metadata, stream->metadata}) {
        if(const auto* encoder = av_dict_get(metadata, "encoder", nullptr, 0)) {
            track.setTool(convertString(encoder->value));
        }
    }
    if(stream->codecpar->codec_id == AV_CODEC_ID_MP3) {
        Metadata::readMpegProperties(header, track);
    }
}

FormatContext createAVFormatContext(const AudioSource& source, std::stop_token abortToken = {})
{
    FormatContext fc;

    auto ioContextData             = std::make_unique<FFmpegIoContext>();
    ioContextData->device          = source.device;
    ioContextData->remoteDevice    = source.remoteStreamDevice;
    ioContextData->abortToken      = std::move(abortToken);
    ioContextData->probeReadOffset = source.device ? source.device->pos() : 0;

    std::optional<FFmpegOpenProbeDeadline> deadline;
    auto* remoteDevice = source.remoteStreamDevice;
    if(remoteDevice) {
        const auto timeout = source.remoteOpenTimeout > 0ms
                               ? source.remoteOpenTimeout
                               : std::chrono::milliseconds{Settings::Core::Internal::DefaultRemoteOpenTimeoutMs};
        deadline.emplace(std::chrono::steady_clock::now() + std::max(1ms, timeout));
        ioContextData->openProbeDeadline = &*deadline;
        remoteDevice->setReadCancellationToken(ioContextData->abortToken);
        remoteDevice->setNonBlockingReadsEnabled(true);

        // HTTP capabilities must be known before choosing the AVIO seek callback
        if(source.device) {
            source.device->waitForReadyRead(
                static_cast<int>(std::clamp<int64_t>(timeout.count(), 1, std::numeric_limits<int>::max())));
        }
        if(ioContextData->abortToken.stop_requested() || deadline->expired()) {
            return {};
        }
    }

    // Known-size sequential sources can answer size queries without supporting seeks
    const bool sequential = source.device && source.device->isSequential();
    const bool knownSize  = source.device && source.device->size() >= 0;
    auto* seek            = sequential && !knownSize ? nullptr : ffSeek;
    fc.ioContext.reset(avio_alloc_context(nullptr, 0, 0, ioContextData.get(), ffRead, nullptr, seek));
    if(!fc.ioContext) {
        qCWarning(FFMPEG) << "Failed to allocate AVIO context";
        return {};
    }
    if(sequential) {
        fc.ioContext->seekable = 0;
    }
    fc.ioContextData = std::move(ioContextData);

    AVFormatContext* avContext = avformat_alloc_context();
    if(!avContext) {
        qCWarning(FFMPEG) << "Unable to allocate AVFormat context";
        return {};
    }

    avContext->pb = fc.ioContext.get();

    QByteArray filepathData;
    const char* filepath{nullptr};
    if(!source.filepath.isEmpty() && (!remoteDevice || remoteDevice->shouldExposePathToDecoder())) {
        filepathData = source.filepath.toUtf8();
        filepath     = filepathData.constData();
    }

    if(deadline) {
        avContext->interrupt_callback.callback = ffmpegInterruptCallback;
        avContext->interrupt_callback.opaque   = fc.ioContextData.get();
    }

    const int ret = avformat_open_input(&avContext, filepath, nullptr, nullptr);
    if(ret < 0) {
        // Format context is freed on failure
        if(deadline && deadline->expired()) {
            qCWarning(FFMPEG) << "Timed out opening input:" << source.filepath;
        }
        else {
            qCDebug(FFMPEG) << "Error opening input:" << Utils::ffmpegErrorString(ret);
        }
        return {};
    }

    fc.formatContext.reset(avContext);

    if(avformat_find_stream_info(avContext, nullptr) < 0) {
        if(deadline && deadline->expired()) {
            qCWarning(FFMPEG) << "Timed out probing input:" << source.filepath;
        }
        else {
            qCDebug(FFMPEG) << "Could not find stream info";
        }
        return {};
    }

    if(auto* ioContext = fc.ioContextData.get()) {
        ioContext->openProbeDeadline = nullptr;
    }

    if(remoteDevice) {
        remoteDevice->setNonBlockingReadsEnabled(false);
    }

    // Needed for seeking of APE files
    fc.formatContext->flags |= AVFMT_FLAG_GENPTS;

    // av_dump_format(avContext, 0, source.toUtf8().constData(), 0);

    return fc;
}

QByteArray findCover(AVFormatContext* context, Track::Cover type)
{
    const auto count = static_cast<int>(context->nb_streams);

    for(int i{0}; i < count; ++i) {
        const AVStream* avStream = context->streams[i];

        if(avStream->disposition & AV_DISPOSITION_ATTACHED_PIC) {
            QString coverType;
            const AVDictionaryEntry* tag{nullptr};
            if((tag = av_dict_get(avStream->metadata, "comment", tag, AV_DICT_IGNORE_SUFFIX))) {
                coverType = convertString(tag->value).toLower();
            }

            if((type == Track::Cover::Front && (coverType.isEmpty() || coverType.contains("front"_L1)))
               || (type == Track::Cover::Back && coverType.contains("back"_L1))
               || (type == Track::Cover::Artist && coverType.contains("artist"_L1))) {
                const AVPacket pkt = avStream->attached_pic;
                if(pkt.size <= 0 || !pkt.data) {
                    return {};
                }

                QByteArray cover(pkt.size, Qt::Uninitialized);
                std::memcpy(cover.data(), pkt.data, static_cast<size_t>(pkt.size));
                return cover;
            }
        }
    }

    return {};
}
} // namespace

class FFmpegInputPrivate
{
public:
    explicit FFmpegInputPrivate(FFmpegDecoder* self)
        : m_self{self}
    { }

    void reset();
    bool setup(const AudioSource& source, std::stop_token abortToken);
    void checkIsVbr(const Track& track);

    bool createCodec(AVStream* avStream);

    void decodeAudio(const PacketPtr& packet);
    [[nodiscard]] int sendAVPacket(const PacketPtr& packet) const;
    int receiveAVFrames();

    void applyStreamProperties(Track& track) const;
    void updateNetworkMetadata(const AVPacket* packet = nullptr, bool initial = false);
    void queueTimedTrack(const AVPacket& packet, const Track& track);
    void processTimedMetadataPacket(const AVPacket& packet);
    void readNext();
    void seek(uint64_t pos);
    [[nodiscard]] bool isRemoteStream() const;

    FFmpegDecoder* m_self;

    std::unique_ptr<FFmpegIoContext> m_ioContextData;
    IOContextPtr m_ioContext;
    FormatContextPtr m_context;
    Stream m_stream;
    Codec m_codec;
    AudioFormat m_audioFormat;

    AVRational m_timeBase{.num = 0, .den = 0};
    bool m_isSeekable{false};
    bool m_isLiveStream{false};
    bool m_draining{false};
    bool m_error{false};
    bool m_eof{false};
    bool m_isDecoding{false};
    bool m_isVbr{false};
    bool m_inputUnavailable{false};
    bool m_returnFrame{false};
    bool m_lastErrorRecoverable{false};
    bool m_trackChanged{false};
    QString m_errorMessage;

    AudioDecoder::DecoderOptions m_options;
    Track m_baseTrack;
    Track m_changedTrack;
    Track m_lastTimedTrack;
    std::deque<AudioDecoder::TimedTrackChange> m_timedTrackChanges;
    RemoteStreamDevice* m_remoteDevice{nullptr};
    const RemoteTimedMetadataDevice* m_timedMetadataDevice{nullptr};
    quint64 m_networkMetadataRevision{0};
    AudioBuffer m_buffer;
    Frame m_frame;
    PacketPtr m_pendingPacket;
    int m_bufferPos{0};
    std::optional<uint64_t> m_lastSeek;
    uint64_t m_bytesSinceSeek{0};
    int64_t m_seekPos{-1};
    uint64_t m_currentPos{0};
    int m_bitrate{0};
    int m_skipBytes{0};
    int m_consecutiveDecodeErrors{0};
};

bool FFmpegInputPrivate::isRemoteStream() const
{
    return m_remoteDevice;
}

void FFmpegInputPrivate::reset()
{
    m_isSeekable       = false;
    m_isLiveStream     = false;
    m_error            = false;
    m_eof              = false;
    m_isDecoding       = false;
    m_draining         = false;
    m_isVbr            = false;
    m_inputUnavailable = false;
    m_bitrate          = 0;
    m_bufferPos        = 0;
    m_currentPos       = 0;
    m_lastSeek.reset();
    m_bytesSinceSeek          = 0;
    m_seekPos                 = -1;
    m_skipBytes               = 0;
    m_consecutiveDecodeErrors = 0;
    m_lastErrorRecoverable    = false;
    m_trackChanged            = false;
    m_errorMessage.clear();
    m_baseTrack      = {};
    m_changedTrack   = {};
    m_lastTimedTrack = {};
    m_timedTrackChanges.clear();
    m_remoteDevice            = nullptr;
    m_timedMetadataDevice     = nullptr;
    m_networkMetadataRevision = 0;
    m_buffer.clear();
    m_pendingPacket = {};

    if(m_context) {
        m_context.reset();
    }

    if(m_ioContext) {
        m_ioContext.reset();
    }
    m_ioContextData.reset();

    m_stream = {};
    m_codec  = {};
    m_buffer = {};
}

bool FFmpegInputPrivate::setup(const AudioSource& source, std::stop_token abortToken)
{
    reset();

    m_remoteDevice = source.remoteStreamDevice;

    FormatContext context = createAVFormatContext(source, std::move(abortToken));
    m_context             = std::move(context.formatContext);
    m_ioContext           = std::move(context.ioContext);
    m_ioContextData       = std::move(context.ioContextData);

    if(!m_context) {
        return false;
    }

    m_isSeekable = !(m_context->ctx_flags & AVFMTCTX_UNSEEKABLE) && m_context->pb
                && (m_context->pb->seekable & AVIO_SEEKABLE_NORMAL);
    m_isLiveStream
        = m_remoteDevice && !Track{source.filepath}.isRemoteFile() && (!source.device || source.device->size() < 0);

    if(m_isLiveStream) {
        m_timedMetadataDevice = dynamic_cast<const RemoteTimedMetadataDevice*>(m_remoteDevice);
    }

    m_stream = Utils::findAudioStream(m_context.get());
    if(!m_stream.isValid()) {
        return false;
    }

    m_timeBase = m_stream.avStream()->time_base;

    if(createCodec(m_stream.avStream())) {
        m_audioFormat = Utils::audioFormatFromCodec(m_stream.avStream()->codecpar, m_codec.context()->sample_fmt);
        return true;
    }

    return false;
}

void FFmpegInputPrivate::checkIsVbr(const Track& track)
{
    const auto codec = m_codec.context()->codec_id;
    m_isVbr          = canBeVBR(track, codec);
}

bool FFmpegInputPrivate::createCodec(AVStream* avStream)
{
    if(!avStream) {
        return false;
    }

    const AVCodec* avCodec = avcodec_find_decoder(avStream->codecpar->codec_id);
    if(!avCodec) {
        Utils::printError(u"Could not find a decoder for stream"_s);
        m_error = true;
        return false;
    }

    CodecContextPtr avCodecContext{avcodec_alloc_context3(avCodec)};
    if(!avCodecContext) {
        Utils::printError(u"Could not allocate context"_s);
        m_error = true;
        return false;
    }

    if(avCodecContext->codec_type != AVMEDIA_TYPE_AUDIO) {
        return false;
    }

    if(avcodec_parameters_to_context(avCodecContext.get(), avStream->codecpar) < 0) {
        Utils::printError(u"Could not obtain codec parameters"_s);
        m_error = true;
        return {};
    }

    avCodecContext.get()->pkt_timebase = m_timeBase;

    if(m_options.testFlag(AudioDecoder::VerifyIntegrity)) {
        avCodecContext.get()->err_recognition |= AV_EF_CRCCHECK | AV_EF_EXPLODE;
    }

    if(avcodec_open2(avCodecContext.get(), avCodec, nullptr) < 0) {
        Utils::printError(u"Could not initialise codec context"_s);
        m_error = true;
        return {};
    }

    m_codec = {std::move(avCodecContext), avStream};

    return true;
}

void FFmpegInputPrivate::decodeAudio(const PacketPtr& packet)
{
    if(!m_isDecoding) {
        return;
    }

    int result = sendAVPacket(packet);

    if(result == AVERROR(EAGAIN)) {
        if(packet) {
            m_pendingPacket.reset(av_packet_clone(packet.get()));
            if(!m_pendingPacket) {
                qCWarning(FFMPEG) << "Failed to retain FFmpeg packet while draining decoder output";
                m_error = true;
                return;
            }
        }

        const int receiveResult = receiveAVFrames();
        if(receiveResult == AVERROR(EAGAIN)) {
            qCWarning(FFMPEG) << "FFmpeg decoder rejected input without making output available";
        }
        return;
    }

    if(result == 0) {
        receiveAVFrames();
    }
    else if(result < 0) {
        m_frame = {};
    }
}

int FFmpegInputPrivate::sendAVPacket(const PacketPtr& packet) const
{
    if(m_error || !m_isDecoding) {
        return -1;
    }

    if(!packet || m_draining) {
        return avcodec_send_packet(m_codec.context(), nullptr);
    }

    return avcodec_send_packet(m_codec.context(), packet.get());
}

int FFmpegInputPrivate::receiveAVFrames()
{
    if(m_error || !m_isDecoding) {
        return -1;
    }

    if(!m_codec.isValid()) {
        return -1;
    }

    m_frame          = Frame{m_timeBase};
    const int result = avcodec_receive_frame(m_codec.context(), m_frame.avFrame());

    if(result == AVERROR_EOF) {
        m_draining = true;
        decodeAudio({});
        return result;
    }

    if(result == AVERROR(EAGAIN)) {
        return result;
    }

    if(result < 0) {
        const QString error = Utils::ffmpegErrorString(result);
        m_errorMessage      = error;
        qCWarning(FFMPEG) << "FFmpeg receive frame failed:"
                          << "error=" << error << "code=" << result << "remote=" << isRemoteStream()
                          << "consecutiveDecodeErrors=" << m_consecutiveDecodeErrors << "currentPosMs=" << m_currentPos
                          << "inputUnavailable=" << m_inputUnavailable << "eof=" << m_eof << "draining=" << m_draining;
        m_lastErrorRecoverable = !m_options.testFlag(AudioDecoder::VerifyIntegrity) && isRecoverableDecodeError(result);

        if(m_lastErrorRecoverable) {
            ++m_consecutiveDecodeErrors;
            if(m_consecutiveDecodeErrors <= MaxConsecutiveDecodeErrors) {
                return result;
            }
        }

        if(isRemoteStream()) {
            qCWarning(FFMPEG) << "Treating remote FFmpeg decode error as temporary:"
                              << "error=" << error << "code=" << result << "currentPosMs=" << m_currentPos
                              << "consecutiveDecodeErrors=" << m_consecutiveDecodeErrors;
            avcodec_flush_buffers(m_codec.context());
            m_consecutiveDecodeErrors = 0;
            m_inputUnavailable        = true;
            return result;
        }

        m_error = true;
        return result;
    }

    m_consecutiveDecodeErrors = 0;
    m_lastErrorRecoverable    = false;

    if(!m_returnFrame) {
        const auto sampleCount   = m_audioFormat.bytesPerFrame() * m_frame.sampleCount();
        const uint64_t startTime = m_codec.context()->codec_id == AV_CODEC_ID_APE ? m_currentPos : m_frame.ptsMs();

        if(m_codec.isPlanar()) {
            m_buffer = {m_audioFormat, startTime};
            m_buffer.resize(static_cast<size_t>(sampleCount));

            if(!interleave(m_frame.avFrame()->extended_data, m_buffer)) {
                qCWarning(FFMPEG) << "Invalid planar audio frame";
                m_buffer.clear();
                m_errorMessage = u"Invalid planar audio frame"_s;
                m_error        = true;
                return AVERROR_INVALIDDATA;
            }
        }
        else {
            m_buffer = {m_frame.avFrame()->data[0], static_cast<size_t>(sampleCount), m_audioFormat, startTime};
        }

        if(m_skipBytes > 0) {
            const auto len = std::min(sampleCount, m_skipBytes);
            m_skipBytes -= len;

            if(sampleCount - len == 0) {
                m_buffer.clear();
            }
            else {
                std::memmove(m_buffer.data(), m_buffer.data() + len, sampleCount - len);
                m_buffer.resize(sampleCount - len);
                m_buffer.setStartTime(m_buffer.startTime()
                                      + m_audioFormat.durationForBytes(static_cast<uint64_t>(len)));
            }
        }

        m_currentPos += m_audioFormat.durationForBytes(m_buffer.byteCount());
    }

    return result;
}

void FFmpegInputPrivate::updateNetworkMetadata(const AVPacket* packet, bool initial)
{
    if(!m_remoteDevice || !m_options.testFlag(AudioDecoder::UpdateTracks)) {
        return;
    }
    if(m_timedMetadataDevice && !initial && !packet) {
        return;
    }

    auto* stream           = m_stream.avStream();
    const bool liveStream  = m_isLiveStream && stream && m_context;
    const bool tagsChanged = liveStream
                          && (initial || (stream->event_flags & AVSTREAM_EVENT_FLAG_METADATA_UPDATED)
                              || (m_context->event_flags & AVFMT_EVENT_FLAG_METADATA_UPDATED));
    if(tagsChanged) {
        stream->event_flags &= ~AVSTREAM_EVENT_FLAG_METADATA_UPDATED;
        m_context->event_flags &= ~AVFMT_EVENT_FLAG_METADATA_UPDATED;
    }

    std::optional<NetworkStreamMetadata> metadata;
    if(m_timedMetadataDevice) {
        // Probing and network reads can run several seconds ahead of this audio packet
        int64_t offset{0};
        if(packet) {
            offset = packet->pos >= 0 ? packet->pos : avio_tell(m_context->pb);
        }
        metadata = m_timedMetadataDevice->metadataAt(std::max<int64_t>(0, offset));
    }
    else {
        metadata = m_remoteDevice->remoteStreamMetadata();
    }

    const bool networkChanged = metadata && metadata->revision != 0 && metadata->revision != m_networkMetadataRevision;
    const bool useEmbeddedTags
        = liveStream && !m_lastTimedTrack.isValid() && (!metadata || metadata->streamTitle.isEmpty());
    if(!networkChanged && !(tagsChanged && useEmbeddedTags)) {
        return;
    }
    if(!metadata) {
        metadata.emplace();
    }
    m_networkMetadataRevision = metadata->revision;

    Track track{m_baseTrack};

    if(!metadata->streamTitle.isEmpty()) {
        if(!metadata->title.isEmpty()) {
            track.setTitle(metadata->title);
            if(!metadata->artist.isEmpty() && (liveStream || track.artists().isEmpty())) {
                track.setArtists({metadata->artist});
            }
            if(!metadata->album.isEmpty() && (liveStream || track.album().isEmpty())) {
                track.setAlbum(metadata->album);
            }
        }
        else {
            const auto [artist, title] = splitIcyStreamTitle(metadata->streamTitle);
            track.setTitle(title.isEmpty() ? metadata->streamTitle : title);
            if(!artist.isEmpty()) {
                track.setArtists({artist});
            }
        }
        track.replaceExtraTag(u"STREAMTITLE"_s, metadata->streamTitle);
    }
    if(!metadata->streamUrl.isEmpty()) {
        track.replaceExtraTag(u"STREAMURL"_s, metadata->streamUrl);
        track.replaceExtraTag(u"ARTWORKURL"_s, metadata->streamUrl);
    }
    if(!metadata->streamName.isEmpty()) {
        track.replaceExtraTag(u"STATION"_s, metadata->streamName);
    }
    if(!metadata->streamGenre.isEmpty()) {
        track.setGenres({metadata->streamGenre});
    }
    if(metadata->bitrateKbps > 0) {
        track.setBitrate(metadata->bitrateKbps);
    }

    if(useEmbeddedTags) {
        applyLiveStreamTags(m_context.get(), stream, track);
    }

    applyStreamProperties(track);
    track.setMetadataWasRead(true);

    if(m_timedMetadataDevice && packet && !metadata->streamTitle.isEmpty()) {
        queueTimedTrack(*packet, track);
        return;
    }

    if(track.sameDataAs(m_changedTrack)) {
        return;
    }

    m_changedTrack = track;
    m_trackChanged = true;
}

void FFmpegInputPrivate::queueTimedTrack(const AVPacket& packet, const Track& track)
{
    if(track.sameDataAs(m_lastTimedTrack)) {
        return;
    }

    uint64_t timestampMs{0};
    const int64_t timestamp = packet.pts != AV_NOPTS_VALUE ? packet.pts : packet.dts;
    if(timestamp != AV_NOPTS_VALUE && timestamp >= 0) {
        timestampMs = static_cast<uint64_t>(
            av_rescale_q(timestamp, m_context->streams[packet.stream_index]->time_base, TimeBaseMs));
    }
    else if(packet.stream_index == m_codec.streamIndex()) {
        timestampMs = m_audioFormat.durationForBytes(m_bytesSinceSeek);
    }

    m_lastTimedTrack = track;
    m_timedTrackChanges.push_back({.timestampMs = timestampMs, .track = track});
}

void FFmpegInputPrivate::processTimedMetadataPacket(const AVPacket& packet)
{
    if(!m_options.testFlag(AudioDecoder::UpdateTracks) || !m_context || packet.stream_index < 0
       || std::cmp_greater_equal(packet.stream_index, m_context->nb_streams) || !packet.data || packet.size <= 0) {
        return;
    }

    const AVStream* stream = m_context->streams[packet.stream_index];
    if(!stream || !stream->codecpar || stream->codecpar->codec_id != AV_CODEC_ID_TIMED_ID3) {
        return;
    }

    const auto metadata
        = Metadata::parseTimedId3Metadata(QByteArrayView{reinterpret_cast<const char*>(packet.data), packet.size});
    if(!metadata) {
        return;
    }

    Track track = m_lastTimedTrack.isValid() ? m_lastTimedTrack : m_baseTrack;
    if(!metadata->title.isEmpty()) {
        track.setTitle(metadata->title);
        track.setArtists(metadata->artist.isEmpty() ? QStringList{} : QStringList{metadata->artist});
        const QString streamTitle
            = metadata->artist.isEmpty() ? metadata->title : u"%1 - %2"_s.arg(metadata->artist, metadata->title);
        track.replaceExtraTag(u"STREAMTITLE"_s, streamTitle);
    }
    if(!metadata->station.isEmpty()) {
        track.replaceExtraTag(u"STATION"_s, metadata->station);
    }

    track.setMetadataWasRead(true);
    applyStreamProperties(track);

    queueTimedTrack(packet, track);
}

void FFmpegInputPrivate::applyStreamProperties(Track& track) const
{
    if(!m_codec.isValid() || !m_audioFormat.isValid()) {
        return;
    }

    const auto* codecPar    = m_stream.avStream() ? m_stream.avStream()->codecpar : nullptr;
    const AVCodecID codecId = m_codec.context()->codec_id;
    const QString codec     = getCodec(codecId);
    if(!codec.isEmpty()) {
        track.setCodec(codec);
    }
    if(m_audioFormat.sampleRate() > 0) {
        track.setSampleRate(m_audioFormat.sampleRate());
    }
    if(m_audioFormat.channelCount() > 0) {
        track.setChannels(m_audioFormat.channelCount());
    }
    if(m_audioFormat.bitdepth() > 0) {
        track.setBitDepth(m_audioFormat.bitdepth());
    }
    if(track.bitrate() <= 0 && codecPar && codecPar->bit_rate > 0) {
        track.setBitrate(static_cast<int>(codecPar->bit_rate / 1000));
    }
    if(track.duration() == 0 && !m_isLiveStream) {
        track.setDuration(streamDurationMs(m_context.get(), m_stream.avStream()));
    }
    if(m_ioContextData) {
        applyFileProperties(m_ioContextData->device, m_remoteDevice, track);
        applyCodecMetadata(m_context.get(), m_stream.avStream(), m_ioContextData->probeHeader, track);
    }
    track.setEncoding(isLossless(codecId) ? u"Lossless"_s : u"Lossy"_s);
}

void FFmpegInputPrivate::readNext()
{
    if(!m_isDecoding) {
        return;
    }

    updateNetworkMetadata();

    // Exhaust the current packet first
    if(receiveAVFrames() == 0) {
        updateNetworkMetadata();
        return;
    }

    if(m_pendingPacket) {
        const PacketPtr pendingPacket = std::move(m_pendingPacket);
        decodeAudio(pendingPacket);
        return;
    }

    const PacketPtr packet{av_packet_alloc()};
    const int readResult = av_read_frame(m_context.get(), packet.get());
    if(readResult < 0) {
        updateNetworkMetadata();
        const auto* ioContext = m_ioContextData.get();
        if(readResult == AVERROR_EXIT && ioContext && ioContext->abortToken.stop_requested()) {
            m_inputUnavailable = true;
            return;
        }
        if(readResult == AVERROR(EAGAIN)) {
            m_inputUnavailable = true;
            return;
        }
        if(readResult == AVERROR_EOF && !m_eof) {
            qCDebug(FFMPEG) << "FFmpeg input reached EOF:"
                            << "remote=" << isRemoteStream() << "currentPosMs=" << m_currentPos
                            << "bufferValid=" << m_buffer.isValid() << "draining=" << m_draining;
            m_inputUnavailable = false;
            decodeAudio(packet);
            m_eof = true;
        }
        else {
            const QString error = Utils::ffmpegErrorString(readResult);
            if(isRemoteStream() && readResult != AVERROR(EIO) && !m_options.testFlag(AudioDecoder::VerifyIntegrity)) {
                qCWarning(FFMPEG) << "Treating remote FFmpeg read error as temporary:"
                                  << "error=" << error << "code=" << readResult << "currentPosMs=" << m_currentPos
                                  << "eof=" << m_eof << "draining=" << m_draining
                                  << "bufferValid=" << m_buffer.isValid();
                m_inputUnavailable = true;
                return;
            }
            qCWarning(FFMPEG) << (isRemoteStream() ? "Remote FFmpeg input failed:" : "FFmpeg read failed:")
                              << "error=" << error << "code=" << readResult << "currentPosMs=" << m_currentPos;
            m_lastErrorRecoverable = isRemoteStream() && m_isSeekable && readResult == AVERROR(EIO)
                                  && !m_options.testFlag(AudioDecoder::VerifyIntegrity);
            m_errorMessage         = error;
            m_error                = true;
            return;
        }
        return;
    }

    m_inputUnavailable = false;
    m_eof              = false;
    if(packet->stream_index != m_codec.streamIndex()) {
        processTimedMetadataPacket(*packet);
        readNext();
        return;
    }

    updateNetworkMetadata(packet.get());

    if(m_isVbr && packet && packet->duration > 0) {
        const auto durSecs = static_cast<double>(av_rescale_q_rnd(packet->duration, m_timeBase, TimeBaseAv,
                                                                  AVRounding::AV_ROUND_NEAR_INF))
                           / static_cast<double>(AV_TIME_BASE);
        if(durSecs > 0) {
            if(const int bitrate = static_cast<int>((packet->size * 8) / durSecs) / 1000; bitrate > 0) {
                m_bitrate = bitrate;
            }
        }
    }

    if(m_seekPos > 0 && packet->pts != AV_NOPTS_VALUE) {
        const auto packetPts = av_rescale_q_rnd(packet->pts, m_timeBase, TimeBaseMs, AVRounding::AV_ROUND_DOWN);
        if(packetPts < m_seekPos) {
            m_skipBytes = m_audioFormat.bytesForDuration(static_cast<uint64_t>(m_seekPos - packetPts));
        }
    }
    m_seekPos = -1;

    decodeAudio(packet);
}

void FFmpegInputPrivate::seek(uint64_t pos)
{
    if(!m_context || !m_isSeekable) {
        return;
    }

    // A new range request can recover from a failed remote read
    if(isRemoteStream() && m_context->pb && m_context->pb->error == AVERROR(EIO)) {
        m_context->pb->error       = 0;
        m_context->pb->eof_reached = 0;
    }

    constexpr static auto min = std::numeric_limits<int64_t>::min();
    constexpr static auto max = std::numeric_limits<int64_t>::max();

    const auto target = av_rescale_q_rnd(static_cast<int64_t>(pos), TimeBaseMs, TimeBaseAv, AVRounding::AV_ROUND_DOWN);

    if(const auto ret = avformat_seek_file(m_context.get(), -1, min, target, max, 0); ret < 0) {
        Utils::printError(ret);
        return;
    }

    if(m_lastErrorRecoverable) {
        m_error = false;
        m_errorMessage.clear();
    }
    m_consecutiveDecodeErrors = 0;
    m_lastErrorRecoverable    = false;
    m_inputUnavailable        = false;
    m_lastSeek                = pos;
    m_bytesSinceSeek          = 0;
    m_seekPos                 = static_cast<int64_t>(pos);
    avcodec_flush_buffers(m_codec.context());

    m_bufferPos     = 0;
    m_buffer        = {};
    m_pendingPacket = {};
    m_timedTrackChanges.clear();
    m_lastTimedTrack = {};
    m_eof            = false;
    m_draining       = false;
    m_skipBytes      = 0;
    m_currentPos     = pos;
}

FFmpegDecoder::FFmpegDecoder()
    : p{std::make_unique<FFmpegInputPrivate>(this)}
{ }

FFmpegDecoder::~FFmpegDecoder() = default;

QStringList FFmpegDecoder::extensions() const
{
    const FySettings settings;
    return fileExtensions(settings.value(Settings::Core::Internal::FFmpegAllExtensions).toBool());
}

int FFmpegDecoder::bitrate() const
{
    return p->m_bitrate;
}

bool FFmpegDecoder::trackHasChanged() const
{
    p->updateNetworkMetadata();
    return p->m_trackChanged;
}

Track FFmpegDecoder::changedTrack() const
{
    p->updateNetworkMetadata();
    p->m_trackChanged = false;
    return p->m_changedTrack;
}

std::optional<AudioDecoder::TimedTrackChange> FFmpegDecoder::takeTimedTrackChange()
{
    if(p->m_timedTrackChanges.empty()) {
        return {};
    }

    TimedTrackChange change = std::move(p->m_timedTrackChanges.front());
    p->m_timedTrackChanges.pop_front();
    return change;
}

void FFmpegDecoder::applyStreamProperties(Track& track) const
{
    p->applyStreamProperties(track);
}

std::optional<AudioFormat> FFmpegDecoder::init(const AudioSource& source, const Track& track, DecoderOptions options)
{
    p->m_options = options;

    if(p->setup(source, abortToken())) {
        Track runtimeTrack{track};
        const bool remoteFile = track.isRemoteFile();
        if(track.isRemote() && p->m_remoteDevice) {
            p->m_remoteDevice->setReconnectOnFinishedEnabled(p->m_isLiveStream && track.duration() == 0);
        }
        if(remoteFile && !p->m_isLiveStream) {
            if(const auto duration = streamDurationMs(p->m_context.get(), p->m_stream.avStream()); duration > 0) {
                runtimeTrack.setDuration(duration);
            }
        }
        if(track.isRemote() && (options.testFlag(UpdateTracks) || remoteFile)) {
            p->applyStreamProperties(runtimeTrack);
            runtimeTrack.setMetadataWasRead(true);
        }

        p->m_baseTrack    = runtimeTrack;
        p->m_changedTrack = runtimeTrack;
        p->m_trackChanged
            = track.isRemote() && (options.testFlag(UpdateTracks) || remoteFile) && !runtimeTrack.sameDataAs(track);

        p->updateNetworkMetadata(nullptr, true);
        p->checkIsVbr(track);
        return p->m_audioFormat;
    }

    p->m_error = true;
    return {};
}

void FFmpegDecoder::start()
{
    p->m_isDecoding = true;
}

void FFmpegDecoder::stop()
{
    p->reset();
}

bool FFmpegDecoder::isSeekable() const
{
    return p->m_isSeekable;
}

void FFmpegDecoder::seek(uint64_t pos)
{
    p->seek(pos);
}

bool FFmpegDecoder::canReopen() const
{
    if(!p->m_isSeekable || p->m_remoteDevice || p->m_returnFrame || p->m_error || !p->m_codec.isValid()) {
        return false;
    }

    const auto codec = p->m_codec.context()->codec_id;
    const QByteArrayView container{p->m_context->iformat->name};
    return (container == "flac" && codec == AV_CODEC_ID_FLAC)
        || (container == "wav" && av_get_exact_bits_per_sample(codec) > 0)
        || (container == "mp3" && codec == AV_CODEC_ID_MP3)
        || (container == "ogg" && (codec == AV_CODEC_ID_VORBIS || codec == AV_CODEC_ID_OPUS))
        || (container.startsWith("mov,") && codec == AV_CODEC_ID_AAC);
}

bool FFmpegDecoder::reopen(const AudioSource& source)
{
    if(!canReopen() || !source.device) {
        return false;
    }

    const auto format{p->m_audioFormat};
    const auto track{p->m_baseTrack};
    const auto codec{p->m_codec.context()->codec_id};
    const auto lastSeek{p->m_lastSeek};
    const auto bytes{p->m_bytesSinceSeek};
    const bool drained = p->m_eof && !p->m_buffer.isValid();
    const auto buffered{std::move(p->m_buffer)};
    const int offset{p->m_bufferPos};
    const auto* frame{p->m_frame.avFrame()};
    const int64_t pts = frame ? frame->pts : AV_NOPTS_VALUE;
    const auto timeBase{p->m_timeBase};

    const auto open = [&] {
        if(!source.device->seek(0) || init(source, track, p->m_options) != format
           || p->m_codec.context()->codec_id != codec) {
            return false;
        }
        start();
        return true;
    };
    if(!open()) {
        return false;
    }

    if(drained) {
        // All audio is already queued; keep the new input available for subsequent seeks
        p->m_eof = true;
        return true;
    }

    // Seek with preroll, then locate the original frame in the stream time base
    if(pts > 0 && buffered.byteCount() > 0 && av_cmp_q(timeBase, p->m_timeBase) == 0) {
        static constexpr int64_t PrerollMs = 1000;

        const int64_t ms = av_rescale_q(pts, timeBase, TimeBaseMs);
        if(ms > PrerollMs) {
            seek(ms - PrerollMs);
        }

        while(!p->m_eof && !p->m_error && !abortToken().stop_requested()) {
            p->m_buffer = {};
            p->readNext();
            if(!p->m_buffer.isValid()) {
                continue;
            }

            const auto* decoded = p->m_frame.avFrame();
            if(!decoded || decoded->pts == AV_NOPTS_VALUE) {
                break;
            }

            const auto current{decoded->pts};
            if(current < pts) {
                continue;
            }

            const int skip = p->m_buffer.byteCount() - buffered.byteCount();
            if(current == pts && skip >= 0
               && std::memcmp(p->m_buffer.constData().data() + skip, buffered.constData().data(), buffered.byteCount())
                      == 0) {
                p->m_bufferPos      = skip + offset;
                p->m_lastSeek       = lastSeek;
                p->m_bytesSinceSeek = bytes;
                return true;
            }
            break;
        }
        if(abortToken().stop_requested() || !open()) {
            return false;
        }
    }

    // Reproduce the original decode from its last seek if the demuxer can't seek precisely e.g. VBR MP3
    if(lastSeek) {
        seek(*lastSeek);
        if(p->m_lastSeek != lastSeek) {
            return false;
        }
    }
    while(p->m_bytesSinceSeek < bytes && !abortToken().stop_requested()) {
        const auto before{p->m_bytesSinceSeek};
        const auto count = std::min<uint64_t>(bytes - before, 65536);
        if(readAudio(count).status != ReadStatus::DecodedAudio || p->m_bytesSinceSeek == before) {
            return false;
        }
    }
    return p->m_bytesSinceSeek == bytes;
}

Frame FFmpegDecoder::readFrame()
{
    if(!p->m_isDecoding || p->m_error || !p->m_context) {
        return {};
    }

    p->m_returnFrame = true;

    if(!p->m_eof && !p->m_error) {
        p->readNext();
        return p->m_frame;
    }

    return {};
}

AudioDecoder::ReadResult FFmpegDecoder::readAudio(size_t bytes)
{
    if(!p->m_isDecoding || p->m_error || !p->m_context) {
        qCWarning(FFMPEG) << "FFmpeg readAudio unavailable:"
                          << "isDecoding=" << p->m_isDecoding << "error=" << p->m_error
                          << "hasContext=" << static_cast<bool>(p->m_context) << "remote=" << p->isRemoteStream()
                          << "currentPosMs=" << p->m_currentPos;
        return p->m_error ? ReadResult::errorResult(p->m_errorMessage) : ReadResult::endOfStream();
    }

    p->m_inputUnavailable = false;
    while(!p->m_buffer.isValid() && !p->m_eof && !p->m_error && !p->m_inputUnavailable) {
        p->readNext();
    }

    AudioBuffer buffer;

    const auto frameBytes       = static_cast<size_t>(p->m_audioFormat.bytesPerFrame());
    const size_t requestedBytes = std::min(bytes, static_cast<size_t>(std::numeric_limits<int>::max()));
    const size_t alignedBytes   = requestedBytes - (requestedBytes % frameBytes);
    const int bytesRequested    = static_cast<int>(std::max(frameBytes, alignedBytes));
    int bytesWritten{0};

    while(p->m_buffer.isValid() && bytesWritten < bytesRequested) {
        if(!buffer.isValid()) {
            buffer = {p->m_buffer.format(), p->m_buffer.startTime()};
            buffer.reserve(static_cast<size_t>(bytesRequested));
        }
        const int remaining = bytesRequested - bytesWritten;
        const int count     = p->m_buffer.byteCount() - p->m_bufferPos;
        if(count <= remaining) {
            buffer.append(p->m_buffer.data() + p->m_bufferPos, count);
            bytesWritten += count;
            p->m_buffer           = {};
            p->m_bufferPos        = 0;
            p->m_inputUnavailable = false;
            p->readNext();
        }
        else {
            buffer.append(p->m_buffer.data() + p->m_bufferPos, remaining);
            bytesWritten += remaining;
            p->m_bufferPos += remaining;
        }
    }

    if(buffer.isValid()) {
        p->m_bytesSinceSeek += buffer.byteCount();
        return ReadResult::data(std::move(buffer));
    }
    if(p->m_inputUnavailable) {
        return ReadResult::needMoreInput();
    }
    if(p->m_error) {
        qCWarning(FFMPEG) << "FFmpeg readAudio returning error:"
                          << "remote=" << p->isRemoteStream() << "currentPosMs=" << p->m_currentPos
                          << "eof=" << p->m_eof << "inputUnavailable=" << p->m_inputUnavailable;
        return ReadResult::errorResult(p->m_errorMessage);
    }

    qCDebug(FFMPEG) << "FFmpeg readAudio returning end of stream:"
                    << "remote=" << p->isRemoteStream() << "currentPosMs=" << p->m_currentPos << "eof=" << p->m_eof
                    << "inputUnavailable=" << p->m_inputUnavailable << "bufferValid=" << p->m_buffer.isValid();
    return ReadResult::endOfStream();
}

AudioBuffer FFmpegDecoder::readBuffer(size_t bytes)
{
    auto result = readAudio(bytes);
    return result.status == ReadStatus::DecodedAudio ? std::move(result.buffer) : AudioBuffer{};
}

std::optional<bool> FFmpegDecoder::isPlanar() const
{
    if(p->m_codec.isValid()) {
        return p->m_codec.isPlanar();
    }

    return {};
}

class FFmpegReaderPrivate
{
public:
    void reset()
    {
        if(m_context) {
            m_context.reset();
        }

        if(m_ioContext) {
            m_ioContext.reset();
        }
        m_ioContextData.reset();

        m_stream       = {};
        m_chapterCount = 0;
    }

    bool setup(const AudioSource& source)
    {
        reset();

        FormatContext context = createAVFormatContext(source, m_readCancellationToken);
        m_context             = std::move(context.formatContext);
        m_ioContext           = std::move(context.ioContext);
        m_ioContextData       = std::move(context.ioContextData);

        if(!m_context) {
            return false;
        }

        m_stream = Utils::findAudioStream(m_context.get());
        if(!m_stream.isValid()) {
            return false;
        }

        if(m_context->nb_chapters >= 1) {
            m_chapterCount = static_cast<int>(m_context->nb_chapters);
        }

        return true;
    }

    std::unique_ptr<FFmpegIoContext> m_ioContextData;
    IOContextPtr m_ioContext;
    FormatContextPtr m_context;
    Stream m_stream;
    int m_chapterCount{0};
    std::stop_token m_readCancellationToken;
};

FFmpegReader::FFmpegReader()
    : p{std::make_unique<FFmpegReaderPrivate>()}
{ }

FFmpegReader::~FFmpegReader() = default;

void FFmpegReader::setReadCancellationToken(std::stop_token token)
{
    p->m_readCancellationToken = std::move(token);
}

QStringList FFmpegReader::extensions() const
{
    const FySettings settings;
    return fileExtensions(settings.value(Settings::Core::Internal::FFmpegAllExtensions).toBool());
}

bool FFmpegDecoder::supportsRemoteSources() const
{
    return true;
}

bool FFmpegReader::supportsRemoteSources() const
{
    return true;
}

bool FFmpegReader::canReadCover() const
{
    return true;
}

bool FFmpegReader::canWriteMetaData() const
{
    return false;
}

int FFmpegReader::subsongCount() const
{
    return p->m_chapterCount > 1 ? p->m_chapterCount : 1;
}

bool FFmpegReader::init(const AudioSource& source)
{
    return p->setup(source);
}

bool FFmpegReader::readTrack(const AudioSource& source, Track& track)
{
    if(!p->m_context || !p->m_stream.isValid()) {
        return false;
    }

    const auto* avStream = p->m_stream.avStream();
    const auto* codecPar = p->m_stream.avStream()->codecpar;

    const AVCodec* avCodec = avcodec_find_decoder(avStream->codecpar->codec_id);
    if(!avCodec) {
        Utils::printError(u"Could not find a decoder for stream"_s);
        return false;
    }

    CodecContextPtr avCodecContext{avcodec_alloc_context3(avCodec)};
    if(!avCodecContext) {
        Utils::printError(u"Could not allocate context"_s);
        return false;
    }

    if(avCodecContext->codec_type != AVMEDIA_TYPE_AUDIO) {
        return false;
    }

    if(avcodec_parameters_to_context(avCodecContext.get(), avStream->codecpar) < 0) {
        Utils::printError(u"Could not obtain codec parameters"_s);
        return {};
    }

    if(avcodec_open2(avCodecContext.get(), avCodec, nullptr) < 0) {
        Utils::printError(u"Could not initialise codec context"_s);
        return {};
    }

    const auto format = Utils::audioFormatFromCodec(p->m_stream.avStream()->codecpar, avCodecContext->sample_fmt);

    track.setCodec(getCodec(codecPar->codec_id));
    track.setSampleRate(format.sampleRate());
    track.setChannels(format.channelCount());
    track.setBitDepth(format.bitdepth());
    track.setEncoding(isLossless(codecPar->codec_id) ? u"Lossless"_s : u"Lossy"_s);

    if(track.duration() == 0 && (!track.isStream() || (source.device && source.device->size() >= 0))) {
        track.setDuration(streamDurationMs(p->m_context.get(), avStream));
    }

    auto bitrate = static_cast<int>(codecPar->bit_rate / 1000);
    if(bitrate <= 0) {
        bitrate = static_cast<int>(p->m_context->bit_rate / 1000);
    }
    if(bitrate > 0) {
        track.setBitrate(bitrate);
    }

    // Embedded tags on radio streams describe the current track
    if(const auto* device = dynamic_cast<const RemoteStationDevice*>(source.remoteStreamDevice)) {
        if(const auto station = device->stationMetadata()) {
            if(!station->name.isEmpty()) {
                track.setTitle(station->name);
                track.replaceExtraTag(u"STATION"_s, station->name);
            }
            if(!station->genre.isEmpty()) {
                track.setGenres({station->genre});
            }
            if(!station->url.isEmpty()) {
                track.replaceExtraTag(u"URL"_s, station->url);
            }
            return true;
        }
    }

    const auto tagType     = getTagType(source.device);
    const TagPolicy policy = tagPolicy();

    bool readGlobalTagsFromContext{true};
    if(tagType == TagType::APE) {
        if(const auto apeItems = readApeTextItems(source.device); apeItems && !apeItems->empty()) {
            for(const auto& item : *apeItems) {
                parseTagValues(track, tagType, item.key, item.values, TagScope::Global, p->m_chapterCount, policy);
            }
            readGlobalTagsFromContext = false;
        }
    }

    if(readGlobalTagsFromContext) {
        const AVDictionaryEntry* tag{nullptr};
        while((tag = av_dict_get(p->m_context->metadata, "", tag, AV_DICT_IGNORE_SUFFIX))) {
            parseTag(track, tagType, tag, TagScope::Global, p->m_chapterCount, policy);
        }
    }

    const AVDictionaryEntry* streamTag{nullptr};
    while((streamTag = av_dict_get(avStream->metadata, "", streamTag, AV_DICT_IGNORE_SUFFIX))) {
        parseTag(track, tagType, streamTag, TagScope::Track, p->m_chapterCount, policy);
    }

    applyFileProperties(source.device, source.remoteStreamDevice, track);
    if(p->m_ioContextData) {
        applyCodecMetadata(p->m_context.get(), p->m_stream.avStream(), p->m_ioContextData->probeHeader, track);
    }

    const int subsong = track.subsong();
    if(p->m_chapterCount > 1 && subsong >= 0 && subsong < p->m_chapterCount) {
        const AVChapter* chapter = p->m_context->chapters[subsong];

        const auto startMs = static_cast<uint64_t>(av_rescale_q(chapter->start, chapter->time_base, TimeBaseMs));
        const auto endMs   = static_cast<uint64_t>(av_rescale_q(chapter->end, chapter->time_base, TimeBaseMs));

        track.setOffset(startMs);

        // Set default track number before parsing chapter tags
        track.setTrackNumber(QString::number(subsong + 1));

        // Read chapter-level metadata (overrides container tags where defined)
        const AVDictionaryEntry* chapterTag{nullptr};
        while((chapterTag = av_dict_get(chapter->metadata, "", chapterTag, AV_DICT_IGNORE_SUFFIX))) {
            parseTag(track, tagType, chapterTag, TagScope::Track, p->m_chapterCount, policy);
        }

        // Ensure chapter timing and totals are authoritative
        track.setDuration(endMs - startMs);
        track.setTrackTotal(QString::number(p->m_chapterCount));

        track.setIsChapter(true);
    }

    return true;
}

QByteArray FFmpegReader::readCover(const AudioSource& source, const Track& /*track*/, Track::Cover cover)
{
    if(source.device && source.device->isOpen() && !source.device->isSequential()) {
        const int64_t pos         = source.device->pos();
        const QByteArray apeCover = readApeCover(source.device, cover);
        source.device->seek(pos);
        if(!apeCover.isEmpty()) {
            return apeCover;
        }
    }

    if(!p->m_context) {
        return {};
    }

    return findCover(p->m_context.get(), cover);
}

bool FFmpegReader::writeTrack(const AudioSource& /*source*/, const Track& /*track*/, WriteOptions /*options*/)
{
    return false;
}
} // namespace Fooyin
