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

#include "fygui_export.h"

#include <QWidget>

#include <memory>

namespace Fooyin {
class MessageBannerPrivate;

class FYGUI_EXPORT MessageBanner : public QWidget
{
    Q_OBJECT

public:
    enum class Position : uint8_t
    {
        Top = 0,
        Bottom,
    };

    explicit MessageBanner(QWidget* parent = nullptr);
    ~MessageBanner() override;

    void setPosition(Position position);
    void setDismissible(bool dismissible);
    void addWidget(QWidget* widget);

    void setText(const QString& text);
    void clear();

    [[nodiscard]] QString text() const;

    bool eventFilter(QObject* watched, QEvent* event) override;

Q_SIGNALS:
    void closed();

protected:
    bool event(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    std::unique_ptr<MessageBannerPrivate> p;
};
} // namespace Fooyin
