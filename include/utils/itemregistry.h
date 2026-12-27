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

#pragma once

#include "fyutils_export.h"

#include <utils/helpers.h>
#include <utils/settings/settingsmanager.h>

#include <QIODevice>
#include <QObject>

#include <algorithm>
#include <optional>
#include <ranges>
#include <unordered_map>
#include <utility>
#include <vector>

template <typename T>
concept ValidRegistry = requires(T t) {
    { t.id } -> std::convertible_to<int>;
    { t.name } -> std::convertible_to<QString>;
    { t.index } -> std::convertible_to<int>;
};

namespace Fooyin {
class FYUTILS_EXPORT RegistryBase : public QObject
{
    Q_OBJECT

public:
    explicit RegistryBase(QObject* parent = nullptr);

Q_SIGNALS:
    void itemAdded(int id);
    void itemChanged(int id);
    void itemRemoved(int id);
};

/*!
 * Represents a registry of items ordered by index.
 * Items are saved and loaded to/from a QByteArray which is stored in the passed settingKey.
 * New items append. Changing an item’s index moves it and keeps the other indices contiguous.
 * @tparam Item A struct or class with public members: int id, int index, QString name,
 * and optionally bool isDefault and bool isEnabled. Items without isDefault are treated as custom items.
 */
template <typename Item>
    requires ValidRegistry<Item>
class ItemRegistry : public RegistryBase
{
public:
    using ItemList = std::vector<Item>;

    explicit ItemRegistry(QString settingKey, SettingsManager* settings, QString defaultOverrideKey,
                          QObject* parent = nullptr)
        : RegistryBase{parent}
        , m_settings{settings}
        , m_settingKey{std::move(settingKey)}
        , m_defaultOverrideKey{std::move(defaultOverrideKey)}
    { }

    explicit ItemRegistry(QString settingKey, SettingsManager* settings, QObject* parent = nullptr)
        : ItemRegistry{settingKey, settings, {}, parent}
    { }

    [[nodiscard]] ItemList items() const
    {
        return m_items;
    }

    [[nodiscard]] int count() const
    {
        return static_cast<int>(m_items.size());
    }

    [[nodiscard]] bool empty() const
    {
        return m_items.empty();
    }

    void reset()
    {
        const auto previousItems = std::move(m_items);

        m_itemsChanged = false;
        m_settings->fileRemove(m_settingKey);

        m_defaultOverrides.clear();
        if(!m_defaultOverrideKey.isEmpty()) {
            m_settings->fileRemove(m_defaultOverrideKey);
        }

        m_items.clear();
        loadDefaults();

        for(const auto& item : previousItems) {
            if(std::ranges::find(m_items, item.id, &Item::id) == m_items.end()) {
                Q_EMIT itemRemoved(item.id);
            }
        }

        for(const auto& item : m_items) {
            const auto previous = std::ranges::find(previousItems, item.id, &Item::id);
            if(previous == previousItems.end()) {
                Q_EMIT itemAdded(item.id);
            }
            else if(*previous != item) {
                Q_EMIT itemChanged(item.id);
            }
        }
    }

    Item addItem(const Item& item)
    {
        Item newItem{item};
        newItem.name  = findUniqueName(newItem.name);
        newItem.id    = findValidId();
        newItem.index = count();
        if constexpr(requires { newItem.isDefault = false; }) {
            newItem.isDefault = false;
        }
        m_items.push_back(newItem);
        m_itemsChanged = true;

        saveItems();
        Q_EMIT itemAdded(newItem.id);
        return newItem;
    }

