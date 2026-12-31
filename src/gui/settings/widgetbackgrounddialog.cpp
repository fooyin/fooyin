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

#include "widgetbackgrounddialog.h"

#include "filters/filterwidget.h"

#include <gui/layout/editablelayout.h>
#include <gui/widgets/backgroundconfigwidget.h>
#include <gui/widgets/hintlabel.h>
#include <utils/helpers.h>

#include <QDialogButtonBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QImageReader>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTreeWidget>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
BackgroundImageMode backgroundSource(const BackgroundConfig& config)
{
    return config.usesTrackArtwork() ? BackgroundImageMode::AlbumCover
                                     : static_cast<BackgroundImageMode>(config.imageMode);
}

QString sourceName(BackgroundImageMode source)
{
    switch(source) {
        case BackgroundImageMode::None:
            return BackgroundConfigWidget::tr("No background image");
        case BackgroundImageMode::Global:
            return BackgroundConfigWidget::tr("Global background");
        case BackgroundImageMode::Custom:
            return BackgroundConfigWidget::tr("Custom image");
        case BackgroundImageMode::AlbumCover:
        case BackgroundImageMode::AlbumCoverPreferEmbedded:
        case BackgroundImageMode::AlbumCoverPreferDirectory:
            return BackgroundConfigWidget::tr("Track artwork");
    }
    return {};
}

QString widgetLabel(const FyWidget* widget)
{
    QStringList parts{widget->name()};

    // Not the cleanest, but it will do for now
    if(const auto* filter = qobject_cast<const Filters::FilterWidget*>(widget)) {
        QStringList columns;
        for(const auto& column : filter->columns()) {
            if(!column.name.isEmpty()) {
                columns.append(column.name);
            }
        }
        if(!columns.isEmpty()) {
            parts.append(columns.join(u", "_s));
        }
    }

    if(widget->findToolbar()) {
        parts.append(WidgetBackgroundDialog::tr("Toolbar"));
    }
    else {
        for(auto* parent = widget->parentWidget(); parent; parent = parent->parentWidget()) {
            const auto* tabs = qobject_cast<const QTabWidget*>(parent);
            if(!tabs) {
                continue;
            }

            for(int i{0}; i < tabs->count(); ++i) {
                const auto* page = tabs->widget(i);
                if(page == widget || page->isAncestorOf(widget)) {
                    const QString title = tabs->tabText(i);
                    if(!title.isEmpty() && !parts.contains(title)) {
                        parts.append(title);
                    }
                    break;
                }
            }
        }
    }

    return parts.join(u" — "_s);
}
} // namespace

WidgetBackgroundDialog::WidgetBackgroundDialog(EditableLayout* editableLayout, QWidget* parent)
    : QDialog{parent}
    , m_background{new BackgroundConfigWidget(this)}
    , m_widgets{new QTreeWidget(this)}
    , m_selection{new QLabel(this)}
    , m_buttons{new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Close, this)}
{
    setWindowTitle(tr("Configure Widget Backgrounds"));
    resize(1000, 570);

    m_background->setOptions(BackgroundConfigWidget::TrackPreference | BackgroundConfigWidget::FadeDuration
                             | BackgroundConfigWidget::Compact);

    BackgroundConfig config;
    config.imageMode = static_cast<int>(BackgroundImageMode::Global);
    m_background->setConfig(config);

    m_widgets->setHeaderLabels({tr("Widget"), tr("Current background")});
    m_widgets->setRootIsDecorated(false);
    m_widgets->setUniformRowHeights(true);
    m_widgets->setSelectionMode(QAbstractItemView::NoSelection);
    m_widgets->header()->setStretchLastSection(false);
    m_widgets->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_widgets->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);

    auto* group = new QGroupBox(tr("Widgets"), this);

    auto* all      = new QPushButton(tr("Select all"), group);
    auto* none     = new QPushButton(tr("Select none"), group);
    auto* bySource = new QPushButton(tr("Select by background"), group);

    auto* menu = new QMenu(bySource);
    for(const auto source : {BackgroundImageMode::None, BackgroundImageMode::Global, BackgroundImageMode::AlbumCover,
                             BackgroundImageMode::Custom}) {
        menu->addAction(sourceName(source), this, [this, source] { selectWidgets(source, true); });
    }
    bySource->setMenu(menu);

    for(auto* button : {all, none, bySource}) {
        button->setAutoDefault(false);
    }
    QObject::connect(all, &QPushButton::clicked, this, [this] { selectWidgets({}, true); });
    QObject::connect(none, &QPushButton::clicked, this, [this] { selectWidgets({}, false); });

    auto* widgetLayout = new QGridLayout(group);

    int row{0};
    widgetLayout->addWidget(m_widgets, row++, 0, 1, 4);
    widgetLayout->addWidget(all, row, 0);
    widgetLayout->addWidget(none, row, 1);
    widgetLayout->addWidget(bySource, row++, 2);
    widgetLayout->setColumnStretch(3, 1);

    QObject::connect(m_buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this,
                     &WidgetBackgroundDialog::apply);
    QObject::connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QGridLayout(this);

    row = 0;
    layout->addWidget(group, row, 0, 2, 1);
    layout->addWidget(m_background, row++, 1, Qt::AlignTop);
    layout->setRowStretch(row, 1);
    layout->addWidget(new HintLabel(tr("Changes to widgets take effect immediately."), this), row++, 1, Qt::AlignTop);
    layout->addWidget(m_selection, row, 0);
    layout->addWidget(m_buttons, row++, 1);
    layout->setColumnStretch(0, 6);
    layout->setColumnStretch(1, 5);

    populate(editableLayout);
    selectWidgets(BackgroundImageMode::None, true);

    QObject::connect(m_widgets, &QTreeWidget::itemChanged, this, &WidgetBackgroundDialog::updateSelection);
    QObject::connect(editableLayout, &EditableLayout::layoutChanged, this, &QDialog::reject);
}

