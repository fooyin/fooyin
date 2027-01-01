/*
 * Fooyin
 * Copyright © 2022, Luke Taylor <luket@pm.me>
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

#include "artwork/artworkreflection.h"
#include "scripting/inlinetrackeditors.h"
#include "widgets/reseteditor.h"

#include <gui/metadatadestinations.h>

#include <QLineEdit>
#include <QStyledItemDelegate>

class QLabel;

namespace Fooyin {
class PlaylistMetadataEditor : public Gui::ResetEditor
{
public:
    PlaylistMetadataEditor(QWidget* parent, QObject* filter);

    [[nodiscard]] QLineEdit* lineEdit() const;

    bool setDestinations(const QModelIndexList& rows);
    [[nodiscard]] bool destinationsMatch(const QModelIndexList& rows) const;

    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void updateIndicator();

    QLineEdit* m_lineEdit;
    QLabel* m_indicator;
    Gui::MetadataDestinations m_summary;
};

class PlaylistDelegate : public QStyledItemDelegate
{
    Q_OBJECT

public:
    using ReflectionOptions = Gui::ArtworkReflectionOptions;

    using QStyledItemDelegate::QStyledItemDelegate;

    [[nodiscard]] QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem& option,
                                        const QModelIndex& index) const override;
    void setEditorData(QWidget* editor, const QModelIndex& index) const override;
    void setModelData(QWidget* editor, QAbstractItemModel* model, const QModelIndex& index) const override;
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    [[nodiscard]] QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;

    void setArtworkCornerRadius(int radius);
    void setArtworkReflection(const ReflectionOptions& options);

    [[nodiscard]] int artworkSpanHeight(int width, const QModelIndex& index) const;
    [[nodiscard]] InlineTrackEditorHit inlineEditorAt(const QStyleOptionViewItem& option, const QModelIndex& index,
                                                      const QPoint& pos, const InlineTrackEditors& editors) const;

    static QRect subheaderContentRect(const QStyleOptionViewItem& option, const QModelIndex& index, int offset = 0);

private:
    int m_artworkCornerRadius{0};
    ReflectionOptions m_reflectionOptions;
};
} // namespace Fooyin
