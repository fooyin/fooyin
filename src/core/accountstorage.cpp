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

#include "accountstorage.h"

#include "internalcoresettings.h"

#include <core/coresettings.h>
#include <utils/database/dbtransaction.h>
#include <utils/fypaths.h>

#include <QCryptographicHash>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QPromise>
#include <QSemaphore>
#include <QStandardPaths>
#include <QThread>

#include <qt6keychain/keychain.h>

#ifdef QT_DBUS_LIB
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#endif

#include <algorithm>

Q_DECLARE_LOGGING_CATEGORY(ACCOUNT_STORE)

using namespace Qt::StringLiterals;

constexpr auto KeychainMarker = "keychain"_L1;

namespace Fooyin {
namespace {
QString accountKey(const QString& account)
{
    bool defaultProfile = !Utils::isPortable() && !QStandardPaths::isTestModeEnabled();
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    // Flatpak already isolates the apps's keyring through the Secret portal
    if(!Utils::isFlatpak()
       && QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
              != QDir::home().filePath(u".config"_s)) {
        defaultProfile = false;
    }
#endif
    if(defaultProfile) {
        return account;
    }

    const auto profile = QCryptographicHash::hash(FySettings{}.fileName().toUtf8(), QCryptographicHash::Sha256);
    return QString::fromLatin1(profile.left(6).toHex()) + '/'_L1 + account;
}

// QtKeychain shares a job queue, so run all jobs on one event loop, independent of
// both the GUI and the database workers waiting for their results
class KeychainWorker
{
public:
    KeychainWorker()
    {
        context.moveToThread(&thread);
        thread.start();
    }

    ~KeychainWorker()
    {
        thread.quit();
        thread.wait();
    }

