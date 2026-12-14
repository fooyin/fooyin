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

#include <gui/widgets/slidereditor.h>

#include <gui/widgets/specialvaluespinbox.h>

#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QSlider>
#include <QSpinBox>

using namespace Qt::StringLiterals;

namespace Fooyin {
class SliderEditorPrivate
{
public:
    explicit SliderEditorPrivate(SliderEditor* self)
        : m_self{self}
        , m_slider{new QSlider(Qt::Horizontal, self)}
        , m_spinBox{new SpecialValueSpinBox(self)}
    { }

    void sliderValueChanged(int value) const
    {
        m_self->setValue(value);
        Q_EMIT m_self->valueChanged(value);
    }
    void spinBoxValueChanged(int value) const
    {
        m_self->setValue(value);
        Q_EMIT m_self->valueChanged(value);
    }

    SliderEditor* m_self;
    QPointer<QLabel> m_label;
    QSlider* m_slider;
    SpecialValueSpinBox* m_spinBox;
};

SliderEditor::SliderEditor(const QString& name, QWidget* parent)
    : QWidget{parent}
    , p{std::make_unique<SliderEditorPrivate>(this)}
{
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins({});

    if(!name.isEmpty()) {
        p->m_label = new QLabel(name + ":"_L1, this);
        layout->addWidget(p->m_label);
    }

    layout->addWidget(p->m_slider);
    layout->addWidget(p->m_spinBox);

    QObject::connect(p->m_slider, &QSlider::valueChanged, this, [this](int value) { p->sliderValueChanged(value); });
    QObject::connect(p->m_spinBox, &QSpinBox::valueChanged, this, [this](int value) { p->spinBoxValueChanged(value); });
}

SliderEditor::SliderEditor(QWidget* parent)
    : SliderEditor{{}, parent}
{ }

SliderEditor::~SliderEditor() = default;

int SliderEditor::value() const
{
    return p->m_spinBox->value();
}

void SliderEditor::setValue(int value)
{
    if(value != p->m_spinBox->value()) {
        const QSignalBlocker blocker{p->m_spinBox};
        p->m_spinBox->setValue(value);
    }
    if(value != p->m_slider->value()) {
        const QSignalBlocker blocker{p->m_slider};
        p->m_slider->setValue(value);
    }
}

int SliderEditor::minimum() const
{
    return p->m_spinBox->minimum();
}

void SliderEditor::setMinimum(int min)
{
    p->m_spinBox->setMinimum(min);
    p->m_slider->setMinimum(min);
}

int SliderEditor::maximum() const
{
    return p->m_spinBox->maximum();
}

void SliderEditor::setMaximum(int max)
{
    p->m_spinBox->setMaximum(max);
    p->m_slider->setMaximum(max);
}

int SliderEditor::singleStep() const
{
    return p->m_spinBox->singleStep();
}

void SliderEditor::setSingleStep(int step)
{
    p->m_spinBox->setSingleStep(step);
    p->m_slider->setSingleStep(step);
    p->m_slider->setTickInterval(step);
}

void SliderEditor::setPageStep(int step)
{
    p->m_slider->setPageStep(step);
}

void SliderEditor::setTicksVisible(bool visible)
{
    p->m_slider->setTickPosition(visible ? QSlider::TicksBelow : QSlider::NoTicks);
}

void SliderEditor::setRange(int min, int max)
{
    p->m_spinBox->setRange(min, max);
    p->m_slider->setRange(min, max);
}

QString SliderEditor::prefix() const
{
    return p->m_spinBox->prefix();
}

void SliderEditor::setPrefix(const QString& prefix)
{
    p->m_spinBox->setSpecialPrefix(prefix);
}

QString SliderEditor::suffix() const
{
    return p->m_spinBox->suffix();
}

void SliderEditor::setSuffix(const QString& suffix)
{
    p->m_spinBox->setSpecialSuffix(suffix);
}

void SliderEditor::addSpecialValue(int val, const QString& text)
{
    p->m_spinBox->addSpecialValue(val, text);
}

int SliderEditor::labelWidthHint() const
{
    if(!p->m_label) {
        return 0;
    }
    return p->m_label->sizeHint().width();
}

void SliderEditor::setLabelWidth(int width)
{
    if(!p->m_label) {
        return;
    }
    p->m_label->setMinimumWidth(std::max(width, labelWidthHint()));
    updateGeometry();
}

int SliderEditor::valueWidthHint() const
{
    return p->m_spinBox->sizeHint().width();
}

void SliderEditor::setValueWidth(int width)
{
    p->m_spinBox->setMinimumWidth(std::max(width, valueWidthHint()));
    updateGeometry();
}
} // namespace Fooyin

#include "gui/widgets/moc_slidereditor.cpp"
