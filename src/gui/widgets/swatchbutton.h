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

#include <gui/brushsource.h>

#include <QAbstractButton>
#include <QIcon>

#include <optional>

class QAction;
class QPainter;

namespace Fooyin {
void paintBrushSwatch(QPainter& painter, const BrushSource& brush, const QPalette& palette, QPalette::ColorGroup group,
                      const QRectF& bounds);
QIcon brushSourceIcon(const BrushSource& brush, const QPalette& palette, QPalette::ColorGroup group, qreal ratio,
                      const QSize& size = QSize{16, 12});

class SwatchButton : public QAbstractButton
{
    Q_OBJECT

public:
    enum class ClipboardMode : uint8_t
    {
        Colour = 0,
        Palette,
        Brush,
    };

    explicit SwatchButton(QWidget* parent);

    void setClipboardSource(const BrushSource& source, ClipboardMode mode);

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;

Q_SIGNALS:
    void pasteRequested(const Fooyin::BrushSource& source);

protected:
    bool event(QEvent* event) override;
    void paintBackground(QPainter& painter) const;
    void paintFocus(QPainter& painter) const;
    void paintEvent(QPaintEvent* event) override;

private:
    [[nodiscard]] std::optional<BrushSource> clipboardSource() const;
    void updateClipboardActions();
    void showContextMenu(const QPoint& globalPos);
    void copySource();
    void pasteSource();

    ClipboardMode m_clipboardMode;
    BrushSource m_source;
    QAction* m_copyAction;
    QAction* m_pasteAction;
};
} // namespace Fooyin
