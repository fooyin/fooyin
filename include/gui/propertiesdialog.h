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

#include "fygui_export.h"

#include <core/library/musiclibrary.h>
#include <core/track.h>

#include <QWidget>

#include <memory>
#include <set>

class QWidget;

namespace Fooyin {
class ActionManager;
class PropertiesDialogPrivate;
class PropertiesDialogSessionPrivate;
class PropertiesTabPrivate;
class SettingsManager;

class FYGUI_EXPORT PropertiesDialogSession
{
public:
    PropertiesDialogSession();
    ~PropertiesDialogSession();

    PropertiesDialogSession(const PropertiesDialogSession& other);
    PropertiesDialogSession& operator=(const PropertiesDialogSession& other);

    void reset(const TrackList& tracks);

    [[nodiscard]] const TrackList& originalTracks() const;
    [[nodiscard]] const TrackList& workingTracks() const;
    [[nodiscard]] TrackList activeTracks() const;

    [[nodiscard]] const std::set<int>& activeTrackIndexes() const;
    [[nodiscard]] bool isAllTracksScope() const;
    bool setActiveTrackIndexes(std::set<int> trackIndexes);

    void updateTracks(const TrackList& tracks);
    void acceptChanges();

    [[nodiscard]] bool hasChanges() const;
    [[nodiscard]] bool hasActiveTrackChanges() const;
    [[nodiscard]] bool hasOnlyStatChanges() const;
    [[nodiscard]] int trackRevision(int index) const;

private:
    std::unique_ptr<PropertiesDialogSessionPrivate> p;
};

class FYGUI_EXPORT PropertiesTabWidget : public QWidget
{
    Q_OBJECT

public:
    explicit PropertiesTabWidget(QWidget* parent)
        : QWidget{parent}
    { }

    [[nodiscard]] virtual bool canApply() const;

    virtual void load();
    //! Return false to retain the staged edits and keep the dialog open.
    virtual bool apply();
    virtual void finish();

    virtual void setSession(PropertiesDialogSession* session);
    virtual void setTrackScope(const TrackList& tracks);
    virtual void updateTracks(const TrackList& tracks);

    [[nodiscard]] virtual bool isAvailableForScope(const TrackList& tracks) const;
    [[nodiscard]] virtual bool hasPendingScopeChanges() const;
    [[nodiscard]] virtual bool commitPendingChanges();

Q_SIGNALS:
    void pendingChangesStateChanged();
    void tracksChanged(const Fooyin::TrackList& tracks);
    void tracksReloaded(const Fooyin::TrackList& tracks);
    void writeRequestStarted(Fooyin::WriteRequest request);
    //! Set the notice beside the dialog buttons when the active track scope is applied.
    void footerTextChanged(const QString& text);
};

using WidgetBuilder = std::function<PropertiesTabWidget*(const TrackList& tracks)>;

class FYGUI_EXPORT PropertiesTab
{
public:
    PropertiesTab(QString title, WidgetBuilder widgetBuilder, int index = -1);
    virtual ~PropertiesTab();

    PropertiesTab(const PropertiesTab& other);
    PropertiesTab& operator=(const PropertiesTab& other);

    [[nodiscard]] int index() const;
    [[nodiscard]] QString title() const;
    [[nodiscard]] PropertiesTabWidget* widget(const TrackList& tracks) const;
    [[nodiscard]] bool hasVisited() const;

    void load(const TrackList& tracks);
    void updateIndex(int index);
    void setVisited(bool visited);

    virtual void apply();
    virtual void finish();

private:
    std::unique_ptr<PropertiesTabPrivate> p;
};

class FYGUI_EXPORT PropertiesDialog : public QObject
{
    Q_OBJECT

public:
    using TabList = std::vector<PropertiesTab>;

    explicit PropertiesDialog(ActionManager* actionManager, SettingsManager* settings, QObject* parent = nullptr);
    ~PropertiesDialog() override;

    void addTab(const QString& title, const WidgetBuilder& widgetBuilder);
    void addTab(const PropertiesTab& tab);
    void insertTab(int index, const QString& title, const WidgetBuilder& widgetBuilder);

    void show(const TrackList& tracks);

private:
    std::unique_ptr<PropertiesDialogPrivate> p;
};
} // namespace Fooyin
