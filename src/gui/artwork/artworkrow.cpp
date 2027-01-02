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

#include "artworkrow.h"

#include "artworkclipboard.h"
#include "artworksaveutils.h"
#include "internalguisettings.h"

#include <gui/guiconstants.h>
#include <gui/iconloader.h>
#include <gui/widgets/overlaywidget.h>
#include <utils/settings/settingsmanager.h>
#include <utils/stringutils.h>
#include <utils/utils.h>

#include <QBuffer>
#include <QContextMenuEvent>
#include <QCryptographicHash>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QLoggingCategory>
#include <QMenu>
#include <QMimeData>
#include <QMimeDatabase>
#include <QPushButton>

Q_LOGGING_CATEGORY(ARTWORK_ROW, "fy.artworkrow")

using namespace Qt::StringLiterals;

constexpr auto ImageSize = 150;

namespace {
QString droppedImagePath(const QMimeData* mimeData)
{
    const auto urls = mimeData->urls();
    if(urls.size() != 1 || !urls.front().isLocalFile()) {
        return {};
    }

    const QString path = urls.front().toLocalFile();
    const auto suffix  = QFileInfo{path}.suffix().toLower().toLatin1();
    return QImageReader::supportedImageFormats().contains(suffix) ? path : QString{};
}
} // namespace

