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

#include "gmesettings.h"

#include "gmedefs.h"
#include "gmeinput.h"

#include <gui/widgets/slidereditor.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>

using namespace Qt::StringLiterals;

namespace Fooyin::Gme {
GmeSettings::GmeSettings(std::shared_ptr<GmeChannelNotifier> notifier, QWidget* parent)
    : QDialog{parent}
    , m_notifier{std::move(notifier)}
    , m_maxLength{new QDoubleSpinBox(this)}
    , m_loopCount{new QSpinBox(this)}
    , m_fadeLength{new QSpinBox(this)}
    , m_fadeNonLoopingTracks{new QCheckBox(tr("Fade non-looping tracks"), this)}
    , m_sampleRate{new QComboBox(this)}
    , m_accurateEmulation{new QCheckBox(tr("Accurate emulation"), this)}
    , m_ignoreNsfePlaylists{new QCheckBox(tr("Ignore NSFE playlists"), this)}
    , m_disableSpcEcho{new QCheckBox(tr("Disable SPC echo"), this)}
    , m_effects{new QGroupBox(tr("Effects"), this)}
    , m_bass{new SliderEditor(tr("Bass"), m_effects)}
    , m_treble{new SliderEditor(tr("Treble"), m_effects)}
    , m_stereoDepth{new SliderEditor(tr("Stereo echo depth"), m_effects)}
{
    setWindowTitle(tr("GME Settings"));

    auto* reset = new QPushButton(tr("Restore defaults"), this);
    reset->setAutoDefault(false);
    QObject::connect(reset, &QPushButton::clicked, this, [this] {
        m_maxLength->setValue(DefaultLengthMinutes);
        m_loopCount->setValue(DefaultLoopCount);
        m_fadeLength->setValue(DefaultFadeLength);
        m_fadeNonLoopingTracks->setChecked(DefaultFadeNonLoopingTracks);

        m_sampleRate->setCurrentIndex(m_sampleRate->findData(DefaultSampleRate));
        m_accurateEmulation->setChecked(true);
        m_ignoreNsfePlaylists->setChecked(false);

        const QSignalBlocker echoBlocker{m_disableSpcEcho};
        const QSignalBlocker effectsBlocker{m_effects};
        m_disableSpcEcho->setChecked(false);
        m_effects->setChecked(false);
        m_bass->setValue(0);
        m_treble->setValue(0);
        m_stereoDepth->setValue(0);
        previewEffects();
    });

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    QObject::connect(buttons, &QDialogButtonBox::accepted, this, &GmeSettings::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, this, &GmeSettings::reject);

    auto* lengthGroup  = new QGroupBox(tr("Length"), this);
    auto* lengthLayout = new QGridLayout(lengthGroup);

    auto* defaultLengthLabel = new QLabel(tr("Default length") + u":"_s, this);

    m_maxLength->setRange(1.0, 60.0);
    m_maxLength->setSingleStep(0.5);
    m_maxLength->setSuffix(u" min"_s);

    auto* loopLabel = new QLabel(tr("Loop count") + u":"_s, this);

    m_loopCount->setRange(1, 16);
    m_loopCount->setSingleStep(1);
    auto* fadeLabel = new QLabel(tr("Fade length") + u":"_s, this);

    m_fadeLength->setRange(0, 10000);
    m_fadeLength->setSingleStep(500);
    m_fadeLength->setSuffix(u" ms"_s);

    int row{0};
    lengthLayout->addWidget(defaultLengthLabel, row, 0);
    lengthLayout->addWidget(m_maxLength, row++, 1);
    lengthLayout->addWidget(loopLabel, row, 0);
    lengthLayout->addWidget(m_loopCount, row++, 1);
    lengthLayout->addWidget(fadeLabel, row, 0);
    lengthLayout->addWidget(m_fadeLength, row++, 1);
    lengthLayout->addWidget(m_fadeNonLoopingTracks, row++, 0, 1, 2);
    lengthLayout->setColumnStretch(3, 1);
    lengthLayout->setRowStretch(row++, 1);

    auto* playbackGroup = createPlaybackGroup();
    setupEffects();

    auto* layout = new QGridLayout(this);
    layout->setSizeConstraint(QLayout::SetFixedSize);

    row = 0;
    layout->addWidget(lengthGroup, row, 0);
    layout->addWidget(playbackGroup, row++, 1);
    layout->addWidget(m_effects, row++, 0, 1, 2);
    layout->addWidget(reset, row, 0, Qt::AlignLeft);
    layout->addWidget(buttons, row++, 1, Qt::AlignRight);

    m_maxLength->setValue(m_settings.value(DefaultLength, DefaultLengthMinutes).toDouble());
    m_loopCount->setValue(m_settings.value(LoopCount, DefaultLoopCount).toInt());
    m_fadeLength->setValue(m_settings.value(FadeLength, DefaultFadeLength).toInt());
    m_fadeNonLoopingTracks->setChecked(m_settings.value(FadeNonLoopingTracks, DefaultFadeNonLoopingTracks).toBool());

#if defined(GME_VERSION) && GME_VERSION < 0x000604
    fadeLabel->setVisible(false);
    m_fadeLength->setVisible(false);
    m_fadeNonLoopingTracks->setVisible(false);
#endif

    QObject::connect(m_effects, &QGroupBox::toggled, this, &GmeSettings::previewEffects);
    QObject::connect(m_disableSpcEcho, &QCheckBox::toggled, this, &GmeSettings::previewEffects);
    for(const auto* slider : {m_bass, m_treble, m_stereoDepth}) {
        QObject::connect(slider, &SliderEditor::valueChanged, this, &GmeSettings::previewEffects);
    }
    QObject::connect(this, &QDialog::rejected, this, [this] {
        m_notifier->effects.store(GmeEffects::fromSettings(m_settings), std::memory_order_relaxed);
    });
}

void GmeSettings::accept()
{
    m_settings.setValue(DefaultLength, m_maxLength->value());
    m_settings.setValue(LoopCount, m_loopCount->value());
    m_settings.setValue(FadeLength, m_fadeLength->value());
    m_settings.setValue(FadeNonLoopingTracks, m_fadeNonLoopingTracks->isChecked());

    m_settings.setValue(SampleRate, m_sampleRate->currentData());
    m_settings.setValue(AccurateEmulation, m_accurateEmulation->isChecked());
    m_settings.setValue(IgnoreNsfePlaylists, m_ignoreNsfePlaylists->isChecked());
#if defined(GME_VERSION) && GME_VERSION >= 0x000604
    m_settings.setValue(DisableSpcEcho, m_disableSpcEcho->isChecked());
#endif
    m_settings.setValue(EffectsEnabled, m_effects->isChecked());
    m_settings.setValue(Bass, m_bass->value());
    m_settings.setValue(Treble, m_treble->value());
    m_settings.setValue(StereoDepth, m_stereoDepth->value());

    previewEffects();
    done(Accepted);
}

QGroupBox* GmeSettings::createPlaybackGroup()
{
    for(const int rate : SampleRates) {
        m_sampleRate->addItem(QString::number(rate) + u" Hz"_s, rate);
    }
    const int index = m_sampleRate->findData(m_settings.value(SampleRate, DefaultSampleRate).toInt());
    m_sampleRate->setCurrentIndex(index >= 0 ? index : m_sampleRate->findData(DefaultSampleRate));
    m_accurateEmulation->setChecked(m_settings.value(AccurateEmulation, true).toBool());
    m_ignoreNsfePlaylists->setChecked(m_settings.value(IgnoreNsfePlaylists, false).toBool());
    m_ignoreNsfePlaylists->setToolTip(tr("Rescan NSFE files after changing this setting to update the subsong list."));
    m_disableSpcEcho->setChecked(m_settings.value(DisableSpcEcho, false).toBool());
#if !defined(GME_VERSION) || GME_VERSION < 0x000604
    m_disableSpcEcho->hide();
#endif

    auto* group  = new QGroupBox(tr("Playback"), this);
    auto* layout = new QGridLayout(group);

    int row{0};
    layout->addWidget(new QLabel(tr("Sample rate") + u":"_s, group), row, 0);
    layout->addWidget(m_sampleRate, row++, 1);
    layout->addWidget(m_accurateEmulation, row++, 0, 1, 2);
    layout->addWidget(m_ignoreNsfePlaylists, row++, 0, 1, 2);
    layout->addWidget(m_disableSpcEcho, row++, 0, 1, 2);
    layout->setRowStretch(row, 1);

    return group;
}

void GmeSettings::setupEffects()
{
    m_effects->setCheckable(true);
    m_effects->setChecked(m_settings.value(EffectsEnabled, false).toBool());

    m_bass->setRange(-100, 100);
    m_bass->setValue(m_settings.value(Bass, 0).toInt());
    m_treble->setRange(-50, 5);
    m_treble->setSuffix(u" dB"_s);
    m_treble->setValue(m_settings.value(Treble, 0).toInt());
    m_stereoDepth->setRange(0, 100);
    m_stereoDepth->setSuffix(u"%"_s);
    m_stereoDepth->setValue(m_settings.value(StereoDepth, 0).toInt());
    m_stereoDepth->setToolTip(tr("Stereo echo has no effect on SPC or Mega Drive VGM files."));

    SliderEditor::alignLabels({m_bass, m_treble, m_stereoDepth});
    SliderEditor::alignEditors({m_bass, m_treble, m_stereoDepth});

    auto* layout = new QGridLayout(m_effects);

    int row{0};
    layout->addWidget(m_bass, row++, 0);
    layout->addWidget(m_treble, row++, 0);
    layout->addWidget(m_stereoDepth, row++, 0);
}

void GmeSettings::previewEffects()
{
    const GmeEffects effects{
        .bass           = static_cast<int8_t>(m_bass->value()),
        .treble         = static_cast<int8_t>(m_treble->value()),
        .stereoDepth    = static_cast<int8_t>(m_stereoDepth->value()),
        .enabled        = m_effects->isChecked(),
        .disableSpcEcho = m_disableSpcEcho->isChecked(),
    };
    m_notifier->effects.store(effects, std::memory_order_relaxed);
}
} // namespace Fooyin::Gme
