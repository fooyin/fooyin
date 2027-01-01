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

#include "librarytreepopulator.h"

#include "librarytreescriptcontext.h"

#include <core/constants.h>
#include <core/scripting/scriptparser.h>
#include <gui/scripting/richtextutils.h>
#include <gui/scripting/scriptformatter.h>

#include <ranges>
#include <unordered_map>

using namespace Qt::StringLiterals;

constexpr int InitialBatchSize = 3000;
constexpr int BatchSize        = 4000;

namespace Fooyin {
namespace {
QString identityText(const RichText& richText)
{
    return richText.joinedText().trimmed();
}
} // namespace

class LibraryTreePopulatorPrivate
{
public:
    explicit LibraryTreePopulatorPrivate(LibraryTreePopulator* self)
        : m_self{self}
    {
        m_scriptContext.values = m_nodeValues;
    }

    LibraryTreeItem* getOrInsertItem(const Md5Hash& key, const LibraryTreeItem* parent, const QString& title,
                                     const RichText& richTitle, const QString& sortTitle, int level);
    Md5Hash nodeKey(const Md5Hash& parentKey, const QString& title);
    void setNodeScriptSource(LibraryTreeItem& item, const Track& track, int valueIndex, const QStringList& levels);
    void refreshNodeScriptSource(LibraryTreeItem& item, const Track& track);
    QString evaluateNodeTitle(LibraryTreeItem& item);
    void updateRichTitle(LibraryTreeItem& item);
    bool emitBatch();
    void iterateTrack(const Track& track);
    bool populate(const TrackList& tracks);

    LibraryTreePopulator* m_self;
    LibraryTreePopulationContext m_context;

    bool mayRun() const
    {
        return m_self->mayRun();
    }

    void setContext(LibraryTreePopulationContext context)
    {
        m_context = std::move(context);
        m_formatter.setBaseFont(m_context.font);
        m_scriptContext.libraries   = &m_context.libraries;
        m_options.ratingSymbols     = m_context.ratingSymbols;
        m_options.escapeRichText    = true;
        m_options.useVariousArtists = m_context.useVarious;
    }

    ScriptParser m_parser;
    ScriptFormatter m_formatter;
    LibraryTreeScriptValues m_nodeValues{libraryTreeScriptValues(1, 0)};
    ScriptEvaluationOptions m_options;
    ScriptContext m_scriptContext;

    LibraryTreeGrouping m_currentGrouping;
    ParsedScript m_groupScript;
    ParsedScript m_displayScript;
    ParsedScript m_sortScript;
    bool m_usesNodeCounts{false};

