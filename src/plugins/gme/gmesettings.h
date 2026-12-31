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

#include <core/coresettings.h>

#include <QDialog>

#include <memory>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QSpinBox;

namespace Fooyin {
class SliderEditor;

namespace Gme {
class GmeChannelNotifier;

class GmeSettings : public QDialog
{
    Q_OBJECT

public:
    explicit GmeSettings(std::shared_ptr<GmeChannelNotifier> notifier, QWidget* parent = nullptr);

    void accept() override;

private:
    QGroupBox* createPlaybackGroup();
    void setupEffects();
    void previewEffects();

    std::shared_ptr<GmeChannelNotifier> m_notifier;
    FySettings m_settings;
    QDoubleSpinBox* m_maxLength;
    QSpinBox* m_loopCount;
    QSpinBox* m_fadeLength;
    QCheckBox* m_fadeNonLoopingTracks;
    QComboBox* m_sampleRate;
    QCheckBox* m_accurateEmulation;
    QCheckBox* m_ignoreNsfePlaylists;
    QCheckBox* m_disableSpcEcho;
    QGroupBox* m_effects;
    SliderEditor* m_bass;
    SliderEditor* m_treble;
    SliderEditor* m_stereoDepth;
};
} // namespace Gme
} // namespace Fooyin
