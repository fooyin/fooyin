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

#include "radioguidewidget.h"

#include "radiobrowsercontroller.h"
#include "radioguideconfig.h"
#include "radioguideconfigdialog.h"
#include "radioguidemodel.h"
#include "radioguideview.h"
#include "radiostationdialog.h"
#include "radiostationimportexportdialog.h"

#include <core/coresettings.h>
#include <gui/coverprovider.h>
#include <gui/guisettings.h>
#include <gui/widgets/backgroundimagesource.h>
#include <utils/modelutils.h>
#include <utils/settings/settingsmanager.h>
#include <utils/utils.h>

#include <QAbstractItemModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

constexpr auto GuideDisplayDefaults = "RadioBrowser/GuideDisplayDefaults"_L1;
constexpr auto GuideState           = "RadioBrowser/GuideState"_L1;
constexpr auto LastEntryKey         = "LastEntry"_L1;

namespace Fooyin::RadioBrowser {
namespace {
void saveDisplayConfig(const RadioGuideConfig& config, QJsonObject& layout)
{
    layout["ShowScrollbar"_L1] = config.showScrollbar;

    QJsonObject background;
    config.background.saveLayout(background);
    layout["Background"_L1] = background;
}

QString loadingTextForCategory(const RadioCategoryType type)
{
    switch(type) {
        case RadioCategoryType::Country:
            return RadioGuideWidget::tr("Loading Countries…");
        case RadioCategoryType::Language:
            return RadioGuideWidget::tr("Loading Languages…");
        case RadioCategoryType::Tag:
            return RadioGuideWidget::tr("Loading Genres…");
        case RadioCategoryType::Codec:
            return RadioGuideWidget::tr("Loading Codecs…");
    }

    return RadioGuideWidget::tr("Loading…");
}

QString sectionExpansionKey(const QModelIndex& index)
{
    return index.data(RadioGuideModel::SectionKeyRole).toString();
}

void expandSections(QTreeView* view, const QAbstractItemModel* model, const QModelIndex& parent = {})
{
    for(int row{0}; row < model->rowCount(parent); ++row) {
        const QModelIndex index = model->index(row, 0, parent);
        if(index.data(RadioGuideModel::ItemKindRole).toInt() == static_cast<int>(ItemKind::Section)) {
            view->expand(index);
            expandSections(view, model, index);
        }
    }
}

QModelIndex findActionIndex(const QAbstractItemModel* model, const Action action, const QModelIndex& parent = {})
{
    for(int row{0}; row < model->rowCount(parent); ++row) {
        const QModelIndex index = model->index(row, 0, parent);
        const auto kind         = static_cast<ItemKind>(index.data(RadioGuideModel::ItemKindRole).toInt());
        if(kind == ItemKind::Action && index.data(RadioGuideModel::ActionRole).toInt() == static_cast<int>(action)) {
            return index;
        }

        if(const QModelIndex childIndex = findActionIndex(model, action, index); childIndex.isValid()) {
            return childIndex;
        }
    }

    return {};
}

void collapseDefaultSections(QTreeView* view, const QAbstractItemModel* model)
{
    for(int row{0}; row < model->rowCount(); ++row) {
        const QModelIndex index  = model->index(row, 0);
        const QString sectionKey = sectionExpansionKey(index);
        if(sectionKey.isEmpty()) {
            continue;
        }

        if(sectionKey != RadioGuideWidget::tr("Selections") && sectionKey != RadioGuideWidget::tr("Library")) {
            view->collapse(index);
        }
    }
}

QString discoverEntryKey(const QModelIndex& index)
{
    if(!index.isValid()) {
        return {};
    }

    const auto kind = static_cast<ItemKind>(index.data(RadioGuideModel::ItemKindRole).toInt());

    switch(kind) {
        case ItemKind::Action:
            return u"action:%1"_s.arg(index.data(RadioGuideModel::ActionRole).toInt());
        case ItemKind::Category:
            return u"category:%1:%2"_s.arg(index.data(RadioGuideModel::CategoryTypeRole).toInt())
                .arg(index.data(RadioGuideModel::CategoryValueRole).toString());
        case ItemKind::SavedSearch:
            return u"saved:%1"_s.arg(index.data(RadioGuideModel::SavedSearchIdRole).toString());
        case ItemKind::Section:
            return u"section:%1"_s.arg(index.data(RadioGuideModel::SectionKeyRole).toString());
    }

    return {};
}

QModelIndex findGuideEntryIndex(const QAbstractItemModel* model, const QString& key, const QModelIndex& parent = {})
{
    if(key.isEmpty()) {
        return {};
    }

    for(int row{0}; row < model->rowCount(parent); ++row) {
        const QModelIndex index = model->index(row, 0, parent);
        if(discoverEntryKey(index) == key) {
            return index;
        }

        if(const QModelIndex childIndex = findGuideEntryIndex(model, key, index); childIndex.isValid()) {
            return childIndex;
        }
    }

    return {};
}
} // namespace

RadioGuideWidget::RadioGuideWidget(RadioBrowserController* controller, SettingsManager* settings,
                                   PlayerController* playerController, TrackSelectionController* trackSelection,
                                   CoverRepository* coverRepository, QWidget* parent)
    : RadioWidget{parent}
    , m_controller{controller}
    , m_settings{settings}
    , m_treeView{new RadioGuideView(this)}
    , m_model{new RadioGuideModel(controller, this)}
    , m_backgroundSource{new BackgroundImageSource(new CoverProvider(coverRepository, this), playerController,
                                                   trackSelection, this)}
    , m_config{defaultConfig()}
    , m_savedSearchCount{0}
    , m_savedSearchesLoaded{false}
    , m_showCountries{m_config.showCountries}
{
    setObjectName(RadioGuideWidget::name());

    m_controller->clearActivatedBrowse();

    m_treeView->setModel(m_model);
    m_treeView->setHeaderHidden(true);
    m_treeView->setRootIsDecorated(true);
    m_treeView->setItemsExpandable(true);
    m_treeView->setAnimated(true);
    m_treeView->setIndentation(18);
    m_treeView->setUniformRowHeights(true);
    m_treeView->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_treeView->setSelectionMode(QAbstractItemView::SingleSelection);
    m_treeView->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    m_treeView->setContextMenuPolicy(Qt::CustomContextMenu);
    m_treeView->setAlternatingRowColors(false);
    setScrollbarVisible(m_config.showScrollbar);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins({});
    layout->addWidget(m_treeView);

    m_model->setTagPresets(m_config.sections, m_config.showCountries);
    initialiseModel();

    QObject::connect(m_backgroundSource, &BackgroundImageSource::pixmapChanged, m_treeView,
                     &RadioGuideView::setBackgroundPixmap);
    applyBackground();

    QObject::connect(m_treeView, &QTreeView::clicked, this, &RadioGuideWidget::activateIndex);
    QObject::connect(m_treeView, &QTreeView::activated, this, &RadioGuideWidget::activateIndex);
    QObject::connect(m_treeView, &QWidget::customContextMenuRequested, this, &RadioGuideWidget::showContextMenu);
    QObject::connect(m_controller, &RadioBrowserController::categoriesStarted, this, [this](RadioCategoryType type) {
        if(m_activeCategoryRequest == type) {
            m_treeView->setStatusText(loadingTextForCategory(type));
        }
    });
    QObject::connect(
        m_controller, &RadioBrowserController::categoriesChanged, this,
        [this](const RadioCategoryType type, const RadioCategoryList& categories) { setCategories(type, categories); });
    QObject::connect(m_controller, &RadioBrowserController::categoriesFailed, this,
                     [this](RadioCategoryType type, const QString& error) {
                         if(m_activeCategoryRequest == type) {
                             m_activeCategoryRequest.reset();
                             m_treeView->clearStatusText();
                             m_treeView->setErrorText(error);
                             requestNextCategory();
                         }
                     });
    QObject::connect(m_controller, &RadioBrowserController::savedSearchesChanged, this,
                     &RadioGuideWidget::setSavedSearches);
    QObject::connect(m_controller, &RadioBrowserController::latestSearchChanged, this,
                     &RadioGuideWidget::selectLatestSearch);

    const auto handleThemeChange = [this] {
        refreshThemeIcons();
    };
    m_settings->subscribe<Settings::Gui::IconTheme>(this, handleThemeChange);
    m_settings->subscribe<Settings::Gui::ResolvedAppStyle>(this, handleThemeChange);

    setSavedSearches(m_controller->savedSearches());
    if(m_showCountries) {
        requestCategories(RadioCategoryType::Country);
    }
}

QString RadioGuideWidget::name() const
{
    return tr("Radio Guide");
}

QString RadioGuideWidget::layoutName() const
{
    return u"RadioGuide"_s;
}

void RadioGuideWidget::saveLayoutData(QJsonObject& layout)
{
    saveState();
    layout["CollapsedSections"_L1]
        = QJsonArray::fromStringList(Utils::saveCollapsedExpansionState(m_treeView, sectionExpansionKey));
    saveDisplayConfig(m_config, layout);
}

void RadioGuideWidget::loadLayoutData(const QJsonObject& layout)
{
    if(layout.contains("ShowScrollbar"_L1)) {
        setScrollbarVisible(layout.value("ShowScrollbar"_L1).toBool());
    }

    if(layout.contains("Background"_L1)) {
        m_config.background.loadLayout(layout.value("Background"_L1).toObject());
        applyBackground();
    }

    if(layout.contains("CollapsedSections"_L1)) {
        QStringList collapsedSections;
        const QJsonArray sections = layout.value("CollapsedSections"_L1).toArray();
        for(const auto& section : sections) {
            collapsedSections.push_back(section.toString());
        }
        Utils::restoreCollapsedExpansionState(m_treeView, collapsedSections, sectionExpansionKey);
    }
}

void RadioGuideWidget::finalise()
{
    if(!m_config.startupEntryKey.isEmpty()) {
        m_pendingRestoreEntryKey = m_config.startupEntryKey;
        if(!restoreLastEntry() && !m_activeCategoryRequest && m_categoryRequests.empty()) {
            activateDefaultEntry();
        }
        return;
    }

    if(!restoreState()) {
        activateDefaultEntry();
    }
}

RadioGuideWidget::ConfigData RadioGuideWidget::factoryConfig() const
{
    return RadioGuideConfigStore::defaultConfig();
}

RadioGuideWidget::ConfigData RadioGuideWidget::defaultConfig() const
{
    auto config          = RadioGuideConfigStore::fromSettings(*m_settings);
    const auto display   = QJsonObject::fromVariantMap(m_settings->fileValue(GuideDisplayDefaults).toMap());
    config.showScrollbar = display.value("ShowScrollbar"_L1).toBool(config.showScrollbar);
    config.background.loadLayout(display.value("Background"_L1).toObject());
    return config;
}

const RadioGuideWidget::ConfigData& RadioGuideWidget::currentConfig() const
{
    return m_config;
}

void RadioGuideWidget::saveDefaults(const ConfigData& config) const
{
    RadioGuideConfigStore::save(*m_settings, config);

    QJsonObject display;
    saveDisplayConfig(config, display);
    m_settings->fileSet(GuideDisplayDefaults, display.toVariantMap());
}

void RadioGuideWidget::clearSavedDefaults() const
{
    RadioGuideConfigStore::reset(*m_settings);
    m_settings->fileRemove(GuideDisplayDefaults);
}

void RadioGuideWidget::applyConfig(const ConfigData& config)
{
    if(config.sections != m_config.sections || config.showCountries != m_config.showCountries
       || config.startupEntryKey != m_config.startupEntryKey) {
        RadioGuideConfigStore::save(*m_settings, config);
    }
    reloadGuideConfig(config);
}

RadioGuideWidget::ConfigData RadioGuideWidget::configFromLayout(const QJsonObject& layout) const
{
    auto config{factoryConfig()};

    if(layout.value("Sections"_L1).isArray()) {
        config.sections.clear();

        for(const auto& sectionValue : layout.value("Sections"_L1).toArray()) {
            const auto sectionData = sectionValue.toObject();
            RadioGuideTagSection section{.name = sectionData.value("Name"_L1).toString(), .tags = {}};

            for(const auto& tagValue : sectionData.value("Tags"_L1).toArray()) {
                const auto tag = tagValue.toObject();
                section.tags.push_back(
                    {.name = tag.value("Name"_L1).toString(), .tag = tag.value("Tag"_L1).toString()});
            }
            config.sections.push_back(std::move(section));
        }
    }

    config.showCountries   = layout.value("ShowCountries"_L1).toBool(config.showCountries);
    config.showScrollbar   = layout.value("ShowScrollbar"_L1).toBool(config.showScrollbar);
    config.startupEntryKey = layout.value("StartupEntry"_L1).toString(config.startupEntryKey);
    config.background.loadLayout(layout.value("Background"_L1).toObject());
    return config;
}

void RadioGuideWidget::saveConfigToLayout(const ConfigData& config, QJsonObject& layout)
{
    QJsonArray sections;
    for(const auto& section : config.sections) {
        QJsonArray tags;
        for(const auto& tag : section.tags) {
            tags.append(QJsonObject{{"Name"_L1, tag.name}, {"Tag"_L1, tag.tag}});
        }
        sections.append(QJsonObject{{"Name"_L1, section.name}, {"Tags"_L1, tags}});
    }
    layout["Sections"_L1] = sections;

    layout["ShowCountries"_L1] = config.showCountries;
    layout["StartupEntry"_L1]  = config.startupEntryKey;
    saveDisplayConfig(config, layout);
}

void RadioGuideWidget::openConfigDialog()
{
    showConfigDialog(new RadioGuideConfigDialog(this, this), Qt::NonModal);
}

void RadioGuideWidget::applyBackground()
{
    m_treeView->setBackgroundConfig(m_config.background);
    m_backgroundSource->setConfig(m_config.background);
}

void RadioGuideWidget::initialiseModel()
{
    expandSections(m_treeView, m_model);
    collapseDefaultSections(m_treeView, m_model);
}

void RadioGuideWidget::reloadGuideConfig(const RadioGuideConfig& config)
{
    const bool reloadModel = m_config.sections != config.sections || m_config.showCountries != config.showCountries;

    m_config = config;
    setScrollbarVisible(config.showScrollbar);
    applyBackground();
    if(!reloadModel) {
        return;
    }

    const QString currentEntry = discoverEntryKey(m_treeView->currentIndex().siblingAtColumn(0));

    m_showCountries = config.showCountries;
    m_model->setTagPresets(config.sections, config.showCountries);

    setSavedSearches(m_controller->savedSearches());
    initialiseModel();
    m_treeView->clearErrorText();

    if(m_showCountries) {
        requestCategories(RadioCategoryType::Country);
    }

    if(const QModelIndex index = findGuideEntryIndex(m_model, currentEntry); index.isValid()) {
        m_treeView->setCurrentIndex(index);
    }
}

void RadioGuideWidget::requestCategories(const RadioCategoryType type)
{
    if(!m_categoryRequests.contains(type)) {
        m_categoryRequests.enqueue(type);
        m_treeView->clearErrorText();
    }
    requestNextCategory();
}

void RadioGuideWidget::requestNextCategory()
{
    if(m_activeCategoryRequest || m_categoryRequests.empty()) {
        if(!m_activeCategoryRequest && m_categoryRequests.empty() && !m_pendingRestoreEntryKey.isEmpty()) {
            m_pendingRestoreEntryKey.clear();
            activateDefaultEntry();
        }
        return;
    }

    m_activeCategoryRequest = m_categoryRequests.dequeue();
    m_treeView->setStatusText(loadingTextForCategory(*m_activeCategoryRequest));
    m_controller->fetchCategories(*m_activeCategoryRequest);
}

void RadioGuideWidget::setCategories(const RadioCategoryType type, const RadioCategoryList& categories)
{
    if(!m_model->sectionForCategoryType(type).isValid()) {
        if(m_activeCategoryRequest == type) {
            m_activeCategoryRequest.reset();
            requestNextCategory();
        }
        return;
    }

    m_model->setCategories(type, categories);

    if(m_activeCategoryRequest == type) {
        m_activeCategoryRequest.reset();
        m_treeView->clearStatusText();
    }
    restoreLastEntry();
    requestNextCategory();
}

void RadioGuideWidget::setSavedSearches(const RadioSavedSearchList& searches)
{
    const bool searchAdded = m_savedSearchesLoaded && searches.size() > m_savedSearchCount;

    m_model->setSavedSearches(searches);
    m_savedSearchesLoaded = true;
    m_savedSearchCount    = searches.size();

    if(searchAdded) {
        expandSavedSearches();
    }

    restoreLastEntry();
}

void RadioGuideWidget::expandSavedSearches()
{
    const QModelIndex index = m_model->savedSearchesSection();
    if(!index.isValid()) {
        return;
    }

    m_treeView->expand(index.parent());
    m_treeView->expand(index);
    m_treeView->scrollTo(index);
}

void RadioGuideWidget::selectLatestSearch()
{
    const QModelIndex index = findActionIndex(m_model, Action::LatestSearch);
    if(!index.isValid()) {
        return;
    }

    m_treeView->expand(index.parent());
    m_treeView->setCurrentIndex(index);
    m_treeView->scrollTo(index);
}

void RadioGuideWidget::saveState() const
{
    QJsonObject state;
    state.insert(LastEntryKey, discoverEntryKey(m_treeView->currentIndex().siblingAtColumn(0)));

    FyStateSettings stateSettings;
    stateSettings.setValue(GuideState, QJsonDocument{state}.toJson(QJsonDocument::Compact));
}

bool RadioGuideWidget::restoreState()
{
    const FyStateSettings stateSettings;
    const QByteArray state = stateSettings.value(GuideState).toByteArray();
    if(state.isEmpty()) {
        return false;
    }

    const QJsonDocument doc = QJsonDocument::fromJson(state);
    if(!doc.isObject()) {
        return false;
    }

    m_pendingRestoreEntryKey = doc.object().value(LastEntryKey).toString();
    if(m_pendingRestoreEntryKey.isEmpty()) {
        return false;
    }

    restoreLastEntry();
    return true;
}

bool RadioGuideWidget::restoreLastEntry()
{
    if(m_pendingRestoreEntryKey.isEmpty()) {
        return false;
    }

    const QModelIndex index = findGuideEntryIndex(m_model, m_pendingRestoreEntryKey);
    if(!index.isValid()) {
        return false;
    }

    m_pendingRestoreEntryKey.clear();

    if(static_cast<ItemKind>(index.data(RadioGuideModel::ItemKindRole).toInt()) == ItemKind::Section) {
        m_treeView->setCurrentIndex(index);
        m_treeView->expand(index);
    }
    else {
        activateIndex(index);
    }

    m_treeView->restoreScrollPosition();
    return true;
}

void RadioGuideWidget::activateDefaultEntry()
{
    const QModelIndex index = findActionIndex(m_model, Action::Popular);
    if(index.isValid()) {
        activateIndex(index);
        m_treeView->restoreScrollPosition();
    }
}

void RadioGuideWidget::activateCurrentIndex()
{
    activateIndex(m_treeView->currentIndex());
}

void RadioGuideWidget::activateIndex(const QModelIndex& index)
{
    if(!index.isValid()) {
        return;
    }

    const QModelIndex itemIndex = index.siblingAtColumn(0);
    const auto kind             = static_cast<ItemKind>(itemIndex.data(RadioGuideModel::ItemKindRole).toInt());

    if(kind == ItemKind::Section) {
        m_treeView->setExpanded(itemIndex, !m_treeView->isExpanded(itemIndex));
        return;
    }

    m_treeView->setCurrentIndex(itemIndex);
    saveState();

    if(kind == ItemKind::Action) {
        switch(static_cast<Action>(itemIndex.data(RadioGuideModel::ActionRole).toInt())) {
            case Action::NowListening:
                m_controller->fetchNowListening();
                break;
            case Action::Trending:
                m_controller->fetchRecentlyClicked();
                break;
            case Action::Popular:
                m_controller->fetchTopVoted();
                break;
            case Action::Newest:
                m_controller->fetchRecentlyChanged();
                break;
            case Action::Random:
                m_controller->fetchRandom();
                break;
            case Action::LatestSearch:
                if(const auto request = m_controller->latestSearchRequest()) {
                    m_controller->searchStations(*request);
                }
                break;
            case Action::MyStations:
                m_controller->browseSavedStations();
                break;
        }
        return;
    }

    if(kind == ItemKind::Category) {
        m_controller->browseCategory(m_model->categoryForIndex(itemIndex));
        return;
    }

    if(kind == ItemKind::SavedSearch) {
        const QString id = itemIndex.data(RadioGuideModel::SavedSearchIdRole).toString();
        for(const RadioSavedSearch& search : m_controller->savedSearches()) {
            if(search.id == id) {
                m_controller->activateSavedSearch(search);
                return;
            }
        }
    }
}

void RadioGuideWidget::showContextMenu(const QPoint& pos)
{
    const QModelIndex contextIndex = m_treeView->indexAt(pos);
    if(contextIndex.isValid()) {
        m_treeView->setCurrentIndex(contextIndex.siblingAtColumn(0));
    }

    const QModelIndex index  = m_treeView->currentIndex().siblingAtColumn(0);
    const auto kind          = static_cast<ItemKind>(index.data(RadioGuideModel::ItemKindRole).toInt());
    const bool isSavedSearch = kind == ItemKind::SavedSearch;
    const bool canBrowse     = kind == ItemKind::Action || kind == ItemKind::Category || isSavedSearch;

    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    Utils::forwardMenuStatusTips(menu);

    auto* browseAction = menu->addAction(tr("Browse"));
    browseAction->setStatusTip(tr("Browse the selected section"));
    browseAction->setEnabled(canBrowse);
    QObject::connect(browseAction, &QAction::triggered, this, &RadioGuideWidget::activateCurrentIndex);
    menu->addSeparator();

    if(isSavedSearch) {
        const QString id = index.data(RadioGuideModel::SavedSearchIdRole).toString();

        auto* renameAction = menu->addAction(tr("Rename saved search"));
        renameAction->setStatusTip(tr("Rename the selected saved search"));
        QObject::connect(renameAction, &QAction::triggered, this, [this, index] { m_treeView->edit(index); });

        auto* removeAction = menu->addAction(tr("Remove saved search"));
        removeAction->setStatusTip(tr("Remove the selected saved search"));
        QObject::connect(removeAction, &QAction::triggered, this, [this, id] { removeSavedSearch(id); });

        menu->addSeparator();
    }

    const bool isMyStations
        = kind == ItemKind::Action
       && static_cast<Action>(index.data(RadioGuideModel::ActionRole).toInt()) == Action::MyStations;
    if(isMyStations) {
        auto* addCustomAction = menu->addAction(tr("Add custom station…"));
        addCustomAction->setStatusTip(tr("Add a custom station to My Stations"));
        QObject::connect(addCustomAction, &QAction::triggered, this, &RadioGuideWidget::addCustomStation);

        menu->addSeparator();

        auto* importAction = menu->addAction(tr("Import stations…"));
        importAction->setStatusTip(tr("Import saved stations from a playlist file"));
        QObject::connect(importAction, &QAction::triggered, this, &RadioGuideWidget::importSavedStations);

        auto* exportAction = menu->addAction(tr("Export stations…"));
        exportAction->setStatusTip(tr("Export My Stations to a playlist file"));
        exportAction->setEnabled(!m_controller->savedStations().empty());
        QObject::connect(exportAction, &QAction::triggered, this, &RadioGuideWidget::exportSavedStations);

        menu->addSeparator();
    }

    const auto* expandAllAction = menu->addAction(tr("Expand all"));
    QObject::connect(expandAllAction, &QAction::triggered, m_treeView, &QTreeView::expandAll);

    const auto* collapseAllAction = menu->addAction(tr("Collapse all"));
    QObject::connect(collapseAllAction, &QAction::triggered, m_treeView, &QTreeView::collapseAll);

    addConfigureAction(menu);
    menu->popup(m_treeView->viewport()->mapToGlobal(pos));
}

void RadioGuideWidget::setScrollbarVisible(const bool visible)
{
    m_treeView->setVerticalScrollBarPolicy(visible ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
    if(m_config.showScrollbar != visible) {
        m_config.showScrollbar = visible;
        Q_EMIT configChanged();
    }
}

void RadioGuideWidget::refreshThemeIcons()
{
    m_model->refreshIcons();
    m_treeView->viewport()->update();
}

void RadioGuideWidget::addCustomStation()
{
    RadioStationDialog dialog{m_controller, this};
    if(dialog.exec() == QDialog::Accepted) {
        m_controller->addLocalStation(dialog.station());
        m_controller->browseSavedStations();
    }
}

void RadioGuideWidget::importSavedStations()
{
    RadioStationImportExportDialog::importStations(m_controller, this);
}

void RadioGuideWidget::exportSavedStations()
{
    RadioStationImportExportDialog::exportStations(m_controller, this);
}

void RadioGuideWidget::removeSavedSearch(const QString& id)
{
    m_controller->removeSearch(id);
}
} // namespace Fooyin::RadioBrowser

#include "moc_radioguidewidget.cpp"
