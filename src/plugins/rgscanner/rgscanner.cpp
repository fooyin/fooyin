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

#include "rgscanner.h"

#include "ffmpegscanner.h"
#include "rgscannerdefs.h"

#ifdef HAVE_EBUR128
#include "ebur128scanner.h"
#endif

#include <core/coresettings.h>
#include <core/scripting/scriptparser.h>

#include <ranges>

using namespace Qt::StringLiterals;

namespace Fooyin::RGScanner {
RGWorker::RGWorker(QObject* parent)
    : Worker{parent}
{ }

RGScanner::RGScanner(const std::shared_ptr<AudioLoader>& audioLoader, QObject* parent)
    : QObject{parent}
{
    const FySettings settings;
    const auto scanner = settings.value(ScannerOption, u"libebur128"_s).toString();

#ifdef HAVE_EBUR128
    if(scanner == "libebur128"_L1) {
        m_worker = std::make_unique<Ebur128Scanner>(audioLoader);
    }
    else {
        m_worker = std::make_unique<FFmpegScanner>(audioLoader);
    }
#else
    m_worker = std::make_unique<FFmpegScanner>(audioLoader);
#endif

    m_worker->moveToThread(&m_scanThread);
    m_scanThread.start();

    QObject::connect(m_worker.get(), &RGWorker::startingCalculation, this, &RGScanner::startingCalculation);
    QObject::connect(m_worker.get(), &RGWorker::calculationFinished, this, &RGScanner::calculationFinished);
    QObject::connect(m_worker.get(), &RGWorker::closed, &m_scanThread, &QThread::quit, Qt::DirectConnection);
    QObject::connect(m_worker.get(), &RGWorker::closed, this, &RGScanner::deleteLater);
}

RGScanner::~RGScanner()
{
    if(!m_worker->closing()) {
        m_worker->closeThread();
    }
    m_scanThread.wait();
}

void RGScanner::close()
{
    m_worker->closeThread();
}

QStringList RGScanner::scannerNames()
{
    QStringList scanners{
        u"FFmpeg"_s,
#ifdef HAVE_EBUR128
        u"libebur128"_s,
#endif
    };
    return scanners;
}

void RGScanner::calculatePerTrack(const TrackList& tracks)
{
    QMetaObject::invokeMethod(m_worker.get(), [this, tracks, token = m_worker->prepareWork()] {
        const FySettings settings;
        m_worker->calculatePerTrack(tracks, settings.value(TruePeakSetting, false).toBool(), token);
    });
}

void RGScanner::calculateAsAlbum(const TrackList& tracks)
{
    QMetaObject::invokeMethod(m_worker.get(), [this, tracks, token = m_worker->prepareWork()] {
        const FySettings settings;
        m_worker->calculateAsAlbum(tracks, settings.value(TruePeakSetting, false).toBool(), token);
    });
}

void RGScanner::calculateByAlbumTags(const TrackList& tracks, std::function<bool(const Track&)> needsScan)
{
    QMetaObject::invokeMethod(
        m_worker.get(), [this, tracks, needsScan = std::move(needsScan), token = m_worker->prepareWork()] {
            const FySettings settings;
            ScriptParser parser;
            const auto script = parser.parse(
                settings.value(AlbumGroupScriptSetting, QString::fromLatin1(DefaultAlbumGroupScript)).toString());

            Albums albums;
            for(const auto& track : tracks) {
                if(token.stop_requested()) {
                    return;
                }
                albums[parser.evaluate(script, track)].push_back(track);
            }

            // Album gain and peak must include every track in each affected album
            if(needsScan) {
                int skipped{0};
                std::erase_if(albums, [&](const auto& entry) {
                    if(std::ranges::any_of(entry.second, std::cref(needsScan))) {
                        return false;
                    }
                    skipped += static_cast<int>(entry.second.size());
                    return true;
                });
                Q_EMIT tracksSkipped(skipped);
            }

            for(auto& album : albums | std::views::values) {
                for(auto& track : album) {
                    track.clearRGInfo();
                }
            }

            m_worker->calculateByAlbumTags(std::move(albums), settings.value(TruePeakSetting, false).toBool(), token);
        });
}
} // namespace Fooyin::RGScanner

#include "moc_rgscanner.cpp"
