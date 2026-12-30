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

#pragma once

#include "cdburnimage.h"

#include <core/library/musiclibrary.h>
#include <core/track.h>

#include <QDialog>
#include <QFutureWatcher>
#include <QPromise>

#include <memory>
#include <optional>
#include <stop_token>

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QLabel;
class QMimeData;
class QProgressBar;
class QPushButton;
class QSpinBox;

namespace Fooyin {
class AudioLoader;
class ConversionController;
class ConversionService;

namespace Cdda {
enum class CdEraseMode : uint8_t;
class BurnTrackModel;
class BurnTrackView;
class CdDriveManager;

class BurnAudioCdDialog : public QDialog
{
    Q_OBJECT

public:
    BurnAudioCdDialog(std::shared_ptr<CdDriveManager> manager, std::shared_ptr<AudioLoader> loader,
                      ConversionService* conversion, MusicLibrary* library, QWidget* parent);
    ~BurnAudioCdDialog() override;

    [[nodiscard]] bool canAddTracks() const;
    void addTracks(const TrackList& tracks);

    void reject() override;

private:
    void saveState();
    void restoreState();
    void insertTracks(int row, const TrackList& tracks);
    void handleDrop(int row, const QMimeData* mimeData);
    void refreshDrives();
    void inspectDrive();
    void updateEstimate();
    void setProcessingEnabled(bool enabled);
    void prepareImage();
    void cancelPreparation();
    void editCdText();
    void eraseDisc();
    void confirmErase();
    void burnDisc(bool simulate);
    void beginDriveOperation();
    void cancelWrite();
    void finishDriveOperation();

    std::shared_ptr<CdDriveManager> m_manager;
    std::shared_ptr<AudioLoader> m_loader;
    ConversionController* m_converter;
    MusicLibrary* m_library;
    BurnTrackModel* m_tracks;
    BurnTrackView* m_table;
    QLabel* m_trackCount;
    QProgressBar* m_capacity;
    std::optional<ScanRequest> m_scan;
    TrackList m_scanned;
    QString m_scanError;
    int m_scanRow;
    std::shared_ptr<CdBurnImage> m_image;
    std::stop_source m_stop;
    QString m_preferredDrive;
    QComboBox* m_drives;
    QPushButton* m_refresh;
    QPushButton* m_erase;
    QLabel* m_media;
    QSpinBox* m_pause;
    QComboBox* m_writer;
    QComboBox* m_speed;
    QComboBox* m_replayGain;
    QComboBox* m_dsp;
    QCheckBox* m_cdText;
    QPushButton* m_editText;
    QCheckBox* m_eject;
    QLabel* m_estimate;
    QPushButton* m_prepare;
    QPushButton* m_simulate;
    QPushButton* m_burn;
    QDialogButtonBox* m_buttons;
    QLabel* m_status;
    QProgressBar* m_progress;
    QFutureWatcher<CdBurnResult>* m_preparation;
    QFutureWatcher<QString>* m_operation;
    std::optional<QPromise<CdEraseMode>> m_eraseDecision;
    int m_capacitySectors;
    bool m_closeAfterPreparation;
    bool m_simulating;
    bool m_hasCdrdao;
};
} // namespace Cdda
} // namespace Fooyin
