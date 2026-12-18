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

#include "librarydatabase.h"

#include "core/library/libraryscanutils.h"

#include <utils/database/dbquery.h>

#include <QDataStream>
#include <QIODevice>
#include <QJsonDocument>
#include <QSqlError>
#include <QStringList>

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
QByteArray serialisePaths(const std::set<QString>& paths)
{
    QByteArray data;
    QDataStream stream{&data, QIODevice::WriteOnly};
    stream.setVersion(QDataStream::Qt_6_0);
    stream << QStringList{paths.cbegin(), paths.cend()};
    return data;
}

bool readPaths(const QByteArray& data, std::set<QString>& paths, bool source)
{
    if(data.isEmpty()) {
        return true;
    }

    QDataStream stream{data};
    stream.setVersion(QDataStream::Qt_6_0);

    QStringList storedPaths;
    stream >> storedPaths;
    if(stream.status() != QDataStream::Ok || !stream.atEnd()) {
        return false;
    }

    // Server paths and stable source URLs shouldn't be resolved against the local working dir
    if(!source) {
        storedPaths = normalisePaths(storedPaths);
    }
    paths.insert(storedPaths.cbegin(), storedPaths.cend());
    return true;
}
} // namespace

bool LibraryDatabase::getAllLibraries(LibraryInfoMap& libraries)
{
    static const QString statement = u"SELECT l.LibraryID, l.Name, l.Path, c.ProviderID, c.Name FROM Libraries l "
                                     "LEFT JOIN LibraryConnections c ON l.ConnectionID = c.ConnectionID;"_s;

    DbQuery query{db(), statement};

    if(!query.exec()) {
        return false;
    }

    while(query.next()) {
        const int id             = query.value(0).toInt();
        const QString name       = query.value(1).toString();
        const QString path       = query.value(2).toString();
        const QString provider   = query.value(3).toString();
        const QString connection = query.value(4).toString();

        libraries.emplace(
            id,
            LibraryInfo{.name = name, .path = path, .id = id, .providerId = provider, .connectionName = connection});
    }

    return !query.lastError().isValid();
}

bool LibraryDatabase::getConnections(std::map<QString, Connection>& connections)
{
    DbQuery query{db(), u"SELECT UUID, ProviderID, Name, Configuration, ConfigurationVersion, CredentialSlot "
                        "FROM LibraryConnections;"_s};
    if(!query.exec()) {
        return false;
    }
    while(query.next()) {
        const auto document = QJsonDocument::fromJson(query.value(3).toByteArray());
        LibraryConnectionInfo info{.uuid                 = query.value(0).toString(),
                                   .providerId           = query.value(1).toString(),
                                   .name                 = query.value(2).toString(),
                                   .configuration        = document.object(),
                                   .configurationVersion = document.isObject() ? query.value(4).toInt() : 0};

        Connection connection{std::move(info), query.value(5).toBool()};
        connections.emplace(connection.uuid, std::move(connection));
    }
    return !query.lastError().isValid();
}

bool LibraryDatabase::getSources(std::map<int, LibrarySourceInfo>& sources)
{
    DbQuery query{db(), u"SELECT l.LibraryID, l.Path, c.UUID, l.RemoteID, l.Configuration FROM Libraries l "
                        "JOIN LibraryConnections c ON l.ConnectionID = c.ConnectionID;"_s};
    if(!query.exec()) {
        return false;
    }
    while(query.next()) {
        LibrarySourceInfo info;
        info.library.id      = query.value(0).toInt();
        info.uuid            = QUrl{query.value(1).toString()}.host();
        info.connection.uuid = query.value(2).toString();
        info.remoteId        = query.value(3).toString();
        info.configuration   = QJsonDocument::fromJson(query.value(4).toByteArray()).object();
        sources.emplace(info.library.id, std::move(info));
    }
    return !query.lastError().isValid();
}

