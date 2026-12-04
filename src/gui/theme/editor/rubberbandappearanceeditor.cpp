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

#include "rubberbandappearanceeditor.h"

#include "style/fooyinstyle.h"
#include "theme/rubberbandappearance.h"

#include <QLabel>
#include <QMouseEvent>
#include <QRubberBand>
#include <QStyleOptionRubberBand>
#include <QStylePainter>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
class RubberBandPreview : public QWidget
{
public:
    explicit RubberBandPreview(QWidget* parent)
        : QWidget{parent}
    {
        setMinimumSize(120, 120);
    }

    [[nodiscard]] QRect bandRect() const
    {
        return rect().adjusted(12, 12, -12, -12);
    }

protected:
    void paintEvent(QPaintEvent* /*event*/) override
    {
        QStyleOptionRubberBand option;
        option.initFrom(this);

        option.rect   = bandRect();
        option.shape  = QRubberBand::Rectangle;
        option.opaque = false;

        QStylePainter painter{this};
        painter.drawControl(QStyle::CE_RubberBand, option);
    }
};
} // namespace

RubberBandAppearanceEditor::RubberBandAppearanceEditor(AppearancePropertyModel* propertyModel)
    : ComponentAppearanceEditor{propertyModel, AppearanceComponent::RubberBand, tr("Rubber bands")}
    , m_previewStyle{std::make_unique<FooyinStyle>()}
    , m_preview{new QWidget(previewWidget())}
    , m_sample{new RubberBandPreview(m_preview)}
{
    auto* samples = new QVBoxLayout(m_preview);
    samples->addWidget(new QLabel(tr("Selection rectangle"), m_preview));
    samples->addWidget(m_sample, 1);

    auto* canvas = new QVBoxLayout(previewWidget());
    canvas->setContentsMargins({});
    canvas->addWidget(m_preview, 1);

    static constexpr RubberBandAppearance defaults;

    auto* rectangle = addPartPage({}, {});
    addNumber(rectangle, tr("Corner radius"), {}, u"radius"_s, defaults.radius, 0, 128, 2);

    auto* background = addPartPage(u"background"_s, tr("Background"));
    addBrush(background, tr("Background"), {}, u"backgroundColour"_s, defaults.backgroundColour);
    auto* backgroundOpacity
        = addNumber(background, tr("Opacity"), {}, u"backgroundOpacity"_s, defaults.backgroundOpacity, 0, 100, 0);
    backgroundOpacity->suffix = tr(" %");

    auto* border = addPartPage(u"border"_s, tr("Border"));
    addNumber(border, tr("Width"), {}, u"borderWidth"_s, defaults.borderWidth, 0, 32, 2);
    addColour(border, tr("Colour"), {}, u"borderColour"_s, defaults.borderColour);
    auto* borderOpacity   = addNumber(border, tr("Opacity"), {}, u"borderOpacity"_s, defaults.borderOpacity, 0, 100, 0);
    borderOpacity->suffix = tr(" %");

    applyPreviewStyle(m_previewStyle.get());
    preparePreview(m_preview);
}

RubberBandAppearanceEditor::~RubberBandAppearanceEditor()
{
    applyPreviewStyle(nullptr);
}

void RubberBandAppearanceEditor::selectPart(const QString& part, bool updateState)
{
    if(!showPage(part)) {
        return;
    }
    if(updateState) {
        requestPreviewState(part);
    }
}

bool RubberBandAppearanceEditor::eventFilter(QObject* watched, QEvent* event)
{
    if(event->type() == QEvent::MouseButtonPress && watched == m_sample) {
        const auto position = static_cast<QMouseEvent*>(event)->position();
        const auto* sample  = static_cast<RubberBandPreview*>(m_sample);
        const double border = std::max(3.0, m_previewStyle->appearance().rubberBand.borderWidth);
        const QRectF inner  = QRectF{sample->bandRect()}.adjusted(border, border, -border, -border);
        Q_EMIT partSelected(inner.contains(position) ? u"background"_s : u"border"_s);
    }
    return ComponentAppearanceEditor::eventFilter(watched, event);
}

void RubberBandAppearanceEditor::updatePreviewPalette(const QPalette& palette, const QFont& font)
{
    m_preview->setPalette(palette);
    m_preview->setFont(font);
}

void RubberBandAppearanceEditor::updatePreview()
{
    const auto resolved = resolveRubberBandAppearance(QJsonObject{{key(), effectiveOverrides()}});
    setValidationError(resolved ? QString{} : tr("Rubber band appearance: %1").arg(resolved.error()));
    if(!resolved || m_previewStyle->appearance().rubberBand == *resolved) {
        return;
    }

    auto style = std::make_unique<FooyinStyle>(ThemeAppearance{.rubberBand = *resolved});
    applyPreviewStyle(style.get());
    m_previewStyle = std::move(style);
}

void RubberBandAppearanceEditor::updatePreviewState(PreviewState /*state*/) { }

void RubberBandAppearanceEditor::applyPreviewStyle(QStyle* style)
{
    setPreviewStyle(m_preview, style);
    m_sample->update();
}
} // namespace Fooyin
