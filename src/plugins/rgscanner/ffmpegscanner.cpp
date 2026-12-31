/*
 * Fooyin
 * Copyright © 2024, Luke Taylor <luket@pm.me>
 * Copyright © 2024, Gustav Oechler <gustavoechler@gmail.com>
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

#include "ffmpegscanner.h"

#include <core/constants.h>
#include <core/coresettings.h>
#include <core/engine/input/archiveinput.h>
#include <core/engine/input/ffmpeg/ffmpeginput.h>
#include <core/engine/input/ffmpeg/ffmpegutils.h>
#include <core/track.h>
#include <utils/settings/settingsmanager.h>

#if defined(__GNUG__)
#pragma GCC diagnostic ignored "-Wold-style-cast"
#elif defined(__clang__)
#pragma clang diagnostic ignored "-Wold-style-cast"
#endif

extern "C"
{
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersrc.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
}

#include <QDebug>
#include <QFile>
#include <QFuture>
#include <QFutureWatcher>
#include <QLoggingCategory>
#include <QString>
#include <QtConcurrentMap>

#include <ranges>

Q_LOGGING_CATEGORY(REPLAYGAIN, "fy.ffmpegscanner")

using namespace Qt::StringLiterals;

constexpr auto FrameFlags   = AV_BUFFERSRC_FLAG_KEEP_REF | AV_BUFFERSRC_FLAG_NO_CHECK_FORMAT | AV_BUFFERSRC_FLAG_PUSH;
constexpr auto DecoderFlags = Fooyin::AudioDecoder::NoSeeking | Fooyin::AudioDecoder::NoLooping;

namespace {
bool storesReplayGainPeak(const Fooyin::Track& track)
{
    return !track.isOpus();
}

void clearReplayGain(Fooyin::TrackList& tracks)
{
    for(Fooyin::Track& track : tracks) {
        track.clearRGInfo();
    }
}

struct FilterGraphDeleter
{
    void operator()(AVFilterGraph* graph) const
    {
        if(graph) {
            avfilter_graph_free(&graph);
        }
    }
};
using FilterGraphPtr = std::unique_ptr<AVFilterGraph, FilterGraphDeleter>;

struct ReplayGainResult
{
    double gain{Fooyin::Constants::InvalidGain};
    double peak{Fooyin::Constants::InvalidPeak};
};

struct ReplayGainFilter
{
    AVFilterContext* filterContext{nullptr};
    FilterGraphPtr filterGraph;
};

struct FFmpegContext
{
    explicit FFmpegContext(bool truePeak_)
        : truePeak{truePeak_}
    { }

    ~FFmpegContext()
    {
        decoder.stop();
        trackFilter.filterContext = nullptr;
        albumFilter.filterContext = nullptr;
    }

    Fooyin::AudioFormat format;
    Fooyin::LoadedSource input;
    Fooyin::FFmpegDecoder decoder;
    ReplayGainFilter albumFilter;
    ReplayGainFilter trackFilter;
    bool truePeak{false};
};

bool finishFilter(AVFilterContext* filter)
{
    return av_buffersrc_add_frame_flags(filter, nullptr, FrameFlags) >= 0;
}

ReplayGainResult extractRGValues(AVFilterGraph* graph, bool truePeak)
{
    ReplayGainResult result;

    av_opt_get_double(graph->filters[1], "integrated", AV_OPT_SEARCH_CHILDREN, &result.gain);
    av_opt_get_double(graph->filters[1], truePeak ? "true_peak" : "sample_peak", AV_OPT_SEARCH_CHILDREN, &result.peak);
    result.gain = -18.0 - result.gain; // TODO - newer standard uses 23.0 as reference. make configurable?
    result.peak = std::pow(10, result.peak / 20.0);

    return result;
}

ReplayGainFilter initialiseRGFilter(const Fooyin::AudioFormat& format, bool isPlanar, bool truePeak)
{
    int rc{0};
    ReplayGainFilter filter;

    AVFilterGraph* filterGraph = avfilter_graph_alloc();
    if(!filterGraph) {
        qCWarning(REPLAYGAIN, "Unable to allocate filter graph");
        return {};
    }
    filter.filterGraph.reset(filterGraph);

    const auto sampleFmt  = format.sampleFormat();
    const auto sampleRate = format.sampleRate();

    const auto sampleFmtName = std::string{av_get_sample_fmt_name(Fooyin::Utils::sampleFormat(sampleFmt, isPlanar))};
    const auto args          = QString{u"time_base=%1/%2:sample_rate=%2:sample_fmt=%3:channel_layout=0x%4"_s}
                                   .arg(1)
                                   .arg(sampleRate)
                                   .arg(QString::fromStdString(sampleFmtName))
                                   .arg(AV_CH_LAYOUT_STEREO, 0, 16);

    // Allocate and configure filter
    AVFilterContext* filterCtx{nullptr};
    rc = avfilter_graph_create_filter(&filterCtx, avfilter_get_by_name("abuffer"), "in", args.toUtf8().constData(),
                                      nullptr, filterGraph);
    if(rc < 0) {
        Fooyin::Utils::printError(rc);
        return {};
    }
    filter.filterContext = filterCtx;

    // Add ebur128 graph
    AVFilterInOut* outputs = avfilter_inout_alloc();
    if(!outputs) {
        qCWarning(REPLAYGAIN, "Unable to allocate filter output");
        return {};
    }
    outputs->name       = av_strdup("in");
    outputs->filter_ctx = filterCtx;
    outputs->pad_idx    = 0;
    outputs->next       = nullptr;

    AVFilterInOut* inputs   = nullptr;
    const auto filterParams = QString{u"ebur128=peak=%1,anullsink"_s}.arg(truePeak ? "true"_L1 : "sample"_L1);
    rc = avfilter_graph_parse(filterGraph, filterParams.toUtf8().constData(), inputs, outputs, nullptr);
    if(rc < 0) {
        Fooyin::Utils::printError(rc);
        return {};
    }

    rc = avfilter_graph_config(filterGraph, nullptr);
    if(rc < 0) {
        Fooyin::Utils::printError(rc);
        return {};
    }

    return filter;
}

bool setupTrack(FFmpegContext& context, const Fooyin::Track& track, const Fooyin::AudioLoader& loader)
{
    context.decoder.stop();
    context.input = {};

    auto& input{context.input};
    if(track.isInArchive()) {
        if(!Fooyin::openArchiveSource(input, loader, track.archivePath(), track.pathInArchive())) {
            return false;
        }
    }
    else {
        input.device = std::make_unique<QFile>(track.filepath());
        if(!input.device->open(QIODevice::ReadOnly)) {
            return false;
        }
        input.source.filepath = track.filepath();
        input.rebind();
    }

    const auto format = context.decoder.init(input.source, track, DecoderFlags);
    if(!format) {
        return false;
    }

    context.format = *format;
    context.trackFilter
        = initialiseRGFilter(context.format, context.decoder.isPlanar().value_or(false), context.truePeak);
    if(!context.trackFilter.filterContext || !context.trackFilter.filterGraph) {
        return false;
    }

    context.decoder.start();

    return true;
}

ReplayGainResult handleTrack(FFmpegContext& context, bool inAlbum)
{
    int rc{0};
    Fooyin::Frame frame;

    while((frame = context.decoder.readFrame()).isValid()) {
        rc = av_buffersrc_add_frame_flags(context.trackFilter.filterContext, frame.avFrame(), FrameFlags);
        if(rc < 0) {
            Fooyin::Utils::printError(rc);
            break;
        }
        if(inAlbum) {
            rc = av_buffersrc_add_frame_flags(context.albumFilter.filterContext, frame.avFrame(), FrameFlags);
            if(rc < 0) {
                Fooyin::Utils::printError(rc);
                break;
            }
        }
    }

    if(!finishFilter(context.trackFilter.filterContext)) {
        return {};
    }

    return extractRGValues(context.trackFilter.filterGraph.get(), context.truePeak);
}
} // namespace

namespace Fooyin::RGScanner {
class FFmpegReplayGainPrivate
{
public:
    explicit FFmpegReplayGainPrivate(FFmpegScanner* self, std::shared_ptr<AudioLoader> audioLoader);

    void scanAlbum(FFmpegContext& context, TrackList& tracks, std::stop_token token) const;

    FFmpegScanner* m_self;
    std::shared_ptr<AudioLoader> m_audioLoader;

    TrackList m_tracks;
    TrackList m_scannedTracks;
    QFutureWatcher<void>* m_future{nullptr};
    int m_logLevel{av_log_get_level()};
    Albums m_albums;
};

FFmpegReplayGainPrivate::FFmpegReplayGainPrivate(FFmpegScanner* self, std::shared_ptr<AudioLoader> audioLoader)
    : m_self{self}
    , m_audioLoader{std::move(audioLoader)}
{
    av_log_set_level(AV_LOG_QUIET);
}

void FFmpegReplayGainPrivate::scanAlbum(FFmpegContext& context, TrackList& tracks, std::stop_token token) const
{
    if(!m_self->mayRun(token)) {
        return;
    }

    for(Track& track : tracks) {
        if(!m_self->mayRun(token)) {
            return;
        }
        QMetaObject::invokeMethod(
            m_self, [this, filepath = track.prettyFilepath()] { Q_EMIT m_self->startingCalculation(filepath); });

        if(setupTrack(context, track, *m_audioLoader)) {
            if(!context.albumFilter.filterGraph) {
                context.albumFilter
                    = initialiseRGFilter(context.format, context.decoder.isPlanar().value_or(false), context.truePeak);
                if(!context.albumFilter.filterContext || !context.albumFilter.filterGraph) {
                    return;
                }
            }

            const ReplayGainResult trackResult = handleTrack(context, true);
            track.setRGTrackGain(static_cast<float>(trackResult.gain));
            if(storesReplayGainPeak(track)) {
                track.setRGTrackPeak(static_cast<float>(trackResult.peak));
            }
        }
    }

    if(!context.albumFilter.filterContext || !finishFilter(context.albumFilter.filterContext)) {
        return;
    }

    const auto albumResult = extractRGValues(context.albumFilter.filterGraph.get(), context.truePeak);

    for(Track& track : tracks) {
        track.setRGAlbumGain(static_cast<float>(albumResult.gain));
        if(storesReplayGainPeak(track)) {
            track.setRGAlbumPeak(static_cast<float>(albumResult.peak));
        }
    }
}

FFmpegScanner::FFmpegScanner(std::shared_ptr<AudioLoader> audioLoader, QObject* parent)
    : RGWorker{parent}
    , p{std::make_unique<FFmpegReplayGainPrivate>(this, std::move(audioLoader))}
{ }

void FFmpegScanner::closeThread()
{
    RGWorker::closeThread();

    QMetaObject::invokeMethod(this, [this] {
        if(p->m_future) {
            p->m_future->cancel();
            p->m_future->waitForFinished();
        }
        Q_EMIT closed();
    });
}

FFmpegScanner::~FFmpegScanner()
{
    av_log_set_level(p->m_logLevel);
};

void FFmpegScanner::calculatePerTrack(const TrackList& tracks, bool truePeak, std::stop_token token)
{
    if(!startWork(token)) {
        Q_EMIT finished();
        return;
    }

    qCDebug(FFMPEG) << "Calculating RG using ffmpeg for" << tracks.size() << "tracks";

    p->m_future = new QFutureWatcher<void>(this);

    p->m_tracks        = tracks;
    p->m_scannedTracks = tracks;
    clearReplayGain(p->m_scannedTracks);

    QObject::connect(p->m_future, &QFutureWatcher<void>::progressValueChanged, this, [this](const int val) {
        if(val >= 0 && std::cmp_less(val, p->m_tracks.size())) {
            Q_EMIT startingCalculation(p->m_tracks.at(val).prettyFilepath());
        }
    });

    auto future = QtConcurrent::map(p->m_scannedTracks, [this, truePeak, token](Track& track) {
        if(!mayRun(token)) {
            return;
        }
        FFmpegContext context{truePeak};

        if(setupTrack(context, track, *p->m_audioLoader)) {
            const ReplayGainResult result = handleTrack(context, false);
            track.setRGTrackGain(static_cast<float>(result.gain));
            if(storesReplayGainPeak(track)) {
                track.setRGTrackPeak(static_cast<float>(result.peak));
            }
        }
    });

    p->m_future->setFuture(future);

    future.then(this, [this, token] {
        if(mayRun(token)) {
            qCDebug(FFMPEG) << "Finished calculating RG for" << p->m_scannedTracks.size() << "tracks";
            Q_EMIT calculationFinished(p->m_scannedTracks);
        }

        Q_EMIT finished();
        setState(Idle);
    });
}

void FFmpegScanner::calculateAsAlbum(const TrackList& tracks, bool truePeak, std::stop_token token)
{
    if(!startWork(token)) {
        Q_EMIT finished();
        return;
    }

    qCDebug(FFMPEG) << "Calculating RG using ffmpeg for" << tracks.size() << "tracks";

    FFmpegContext context{truePeak};

    TrackList scannedTracks{tracks};
    clearReplayGain(scannedTracks);
    p->scanAlbum(context, scannedTracks, token);

    if(mayRun(token)) {
        qCDebug(FFMPEG) << "Finished calculating RG for" << p->m_scannedTracks.size() << "tracks";
        Q_EMIT calculationFinished(scannedTracks);
    }

    Q_EMIT finished();
    setState(Idle);
}

void FFmpegScanner::calculateByAlbumTags(Albums albums, bool truePeak, std::stop_token token)
{
    if(!startWork(token)) {
        Q_EMIT finished();
        return;
    }

    qCDebug(FFMPEG) << "Calculating RG using ffmpeg for" << albums.size() << "albums";
    p->m_future = new QFutureWatcher<void>(this);
    p->m_scannedTracks.clear();
    p->m_albums = std::move(albums);

    auto future = QtConcurrent::map(p->m_albums, [this, truePeak, token](auto& album) {
        FFmpegContext context{truePeak};
        p->scanAlbum(context, album.second, token);
    });

    p->m_future->setFuture(future);

    future.then(this, [this, token] {
        if(mayRun(token)) {
            for(const auto& album : p->m_albums | std::views::values) {
                p->m_scannedTracks.insert(p->m_scannedTracks.end(), album.cbegin(), album.cend());
            }
            qCDebug(FFMPEG) << "Finished calculating RG for" << p->m_scannedTracks.size() << "tracks";
            Q_EMIT calculationFinished(p->m_scannedTracks);
        }

        Q_EMIT finished();
        setState(Idle);
    });
}
} // namespace Fooyin::RGScanner
