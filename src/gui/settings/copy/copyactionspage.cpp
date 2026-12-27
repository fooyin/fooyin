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

#include "copyactionspage.h"

#include "copy/copyactionregistry.h"
#include "settings/scriptactionseditor.h"
#include "settings/scriptactionsmodel.h"

#include <gui/guiconstants.h>
#include <gui/widgets/hintlabel.h>
#include <utils/settings/settingsmanager.h>

#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
class CopyActionsPageWidget : public SettingsPageWidget
{
    Q_OBJECT

public:
    explicit CopyActionsPageWidget(CopyActionRegistry* registry);

    void load() override;
    void apply() override;
    void reset() override;

    [[nodiscard]] QString validationError() const override;

private:
    void updateOptions();
    void updateSeparator();

    ScriptActionsModel<CopyActionRegistry>* m_model;
    ScriptActionsEditor* m_table;
    QGroupBox* m_options;
    QComboBox* m_separator;
    QLineEdit* m_custom;
    QCheckBox* m_unique;
};

CopyActionsPageWidget::CopyActionsPageWidget(CopyActionRegistry* registry)
    : m_model{new ScriptActionsModel(registry, this)}
    , m_table{new ScriptActionsEditor(m_model, false, this)}
    , m_options{new QGroupBox(tr("Selected Action"), this)}
    , m_separator{new QComboBox(m_options)}
    , m_custom{new QLineEdit(m_options)}
    , m_unique{new QCheckBox(tr("Remove duplicates"), m_options)}
{
    setProperty(InlineValidationProperty, true);

    m_separator->addItem(tr("New line"), u"\n"_s);
    m_separator->addItem(tr("Comma and space"), u", "_s);
    m_separator->addItem(tr("Space"), u" "_s);
    m_separator->addItem(tr("Tab"), u"\t"_s);
    m_separator->addItem(tr("Custom"));
    m_custom->setPlaceholderText(tr("Custom separator"));

    auto* options = new QGridLayout(m_options);
    options->addWidget(new QLabel(tr("Separator") + u":"_s, m_options), 0, 0);
    options->addWidget(m_separator, 0, 1);
    options->addWidget(m_custom, 0, 2);
    options->addWidget(m_unique, 1, 0, 1, 3);
    options->setColumnStretch(2, 1);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(
        new HintLabel(tr("Each pattern is evaluated once per selected track. Empty results are skipped."), this));
    layout->addWidget(m_table, 1);
    layout->addWidget(m_options);

    QObject::connect(m_table->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
                     &CopyActionsPageWidget::updateOptions);
    QObject::connect(m_model, &QAbstractItemModel::rowsRemoved, this, &CopyActionsPageWidget::updateOptions);
    QObject::connect(m_separator, &QComboBox::currentIndexChanged, this, &CopyActionsPageWidget::updateSeparator);
    QObject::connect(m_custom, &QLineEdit::textEdited, this, &CopyActionsPageWidget::updateSeparator);
    QObject::connect(m_unique, &QCheckBox::clicked, this, [this](bool checked) {
        if(const auto index = m_table->currentIndex(); index.isValid()) {
            m_model->item(index.row()).removeDuplicates = checked;
            m_table->refreshValidation();
        }
    });
}

void CopyActionsPageWidget::load()
{
    m_model->populate();
    m_table->setCurrentIndex(m_model->index(0, 1));
    updateOptions();
}

void CopyActionsPageWidget::apply()
{
    const int row = m_table->currentIndex().row();
    m_model->apply();
    m_table->setCurrentIndex(m_model->index(row, 1));
    updateOptions();
}

void CopyActionsPageWidget::reset()
{
    m_model->reset();
    load();
}

QString CopyActionsPageWidget::validationError() const
{
    return m_table->validate([this] { return m_model->firstError(); }).message;
}

void CopyActionsPageWidget::updateOptions()
{
    const auto index = m_table->currentIndex();
    m_options->setEnabled(index.isValid());
    if(!index.isValid()) {
        return;
    }

    const auto& item = m_model->item(index.row());
    const QSignalBlocker blocker{m_separator};
    const int preset = m_separator->findData(item.separator);
    m_separator->setCurrentIndex(preset < 0 ? m_separator->count() - 1 : preset);
    m_custom->setText(preset < 0 ? item.separator : QString{});
    m_custom->setVisible(preset < 0);
    m_unique->setChecked(item.removeDuplicates);
}

void CopyActionsPageWidget::updateSeparator()
{
    const auto index = m_table->currentIndex();
    if(!index.isValid()) {
        return;
    }

    const auto preset = m_separator->currentData();
    m_custom->setVisible(!preset.isValid());
    m_model->item(index.row()).separator = preset.isValid() ? preset.toString() : m_custom->text();
    m_table->refreshValidation();
}
} // namespace

CopyActionsPage::CopyActionsPage(CopyActionRegistry* registry, SettingsManager* settings, QObject* parent)
    : SettingsPage{settings->settingsDialog(), parent}
{
    setId(Constants::Page::InterfaceCopyActions);
    setName(tr("Copy Actions"));
    setCategory({tr("Interface")});
    setWidgetCreator([registry] { return new CopyActionsPageWidget(registry); });
}
} // namespace Fooyin

#include "copyactionspage.moc"
#include "moc_copyactionspage.cpp"