    QThread thread;
    QObject context;
};

KeychainWorker& keychainWorker()
{
    static KeychainWorker worker;
    return worker;
}

QPromise<void>& unavailableNotification()
{
    static QPromise<void> notification;
    return notification;
}

bool missingBackend(QKeychain::Error error)
{
    if(error == QKeychain::NoBackendAvailable) {
        return true;
    }
#ifdef QT_DBUS_LIB
    // libsecret and KWallet can report a missing service as OtherError on writes
    if(error == QKeychain::OtherError) {
        if(Utils::isFlatpak()) {
            // Flatpak hides host keyrings even when libsecret can use the Secret portal
            auto request = QDBusMessage::createMethodCall(u"org.freedesktop.portal.Desktop"_s,
                                                          u"/org/freedesktop/portal/desktop"_s,
                                                          u"org.freedesktop.DBus.Properties"_s, u"Get"_s);
            request << u"org.freedesktop.portal.Secret"_s << u"version"_s;
            const QDBusError portalError{QDBusConnection::sessionBus().call(request)};
            return portalError.type() == QDBusError::ServiceUnknown
                || portalError.type() == QDBusError::UnknownInterface
                || portalError.type() == QDBusError::UnknownProperty || portalError.type() == QDBusError::InvalidArgs;
        }

        const auto* bus = QDBusConnection::sessionBus().interface();
        if(!bus) {
            return false;
        }

        const auto running     = bus->registeredServiceNames();
        const auto activatable = bus->activatableServiceNames();
        if(!running.isValid() || !activatable.isValid()) {
            return false;
        }

        static const QStringList services{u"org.freedesktop.secrets"_s, u"org.kde.kwalletd6"_s, u"org.kde.kwalletd5"_s,
                                          u"org.kde.kwalletd"_s};
        return std::ranges::all_of(services, [&running, &activatable](const auto& service) {
            return !running.value().contains(service) && !activatable.value().contains(service);
        });
    }
#endif
    return false;
}

template <typename Job>
QKeychain::Error runJob(const QString& account, QString& data)
{
    if(unavailableNotification().future().isFinished()) {
        return QKeychain::NoBackendAvailable;
    }

    auto& worker = keychainWorker();

    QSemaphore done;
    QKeychain::Error error{QKeychain::NoError};
    QMetaObject::invokeMethod(
        &worker.context,
        [&] {
            auto* job = new Job(u"fooyin"_s, &worker.context);
            job->setKey(accountKey(account));
            job->setInsecureFallback(false);
            if constexpr(std::is_same_v<Job, QKeychain::WritePasswordJob>) {
                job->setTextData(data);
            }

            QObject::connect(job, &QKeychain::Job::finished, job, [&, job] {
                error = job->error();

                if constexpr(!std::is_same_v<Job, QKeychain::WritePasswordJob>) {
                    if(error == QKeychain::EntryNotFound) {
                        error = QKeychain::NoError;
                    }
                }
                if constexpr(std::is_same_v<Job, QKeychain::ReadPasswordJob>) {
                    data = job->textData();
                }

                if(AccountStorage::activeMode() == CredentialStorage::Keychain && missingBackend(error)) {
                    error = QKeychain::NoBackendAvailable;

                    auto& notification = unavailableNotification();
                    if(!notification.future().isFinished()) {
                        qCWarning(ACCOUNT_STORE)
                            << "System keychain unavailable. Credentials will only be kept in memory.";
                        notification.start();
                        notification.finish();
                    }
                }
                else if(error != QKeychain::NoError) {
                    qCWarning(ACCOUNT_STORE) << "Keychain operation failed:" << account << job->errorString();
                }

                done.release();
            });
            job->start();
        },
        Qt::QueuedConnection);
    done.acquire();
    return error;
}

AccountStore::Values selectFields(const AccountStore::Values& values, const std::vector<QString>& fields)
{
    if(fields.empty() || values.empty()) {
        return values;
    }

    AccountStore::Values selected;
    for(const auto& field : fields) {
        const auto it = values.find(field);
        selected.emplace(field, it == values.end() ? QString{} : it->second);
    }
    return selected;
}

bool removeLegacyAccountValues(const QString& account, const std::vector<QString>& fields)
{
    FySettings legacy;
    bool changed{false};
    for(const auto& field : fields) {
        const QString key = account + '/'_L1 + field;
        if(legacy.contains(key)) {
            legacy.remove(key);
            changed = true;
        }
    }
    if(changed) {
        legacy.sync();
    }
    return legacy.status() == QSettings::NoError;
}
} // namespace

void AccountStorage::initialise(const DbConnectionProvider& provider)
{
    m_database.initialise(provider);
}

std::optional<AccountStore::Values> AccountStorage::load(const QString& account,
                                                         const std::vector<QString>& fields) const
{
    std::optional<QString> stored;
    if(!m_database.load(account, stored)) {
        return {};
    }

    const auto mode = activeMode();

    bool migrate{false};
    AccountStore::Values values;
    if(stored) {
        const bool secure = stored == KeychainMarker;
        if(secure) {
            const auto error = runJob<QKeychain::ReadPasswordJob>(account, *stored);
            if(error == QKeychain::NoBackendAvailable && mode == CredentialStorage::Keychain) {
                return AccountStore::Values{};
            }
            if(error != QKeychain::NoError) {
                return {};
            }
            if(stored->isEmpty()) {
                return AccountStore::Values{};
            }
        }

        const auto document = QJsonDocument::fromJson(stored->toUtf8());
        if(!document.isObject()) {
            qCWarning(ACCOUNT_STORE) << "Invalid database account:" << account;
            return {};
        }

        const auto object = document.object();
        for(auto it = object.begin(); it != object.end(); ++it) {
            if(!it.value().isString()) {
                return {};
            }
            values.emplace(it.key(), it.value().toString());
        }

        const auto source = secure ? CredentialStorage::Keychain : CredentialStorage::Database;
        migrate           = !values.empty() && source != mode;
    }
    else {
        const FySettings legacy;
        for(const auto& field : fields) {
            const QString key = account + '/'_L1 + field;
            if(legacy.contains(key)) {
                values.emplace(field, legacy.value(key).toString());
            }
        }
        migrate = !values.empty();
    }

    if(migrate && !save(account, values)) {
        qCWarning(ACCOUNT_STORE) << "Unable to migrate account:" << account;
    }
    if(!migrate && stored) {
        removeLegacyAccountValues(account, fields);
    }
    return selectFields(values, fields);
}

bool AccountStorage::save(const QString& account, const AccountStore::Values& values) const
{
    std::optional<QString> previous;
    if(!m_database.load(account, previous)) {
        return false;
    }

    const bool empty   = std::ranges::all_of(values, [](const auto& entry) { return entry.second.isEmpty(); });
    const auto mode    = activeMode();
    const bool persist = !empty && mode != CredentialStorage::Memory;

    QJsonObject object;
    std::vector<QString> fields;
    for(const auto& [field, value] : values) {
        if(persist) {
            object.insert(field, value);
        }
        fields.emplace_back(field);
    }
    auto data = QString::fromUtf8(QJsonDocument{object}.toJson(QJsonDocument::Compact));

    if(!empty && mode == CredentialStorage::Keychain) {
        const auto error = runJob<QKeychain::WritePasswordJob>(account, data);
        if(error == QKeychain::NoBackendAvailable) {
            return true;
        }
        if(error != QKeychain::NoError) {
            return false;
        }
        data = KeychainMarker;
    }

    DbTransaction transaction{m_database.db()};
    if(!transaction || !m_database.save(account, data)) {
        return false;
    }
    if(previous == KeychainMarker && data != KeychainMarker
       && runJob<QKeychain::DeletePasswordJob>(account, data) != QKeychain::NoError) {
        return false;
    }
    if(!transaction.commit()) {
        return false;
    }
    return removeLegacyAccountValues(account, fields);
}

CredentialStorage AccountStorage::activeMode()
{
    // Keep all workers on the same backend until restart
    static const auto mode = FySettings{}.value(Settings::Core::Internal::CredentialStorageKey).toInt();
    if(mode == static_cast<int>(CredentialStorage::Database)) {
        return CredentialStorage::Database;
    }
    if(mode == static_cast<int>(CredentialStorage::Memory)) {
        return CredentialStorage::Memory;
    }
    return CredentialStorage::Keychain;
}

QFuture<void> AccountStorage::keychainUnavailable()
{
    return unavailableNotification().future();
}
} // namespace Fooyin
