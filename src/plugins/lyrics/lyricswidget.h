/*
 * Fooyin
 * Copyright © 2024, Luke Taylor <luket@pm.me>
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

#include "lyrics.h"
#include "settings/lyricssettings.h"

#include <core/engine/enginedefs.h>
#include <core/scripting/scriptparser.h>
#include <gui/fywidget.h>
#include <gui/widgets/backgroundconfig.h>

#include <QBasicTimer>
#include <QMargins>
#include <QPointer>
#include <QVariant>

class QJsonObject;
class QPropertyAnimation;

namespace Fooyin {
struct CorePluginContext;
class ScriptContextService;
class BackgroundImageSource;
class CoverRepository;
class EngineController;
class GuiStyleProvider;
class PlayerController;
class PlaylistHandler;
class SettingsManager;
class Track;
class TrackSelectionController;
struct RichText;

namespace Lyrics {
class LyricsView;
class LyricsDelegate;
class LyricsFinder;
class LyricsModel;
class LyricsSaver;
class LyricsPlaybackService;

class LyricsWidget : public FyWidget,
                     public BackgroundConfigurableWidget<LyricsWidget>
{
    Q_OBJECT
    Q_INTERFACES(Fooyin::BackgroundConfigurable)

    friend class BackgroundConfigurableWidget;

public:
    explicit LyricsWidget(const CorePluginContext& core, LyricsPlaybackService* lyricsService, LyricsSaver* lyricsSaver,
                          GuiStyleProvider* styleProvider, CoverRepository* coverRepository,
                          TrackSelectionController* trackSelection, QWidget* parent = nullptr);

    static QString defaultNoLyricsScript();

    [[nodiscard]] QString name() const override;
    [[nodiscard]] QString layoutName() const override;
    void saveLayoutData(QJsonObject& layout) override;
    void loadLayoutData(const QJsonObject& layout) override;

    struct ConfigData
    {
        bool seekOnClick{true};
        QString noLyricsScript{defaultNoLyricsScript()};
        int scrollDuration{500};
        int scrollMode{static_cast<int>(ScrollMode::Synced)};
        int edgeFadeMode{static_cast<int>(EdgeFadeMode::Off)};
        int edgeFadeSize{10};
        bool showScrollbar{true};
        int alignment{Qt::AlignCenter};
        int lineSpacing{5};
        bool centreFirstLine{false};
        bool centreLastLine{true};
        int progressMode{static_cast<int>(ProgressMode::Off)};
        QMargins margins{Defaults::margins()};
        QVariant colours;
        QString baseFont;
        QString lineFont;
        QString wordLineFont;
        QString wordFont;
        BackgroundConfig background;
    };

    [[nodiscard]] ConfigData factoryConfig() const;
    [[nodiscard]] ConfigData defaultConfig() const;
    [[nodiscard]] const ConfigData& currentConfig() const;
    void saveDefaults(const ConfigData& config) const;
    void clearSavedDefaults() const;

    void applyConfig(const ConfigData& config);
    [[nodiscard]] ConfigData configFromLayout(const QJsonObject& layout) const;
    void saveConfigToLayout(const ConfigData& config, QJsonObject& layout) const;

Q_SIGNALS:
    void configChanged();

protected:
    void timerEvent(QTimerEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

    void openConfigDialog() override;

private:
    void applyBackground();

    void syncLyrics();
    void changeLyrics(const Lyrics& lyrics, const Track* sourceTrack = nullptr);
    void openEditor(const Lyrics& lyrics);
    void openSearchDialog();

    void playStateChanged(Player::PlayState state);

    void setCurrentTime(uint64_t time);
    [[nodiscard]] RichText noLyricsDisplayText(const Track& track);
    void updateViewportPadding();
    void seekTo(const QModelIndex& index, const QPoint& pos);

    void highlightCurrentLine();
    void scrollToCurrentLine(int scrollValue);
    void updateScrollMode(ScrollMode mode);

    void syncAutoScroll(uint64_t position);
    void resumeAutoScroll();
    void startAutoScroll(uint64_t position, bool syncPosition);
    void stopAutoScroll();

    void updateEdgeFadeState();
    [[nodiscard]] bool shouldEnableEdgeFade() const;

    PlayerController* m_playerController;
    ScriptContextService* m_scriptContext;
    PlaylistHandler* m_playlistHandler;
    SettingsManager* m_settings;
    GuiStyleProvider* m_styleProvider;

    BackgroundImageSource* m_backgroundSource;
    LyricsView* m_lyricsView;
    LyricsModel* m_model;
    LyricsDelegate* m_delegate;

    LyricsPlaybackService* m_lyricsService;
    LyricsSaver* m_lyricsSaver;

    Lyrics m_currentLyrics;
    uint64_t m_currentTime;
    int m_currentLineStart;
    int m_currentLineEnd;

    Track m_currentTrack;
    ScriptParser m_parser;

    ConfigData m_config;
    ScrollMode m_scrollMode;
    QPointer<QPropertyAnimation> m_scrollAnim;
    bool m_isUserScrolling;
    QBasicTimer m_scrollTimer;
};
} // namespace Lyrics
} // namespace Fooyin
