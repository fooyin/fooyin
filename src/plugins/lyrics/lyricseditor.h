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

#include "lyrics.h"

#include <core/network/networkaccessmanager.h>
#include <gui/propertiesdialog.h>

#include <QDialog>

#include <utility>
#include <vector>

class QComboBox;
class QGridLayout;
class QLabel;
class QSettings;
class QSlider;
class QSpinBox;
class QSplitter;
class QTextEdit;

namespace Fooyin {
class PlayerController;
class SettingsManager;

namespace Lyrics {
class LyricsEditor : public QWidget
{
    Q_OBJECT

public:
    enum class LayoutMode : uint8_t
    {
        Compact = 0,
        Standalone,
    };

    LyricsEditor(PlayerController* playerController, SettingsManager* settings, QWidget* parent = nullptr);
    LyricsEditor(PlayerController* playerController, SettingsManager* settings, LayoutMode layoutMode,
                 QWidget* parent = nullptr);

    void setTrack(const Track& track);
    void setLyrics(const Lyrics& lyrics);
    void setControlsEnabled(bool enabled);
    void setSaveNotice(const QString& notice, const QString& path);

    [[nodiscard]] QString text() const;
    [[nodiscard]] const Lyrics& currentLyrics() const;
    [[nodiscard]] Lyrics editedLyrics() const;

    void reset();
    void saveState(QSettings& settings) const;
    void restoreState(const QSettings& settings);

    [[nodiscard]] QSize sizeHint() const override;
    bool eventFilter(QObject* watched, QEvent* event) override;

Q_SIGNALS:
    void textEdited();
    void lyricsChanged();
    void resetClicked();

protected:
    void changeEvent(QEvent* event) override;

private:
    struct TimedLine
    {
        uint64_t timestamp;
        int blockNumber;
    };

    [[nodiscard]] int64_t currentOffset() const;
    [[nodiscard]] Lyrics lyricsFromText(const QString& text) const;

    void setupUi();
    void setupCompactUi();
    void setupStandaloneUi();
    void setupConnections();

    void updateTimestampPrecision();
    void updateTimingButtonWidths();
    void updatePlaybackLabelWidths();
    void seek();
    void updateButtons();
    void rebuildTimedLines();
    void updatePlaybackLine();
    void followPlaybackLine();
    void updateHighlightColours();
    void highlightCurrentLine();
    void insertOrUpdateTimestamp();
    void insertOrUpdateTimestampAndGotoNextLine();
    void adjustTimestamp();
    void removeTimestamp();
    void removeAllTimestamps();
    void updateOffsetControl();
    void setOffset(int offset);

    Track m_track;
    Lyrics m_lyrics;
    PlayerController* m_playerController;
    SettingsManager* m_settings;
    LayoutMode m_layoutMode;

    QPushButton* m_playPause;
    QPushButton* m_seek;
    QPushButton* m_reset;
    QPushButton* m_insert;
    QPushButton* m_insertNext;
    QPushButton* m_rewind;
    QPushButton* m_forward;
    QPushButton* m_remove;
    QPushButton* m_removeAll;
    QTextEdit* m_lyricsText;
    QComboBox* m_precision;
    QSpinBox* m_step;
    QSpinBox* m_offset;
    QSplitter* m_splitter;
    QLabel* m_positionLabel;
    QLabel* m_durationLabel;
    QLabel* m_saveNotice;
    QSlider* m_positionSlider;
    QGridLayout* m_adjustmentLayout;
    QGridLayout* m_compactTimingLayout;
    QColor m_currentLineColour;
    QColor m_playbackLineColour;
    std::vector<TimedLine> m_timedLines;
    std::pair<size_t, size_t> m_playbackRange;
};
} // namespace Lyrics
} // namespace Fooyin
