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

#include <gui/widgets/expandedtreeview.h>

#include <QWidget>

#include <array>
#include <vector>

class QHBoxLayout;
class QGridLayout;
class QSpinBox;
class QCheckBox;
class QComboBox;

namespace Fooyin {
class ExpandedTreeView;

namespace Filters {
struct ArtworkFrame;

class CoverFlowConfigWidget : public QWidget
{
    Q_OBJECT

public:
    struct Pages
    {
        QHBoxLayout* arrangement;
        QHBoxLayout* appearance;
        QGridLayout* scrolling;
        QSpinBox* width;
        QSpinBox* height;
        QComboBox* type;
        QComboBox* source;
        QSpinBox* radius;
    };

    explicit CoverFlowConfigWidget(QWidget* parent, Pages pages = {});

    [[nodiscard]] CoverFlowSettings settings() const;
    void setSettings(const CoverFlowSettings& settings);
    void setArtworkSettings(const QSize& size, int cornerRadius);
    void setArtworkFrames(const ArtworkFrame& hover, const ArtworkFrame& selection);

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;

Q_SIGNALS:
    void settingsChanged();

private:
    struct ControlGroup;

    void setupControls(const Pages& pages);
    void setupArrangement(ControlGroup& group);
    void setupDepthEffects(ControlGroup& group);
    void setupScrolling(ControlGroup& group);
    void setupArtwork(ControlGroup& group, const Pages& pages);
    void setupLabels(ControlGroup& group);
    void setupReflection(ControlGroup& group);
    void alignGroups(const Pages& pages, const std::vector<QGridLayout*>& groups) const;
    void setupPreview();
    void updateControls();

    struct IntegerControl
    {
        int CoverFlowSettings::* member;
        QSpinBox* editor;
    };

    struct BooleanControl
    {
        bool CoverFlowSettings::* member;
        QCheckBox* editor;
    };

    const bool m_previewOnly;
    ExpandedTreeView* m_preview;
    QComboBox* m_style;
    QComboBox* m_labelPosition;
    QSpinBox* m_animationDuration;
    QSpinBox* m_labelSpacing;
    QCheckBox* m_overlayLabels;
    std::array<QSpinBox*, 3> m_reflectionFields;
    std::vector<IntegerControl> m_integerControls;
    std::vector<BooleanControl> m_booleanControls;
    bool m_updating;
};
} // namespace Filters
} // namespace Fooyin
