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

#pragma once

#include "scrobblercache.h"

#include <QBasicTimer>
#include <QObject>

#include <map>
#include <optional>

namespace Fooyin::Scrobbler {
struct LovedItem
{
    QString key;
    Metadata metadata;
    bool loved{false};
    uint64_t revision{0};
    QString account;
};

class LovedCache : public QObject
{
    Q_OBJECT

public:
    explicit LovedCache(QString filepath, QObject* parent = nullptr);

    void set(Metadata metadata, bool loved);
    [[nodiscard]] QString account() const;
    void setAccount(const QString& account);
    [[nodiscard]] bool contains(const Metadata& metadata) const;
    [[nodiscard]] bool contains(const LovedItem& item) const;
    [[nodiscard]] std::optional<LovedItem> first() const;
    void remove(const QString& key, uint64_t revision);
    [[nodiscard]] int count() const;

    void writeCache();

protected:
    void timerEvent(QTimerEvent* event) override;

private:
    void readCache();
    void scheduleWrite();
    static QString itemKey(const Metadata& metadata);

    QString m_filepath;
    QString m_account;
    std::map<std::pair<QString, QString>, LovedItem> m_items;
    uint64_t m_revision{0};
    QBasicTimer m_writeTimer;
};
} // namespace Fooyin::Scrobbler
