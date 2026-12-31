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

#include <core/track.h>

#include <QWidget>

class QLabel;
class QPushButton;

namespace Fooyin {
struct ArtworkResult;
class SettingsManager;

class ArtworkRow : public QWidget
{
    Q_OBJECT

public:
    enum class Status : uint8_t
    {
        None,
        Added,
        Changed,
        Removed
    };

    explicit ArtworkRow(const QString& name, Track::Cover cover, bool readOnly, SettingsManager* settings,
                        QWidget* parent);

    void replaceImage();
    void pasteImage();
    void removeImage();

    void loadImage(const QByteArray& imageData, bool replace = false);
    void setLoadedState(const QByteArray& imageData, int imageCount, int trackCount, bool multipleImages);
    void finalise(int trackCount);
    void reset();

    [[nodiscard]] Track::Cover type() const;
    [[nodiscard]] Status status() const;
    [[nodiscard]] QString mimeType() const;
    [[nodiscard]] QByteArray image() const;

Q_SIGNALS:
    void requestView();
    void requestExtract();
    void requestExtractAs();

protected:
    void contextMenuEvent(QContextMenuEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    bool replaceImageFromFile(const QString& filepath);
    bool insertArtwork(const ArtworkResult& artwork);
    void setReplacement(const QByteArray& imageData);

    SettingsManager* m_settings;
    Track::Cover m_type;
    QLabel* m_name;
    QLabel* m_image;
    QLabel* m_details;
    QPushButton* m_addButton;
    QPushButton* m_removeButton;

    bool m_readOnly;
    Status m_status;
    QByteArray m_imageData;
    QByteArray m_imageHash;
    QString m_mimeType;

    bool m_multipleImages;
    int m_addedCount;
    int m_imageCount;
};
} // namespace Fooyin
