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

#include "customscriptspage.h"

#include "guiapplication.h"
#include "scriptactionseditor.h"
#include "scriptactionsmodel.h"
#include "scripting/customscriptregistry.h"

#include <gui/guiconstants.h>
#include <gui/widgets/hintlabel.h>
#include <utils/settings/settingsmanager.h>

#include <QTabWidget>
#include <QVBoxLayout>

namespace Fooyin {
namespace {
using ValidationError = ExtendableTableModel::ValidationError;

class CustomScriptsPageWidget : public SettingsPageWidget
{
    Q_OBJECT

public:
    CustomScriptsPageWidget(CustomScriptRegistry* registry, SettingsManager* settings);

    void load() override;
    void apply() override;
    void reset() override;

    [[nodiscard]] QString validationError() const override;

private:
    [[nodiscard]] ValidationError firstError() const;

    CustomScriptRegistry* m_registry;
    SettingsManager* m_settings;
    QTabWidget* m_tabs;
    ScriptActionsModel<CustomScriptRegistry::Fields>* m_fields;
    ScriptActionsModel<CustomScriptRegistry::Functions>* m_functions;
    ScriptActionsEditor* m_fieldTable;
    ScriptActionsEditor* m_functionTable;
};

CustomScriptsPageWidget::CustomScriptsPageWidget(CustomScriptRegistry* registry, SettingsManager* settings)
    : m_registry{registry}
    , m_settings{settings}
    , m_tabs{new QTabWidget(this)}
    , m_fields{new ScriptActionsModel(&registry->fields, this)}
    , m_functions{new ScriptActionsModel(&registry->functions, this)}
    , m_fieldTable{new ScriptActionsEditor(m_fields, false, this)}
    , m_functionTable{new ScriptActionsEditor(m_functions, false, this)}
{
    setProperty(InlineValidationProperty, true);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_tabs, 1);

    const auto addTab = [this, layout](const QString& title, const QString& hint, ScriptActionsEditor* table) {
        auto* tab       = new QWidget(m_tabs);
        auto* tabLayout = new QVBoxLayout(tab);
        tabLayout->addWidget(table);

        const int index = m_tabs->addTab(tab, title);

        auto* label = new HintLabel(hint, this);
        layout->addWidget(label);
        label->setVisible(m_tabs->currentIndex() == index);
        QObject::connect(m_tabs, &QTabWidget::currentChanged, label,
                         [label, index](int current) { label->setVisible(current == index); });
    };

    addTab(tr("Custom Fields"),
           tr("Use %cf_name% in scripts. Field names can contain letters A–Z, digits and underscores."), m_fieldTable);
    addTab(tr("Custom Functions"),
           tr("Enter argument names separated by commas. Use $arg(text) in the script to read the argument ‘text’. "
              "Call the function with $cf_name(%title%)."),
           m_functionTable);

    layout->addWidget(new HintLabel(tr("Changes take effect after restarting fooyin."), this));

    // An edit in either table can resolve a reference in the other
    for(const auto* table : {m_fieldTable, m_functionTable}) {
        auto* other        = table == m_fieldTable ? m_functionTable : m_fieldTable;
        const auto refresh = [other] {
            other->refreshValidation();
        };
        QObject::connect(table->model(), &QAbstractItemModel::dataChanged, other, refresh);
        QObject::connect(table->model(), &QAbstractItemModel::rowsRemoved, other, refresh);
    }
}

void CustomScriptsPageWidget::load()
{
    m_fields->populate();
    m_functions->populate();
    m_fieldTable->resizeColumnToContents(1);
    m_functionTable->resizeColumnToContents(2);
    m_fieldTable->setCurrentIndex(m_fields->index(0, 1));
    m_functionTable->setCurrentIndex(m_functions->index(0, 1));
}

void CustomScriptsPageWidget::apply()
{
    const auto before     = m_registry->definitions();
    const int fieldRow    = m_fieldTable->currentIndex().row();
    const int functionRow = m_functionTable->currentIndex().row();

    m_fields->apply();
    m_functions->apply();
    m_fieldTable->setCurrentIndex(m_fields->index(fieldRow, 1));
    m_functionTable->setCurrentIndex(m_functions->index(functionRow, 1));

    if(!std::ranges::is_permutation(before, m_registry->definitions())) {
        GuiApplication::promptForRestart(this, tr("Custom scripts changed"), m_settings);
    }
}

void CustomScriptsPageWidget::reset()
{
    const auto before = m_registry->definitions();

    m_fields->reset();
    m_functions->reset();

    load();

    if(!std::ranges::is_permutation(before, m_registry->definitions())) {
        GuiApplication::promptForRestart(this, tr("Custom scripts changed"), m_settings);
    }
}

QString CustomScriptsPageWidget::validationError() const
{
    const auto error = firstError();
    if(error.message.isEmpty()) {
        return {};
    }

    const bool function = error.index.model() == m_functions;
    auto* table         = function ? m_functionTable : m_fieldTable;
    m_tabs->setCurrentIndex(function ? 1 : 0);
    table->validate([this, table] {
        const auto current = firstError();
        return current.index.model() == table->model() ? current : ValidationError{};
    });

    return error.message;
}

ValidationError CustomScriptsPageWidget::firstError() const
{
    if(auto error = m_fields->firstError(); error.index.isValid()) {
        return error;
    }
    if(auto error = m_functions->firstError(); error.index.isValid()) {
        return error;
    }

    const auto scripts = CustomScriptRegistry::definitions(m_fields->pendingItems(), m_functions->pendingItems());
    if(const auto error = CustomScripts::validate(scripts); !error.message.isEmpty()) {
        const auto* model = error.function ? m_functionTable->model() : m_fieldTable->model();
        const int column  = error.invalidName ? 1 : error.invalidArguments ? 2 : model->columnCount() - 1;

        for(int row{0}; row < model->rowCount(); ++row) {
            const auto name = model->index(row, 1).data(Qt::EditRole).toString();
            if(name.compare(error.name, Qt::CaseInsensitive) == 0) {
                return {.index = model->index(row, column), .message = error.message};
            }
        }
        return {.index = {}, .message = error.message};
    }
    return {};
}
} // namespace

CustomScriptsPage::CustomScriptsPage(CustomScriptRegistry* registry, SettingsManager* settings, QObject* parent)
    : SettingsPage{settings->settingsDialog(), parent}
{
    setId(Constants::Page::CustomScripts);
    setName(tr("Custom Fields & Functions"));
    setCategory({tr("Scripting")});
    setRelativePosition(SettingsPageRelativePosition::Before, Constants::Page::Advanced);
    setWidgetCreator([registry, settings] { return new CustomScriptsPageWidget(registry, settings); });
}
} // namespace Fooyin

#include "customscriptspage.moc"
#include "moc_customscriptspage.cpp"