bool LibraryDatabase::saveConnection(const Connection& connection)
{
    DbQuery query{db(),
                  u"INSERT INTO LibraryConnections (UUID, ProviderID, Name, Configuration, "
                  "ConfigurationVersion, CredentialSlot) "
                  "VALUES (:uuid, :provider, :name, :config, :version, :slot) "
                  "ON CONFLICT(UUID) DO UPDATE SET "
                  "Name = excluded.Name, Configuration = excluded.Configuration, "
                  "ConfigurationVersion = excluded.ConfigurationVersion, CredentialSlot = excluded.CredentialSlot;"_s};
    query.bindValue(u":uuid"_s, connection.uuid);
    query.bindValue(u":provider"_s, connection.providerId);
    query.bindValue(u":name"_s, connection.name);
    query.bindValue(u":config"_s, QJsonDocument{connection.configuration}.toJson(QJsonDocument::Compact));
    query.bindValue(u":version"_s, connection.configurationVersion);
    query.bindValue(u":slot"_s, static_cast<int>(connection.alternateCredentials));
    return query.execSensitive();
}

bool LibraryDatabase::removeConnection(const QString& uuid)
{
    DbQuery query{db(), u"DELETE FROM LibraryConnections WHERE UUID = :uuid;"_s};
    query.bindValue(u":uuid"_s, uuid);
    return query.exec() && query.numRowsAffected() == 1;
}

bool LibraryDatabase::saveSource(const LibrarySourceInfo& source)
{
    DbQuery query{
        db(), u"UPDATE Libraries SET ConnectionID = (SELECT ConnectionID FROM LibraryConnections WHERE UUID = :uuid), "
              "RemoteID = :remote, Configuration = :config WHERE LibraryID = :id;"_s};
    query.bindValue(u":id"_s, source.library.id);
    query.bindValue(u":uuid"_s, source.connection.uuid);
    query.bindValue(u":remote"_s, source.remoteId.isEmpty() ? u""_s : source.remoteId);
    query.bindValue(u":config"_s, QJsonDocument{source.configuration}.toJson(QJsonDocument::Compact));
    return query.execSensitive() && query.numRowsAffected() == 1;
}

int LibraryDatabase::insertLibrary(const QString& path, const QString& name)
{
    if(name.isEmpty() || path.isEmpty()) {
        return -1;
    }

    static const QString statement = u"INSERT INTO Libraries (Name, Path) VALUES (:name, :path);"_s;

    DbQuery query{db(), statement};

    query.bindValue(u":name"_s, name);
    query.bindValue(u":path"_s, path);

    if(!query.exec()) {
        return -1;
    }

    return query.lastInsertId().toInt();
}

bool LibraryDatabase::removeLibrary(int id)
{
    if(id < 0) {
        return false;
    }

    static const QString statement = u"DELETE FROM Libraries WHERE LibraryID = :id;"_s;

    DbQuery query{db(), statement};

    query.bindValue(u":id"_s, id);

    return query.exec();
}

bool LibraryDatabase::renameLibrary(int id, const QString& name)
{
    if(name.isEmpty()) {
        return false;
    }

    static const QString statement = u"UPDATE Libraries SET Name = :name WHERE LibraryId = :id;"_s;

    DbQuery query{db(), statement};

    query.bindValue(u":name"_s, name);
    query.bindValue(u":id"_s, id);

    return query.exec();
}

std::optional<LibraryExclusions> LibraryDatabase::exclusions(int id) const
{
    DbQuery query{db(), u"SELECT ExcludedFiles, ExcludedFolders, ConnectionID FROM Libraries WHERE LibraryID = :id;"_s};
    query.bindValue(u":id"_s, id);
    if(!query.exec() || !query.next()) {
        return {};
    }

    const bool source = !query.value(2).isNull();

    LibraryExclusions exclusions;
    if(!readPaths(query.value(0).toByteArray(), exclusions.files, source)
       || !readPaths(query.value(1).toByteArray(), exclusions.folders, source)) {
        return {};
    }
    return exclusions;
}

bool LibraryDatabase::setExclusions(int id, const LibraryExclusions& exclusions)
{
    DbQuery query{db(), u"UPDATE Libraries SET ExcludedFiles = :files, ExcludedFolders = :folders "
                        "WHERE LibraryID = :id;"_s};
    query.bindValue(u":id"_s, id);
    query.bindValue(u":files"_s, serialisePaths(exclusions.files));
    query.bindValue(u":folders"_s, serialisePaths(exclusions.folders));
    return query.exec() && query.numRowsAffected() == 1;
}
} // namespace Fooyin
