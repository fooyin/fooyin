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

#include <core/scripting/scriptparser.h>
#include <core/track.h>
#include <gui/brushsource.h>
#include <gui/fywidget.h>
#include <gui/scripting/richtext.h>
#include <gui/trackdisplay.h>
#include <gui/widgets/backgroundconfig.h>

#include <QString>

#include <optional>

class QContextMenuEvent;
class QHBoxLayout;
class QJsonObject;
class QPaintEvent;
class QAction;
class QResizeEvent;
class QTextBrowser;

namespace Fooyin {
class Application;
class ScriptContextService;
class ActionManager;
class BackgroundImageSource;
class Command;
class CoverProvider;
class Playlist;
class PlayerController;
class PlaylistHandler;
class PropertiesDialog;
class ScriptCommandHandler;
class ScriptSubscription;
class SettingsManager;
class TrackSelectionController;
class WidgetBackground;
class WidgetContext;

class ScriptDisplay : public FyWidget,
                      public BackgroundConfigurableWidget<ScriptDisplay>
{
    Q_OBJECT
    Q_INTERFACES(Fooyin::BackgroundConfigurable)

    friend class BackgroundConfigurableWidget;

public:
    enum class ClickAction : uint8_t
    {
        None = 0,
        ShowTrack,
        OpenProperties,
        OpenContainingFolder,
    };

    struct ConfigData
    {
        QString script;
        QString font;
        std::optional<BrushSource> backgroundBrush;
        QString fgColour;
        QString linkColour;
        int horizontalAlignment{Qt::AlignLeft};
        int verticalAlignment{Qt::AlignVCenter};
        bool showScrollBar{true};
        TrackDisplayPreference trackPreference{TrackDisplayPreference::PlayingTrack};
        ClickAction doubleClickAction{ClickAction::None};
        ClickAction middleClickAction{ClickAction::None};
        BackgroundConfig background{};
    };

    ScriptDisplay(Application* core, TrackSelectionController* trackSelection, CoverProvider* coverProvider,
                  ScriptCommandHandler* commandHandler, ActionManager* actionManager, QWidget* parent = nullptr);
    ~ScriptDisplay() override;

    [[nodiscard]] QString name() const override;
    [[nodiscard]] QString layoutName() const override;

    [[nodiscard]] ConfigData defaultConfig() const;
    [[nodiscard]] static ConfigData factoryConfig();
    [[nodiscard]] const ConfigData& currentConfig() const;

    void applyConfig(const ConfigData& config);
    void saveDefaults(const ConfigData& config) const;
    void clearSavedDefaults() const;
    [[nodiscard]] ConfigData configFromLayout(const QJsonObject& layout) const;
    static void saveConfigToLayout(const ConfigData& config, QJsonObject& layout);

    void saveLayoutData(QJsonObject& layout) override;
    void loadLayoutData(const QJsonObject& layout) override;

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;

Q_SIGNALS:
    void configChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void changeEvent(QEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void openConfigDialog() override;
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void applyBackground();

    enum class UpdateReason : uint8_t
    {
        Content = 0,
        Track,
        Palette,
    };

    void applyAppearance();
    void updateText();
    void updateHtml(UpdateReason reason);
    void updateActions() const;
    void updateViewportAlignment();
    [[nodiscard]] Track currentTrack() const;
    [[nodiscard]] Playlist* currentPlaylist() const;
    [[nodiscard]] QString evaluateScript();
    void performAction(ClickAction action) const;
    void activateLink(const QString& link) const;

    PlayerController* m_playerController;
    ScriptContextService* m_scriptContext;
    PlaylistHandler* m_playlistHandler;
    TrackSelectionController* m_trackSelection;
    ScriptCommandHandler* m_commandHandler;
    ActionManager* m_actionManager;
    SettingsManager* m_settings;

    BackgroundImageSource* m_backgroundSource;
    WidgetBackground* m_background;
    ScriptParser m_scriptParser;
    ScriptSubscription* m_scriptSubscription;

    QHBoxLayout* m_layout;
    QTextBrowser* m_text;
    WidgetContext* m_context;

    QAction* m_copyAction;
    Command* m_copyCmd;

    RichText m_richText;
    QString m_lastHtml;
    Track m_lastTrack;
    ConfigData m_config;
    bool m_linkActivated;
};
} // namespace Fooyin
