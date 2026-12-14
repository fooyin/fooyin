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

#include "fygui_export.h"

#include <gui/guiutils.h>

#include <QWidget>

class QSlider;
class QSpinBox;

namespace Fooyin {
class SliderEditorPrivate;
class SpecialValueSpinBox;

class FYGUI_EXPORT SliderEditor : public QWidget
{
    Q_OBJECT

public:
    explicit SliderEditor(const QString& name, QWidget* parent = nullptr);
    explicit SliderEditor(QWidget* parent = nullptr);
    ~SliderEditor() override;

    [[nodiscard]] int value() const;
    void setValue(int value);

    [[nodiscard]] int minimum() const;
    void setMinimum(int min);

    [[nodiscard]] int maximum() const;
    void setMaximum(int max);

    [[nodiscard]] int singleStep() const;
    void setSingleStep(int step);

    void setPageStep(int step);
    void setTicksVisible(bool visible);
    void setRange(int min, int max);

    [[nodiscard]] QString prefix() const;
    void setPrefix(const QString& prefix);

    [[nodiscard]] QString suffix() const;
    void setSuffix(const QString& suffix);

    void addSpecialValue(int val, const QString& text);

    [[nodiscard]] int labelWidthHint() const;
    void setLabelWidth(int width);

    [[nodiscard]] int valueWidthHint() const;
    void setValueWidth(int width);

    static int alignLabels(std::initializer_list<SliderEditor*> editors, int minimumWidth = 0)
    {
        return alignLabels<std::initializer_list<SliderEditor*>>(std::move(editors), minimumWidth);
    }
    template <std::ranges::forward_range R>
        requires std::convertible_to<std::ranges::range_reference_t<R>, SliderEditor*>
    static int alignLabels(R&& editors, int minimumWidth = 0, bool onlyIncludeVisible = false)
    {
        return Gui::alignColumn(std::forward<R>(editors), &SliderEditor::labelWidthHint, &SliderEditor::setLabelWidth,
                                minimumWidth, onlyIncludeVisible);
    }

    static int alignEditors(std::initializer_list<SliderEditor*> editors, int minimumWidth = 0)
    {
        return alignEditors<std::initializer_list<SliderEditor*>>(std::move(editors), minimumWidth);
    }
    template <std::ranges::forward_range R>
        requires std::convertible_to<std::ranges::range_reference_t<R>, SliderEditor*>
    static int alignEditors(R&& editors, int minimumWidth = 0, bool onlyIncludeVisible = false)
    {
        return Gui::alignColumn(std::forward<R>(editors), &SliderEditor::valueWidthHint, &SliderEditor::setValueWidth,
                                minimumWidth, onlyIncludeVisible);
    }

Q_SIGNALS:
    void valueChanged(int value);

private:
    std::unique_ptr<SliderEditorPrivate> p;
};
} // namespace Fooyin