    bool changeItem(const Item& item)
    {
        const auto it = std::ranges::find(m_items, item.id, &Item::id);
        if(it == m_items.end() || (isDefaultItem(*it) && m_defaultOverrideKey.isEmpty())) {
            return false;
        }

        Item changed{item};
        if constexpr(requires { changed.isDefault = true; }) {
            changed.isDefault = it->isDefault;
        }
        if(changed.name != it->name) {
            changed.name = findUniqueName(changed.name);
        }
        const int from = it->index;
        if(changed.index < 0 || changed.index >= count()
           || (m_defaultOverrideKey.isEmpty() && isDefaultItem(m_items[changed.index]))) {
            changed.index = from;
        }
        if(*it == changed) {
            return false;
        }

        const bool isDefault = isDefaultItem(changed);
        const bool moved     = from != changed.index;
        *it                  = changed;
        if(isDefault) {
            m_defaultOverrides[changed.id] = changed;
        }
        else {
            m_itemsChanged = true;
        }
        if(moved) {
            Utils::move(m_items, from, changed.index);
            reindexItems();
        }

        if(isDefault || moved) {
            saveDefaultOverrides();
        }
        if(!isDefault || moved) {
            saveItems();
        }
        Q_EMIT itemChanged(changed.id);
        return true;
    }

    std::optional<Item> itemById(int id) const
    {
        const auto it = std::ranges::find(m_items, id, &Item::id);
        return it == m_items.end() ? std::nullopt : std::optional{*it};
    }

    std::optional<Item> itemByIndex(int index) const
    {
        if(index < 0 || index >= count()) {
            return {};
        }
        return m_items.at(index);
    }

    std::optional<Item> itemByName(const QString& name) const
    {
        const auto it = std::ranges::find(m_items, name, &Item::name);
        return it == m_items.end() ? std::nullopt : std::optional{*it};
    }

    bool removeById(int id)
    {
        if(std::erase_if(m_items, [id](const auto& item) { return !isDefaultItem(item) && item.id == id; }) == 0) {
            return false;
        }

        reindexItems();
        m_itemsChanged = true;
        saveDefaultOverrides();
        saveItems();
        Q_EMIT itemRemoved(id);
        return true;
    }

    // Apply a complete, ordered list from a settings editor. Pending rows have no ID yet.
    void applyItems(ItemList items)
    {
        if(items == m_items) {
            return;
        }

        const auto currItems = this->items();
        for(const auto& item : currItems) {
            if(!isDefaultItem(item) && std::ranges::find(items, item.id, &Item::id) == items.end()) {
                removeById(item.id);
            }
        }

        int index{0};
        for(auto& item : items) {
            if(item.id < 0) {
                item = addItem(item);
            }
            item.index = index++;
            changeItem(item);
        }
    }

    void saveItems() const
    {
        if(!m_itemsChanged) {
            m_settings->fileRemove(m_settingKey);
            return;
        }

        writeItems(m_settingKey, m_items | std::views::filter([](const Item& item) { return !isDefaultItem(item); }));
    }

    void loadItems()
    {
        m_items.clear();
        loadDefaults();

        const auto stored = m_settings->fileValue(m_settingKey).toByteArray();
        m_itemsChanged    = !stored.isEmpty();
        auto customItems  = readItems(stored);

        std::vector<int> reassignedIds;
        if(!customItems.empty()) {
            int nextId = findValidId();
            for(auto& item : m_items) {
                if(std::ranges::find(customItems, item.id, &Item::id) == customItems.end()) {
                    continue;
                }
                while(std::ranges::find(customItems, nextId, &Item::id) != customItems.end()) {
                    ++nextId;
                }
                item.id = nextId++;
                reassignedIds.push_back(item.id);
            }
        }

        loadDefaultOverrides();

        for(auto& item : customItems) {
            item.name = findUniqueName(item.name);
            m_items.push_back(std::move(item));
        }

        std::ranges::stable_sort(m_items, {}, &Item::index);
        if(m_defaultOverrideKey.isEmpty()) {
            // Registries without overrides can't persist a move across a fixed default
            std::ranges::stable_partition(m_items, isDefaultItem);
        }
        reindexItems();

        for(const int id : reassignedIds) {
            Q_EMIT itemChanged(id);
        }
    }

protected:
    virtual void loadDefaults() { }

