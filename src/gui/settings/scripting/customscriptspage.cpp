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
#include <utils/settings/settingspage.h>

#include <QCoreApplication>
#include <QMessageBox>
#include <QVBoxLayout>

#include <algorithm>
#include <concepts>

namespace Fooyin {
namespace {
using ValidationError = ExtendableTableModel::ValidationError;
using Variables       = CustomScriptRegistry::Variables;
using Functions       = CustomScriptRegistry::Functions;

struct ScriptModels
{
    CustomScriptRegistry* registry;
    SettingsManager* settings;
    ScriptActionsModel<Variables>* variables;
    ScriptActionsModel<Functions>* functions;

    [[nodiscard]] CustomScripts::Definitions pendingDefinitions() const
    {
        return CustomScriptRegistry::definitions(variables->pendingItems(), functions->pendingItems());
    }
};

template <typename Registry>
class CustomScriptsPageWidget : public SettingsPageWidget
{
    Q_DECLARE_TR_FUNCTIONS(Fooyin::CustomScriptsPageWidget)

    static constexpr bool IsFunction = std::same_as<Registry, Functions>;

public:
    CustomScriptsPageWidget(const ScriptModels& models, ScriptActionsModel<Registry>* model,
                            ExtendableTableModel* other);

    void load() override;
    void apply() override;
    void reset() override;

    [[nodiscard]] QString validationError() const override;

private:
    [[nodiscard]] ValidationError firstError() const;

    ScriptModels m_models;
    ScriptActionsModel<Registry>* m_model;
    ScriptActionsEditor* m_table;
    bool m_resetBlocked{false};
};

template <typename Registry>
CustomScriptsPageWidget<Registry>::CustomScriptsPageWidget(const ScriptModels& models,
                                                           ScriptActionsModel<Registry>* model,
                                                           ExtendableTableModel* other)
    : m_models{models}
    , m_model{model}
    , m_table{new ScriptActionsEditor(model, false, this)}
{
    setProperty(InlineValidationProperty, true);

    const auto hint
        = IsFunction
            ? tr("Enter argument names separated by commas. Use $arg(text) in the script to read the argument ‘text’. "
                 "Call the function with $cs_name(%title%).")
            : tr("Use %cs_name% in scripts. Variable names can contain letters A–Z, digits and underscores.");

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_table, 1);
    layout->addWidget(new HintLabel(hint, this));
    layout->addWidget(new HintLabel(tr("Changes take effect after restarting fooyin."), this));

    // An edit on the other page can resolve a reference on this one
    QObject::connect(other, &QAbstractItemModel::dataChanged, m_table, &ScriptActionsEditor::refreshValidation);
    QObject::connect(other, &QAbstractItemModel::rowsRemoved, m_table, &ScriptActionsEditor::refreshValidation);
    QObject::connect(other, &QAbstractItemModel::modelReset, m_table, &ScriptActionsEditor::refreshValidation);
}

template <typename Registry>
void CustomScriptsPageWidget<Registry>::load()
{
    // SettingsDialog reloads the page after every reset
    if(std::exchange(m_resetBlocked, false)) {
        return;
    }

    m_model->populate();
    m_table->resizeColumnToContents(IsFunction ? 2 : 1);
    m_table->setCurrentIndex(m_model->index(0, 1));
}

template <typename Registry>
void CustomScriptsPageWidget<Registry>::apply()
{
    const auto before = m_models.registry->definitions();
    const int row     = m_table->currentIndex().row();

    m_model->apply();
    m_table->setCurrentIndex(m_model->index(row, 1));

    // Either page may be applied first
    // Prompt once both sets of definitions are saved
    const auto after = m_models.registry->definitions();
    if(!std::ranges::is_permutation(before, after)
       && std::ranges::is_permutation(after, m_models.pendingDefinitions())) {
        GuiApplication::promptForRestart(this, tr("Custom scripts changed"), m_models.settings);
    }
}

template <typename Registry>
void CustomScriptsPageWidget<Registry>::reset()
{
    // Reset is immediate, so check references from the other page's saved scripts
    const auto* registry = m_models.registry;
    const auto defaults
        = CustomScriptRegistry::definitions(IsFunction ? registry->variables.items() : Variables::defaults(),
                                            IsFunction ? Functions::defaults() : registry->functions.items());
    if(const auto error = CustomScripts::validate(defaults); !error.message.isEmpty()) {
        m_resetBlocked = true;
        QMessageBox::warning(this, tr("Cannot reset custom scripts"),
                             tr("Resetting this page would break a saved script.\n\n%1").arg(error.message));
        return;
    }

    const auto before = registry->definitions();
    m_model->reset();
    if(!std::ranges::is_permutation(before, registry->definitions())) {
        GuiApplication::promptForRestart(this, tr("Custom scripts changed"), m_models.settings);
    }
}

template <typename Registry>
QString CustomScriptsPageWidget<Registry>::validationError() const
{
    return m_table->validate([this] { return firstError(); }).message;
}

template <typename Registry>
ValidationError CustomScriptsPageWidget<Registry>::firstError() const
{
    auto local = m_model->firstError();
    if(local.index.isValid()) {
        return local;
    }

    const auto error = CustomScripts::validate(m_models.pendingDefinitions());
    if(error.message.isEmpty()) {
        return {};
    }
    if(error.function != IsFunction) {
        const auto* registry = m_models.registry;
        const bool changed   = error.function ? m_models.functions->pendingItems() != registry->functions.items()
                                              : m_models.variables->pendingItems() != registry->variables.items();
        if(changed) {
            return {};
        }
        return {.index = m_table->currentIndex(), .message = error.message};
    }

    const int column = error.invalidName ? 1 : error.invalidArguments ? 2 : m_model->columnCount({}) - 1;
    for(int row{0}; row < m_model->rowCount({}); ++row) {
        const auto name = m_model->index(row, 1).data(Qt::EditRole).toString();
        if(name.compare(error.name, Qt::CaseInsensitive) == 0) {
            return {.index = m_model->index(row, column), .message = error.message};
        }
    }
    return {.index = {}, .message = error.message};
}

class CustomScriptsPage : public SettingsPage
{
    Q_OBJECT

public:
    template <typename Registry>
    CustomScriptsPage(const ScriptModels& models, ScriptActionsModel<Registry>* model, ExtendableTableModel* other,
                      QObject* parent)
        : SettingsPage{models.settings->settingsDialog(), parent}
    {
        static constexpr bool functions = std::same_as<Registry, Functions>;

        setId(functions ? Constants::Page::ScriptingFunctions : Constants::Page::ScriptingVariables);
        setName(functions ? tr("Custom Functions") : tr("Custom Variables"));
        setCategory({tr("Scripting")});
        setRelativePosition(SettingsPageRelativePosition::Before, Constants::Page::Advanced);
        setWidgetCreator([models, model, other] { return new CustomScriptsPageWidget(models, model, other); });
    }
};
} // namespace

void registerCustomScriptPages(CustomScriptRegistry* registry, SettingsManager* settings, QObject* parent)
{
    const ScriptModels models{.registry  = registry,
                              .settings  = settings,
                              .variables = new ScriptActionsModel(&registry->variables, parent),
                              .functions = new ScriptActionsModel(&registry->functions, parent)};
    new CustomScriptsPage(models, models.variables, models.functions, parent);
    new CustomScriptsPage(models, models.functions, models.variables, parent);
}
} // namespace Fooyin

#include "customscriptspage.moc"
