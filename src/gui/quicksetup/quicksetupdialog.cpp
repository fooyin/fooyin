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

#include "quicksetupdialog.h"

#include "playlist/playlistwidget.h"
#include "playlist/presetregistry.h"

#include <gui/guisettings.h>
#include <gui/guiutils.h>
#include <gui/layout/editablelayout.h>
#include <gui/layout/layoutprovider.h>
#include <gui/theme/themeregistry.h>

#include <QApplication>
#include <QDialogButtonBox>
#include <QEvent>
#include <QGridLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyle>
#include <QStyleFactory>

using namespace Qt::StringLiterals;

namespace Fooyin {
QuickSetupDialog::QuickSetupDialog(LayoutProvider* layoutProvider, ThemeRegistry* themeRegistry,
                                   PresetRegistry* presetRegistry, EditableLayout* editableLayout,
                                   SettingsManager* settings, QWidget* parent)
    : QDialog{parent}
    , m_layoutProvider{layoutProvider}
    , m_themeRegistry{themeRegistry}
    , m_presetRegistry{presetRegistry}
    , m_editableLayout{editableLayout}
    , m_settings{settings}
    , m_useNativeDarkMode{QApplication::style()
                          && !Gui::styleSupportsCustomPalette(Gui::styleName(QApplication::style()))}
    , m_selectingStyle{false}
    , m_layoutList{new QListWidget(this)}
    , m_themeList{new QListWidget(this)}
    , m_styleList{new QListWidget(this)}
    , m_playlistPresetList{new QListWidget(this)}
    , m_themeLabel{Gui::createSectionHeader(m_useNativeDarkMode ? tr("Dark mode") : tr("Colours"), this)}
    , m_playlistPresetLabel{Gui::createSectionHeader(tr("Playlist Layout"), this)}
    , m_accept{new QPushButton(tr("OK"), this)}
{
    setObjectName(u"Quick Setup"_s);
    setWindowTitle(tr("Quick Setup"));
    setModal(true);

    auto* layout = new QGridLayout(this);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setHorizontalSpacing(16);

    auto* buttons = new QDialogButtonBox(this);
    buttons->addButton(m_accept, QDialogButtonBox::AcceptRole);
    QObject::connect(buttons, &QDialogButtonBox::accepted, this, &QuickSetupDialog::close);

    int row{0};
    layout->addWidget(Gui::createSectionHeader(tr("Layout"), this), row, 0);
    layout->addWidget(m_themeLabel, row++, 1);
    layout->addWidget(m_layoutList, row, 0);
    layout->addWidget(m_themeList, row++, 1);
    layout->addWidget(Gui::createSectionHeader(tr("Widget Style"), this), row, 0);
    layout->addWidget(m_playlistPresetLabel, row++, 1);
    layout->addWidget(m_styleList, row, 0);
    layout->addWidget(m_playlistPresetList, row++, 1);
    layout->addWidget(buttons, row++, 0, 1, 2);
    layout->setRowStretch(1, 3);
    layout->setRowStretch(4, 2);
    layout->setColumnStretch(0, 1);
    layout->setColumnStretch(1, 1);

    m_layoutList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_themeList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_styleList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_playlistPresetList->setSelectionMode(QAbstractItemView::SingleSelection);

    populateLayouts();
    populateThemes();
    populateStyles();
    populatePlaylistPresets();

    m_styleList->viewport()->installEventFilter(this);

    QObject::connect(m_styleList, &QListWidget::currentItemChanged, this, &QuickSetupDialog::changeStyle);
    QObject::connect(m_layoutList, &QListWidget::currentItemChanged, this, &QuickSetupDialog::changeLayout);
    QObject::connect(m_themeList, &QListWidget::currentItemChanged, this, &QuickSetupDialog::changeTheme);
    QObject::connect(m_playlistPresetList, &QListWidget::currentItemChanged, this,
                     &QuickSetupDialog::changePlaylistPreset);

    const auto playlists = m_editableLayout->findWidgetsByType<PlaylistWidget>();
    m_playlistPresetLabel->setEnabled(!playlists.empty());
    m_playlistPresetList->setEnabled(!playlists.empty());
}

QSize QuickSetupDialog::sizeHint() const
{
    return {700, 520};
}

bool QuickSetupDialog::eventFilter(QObject* watched, QEvent* event)
{
    // A style change can move a different row under the pointer while Qt is still selecting it
    if(watched == m_styleList->viewport()) {
        if(event->type() == QEvent::MouseButtonPress) {
            m_selectingStyle = true;
        }
        else if(event->type() == QEvent::MouseButtonRelease && m_selectingStyle) {
            m_selectingStyle = false;
            QMetaObject::invokeMethod(this, &QuickSetupDialog::changeStyle, Qt::QueuedConnection);
        }
    }

    return QDialog::eventFilter(watched, event);
}

void QuickSetupDialog::populateLayouts() const
{
    const auto current = m_layoutProvider->currentLayout();

    const auto layouts = m_layoutProvider->layouts();
    for(const auto& layout : layouts) {
        auto* item = new QListWidgetItem(layout.name(), m_layoutList);
        item->setData(Id, layout.name());
        if(layout.name() == current.name()) {
            m_layoutList->setCurrentItem(item);
        }
    }
}

void QuickSetupDialog::populateThemes() const
{
    const QSignalBlocker blocker{m_themeList};
    m_themeList->clear();

    if(m_useNativeDarkMode) {
        auto* disabled = new QListWidgetItem(tr("Disabled"), m_themeList);
        disabled->setData(Id, 0);

        auto* enabled = new QListWidgetItem(tr("Enabled"), m_themeList);
        enabled->setData(Id, 1);

        const auto* style = QApplication::style();
        if(!style || !Gui::styleSupportsDarkMode(Gui::styleName(style))) {
            enabled->setFlags(enabled->flags() & ~Qt::ItemIsEnabled);
            enabled->setToolTip(tr("Dark mode is not supported by the current style."));
        }

        m_themeList->setCurrentItem(m_settings->value<Settings::Gui::DarkMode>() ? enabled : disabled);
        return;
    }

    auto* systemDefaults = new QListWidgetItem(tr("System defaults"), m_themeList);
    systemDefaults->setData(Id, -1);

    const auto current = m_settings->value<Settings::Gui::CustomTheme>().value<FyTheme>();

    QListWidgetItem* currentThemeItem{systemDefaults};

    const auto themes = m_themeRegistry->items();
    for(const auto& theme : themes) {
        auto* item = new QListWidgetItem(theme.name, m_themeList);
        item->setData(Id, theme.id);
        if(currentThemeItem == systemDefaults && !current.colours.isEmpty() && theme.colours == current.colours) {
            currentThemeItem = item;
        }
    }

    m_themeList->setCurrentItem(currentThemeItem);
}

void QuickSetupDialog::populateStyles() const
{
    auto* systemDefault = new QListWidgetItem(tr("System default"), m_styleList);
    systemDefault->setData(Id, QString{});

    auto styles = QStyleFactory::keys();
    styles.prepend(u"fooyin"_s);

    const auto current = m_settings->value<Settings::Gui::Style>();
    QListWidgetItem* currentStyleItem{systemDefault};
    for(const auto& style : styles) {
        auto* item = new QListWidgetItem(style, m_styleList);
        item->setData(Id, style);
        if(style.compare(current, Qt::CaseInsensitive) == 0) {
            currentStyleItem = item;
        }
    }

    m_styleList->setCurrentItem(currentStyleItem);
}

void QuickSetupDialog::populatePlaylistPresets() const
{
    const auto presets = m_presetRegistry->items();
    for(const auto& preset : presets) {
        auto* item = new QListWidgetItem(preset.name, m_playlistPresetList);
        item->setData(Id, preset.id);
    }

    selectCurrentPlaylistPreset();
}

void QuickSetupDialog::selectCurrentPlaylistPreset() const
{
    const auto playlists = m_editableLayout->findWidgetsByType<PlaylistWidget>();
    if(playlists.empty()) {
        m_playlistPresetList->clearSelection();
        m_playlistPresetList->setCurrentItem(nullptr);
        return;
    }

    const PlaylistPreset currentPreset = playlists.front()->layoutState().currentPreset;
    if(!currentPreset.isValid()) {
        m_playlistPresetList->clearSelection();
        m_playlistPresetList->setCurrentItem(nullptr);
        return;
    }

    QListWidgetItem* currentPresetItem{nullptr};
    for(int row{0}; row < m_playlistPresetList->count(); ++row) {
        auto* item = m_playlistPresetList->item(row);
        if(!item) {
            continue;
        }

        const int presetId = item->data(Id).toInt();
        if(presetId == currentPreset.id) {
            currentPresetItem = item;
            break;
        }
    }

    const QSignalBlocker blocker{m_playlistPresetList};
    m_playlistPresetList->setCurrentItem(currentPresetItem);
}

void QuickSetupDialog::changeStyle()
{
    if(m_selectingStyle || !m_styleList->currentItem()) {
        return;
    }

    const auto name = m_styleList->currentItem()->data(Id).toString();
    if(name == m_settings->value<Settings::Gui::Style>()) {
        return;
    }

    m_settings->set<Settings::Gui::Style>(name);

    const auto* style   = QApplication::style();
    m_useNativeDarkMode = style && !Gui::styleSupportsCustomPalette(Gui::styleName(style));
    m_themeLabel->setText(m_useNativeDarkMode ? tr("Dark mode") : tr("Colours"));
    populateThemes();
}

void QuickSetupDialog::changeLayout()
{
    if(!m_layoutList->currentItem()) {
        return;
    }

    const QString name = m_layoutList->currentItem()->data(Id).toString();
    const auto layout  = m_layoutProvider->layoutByName(name);
    if(!layout.isValid()) {
        return;
    }

    m_editableLayout->changeLayout(layout);

    const auto playlists = m_editableLayout->findWidgetsByType<PlaylistWidget>();
    m_playlistPresetLabel->setEnabled(!playlists.empty());
    m_playlistPresetList->setEnabled(!playlists.empty());
    selectCurrentPlaylistPreset();
}

void QuickSetupDialog::changeTheme()
{
    if(!m_themeList->currentItem()) {
        return;
    }

    const int id = m_themeList->currentItem()->data(Id).toInt();
    if(m_useNativeDarkMode) {
        m_settings->set<Settings::Gui::DarkMode>(id > 0);
        return;
    }

    auto theme = m_settings->value<Settings::Gui::CustomTheme>().value<FyTheme>();
    if(id < 0) {
        theme.colours.clear();
    }
    else if(const auto preset = m_themeRegistry->itemById(id)) {
        theme.colours = preset->colours;
    }
    else {
        return;
    }

    m_settings->set<Settings::Gui::CustomTheme>(QVariant::fromValue(theme));
}

void QuickSetupDialog::changePlaylistPreset()
{
    if(!m_playlistPresetList->currentItem()) {
        return;
    }

    const int id = m_playlistPresetList->currentItem()->data(Id).toInt();
    if(const auto preset = m_presetRegistry->itemById(id)) {
        const auto playlists = m_editableLayout->findWidgetsByType<PlaylistWidget>();
        for(auto* playlist : playlists) {
            if(playlist) {
                playlist->changePreset(preset.value());
            }
        }
    }
}
} // namespace Fooyin

#include "moc_quicksetupdialog.cpp"
