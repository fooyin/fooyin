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

#pragma once

#include <core/engine/audioloader.h>
#include <core/track.h>
#include <utils/worker.h>

#include <QObject>
#include <QThread>

#include <functional>
#include <unordered_map>

namespace Fooyin::RGScanner {
using Albums = std::unordered_map<QString, TrackList>;

class RGWorker : public Worker
{
    Q_OBJECT

public:
    explicit RGWorker(QObject* parent = nullptr);

    virtual void calculatePerTrack(const TrackList& tracks, bool truePeak, std::stop_token token) = 0;
    virtual void calculateAsAlbum(const TrackList& tracks, bool truePeak, std::stop_token token)  = 0;
    virtual void calculateByAlbumTags(Albums albums, bool truePeak, std::stop_token token)        = 0;

Q_SIGNALS:
    void startingCalculation(const QString& filepath);
    void calculationFinished(const Fooyin::TrackList& tracks);
    void closed();
};

class RGScanner : public QObject
{
    Q_OBJECT

public:
    explicit RGScanner(const std::shared_ptr<AudioLoader>& audioLoader, QObject* parent = nullptr);
    ~RGScanner() override;

    void close();

    static QStringList scannerNames();

    void calculatePerTrack(const TrackList& tracks);
    void calculateAsAlbum(const TrackList& tracks);
    void calculateByAlbumTags(const TrackList& tracks, std::function<bool(const Track&)> needsScan = {});

Q_SIGNALS:
    void startingCalculation(const QString& filepath);
    void calculationFinished(const Fooyin::TrackList& tracks);
    void tracksSkipped(int count);

private:
    QThread m_scanThread;
    std::unique_ptr<RGWorker> m_worker;
};
} // namespace Fooyin::RGScanner
