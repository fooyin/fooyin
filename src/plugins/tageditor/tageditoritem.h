/*
 * Fooyin
 * Copyright © 2023, Luke Taylor <luket@pm.me>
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

#include "tageditorfield.h"
#include <utils/treestatusitem.h>

#include <QList>

namespace Fooyin::TagEditor {
class TagEditorItem : public TreeStatusItem<TagEditorItem>
{
public:
    enum Role
    {
        IsDefault = Qt::UserRole,
        Title,
        ScriptField,
        Multiline,
        RestoreOriginal,
    };

    TagEditorItem();
    TagEditorItem(TagEditorField field, TagEditorItem* parent);

    [[nodiscard]] TagEditorField field() const;

    [[nodiscard]] QString title() const;
    [[nodiscard]] QString changedTitle() const;
    [[nodiscard]] bool titleChanged() const;

    [[nodiscard]] QString displayValue() const;
    [[nodiscard]] QString value() const;

    [[nodiscard]] QString changedDisplayValue() const;
    [[nodiscard]] QString changedValue() const;

    [[nodiscard]] bool valueChanged() const;
    [[nodiscard]] bool isSetField() const;
    [[nodiscard]] bool isDefault() const;
    [[nodiscard]] int trackCount() const;
    [[nodiscard]] bool splitTrackValues() const;
    [[nodiscard]] bool multipleValues() const;

    void addTrack(int count = 1);
    void addTrackValue(const QString& value);
    void addTrackValue(const QStringList& values);

    void stageRestore(const TagEditorItem& preview);
    [[nodiscard]] bool restoring() const;

    bool setValue(int newValue);
    bool setValue(const QString& newValue, const QStringList& separators = {});

    bool setTitle(const QString& title);
    void setFieldMultiValue(bool multivalue);
    void setMultipleValues(bool multiple);
    void setSplitTrackValues(bool enabled);
    void setMultiValueSeparators(const QStringList& separators);

    void sortCustomTags();
    void applyChanges(const TagEditorField& field);
    void reset();

private:
    TagEditorField m_field;
    QString m_changedTitle;
    bool m_titleChanged;
    QStringList m_values;
    QStringList m_changedValues;
    QStringList m_multiValueSeparators;
    mutable QString m_value;
    mutable QString m_changedValue;
    bool m_valueChanged;
    bool m_restoring;
    int m_trackCount;
    bool m_multipleValues;
    bool m_splitTrackValues;
    int m_valueCharCount;
};
} // namespace Fooyin::TagEditor