namespace Fooyin {
ArtworkRow::ArtworkRow(const QString& name, Track::Cover cover, bool readOnly, SettingsManager* settings,
                       QWidget* parent)
    : QWidget{parent}
    , m_settings{settings}
    , m_type{cover}
    , m_name{new QLabel(name, parent)}
    , m_image{new QLabel(parent)}
    , m_details{new QLabel(parent)}
    , m_addButton{new QPushButton(Gui::iconFromTheme(Constants::Icons::Add), tr("Add"), parent)}
    , m_removeButton{new QPushButton(Gui::iconFromTheme(Constants::Icons::Remove), tr("Remove"), parent)}
    , m_readOnly{readOnly}
    , m_status{Status::None}
    , m_multipleImages{false}
    , m_addedCount{0}
    , m_imageCount{0}
{
    setAcceptDrops(!m_readOnly);

    m_image->setFixedSize(ImageSize, ImageSize);
    m_addButton->setFixedSize(ImageSize, ImageSize);
    m_removeButton->setFixedHeight(ImageSize);
    m_removeButton->setFlat(true);
    m_addButton->setDisabled(m_readOnly);
    m_removeButton->setDisabled(m_readOnly);

    m_name->setMinimumWidth(fontMetrics().horizontalAdvance(u" Front Cover"_s));
    m_details->setMinimumWidth(fontMetrics().horizontalAdvance(u"No artwork present"_s));
    m_image->setAlignment(Qt::AlignCenter);

    m_image->hide();
    m_image->setPixmap({});
    m_addButton->show();
    m_details->setText(tr("No artwork present"));
    m_removeButton->hide();

    auto* layout = new QHBoxLayout(this);
    layout->addWidget(m_name);
    layout->addWidget(m_image);
    layout->addWidget(m_addButton);
    layout->addWidget(m_details);
    layout->addWidget(m_removeButton);
    layout->addStretch();

    QObject::connect(m_addButton, &QPushButton::clicked, this, &ArtworkRow::replaceImage);
    QObject::connect(m_removeButton, &QPushButton::clicked, this, &ArtworkRow::removeImage);
}

void ArtworkRow::replaceImage()
{
    QStringList imagePatterns;
    const auto formats = QImageReader::supportedImageFormats();
    for(const QByteArray& format : formats) {
        imagePatterns.emplace_back(u"*.%1"_s.arg(QString::fromLatin1(format)));
    }

    const QString filter   = tr("Images (%1)").arg(imagePatterns.join(u' '));
    const QString filepath = QFileDialog::getOpenFileName(this, tr("Open Image"), QDir::homePath(), filter, nullptr,
                                                          QFileDialog::DontResolveSymlinks);
    if(!filepath.isEmpty()) {
        replaceImageFromFile(filepath);
    }
}

void ArtworkRow::pasteImage()
{
    if(!m_readOnly) {
        insertArtwork(artworkFromClipboard());
    }
}

void ArtworkRow::removeImage()
{
    m_image->hide();
    m_image->setPixmap({});
    m_addButton->show();
    m_removeButton->hide();
    m_details->setText(tr("No artwork present"));
    m_status = (m_status == Status::Added || m_status == Status::Changed ? Status::None : Status::Removed);
    m_imageData.clear();
}

void ArtworkRow::loadImage(const QByteArray& imageData, bool replace)
{
    if(imageData.isEmpty()) {
        if(!replace && !m_imageHash.isEmpty()) {
            m_multipleImages = true;
        }
        ++m_addedCount;
        return;
    }

    if(m_addedCount > 0 && m_imageHash.isEmpty()) {
        m_multipleImages = true;
    }

    if(!replace) {
        ++m_imageCount;
    }

    ++m_addedCount;

    if(m_multipleImages) {
        return;
    }

    QCryptographicHash hash{QCryptographicHash::Sha256};
    hash.addData(imageData);
    const QByteArray imageHash = hash.result();

    if(!replace && !m_imageHash.isEmpty() && m_imageHash != imageHash) {
        m_multipleImages = true;
        return;
    }

    m_imageData = imageData;
    m_imageHash = imageHash;

    const QMimeDatabase mimeDb;
    m_mimeType = mimeDb.mimeTypeForData(m_imageData).name();
}

void ArtworkRow::setLoadedState(const QByteArray& imageData, int imageCount, int trackCount, bool multipleImages)
{
    m_status         = Status::None;
    m_multipleImages = multipleImages;
    m_addedCount     = 0;
    m_imageCount     = imageCount;
    m_imageData      = (m_multipleImages ? QByteArray{} : imageData);

    if(m_imageData.isEmpty()) {
        m_imageHash.clear();
        m_mimeType.clear();
    }
    else {
        QCryptographicHash hash{QCryptographicHash::Sha256};
        hash.addData(m_imageData);
        m_imageHash = hash.result();

        const QMimeDatabase mimeDb;
        m_mimeType = mimeDb.mimeTypeForData(m_imageData).name();
    }

    finalise(trackCount);
}

void ArtworkRow::finalise(int trackCount)
{
    m_addedCount = 0;

    if(m_multipleImages) {
        m_image->setPixmap({});
        m_image->setText(tr("Multiple images"));
        m_details->setText(tr("Artwork found in %Ln file(s)", nullptr, m_imageCount) + u"\n"_s
                           + tr("%Ln file(s) selected", nullptr, trackCount));
        m_image->show();
        m_addButton->hide();
        m_removeButton->show();
    }
    else if(m_imageData.isEmpty()) {
        m_image->hide();
        m_image->setPixmap({});
        m_image->setText({});
        m_addButton->show();
        m_removeButton->hide();
        m_details->setText(tr("No artwork present"));
    }
    else if(!m_imageData.isEmpty()) {
        QBuffer buffer{&m_imageData};
        const QMimeDatabase mimeDb;
        const auto mimeType   = mimeDb.mimeTypeForData(&buffer);
        const auto formatHint = mimeType.preferredSuffix().toLocal8Bit().toLower();

        QImageReader reader{&buffer, formatHint};

        if(!reader.canRead()) {
            qCDebug(ARTWORK_ROW) << "Failed to use format hint" << formatHint << "when trying to load artwork row data";
            reader.setFormat({});
            reader.setDevice(&buffer);
            if(!reader.canRead()) {
                qCWarning(ARTWORK_ROW) << u"Failed to decode artwork row image data (%1): %2"_s.arg(
                    mimeType.name(), reader.errorString());
                return;
            }
        }

        if(reader.canRead()) {
            const auto size = reader.size();
            reader.setScaledSize(m_image->size());
            m_image->setText({});
            m_image->setPixmap(QPixmap::fromImageReader(&reader));
            m_image->show();
            m_addButton->hide();
            m_removeButton->show();

            const QString format     = mimeType.comment();
            const qint64 sizeInKiB   = m_imageData.size() / 1024;
            const QString resolution = u"%1x%2"_s.arg(size.width()).arg(size.height());
            m_details->setText(u"%1 KiB\n%2\n%3"_s.arg(sizeInKiB).arg(resolution, format));
        }
        else {
            m_image->hide();
            m_addButton->show();
            m_details->clear();
        }
    }
}

void ArtworkRow::reset()
{
    m_status = ArtworkRow::Status::None;
}

Track::Cover ArtworkRow::type() const
{
    return m_type;
}

ArtworkRow::Status ArtworkRow::status() const
{
    return m_status;
}

QString ArtworkRow::mimeType() const
{
    return m_mimeType;
}

QByteArray ArtworkRow::image() const
{
    return m_imageData;
}

void ArtworkRow::contextMenuEvent(QContextMenuEvent* event)
{
    const bool hasExistingImage = !m_imageData.isEmpty();
    if(m_readOnly && !hasExistingImage) {
        return;
    }

    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    auto* overlay = new OverlayWidget(parentWidget());
    QObject::connect(menu, &QMenu::aboutToHide, overlay, &QObject::deleteLater);
    overlay->setGeometry(geometry());
    overlay->raise();
    overlay->show();

    if(!m_readOnly) {
        auto* add = new QAction(hasExistingImage ? tr("Replace image") : tr("Add image"), menu);
        QObject::connect(add, &QAction::triggered, this, &ArtworkRow::replaceImage);
        menu->addAction(add);
    }

    auto* copy = menu->addAction(tr("Copy image"));
    copy->setEnabled(hasExistingImage);
    QObject::connect(copy, &QAction::triggered, this,
                     [this] { copyArtworkToClipboard({.mimeType = m_mimeType, .image = m_imageData}); });

    if(!m_readOnly) {
        auto* paste = menu->addAction(tr("Paste image"));
        paste->setEnabled(canPasteArtwork());
        QObject::connect(paste, &QAction::triggered, this, &ArtworkRow::pasteImage);
    }

    if(hasExistingImage) {
        auto* viewFullSize = new QAction(tr("View full size"), menu);
        auto* extractFile  = new QAction(tr("Auto-export to file"), menu);
        auto* extractAs    = new QAction(tr("Export as…"), menu);

        extractFile->setStatusTip(
            tr("Export this embedded artwork to a file in the track directory without prompting"));
        extractAs->setStatusTip(tr("Choose where to export this embedded artwork"));

        QObject::connect(extractFile, &QAction::triggered, this, &ArtworkRow::requestExtract);
        QObject::connect(extractAs, &QAction::triggered, this, &ArtworkRow::requestExtractAs);
        QObject::connect(viewFullSize, &QAction::triggered, this, &ArtworkRow::requestView);

        menu->addAction(viewFullSize);
        menu->addSeparator();
        menu->addAction(extractFile);
        menu->addAction(extractAs);

        if(!m_readOnly) {
            auto* remove = new QAction(tr("Remove"), menu);
            remove->setStatusTip(tr("Remove this artwork"));
            QObject::connect(remove, &QAction::triggered, this, &ArtworkRow::removeImage);
            menu->addAction(remove);
        }
    }

    menu->popup(event->globalPos());
}

void ArtworkRow::dragEnterEvent(QDragEnterEvent* event)
{
    const auto* mimeData = event->mimeData();
    if(event->possibleActions().testFlag(Qt::CopyAction)
       && (hasArtwork(mimeData) || !droppedImagePath(mimeData).isEmpty())) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    }
}