void WidgetBackgroundDialog::populate(EditableLayout* layout)
{
    const auto widgets = layout->allWidgets();
    for(auto* widget : widgets) {
        const auto* configurable = qobject_cast<BackgroundConfigurable*>(widget);
        if(!configurable) {
            continue;
        }

        const QString label = Utils::findUniqueString(widgetLabel(widget), m_targets,
                                                      [](const Target& target) { return target.item->text(0); });
        const auto source   = backgroundSource(configurable->backgroundConfig());
        auto* item          = new QTreeWidgetItem(m_widgets, {label, sourceName(source)});
        item->setToolTip(0, label);
        m_targets.push_back({.widget = widget, .item = item, .source = source});
    }
    m_widgets->sortItems(0, Qt::AscendingOrder);
}

void WidgetBackgroundDialog::selectWidgets(std::optional<BackgroundImageMode> source, bool checked)
{
    const QSignalBlocker blocker{m_widgets};

    for(const auto& target : m_targets) {
        const bool select = checked && (!source || source == target.source);
        target.item->setCheckState(0, select ? Qt::Checked : Qt::Unchecked);
    }
    updateSelection();
}

void WidgetBackgroundDialog::updateSelection()
{
    const int count = static_cast<int>(std::ranges::count_if(
        m_targets, [](const Target& target) { return target.item->checkState(0) == Qt::Checked; }));
    m_selection->setText(m_targets.empty() ? tr("No supporting widgets in this layout")
                                           : tr("%Ln selected", nullptr, count));
    m_buttons->button(QDialogButtonBox::Apply)->setEnabled(count > 0);
}

void WidgetBackgroundDialog::apply()
{
    const auto config = m_background->config();
    const auto source = backgroundSource(config);
    if(source == BackgroundImageMode::Custom && !QImageReader{config.customImage}.canRead()) {
        QMessageBox::warning(this, windowTitle(), tr("Choose a readable image file."));
        return;
    }

    const QSignalBlocker blocker{m_widgets};

    for(auto& target : m_targets) {
        if(!target.widget || target.item->checkState(0) != Qt::Checked) {
            continue;
        }

        auto* widget       = qobject_cast<BackgroundConfigurable*>(target.widget.data());
        const auto current = widget->backgroundConfig();

        auto next{config};
        if(source == BackgroundImageMode::None || source == BackgroundImageMode::Global) {
            next           = current;
            next.imageMode = config.imageMode;
        }
        if(next != current) {
            widget->setBackgroundConfig(next);
        }

        target.source = backgroundSource(widget->backgroundConfig());
        target.item->setText(1, sourceName(target.source));
    }
}
} // namespace Fooyin

#include "moc_widgetbackgrounddialog.cpp"
