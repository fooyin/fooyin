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

#include "filterwidget.h"

#include <gui/configdialog.h>

#include <memory>

class QCheckBox;
class QComboBox;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QVBoxLayout;
class QGridLayout;

namespace Fooyin {
class BackgroundConfigWidget;
class ColourButton;

namespace Filters {
class FilterColumnRegistry;
class CoverFlowConfigWidget;
class ExpansionConfigWidget;

class FYGUI_EXPORT FilterConfigDialog : public WidgetConfigDialog<FilterWidget, FilterWidget::ConfigData>
{
    Q_OBJECT

public:
    explicit FilterConfigDialog(FilterWidget* filterWidget, FilterColumnRegistry* columnRegistry,
                                QWidget* parent = nullptr);
    ~FilterConfigDialog() override;

protected:
    [[nodiscard]] FilterWidget::ConfigData config() const override;
    void setConfig(const FilterWidget::ConfigData& config) override;
    void mergeExternalConfig(const FilterWidget::ConfigData& previous,
                             const FilterWidget::ConfigData& current) override;

private:
    struct LibraryControls;
    struct MarginControls;
    struct GridControls;

    struct GeneralTab
    {
        QGridLayout* layout;
        QWidget* actions;
        QWidget* results;
    };

    void setupLibraryFilter(QTabWidget* tabs);
    void setupAlbumGrid(QTabWidget* tabs);
    void setupCoverFlow(QTabWidget* tabs);

    GeneralTab createGeneralTab(QTabWidget* tabs);
    void addExpansionTab(QTabWidget* tabs);
    QWidget* createBackgroundTab(Qt::Orientation orientation);
    QWidget* createDisplayOptions();
    QWidget* createHighlightingGroup();
    QWidget* createGapsGroup();
    QWidget* createCaptionsGroup();
    QVBoxLayout* createSizeLayout();
    QWidget* createImageGroup();

    [[nodiscard]] ExpandedTreeView::ViewMode viewMode() const;
    [[nodiscard]] ExpandedTreeView::CaptionDisplay captionDisplay() const;
    void updateArtworkControls();
    void setupConnections();

    FilterWidget::ConfigData m_loadedConfig;
    std::unique_ptr<LibraryControls> m_library;
    std::unique_ptr<GridControls> m_grid;

    FilterWidget* m_filterWidget;
    ExpansionConfigWidget* m_expansionConfig;
    CoverFlowConfigWidget* m_coverFlowConfig;
    FilterColumnRegistry* m_columnRegistry;

    QComboBox* m_source;
    QComboBox* m_middleClick;
    QComboBox* m_doubleClick;
    QComboBox* m_expansionMiddleClick;
    QComboBox* m_expansionDoubleClick;
    QCheckBox* m_playbackOnSend;

    QCheckBox* m_playlistEnabled;
    QCheckBox* m_autoSwitch;
    QCheckBox* m_preservePlaybackPlaylist;
    QLineEdit* m_playlistName;
    QCheckBox* m_restoreState;

    QComboBox* m_captionPosition;
    QComboBox* m_coverType;
    QComboBox* m_coverSource;
    QCheckBox* m_showHeader;
    QCheckBox* m_showScrollbar;
    QSpinBox* m_iconWidth;
    QSpinBox* m_iconHeight;
    QSpinBox* m_artworkCornerRadius;
    QWidget* m_artworkFrames;
    QCheckBox* m_artworkHoverFrame;
    QSpinBox* m_artworkHoverFrameWidth;
    ColourButton* m_artworkHoverFrameColour;
    QCheckBox* m_artworkSelectionFrame;
    QSpinBox* m_artworkSelectionFrameWidth;
    ColourButton* m_artworkSelectionFrameColour;
    BackgroundConfigWidget* m_background;
    QPushButton* m_manageColumns;
};
} // namespace Filters
} // namespace Fooyin
