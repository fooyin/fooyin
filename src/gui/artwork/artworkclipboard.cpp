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

#include "artworkclipboard.h"

#include <QBuffer>
#include <QClipboard>
#include <QGuiApplication>
#include <QImage>
#include <QImageReader>
#include <QMimeData>
#include <QMimeDatabase>

using namespace Qt::StringLiterals;

namespace Fooyin {
bool hasArtwork(const QMimeData* mimeData)
{
    if(!mimeData) {
        return false;
    }

    if(mimeData->hasImage()) {
        return true;
    }

    const auto imageTypes = QImageReader::supportedMimeTypes();
    return std::ranges::any_of(mimeData->formats(),
                               [&imageTypes](const QString& format) { return imageTypes.contains(format.toLatin1()); });
}

ArtworkResult artworkFromMimeData(const QMimeData* mimeData)
{
    if(!mimeData) {
        return {};
    }

    const auto imageTypes = QImageReader::supportedMimeTypes();
    for(const QString& format : mimeData->formats()) {
        if(imageTypes.contains(format.toLatin1())) {
            if(const QByteArray data = mimeData->data(format); !QImage::fromData(data).isNull()) {
                return {.mimeType = QMimeDatabase{}.mimeTypeForData(data).name(), .image = data};
            }
        }
    }

    const auto image = qvariant_cast<QImage>(mimeData->imageData());
    if(image.isNull()) {
        return {};
    }

    QByteArray data;
    QBuffer buffer{&data};
    if(!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")) {
        return {};
    }

    return {.mimeType = u"image/png"_s, .image = data};
}

bool canPasteArtwork()
{
    return hasArtwork(QGuiApplication::clipboard()->mimeData());
}

ArtworkResult artworkFromClipboard()
{
    return artworkFromMimeData(QGuiApplication::clipboard()->mimeData());
}

void copyArtworkToClipboard(const ArtworkResult& artwork)
{
    const QImage image = QImage::fromData(artwork.image);
    if(image.isNull()) {
        return;
    }

    auto* mimeData = new QMimeData;
    mimeData->setData(QMimeDatabase{}.mimeTypeForData(artwork.image).name(), artwork.image);
    mimeData->setImageData(image);
    QGuiApplication::clipboard()->setMimeData(mimeData);
}
} // namespace Fooyin
