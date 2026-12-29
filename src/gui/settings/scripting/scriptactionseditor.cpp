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

#include "scriptactionseditor.h"

#include <gui/scripting/scripteditor.h>
#include <gui/widgets/checkboxdelegate.h>
#include <gui/widgets/multilinedelegate.h>

#include <QAction>
#include <QHeaderView>
#include <QPersistentModelIndex>
#include <QToolButton>

namespace Fooyin {
ScriptActionsEditor::ScriptActionsEditor(ExtendableTableModel* model, bool scriptedNames, QWidget* parent)
    : RegistryTableView{model, parent}
    , m_openEditor{new QToolButton(this)}
    , m_scriptedNames{scriptedNames}
{
    setSelectionMode(SingleSelection);
    setExtendableColumn(1);
    setItemDelegateForColumn(0, new CheckBoxDelegate(this));

    const int patternColumn = model->columnCount() - 1;
    setItemDelegateForColumn(patternColumn, new MultiLineEditDelegate(this));

    verticalHeader()->hide();
    horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    horizontalHeader()->setSectionResizeMode(1, QHeaderView::Interactive);
    horizontalHeader()->setSectionResizeMode(patternColumn, QHeaderView::Stretch);

    m_openEditor->setText(tr("Script Editor"));
    addCustomTool(m_openEditor);

    QObject::connect(selectionModel(), &QItemSelectionModel::selectionChanged, this,
                     &ScriptActionsEditor::updateButtonState);
    QObject::connect(model, &QAbstractItemModel::modelReset, this, &ScriptActionsEditor::updateButtonState);
    QObject::connect(model, &QAbstractItemModel::rowsMoved, this, &ScriptActionsEditor::updateButtonState);
    QObject::connect(model, &QAbstractItemModel::rowsRemoved, this, &ScriptActionsEditor::updateButtonState);
    QObject::connect(m_openEditor, &QToolButton::clicked, this, [this, patternColumn] {
        const QPersistentModelIndex index{m_scriptedNames ? currentIndex()
                                                          : currentIndex().siblingAtColumn(patternColumn)};
        const QStringList args = patternColumn == 3
                                   ? currentIndex().siblingAtColumn(2).data().toString().split(u',', Qt::SkipEmptyParts)
                                   : QStringList{};
        ScriptEditor::openEditorWithArguments(
            index.data().toString(), args,
            [this, index](const QString& script) {
                if(index.isValid()) {
                    this->model()->setData(index, script, Qt::EditRole);
                }
            },
            {}, this);
    });
    updateButtonState();
}

void ScriptActionsEditor::updateButtonState()
{
    const auto indexes = selectionModel()->selectedIndexes();
    const auto index   = indexes.size() == 1 ? indexes.front() : QModelIndex{};
    removeRowAction()->setEnabled(index.isValid() && !index.data(Qt::UserRole).toBool());
    m_openEditor->setEnabled(index.isValid() && (!m_scriptedNames || index.column() != 0));
}
} // namespace Fooyin

#include "moc_scriptactionseditor.cpp"