    LibraryTreeItem m_root;
    ItemKeyMap m_items;
    PendingTreeData m_data;
    std::unordered_map<Md5Hash, std::unordered_map<QString, Md5Hash>> m_nodeKeyCache;
    LibraryTreePopulator::PopulationMode m_populationMode{LibraryTreePopulator::PopulationMode::Incremental};
};

LibraryTreeItem* LibraryTreePopulatorPrivate::getOrInsertItem(const Md5Hash& key, const LibraryTreeItem* parent,
                                                              const QString& title, const RichText& richTitle,
                                                              const QString& sortTitle, int level)
{
    auto [node, inserted] = m_items.try_emplace(key, title, nullptr, level);
    auto& child           = node->second;
    if(inserted) {
        child.setKey(key);
        child.setPending(true);
        child.setRichTitle(richTitle);
        child.setSortTitle(sortTitle);
        m_data.nodes[parent->key()].push_back(key);
    }
    else if(child.sortTitle().isEmpty() && !sortTitle.isEmpty()) {
        child.setSortTitle(sortTitle);
    }
    return &child;
}

Md5Hash LibraryTreePopulatorPrivate::nodeKey(const Md5Hash& parentKey, const QString& title)
{
    auto& childKeys      = m_nodeKeyCache[parentKey];
    auto [key, inserted] = childKeys.try_emplace(title);
    if(inserted) {
        key->second = Utils::generateMd5Hash(parentKey, title);
    }
    return key->second;
}

void LibraryTreePopulatorPrivate::setNodeScriptSource(LibraryTreeItem& item, const Track&, int valueIndex,
                                                      const QStringList& levels)
{
    item.setTitleSource(levels.value(item.level()));
    if(!m_usesNodeCounts) {
        item.setScriptSource({});
        return;
    }
    item.setScriptSource({.scriptIndex = 0, .valueIndex = valueIndex, .level = item.level()});
}

void LibraryTreePopulatorPrivate::refreshNodeScriptSource(LibraryTreeItem& item, const Track& track)
{
    const auto identityValues = m_parser.evaluate(m_groupScript, track, m_scriptContext, m_options)
                                    .split(QLatin1StringView{Constants::UnitSeparator}, Qt::SkipEmptyParts);
    const auto displayValues  = m_currentGrouping.groupingScript.isEmpty()
                                  ? identityValues
                                  : m_parser.evaluate(m_displayScript, track, m_scriptContext, m_options)
                                        .split(QLatin1StringView{Constants::UnitSeparator});
    for(int index{0}; const auto& value : identityValues) {
        Md5Hash key;
        const auto levels = value.split(u"||"_s);
        for(int level{0}; const auto& text : levels) {
            key = Utils::generateMd5Hash(key, identityText(trimRichText(m_formatter.evaluate(text))));
            if(level == item.level()) {
                if(key == item.key()) {
                    const int displayIndex = displayValues.size() == identityValues.size() ? index : 0;
                    setNodeScriptSource(item, track, displayIndex, displayValues.value(displayIndex).split(u"||"_s));
                    return;
                }
                break;
            }
            ++level;
        }
        ++index;
    }
}

QString LibraryTreePopulatorPrivate::evaluateNodeTitle(LibraryTreeItem& item)
{
    if(item.scriptSource().scriptIndex < 0 || item.tracks().empty()) {
        return item.titleSource();
    }

    const auto& track = item.tracks().front();
    if(item.scriptSource().valueIndex < 0) {
        refreshNodeScriptSource(item, track);
    }

    const auto& source = item.scriptSource();
    if(source.valueIndex < 0) {
        return {};
    }

    if(item.trackCount() == 1 && item.scriptChildCount() == 0) {
        return item.titleSource();
    }

    const auto nodeValues = libraryTreeScriptValues(item.trackCount(), item.scriptChildCount());
    auto context{m_scriptContext};
    context.values           = nodeValues;
    const auto displayValues = m_parser.evaluate(m_displayScript, track, context, m_options)
                                   .split(QLatin1StringView{Constants::UnitSeparator}, Qt::SkipEmptyParts);
    return displayValues.value(source.valueIndex).section(u"||"_s, source.level, source.level);
}

void LibraryTreePopulatorPrivate::updateRichTitle(LibraryTreeItem& item)
{
    const QString title = evaluateNodeTitle(item);
    item.setRichTitle(trimRichText(m_formatter.evaluate(title)));
}

bool LibraryTreePopulatorPrivate::emitBatch()
{
    const bool atomic = m_populationMode == LibraryTreePopulator::PopulationMode::Atomic;
    if(atomic) {
        m_data.items = std::move(m_items);
        m_data.pendingParents.reserve(m_data.items.size());
        for(const auto& [parent, children] : m_data.nodes) {
            if(!parent.isEmpty()) {
                for(const auto& child : children) {
                    m_data.pendingParents.emplace(child, parent);
                }
            }
        }
    }

    for(auto& [key, item] : m_data.items) {
        if(!mayRun()) {
            return false;
        }

        // The key cache spans batches, so it includes children emitted earlier
        const auto children = m_nodeKeyCache.find(key);
        item.setScriptChildCount(children == m_nodeKeyCache.end() ? 0 : static_cast<int>(children->second.size()));
        auto& node = atomic ? item : m_items.at(key);
        if(m_usesNodeCounts && (node.trackCount() > 1 || item.scriptChildCount() > 0)) {
            node.setScriptChildCount(item.scriptChildCount());
            updateRichTitle(node);
        }
        if(!atomic) {
            item.setRichTitles(node.richTitle(), node.rightRichTitle());
        }
    }

    m_data.generation = m_context.generation;
    Q_EMIT m_self->populated(std::make_shared<PendingTreeData>(std::move(m_data)));
    m_data = {};
    return true;
}

void LibraryTreePopulatorPrivate::iterateTrack(const Track& track)
{
    const QString identityField = m_parser.evaluate(m_groupScript, track, m_scriptContext, m_options);
    if(identityField.isNull()) {
        return;
    }
    const bool separateDisplay = !m_currentGrouping.groupingScript.isEmpty();
    const bool separateSort    = !m_sortScript.input.isEmpty();
    const QString displayField
        = !separateDisplay ? identityField : m_parser.evaluate(m_displayScript, track, m_scriptContext, m_options);
    const QString sortField
        = !separateSort ? identityField : m_parser.evaluate(m_sortScript, track, m_scriptContext, m_options);
    const auto identityValues = identityField.split(QLatin1StringView{Constants::UnitSeparator}, Qt::SkipEmptyParts);
    const auto displayValues
        = !separateDisplay ? identityValues : displayField.split(QLatin1StringView{Constants::UnitSeparator});
    const auto sortValues        = !separateSort
                                     ? identityValues
                                     : sortField.split(QLatin1StringView{Constants::UnitSeparator}, Qt::SkipEmptyParts);
    const bool pairDisplayValues = displayValues.size() == identityValues.size();
    const bool pairSortValues    = sortValues.size() == identityValues.size();

    if(identityValues.isEmpty()) {
        return;
    }

    auto& parents = m_data.trackParents[track.id()];
    for(int valueIndex{0}; const auto& identityValue : identityValues) {
        const LibraryTreeItem* parent = &m_root;
        const auto identityItems      = identityValue.split(u"||"_s);
        const int displayIndex        = pairDisplayValues ? valueIndex : 0;
        const auto displayItems  = !separateDisplay ? identityItems : displayValues.value(displayIndex).split(u"||"_s);
        const auto sortItems     = !separateSort  ? identityItems
                                 : pairSortValues ? sortValues.value(valueIndex).split(u"||"_s)
                                                  : QStringList{};
        const bool pairSortItems = identityItems.size() == sortItems.size();

        if(parents.empty()) {
            parents.reserve(identityItems.size());
        }

        for(int level{0}; const auto& identityItem : identityItems) {
            auto richTitle              = trimRichText(m_formatter.evaluate(identityItem));
            const QString groupingTitle = identityText(richTitle);
            const auto key              = nodeKey(parent->key(), groupingTitle);
            if(separateDisplay) {
                richTitle = trimRichText(m_formatter.evaluate(displayItems.value(level)));
            }
            const QString title     = separateDisplay ? identityText(richTitle) : groupingTitle;
            const QString sortTitle = separateSort && pairSortItems
                                        ? identityText(trimRichText(m_formatter.evaluate(sortItems.value(level))))
                                        : groupingTitle;
            auto* node = getOrInsertItem(key, parent, title, richTitle, sortTitle.isEmpty() ? groupingTitle : sortTitle,
                                         level);
            if(node->tracks().empty()) {
                setNodeScriptSource(*node, track, displayIndex, displayItems);
            }
            else if(!m_usesNodeCounts && node->titleSource() != displayItems.value(level)) {
                node->setTitleSource(displayItems.value(level));
                node->setRichTitle(richTitle);
            }
            node->addTrack(track);

            if(m_populationMode == LibraryTreePopulator::PopulationMode::Incremental) {
                auto [batchNode, inserted] = m_data.items.try_emplace(key, title, nullptr, level);
                if(inserted) {
                    batchNode->second.setKey(key);
                    batchNode->second.setPending(true);
                    setNodeScriptSource(batchNode->second, track, displayIndex, displayItems);
                    batchNode->second.setSortTitle(sortTitle.isEmpty() ? groupingTitle : sortTitle);
                }
                batchNode->second.addTrack(track);
            }
            parents.push_back(key);
            parent = node;
            ++level;
        }
        ++valueIndex;
    }
}

bool LibraryTreePopulatorPrivate::populate(const TrackList& tracks)
{
    const bool atomic = m_populationMode == LibraryTreePopulator::PopulationMode::Atomic;
    size_t batchSize  = atomic ? tracks.size() : InitialBatchSize;
    for(size_t start{0}; start < tracks.size();) {
        const size_t end = std::min(start + batchSize, tracks.size());
        m_data.trackParents.reserve(end - start);
        for(size_t index{start}; index < end; ++index) {
            if(!mayRun()) {
                return false;
            }
            if(tracks[index].isInLibrary()) {
                iterateTrack(tracks[index]);
            }
        }
        if(!mayRun() || !emitBatch()) {
            return false;
        }
        start     = end;
        batchSize = BatchSize;
    }

    return true;
}

LibraryTreePopulator::LibraryTreePopulator(QObject* parent)
    : Worker{parent}
    , p{std::make_unique<LibraryTreePopulatorPrivate>(this)}
{ }

LibraryTreePopulator::~LibraryTreePopulator() = default;

void LibraryTreePopulator::run(const LibraryTreeGrouping& grouping, const TrackList& tracks,
                               LibraryTreePopulationContext context, PopulationMode mode)
{
    if(!startWork(context.stopToken)) {
        return;
    }

    p->setContext(std::move(context));

    if(std::exchange(p->m_currentGrouping, grouping) != grouping) {
        p->m_displayScript  = p->m_parser.parse(p->m_currentGrouping.script);
        p->m_sortScript     = p->m_currentGrouping.sortScript.isEmpty()
                                ? ParsedScript{}
                                : p->m_parser.parse(p->m_currentGrouping.sortScript);
        p->m_groupScript    = p->m_currentGrouping.groupingScript.isEmpty()
                                ? p->m_displayScript
                                : p->m_parser.parse(p->m_currentGrouping.groupingScript);
        p->m_usesNodeCounts = usesLibraryTreeNodeVariables(p->m_displayScript.input);
    }

    p->m_populationMode = mode;
    const bool success  = p->populate(tracks);

    p->m_data = {};
    p->m_items.clear();
    p->m_nodeKeyCache.clear();

    setState(Idle);

    if(success) {
        Q_EMIT populationFinished(p->m_context.generation, p->m_context.requestId);
    }
}

void LibraryTreePopulator::updateItems(ItemKeyMap items, LibraryTreePopulationContext context)
{
    if(!startWork(context.stopToken)) {
        return;
    }

    p->setContext(std::move(context));

    PendingTreeData data;
    data.generation = p->m_context.generation;

    for(auto& item : items | std::views::values) {
        if(!p->mayRun()) {
            setState(Idle);
            return;
        }
        p->updateRichTitle(item);
    }

    data.updatedItems = std::move(items);

    Q_EMIT populated(std::make_shared<PendingTreeData>(std::move(data)));
    Q_EMIT populationFinished(p->m_context.generation, p->m_context.requestId);

    setState(Idle);
}
} // namespace Fooyin

#include "moc_librarytreepopulator.cpp"