void ArtworkRow::dropEvent(QDropEvent* event)
{
    const auto* mimeData = event->mimeData();
    const QString path   = droppedImagePath(mimeData);
    if(path.isEmpty() ? insertArtwork(artworkFromMimeData(mimeData)) : replaceImageFromFile(path)) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    }
}

bool ArtworkRow::replaceImageFromFile(const QString& filepath)
{
    QFile file{filepath};
    if(!QFileInfo{file}.isFile() || !file.open(QIODevice::ReadOnly)) {
        return false;
    }

    const QByteArray imageData = file.readAll();
    if(QImage::fromData(imageData).isNull()) {
        return false;
    }

    setReplacement(imageData);
    return true;
}

bool ArtworkRow::insertArtwork(const ArtworkResult& artwork)
{
    if(artwork.image.isEmpty()) {
        return false;
    }

    const auto options
        = m_settings->value<Settings::Gui::Internal::ArtworkSaveMethods>().value<ArtworkSaveMethods>().value(m_type);
    const auto result = prepareArtworkForSave(artwork, options.format, options.quality);

    setReplacement(result.image);
    return true;
}

void ArtworkRow::setReplacement(const QByteArray& imageData)
{
    m_multipleImages = false;
    m_status         = (m_imageData.isEmpty() ? Status::Added : Status::Changed);

    loadImage(imageData, true);
    finalise(0);
}
} // namespace Fooyin

#include "moc_artworkrow.cpp"
