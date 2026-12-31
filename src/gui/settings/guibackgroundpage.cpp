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

#include "guibackgroundpage.h"

#include "internalguisettings.h"
#include "widgetbackgrounddialog.h"

#include <gui/guiconstants.h>
#include <gui/layout/editablelayout.h>
#include <gui/widgets/backgroundconfigwidget.h>
#include <gui/widgets/hintlabel.h>
#include <utils/settings/settingsmanager.h>

#include <QCheckBox>
#include <QGroupBox>
#include <QJsonObject>
#include <QPushButton>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
class GuiBackgroundPageWidget : public SettingsPageWidget
{
    Q_OBJECT

public:
    explicit GuiBackgroundPageWidget(SettingsManager* settings, EditableLayout* editableLayout);

    void load() override;
    void apply() override;
    void reset() override;

private:
    void configureWidgetBackgrounds();

    SettingsManager* m_settings;
    EditableLayout* m_editableLayout;
    BackgroundConfigWidget* m_background;
    QCheckBox* m_showOnWindow;
    QCheckBox* m_useSharedBase;
};
} // namespace

GuiBackgroundPageWidget::GuiBackgroundPageWidget(SettingsManager* settings, EditableLayout* editableLayout)
    : m_settings{settings}
    , m_editableLayout{editableLayout}
    , m_background{new BackgroundConfigWidget(this)}
    , m_showOnWindow{new QCheckBox(tr("Extend the background to tabs, toolbars and gaps between widgets"), this)}
    , m_useSharedBase{new QCheckBox(tr("Use a shared base colour"), this)}
{
    m_background->setOptions(BackgroundConfigWidget::TrackPreference | BackgroundConfigWidget::FadeDuration
                             | BackgroundConfigWidget::NoGlobalSource);

    m_showOnWindow->setToolTip(tr("Widgets keep their own background settings."));
    m_useSharedBase->setToolTip(
        tr("Uses an opaque theme base colour beneath the artwork to keep colouring consistent across widgets.\n"
           "When disabled, the artwork blends with each widget’s own background."));

    auto* configureWidgets = new QPushButton(tr("Configure widget backgrounds…"), this);
    QObject::connect(configureWidgets, &QPushButton::clicked, this,
                     &GuiBackgroundPageWidget::configureWidgetBackgrounds);

    auto* windowGroup  = new QGroupBox(tr("Window && Widgets"), this);
    auto* windowLayout = new QVBoxLayout(windowGroup);
    windowLayout->addWidget(m_showOnWindow);
    windowLayout->addWidget(
        new HintLabel(tr("Some widget styles may obscure parts of the background image."), windowGroup));
    windowLayout->addWidget(m_useSharedBase);
    windowLayout->addWidget(configureWidgets, 0, Qt::AlignLeft);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(
        new HintLabel(tr("Choose ‘Global background’ in a widget’s background settings to use this image."), this));
    layout->addWidget(m_background);
    layout->addWidget(windowGroup);
    layout->addStretch();
}

void GuiBackgroundPageWidget::load()
{
    const auto values
        = QJsonObject::fromVariantMap(m_settings->value<Settings::Gui::Internal::GlobalBackground>().toMap());
    BackgroundConfig config;
    config.loadLayout(values);
    m_background->setConfig(config);
    m_showOnWindow->setChecked(values.value("ShowOnWindow"_L1).toBool());
    m_useSharedBase->setChecked(values.value("UseSharedBase"_L1).toBool());
}

void GuiBackgroundPageWidget::apply()
{
    QJsonObject config;
    m_background->config().saveLayout(config);
    config["ShowOnWindow"_L1]  = m_showOnWindow->isChecked();
    config["UseSharedBase"_L1] = m_useSharedBase->isChecked();
    m_settings->set<Settings::Gui::Internal::GlobalBackground>(config.toVariantMap());
}

void GuiBackgroundPageWidget::reset()
{
    m_settings->reset<Settings::Gui::Internal::GlobalBackground>();
}

void GuiBackgroundPageWidget::configureWidgetBackgrounds()
{
    auto* dialog = new WidgetBackgroundDialog(m_editableLayout, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
}

GuiBackgroundPage::GuiBackgroundPage(SettingsManager* settings, EditableLayout* editableLayout, QObject* parent)
    : SettingsPage{settings->settingsDialog(), parent}
{
    setId(Constants::Page::InterfaceBackground);
    setName(tr("Background"));
    setCategory({tr("Interface")});
    setWidgetCreator([settings, editableLayout] { return new GuiBackgroundPageWidget(settings, editableLayout); });
}
} // namespace Fooyin

#include "guibackgroundpage.moc"
#include "moc_guibackgroundpage.cpp"
