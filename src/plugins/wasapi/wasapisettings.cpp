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

#include "wasapisettings.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QSpinBox>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Fooyin::Wasapi {
WasapiSettings::WasapiSettings(QWidget* parent)
    : QDialog{parent}
    , m_period{new QSpinBox(this)}
    , m_mode{new QComboBox(this)}
{
    setWindowTitle(tr("WASAPI Settings"));

    m_period->setRange(0, MaximumPeriodMs);
    m_period->setSuffix(u" ms"_s);
    m_period->setSpecialValueText(tr("Automatic"));
    m_period->setValue(m_settings.value(PeriodSetting, 0).toInt());
    m_period->setToolTip(tr("Automatic uses the device's default period. Longer buffers may reduce crackling "
                            "but increase latency."));

    m_mode->addItem(tr("Event"), false);
    m_mode->addItem(tr("Push"), true);
    m_mode->setCurrentIndex(m_mode->findData(m_settings.value(PushSetting, false).toBool()));
    m_mode->setToolTip(tr("Event uses device notifications. Try Push if playback clicks or stutters."));

    auto* group = new QGroupBox(tr("Exclusive mode"), this);
    auto* form  = new QFormLayout(group);
    form->addRow(tr("Hardware buffer length") + ":"_L1, m_period);
    form->addRow(tr("Output mode") + ":"_L1, m_mode);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    QObject::connect(buttons, &QDialogButtonBox::accepted, this, &WasapiSettings::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, this, &WasapiSettings::reject);

    auto* layout = new QVBoxLayout(this);
    layout->setSizeConstraint(QLayout::SetFixedSize);
    layout->addWidget(group);
    layout->addWidget(buttons);
}

void WasapiSettings::accept()
{
    m_settings.setValue(PeriodSetting, m_period->value());
    m_settings.setValue(PushSetting, m_mode->currentData().toBool());
    QDialog::accept();
}
} // namespace Fooyin::Wasapi
