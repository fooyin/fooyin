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

#include "playlistcolumnpage.h"

#include "playlist/playlistcolumnregistry.h"
#include "playlistcolumnmodel.h"

#include <gui/guiconstants.h>
#include <gui/scripting/scripteditor.h>
#include <gui/widgets/checkboxdelegate.h>
#include <gui/widgets/extendabletableview.h>
#include <utils/settings/settingsmanager.h>

#include <QAction>
#include <QHeaderView>
#include <QToolButton>
#include <QVBoxLayout>

namespace Fooyin {
class PlaylistColumnPageWidget : public SettingsPageWidget
{
    Q_OBJECT

public:
    explicit PlaylistColumnPageWidget(PlaylistColumnRegistry* columnRegistry);

    void load() override;
    void apply() override;
    void reset() override;

    [[nodiscard]] QString validationError() const override;

private:
    void updateButtonState();

    PlaylistColumnRegistry* m_columnsRegistry;

    ExtendableTableView* m_columnList;
    PlaylistColumnModel* m_model;
    QToolButton* m_openEditor;
};

PlaylistColumnPageWidget::PlaylistColumnPageWidget(PlaylistColumnRegistry* columnRegistry)
    : m_columnsRegistry{columnRegistry}
    , m_columnList{new ExtendableTableView(this)}
    , m_model{new PlaylistColumnModel(m_columnsRegistry, this)}
    , m_openEditor{new QToolButton(this)}
{
    setProperty(InlineValidationProperty, true);

    m_columnList->setExtendableModel(m_model);
    m_columnList->setItemDelegateForColumn(0, new CheckBoxDelegate(this));

    // Hide index column
    m_columnList->hideColumn(1);

    m_columnList->setExtendableColumn(2);
    m_columnList->verticalHeader()->hide();
    m_columnList->horizontalHeader()->setStretchLastSection(false);
    m_columnList->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_columnList->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    m_columnList->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Stretch);

    m_openEditor->setText(tr("Script Editor"));
    m_columnList->addCustomTool(m_openEditor);

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->addWidget(m_columnList);

    QObject::connect(m_columnList->selectionModel(), &QItemSelectionModel::selectionChanged, this,
                     &PlaylistColumnPageWidget::updateButtonState);
    QObject::connect(m_model, &QAbstractItemModel::modelReset, this, &PlaylistColumnPageWidget::updateButtonState);

    QObject::connect(m_openEditor, &QToolButton::clicked, this, [this] {
        const auto selection = m_columnList->selectionModel()->selectedIndexes();
        if(selection.size() != 1 || (selection.front().column() != 3 && selection.front().column() != 4)) {
            return;
        }

        const QModelIndex index = selection.front();
        ScriptEditor::openEditor(
            index.data(Qt::EditRole).toString(),
            [this, index](const QString& script) { m_model->setData(index, script, Qt::EditRole); }, {}, this);
    });
}

void PlaylistColumnPageWidget::load()
{
    m_model->populate();
    updateButtonState();
}

void PlaylistColumnPageWidget::apply()
{
    m_model->processQueue();
}

void PlaylistColumnPageWidget::reset()
{
    m_columnsRegistry->reset();
}

QString PlaylistColumnPageWidget::validationError() const
{
    return m_columnList->validate([this] { return m_model->firstError(); }).message;
}

void PlaylistColumnPageWidget::updateButtonState()
{
    const auto selection = m_columnList->selectionModel()->selectedIndexes();
    if(selection.empty()) {
        m_openEditor->setDisabled(true);
        m_columnList->removeRowAction()->setDisabled(true);
        return;
    }

    const bool hasCustom = std::ranges::any_of(selection, [](const QModelIndex& index) {
        return !index.data(Qt::UserRole).value<PlaylistColumn>().isDefault;
    });

    m_columnList->removeRowAction()->setEnabled(hasCustom);
    m_openEditor->setEnabled(selection.size() == 1
                             && (selection.front().column() == 3 || selection.front().column() == 4));
}

PlaylistColumnPage::PlaylistColumnPage(PlaylistColumnRegistry* columnRegistry, SettingsManager* settings,
                                       QObject* parent)
    : SettingsPage{settings->settingsDialog(), parent}
{
    setId(Constants::Page::PlaylistColumns);
    setName(tr("Columns"));
    setCategory({tr("Playlist"), tr("Columns")});
    setWidgetCreator([columnRegistry] { return new PlaylistColumnPageWidget(columnRegistry); });
}
} // namespace Fooyin

#include "moc_playlistcolumnpage.cpp"
#include "playlistcolumnpage.moc"
