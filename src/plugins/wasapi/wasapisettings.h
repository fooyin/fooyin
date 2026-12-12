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

#include <core/coresettings.h>

#include <QDialog>

class QComboBox;
class QSpinBox;

namespace Fooyin::Wasapi {
constexpr auto PeriodSetting  = "WASAPI/ExclusivePeriodMs";
constexpr auto PushSetting    = "WASAPI/ExclusivePush";
constexpr int MaximumPeriodMs = 100;

class WasapiSettings : public QDialog
{
    Q_OBJECT

public:
    explicit WasapiSettings(QWidget* parent = nullptr);
    void accept() override;

private:
    FySettings m_settings;
    QSpinBox* m_period;
    QComboBox* m_mode;
};
} // namespace Fooyin::Wasapi