    void addDefaultItem(const Item& item, bool isEditable = false, bool isEnabled = true)
    {
        Item defaultItem{item};
        if constexpr(requires { defaultItem.isDefault = !isEditable; }) {
            defaultItem.isDefault = !isEditable;
        }
        if constexpr(requires { defaultItem.isEnabled = isEnabled; }) {
            defaultItem.isEnabled = isEnabled;
        }

        if(defaultItem.name.isEmpty()) {
            defaultItem.name = findUniqueName(defaultItem.name);
        }
        if(defaultItem.id < 0) {
            defaultItem.id = findValidId();
        }
        if(defaultItem.index < 0 || std::cmp_greater(defaultItem.index, m_items.size())) {
            defaultItem.index = static_cast<int>(m_items.size());
        }

        m_items.insert(m_items.begin() + defaultItem.index, defaultItem);
        for(int i{defaultItem.index + 1}; i < count(); ++i) {
            m_items[i].index = i;
        }
    }

private:
    void reindexItems()
    {
        for(int index{0}; auto& item : m_items) {
            if(item.index != index) {
                item.index = index;
                if(isDefaultItem(item)) {
                    m_defaultOverrides[item.id] = item;
                }
            }
            ++index;
        }
    }

    static bool isDefaultItem(const Item& item)
    {
        if constexpr(requires { item.isDefault; }) {
            return item.isDefault;
        }
        else {
            return false;
        }
    }

    static ItemList readItems(const QByteArray& stored)
    {
        if(stored.isEmpty()) {
            return {};
        }

        QDataStream stream{qUncompress(stored)};
        stream.setVersion(QDataStream::Qt_6_0);

        int size{0};
        stream >> size;

        ItemList items;
        for(int i{0}; i < size; ++i) {
            Item item;
            stream >> item;
            if(stream.status() != QDataStream::Ok) {
                break;
            }
            items.push_back(std::move(item));
        }
        return items;
    }

    void writeItems(const QString& key, auto items) const
    {
        QByteArray bytes;
        QDataStream stream{&bytes, QIODevice::WriteOnly};
        stream.setVersion(QDataStream::Qt_6_0);

        stream << static_cast<int>(std::ranges::distance(items));
        for(const auto& item : items) {
            stream << item;
        }

        m_settings->fileSet(key, qCompress(bytes, 9));
    }

    void loadDefaultOverrides()
    {
        m_defaultOverrides.clear();

        if(m_defaultOverrideKey.isEmpty()) {
            return;
        }

        auto items = readItems(m_settings->fileValue(m_defaultOverrideKey).toByteArray());
        for(auto& item : items) {
            const auto it = std::ranges::find(m_items, item.id, &Item::id);
            if(it == m_items.end() || !isDefaultItem(*it)) {
                continue;
            }
            if constexpr(requires { item.isDefault = true; }) {
                item.isDefault = true;
            }
            if(it->name != item.name) {
                item.name = findUniqueName(item.name);
            }
            *it                         = item;
            m_defaultOverrides[item.id] = std::move(item);
        }
    }

    void saveDefaultOverrides() const
    {
        if(!m_defaultOverrideKey.isEmpty() && !m_defaultOverrides.empty()) {
            writeItems(m_defaultOverrideKey, m_defaultOverrides | std::views::values);
        }
    }

    [[nodiscard]] QString findUniqueName(const QString& name) const
    {
        const QString uniqueName{name.isEmpty() ? QStringLiteral("New item") : name};
        return Utils::findUniqueString(uniqueName, m_items, [](const auto& item) { return item.name; });
    }

    [[nodiscard]] int findValidId() const
    {
        if(m_items.empty()) {
            return 0;
        }

        return std::ranges::max_element(m_items, {}, &Item::id)->id + 1;
    }

    SettingsManager* m_settings;
    QString m_settingKey;
    QString m_defaultOverrideKey;
    ItemList m_items;
    std::unordered_map<int, Item> m_defaultOverrides;
    bool m_itemsChanged{false};
};
} // namespace Fooyin
