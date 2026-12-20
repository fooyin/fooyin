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

#include <core/accountstore.h>
#include <core/library/librarysource.h>

#include <QJsonObject>
#include <QtPlugin>

#include <functional>
#include <set>

class QWidget;

namespace Fooyin {
struct LibrarySourceSetupResult
{
    LibraryConnectionInfo connection;
    AccountStore::Values credentials;
    std::vector<LibrarySourceSelection> libraries;
};

struct LibraryConnectionChoice
{
    LibraryConnectionInfo connection;
    AccountStore::Values credentials;
    std::set<QString> added;
};

struct LibrarySourceSetupContext
{
    QString providerId;
    std::vector<LibraryConnectionChoice> connections;
    //! Set when configuring a single library, including one awaiting Apply.
    LibrarySourceSetupResult initial;
};

/*!
 * Setup UI for adding and configuring library sources. Declare this interface with Q_INTERFACES and pass the
 * implementing QObject as the first argument to LibrarySourceRegistry::registerProvider().
 * Providers without this interface are omitted from the Add Library menu.
 */
class LibrarySourceGuiPlugin
{
public:
    using Accepted = std::function<void(LibrarySourceSetupResult)>;

    virtual ~LibrarySourceGuiPlugin() = default;

    /*!
     * Open the setup UI on the GUI thread. Invoke accepted once on success while parent is alive,
     * and copy any required context.
     * Providers without this interface are omitted from the Add Library menu.
     */
    virtual void configureSource(const LibrarySourceSetupContext& context, QWidget* parent, Accepted accepted) = 0;
};
} // namespace Fooyin

Q_DECLARE_INTERFACE(Fooyin::LibrarySourceGuiPlugin, "org.fooyin.fooyin.plugin.gui.librarysource/1.0")
