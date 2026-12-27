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

#include "tageditorautocompletedelegate.h"

#include "tageditoritem.h"

#include <gui/widgets/metadatacompleter.h>
#include <gui/widgets/reseteditor.h>

#include <QLineEdit>
#include <QStringListModel>
#include <QToolButton>

namespace Fooyin::TagEditor {
TagEditorAutocompleteDelegate::TagEditorAutocompleteDelegate(QObject* parent)
    : MultiLineEditDelegate{parent}
{
    for(size_t index{0}; index < TagEditorCompletionDomainCount; ++index) {
        m_models.at(index) = new QStringListModel(this);
    }
}

void TagEditorAutocompleteDelegate::setCompletionValues(const TagEditorCompletionValues& completionValues)
{
    for(size_t index{0}; index < TagEditorCompletionDomainCount; ++index) {
        modelForDomain(static_cast<StringPool::Domain>(index))->setStringList(completionValues.at(index));
    }
}

QWidget* TagEditorAutocompleteDelegate::createEditor(QWidget* parent, const QStyleOptionViewItem& option,
                                                     const QModelIndex& index) const
{
    const auto restore = index.data(TagEditorItem::RestoreOriginal);
    auto* wrapper      = restore.isValid() ? new Gui::ResetEditor(parent) : nullptr;
    QWidget* container = wrapper ? wrapper : parent;

    QWidget* input{nullptr};
    if(index.data(TagEditorItem::Multiline).toBool()) {
        input = MultiLineEditDelegate::createEditor(container, option, index);
    }
    else {
        auto* lineEdit = new QLineEdit(container);
        if(const auto config = completionConfig(index); config.enabled) {
            Gui::setMetadataCompleter(lineEdit, modelForDomain(config.domain)->stringList(), config.multivalue);
        }
        input = lineEdit;
    }

    if(!wrapper) {
        return input;
    }

    auto* self = const_cast<TagEditorAutocompleteDelegate*>(this);
    wrapper->setup(input, self);
    wrapper->resetButton()->setToolTip(restore.toString());
    wrapper->commitOnReset(self);
    return wrapper;
}

void TagEditorAutocompleteDelegate::setEditorData(QWidget* editor, const QModelIndex& index) const
{
    if(const auto* wrapper = qobject_cast<Gui::ResetEditor*>(editor)) {
        editor = wrapper->input();
    }

    MultiLineEditDelegate::setEditorData(editor, index);

    if(auto* lineEdit = qobject_cast<QLineEdit*>(editor)) {
        lineEdit->selectAll();
    }
}

void TagEditorAutocompleteDelegate::setModelData(QWidget* editor, QAbstractItemModel* model,
                                                 const QModelIndex& index) const
{
    if(auto* wrapper = qobject_cast<Gui::ResetEditor*>(editor)) {
        if(wrapper->takeResetRequest()) {
            model->setData(index, {}, TagEditorItem::RestoreOriginal);
            return;
        }
        editor = wrapper->input();
    }
    MultiLineEditDelegate::setModelData(editor, model, index);
}

void TagEditorAutocompleteDelegate::updateEditorGeometry(QWidget* editor, const QStyleOptionViewItem& option,
                                                         const QModelIndex& index) const
{
    if(qobject_cast<Gui::ResetEditor*>(editor) && !index.data(TagEditorItem::Multiline).toBool()) {
        // Let the reset button occupy the space reserved for the database icon
        editor->setGeometry(option.rect);
        return;
    }
    MultiLineEditDelegate::updateEditorGeometry(editor, option, index);
}

void TagEditorAutocompleteDelegate::initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const
{
    option->decorationSize = {16, 16};
    MultiLineEditDelegate::initStyleOption(option, index);
    option->decorationPosition  = QStyleOptionViewItem::Right;
    option->decorationAlignment = Qt::AlignLeft | Qt::AlignVCenter;
}

TagEditorAutocompleteDelegate::CompletionConfig
TagEditorAutocompleteDelegate::completionConfig(const QModelIndex& index)
{
    if(!index.isValid()) {
        return {};
    }

    if(index.column() == 0 && !index.data(TagEditorItem::IsDefault).toBool()) {
        return {.enabled = true, .multivalue = false, .domain = StringPool::Domain::ExtraTagKey};
    }

    if(index.column() != 1) {
        return {};
    }

    const QString field = index.siblingAtColumn(0).data(TagEditorItem::ScriptField).toString().toUpper();

    if(const auto domain = Gui::metadataCompletionDomain(field); domain.has_value()) {
        return {.enabled = true, .multivalue = Track::isMultiValueTag(field), .domain = *domain};
    }

    return {};
}

QStringListModel* TagEditorAutocompleteDelegate::modelForDomain(StringPool::Domain domain) const
{
    return m_models.at(static_cast<size_t>(domain));
}
} // namespace Fooyin::TagEditor
