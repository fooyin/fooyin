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

#include "scriptdisplay.h"

#include "guistyleutils.h"
#include "scriptdisplayconfigdialog.h"
#include "scripting/scriptcommandhandler.h"

#include <core/application.h>
#include <core/player/playercontroller.h>
#include <core/playlist/playlisthandler.h>
#include <core/scripting/scriptcontextservice.h>
#include <core/scripting/scriptparser.h>
#include <core/scripting/scripttypes.h>
#include <core/track.h>
#include <gui/configdialog.h>
#include <gui/guiconstants.h>
#include <gui/guisettings.h>
#include <gui/guiutils.h>
#include <gui/scripting/richtextutils.h>
#include <gui/scripting/scriptformatter.h>
#include <gui/trackselectioncontroller.h>
#include <gui/widgets/backgroundimagesource.h>
#include <gui/widgets/colourbutton.h>
#include <gui/widgets/scriptlineedit.h>
#include <gui/widgets/widgetbackground.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/actions/widgetcontext.h>
#include <utils/fileutils.h>
#include <utils/settings/settingsmanager.h>

#include <QAbstractTextDocumentLayout>
#include <QActionGroup>
#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QProcess>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTextBrowser>
#include <QTextDocument>
#include <QUrl>
#include <QUrlQuery>

#include <array>

using namespace Qt::StringLiterals;

constexpr auto ScriptKey              = "TextWidget/Script";
constexpr auto FontKey                = "TextWidget/Font";
constexpr auto BackgroundKey          = "TextWidget/Background";
constexpr auto BackgroundColourKey    = "TextWidget/BackgroundColour";
constexpr auto ForegroundColourKey    = "TextWidget/ForegroundColour";
constexpr auto LinkColourKey          = "TextWidget/LinkColour";
constexpr auto HorizontalAlignmentKey = "TextWidget/HorizontalAlignment";
constexpr auto VerticalAlignmentKey   = "TextWidget/VerticalAlignment";
constexpr auto ScrollBarKey           = "TextWidget/Scrollbar";
constexpr auto ShowStoppedTrackKey    = "TextWidget/ShowStoppedTrack";
constexpr auto DoubleClickActionKey   = "TextWidget/DoubleClickAction";
constexpr auto MiddleClickActionKey   = "TextWidget/MiddleClickAction";
constexpr auto TrackPreferenceKey     = "TextWidget/TrackPreference";

Q_LOGGING_CATEGORY(SCRIPT_DISPLAY, "fy.scriptdisplay")

namespace Fooyin {
namespace {
QFont fontFromString(const QString& fontString)
{
    QFont font;
    if(!fontString.isEmpty()) {
        font.fromString(fontString);
    }
    return font;
}

QString normaliseColour(const QString& colour)
{
    const QColor parsedColour{colour};
    return parsedColour.isValid() ? parsedColour.name(QColor::HexArgb) : QString{};
}

std::optional<BrushSource> readBackgroundBrush(const QJsonValue& value, const std::optional<BrushSource>& fallback = {})
{
    if(value.isUndefined()) {
        return fallback;
    }
    if(value.isString()) {
        const QColor colour{value.toString()};
        return colour.isValid() ? std::optional<BrushSource>{colour} : std::nullopt;
    }
    if(const auto brush = readBrushSource(value, QString{})) {
        return *brush;
    }
    return {};
}

QString alignmentToCss(const int alignment)
{
    if((alignment & Qt::AlignRight) != 0) {
        return u"right"_s;
    }
    if((alignment & Qt::AlignHCenter) != 0) {
        return u"center"_s;
    }
    return u"left"_s;
}
} // namespace

// Used to make QTextBrowser::setViewportMargins public
class TextBrowser : public QTextBrowser
{
    Q_OBJECT

public:
    using QTextBrowser::QTextBrowser;
    using QTextBrowser::setViewportMargins;
};

ScriptDisplay::ScriptDisplay(Application* core, TrackSelectionController* trackSelection, CoverProvider* coverProvider,
                             ScriptCommandHandler* commandHandler, ActionManager* actionManager, QWidget* parent)
    : FyWidget{parent}
    , m_playerController{core->playerController()}
    , m_scriptContext{core->scriptContextService()}
    , m_playlistHandler{core->playlistHandler()}
    , m_trackSelection{trackSelection}
    , m_commandHandler{commandHandler}
    , m_actionManager{actionManager}
    , m_settings{core->settingsManager()}
    , m_backgroundSource{new BackgroundImageSource(coverProvider, m_playerController, trackSelection, this)}
    , m_background{new WidgetBackground(this)}
    , m_scriptSubscription{m_scriptContext->subscribe(this)}
    , m_layout{new QHBoxLayout(this)}
    , m_text{new TextBrowser(this)}
    , m_context{new WidgetContext(this, Context{Id{"Fooyin.Context.ScriptDisplay."}.append(id())}, this)}
    , m_copyAction{new QAction(tr("&Copy"), this)}
    , m_copyCmd{m_actionManager->registerAction(m_copyAction, Constants::Actions::Copy, m_context->context())}
    , m_linkActivated{false}
{
    setObjectName(ScriptDisplay::name());
    m_layout->addWidget(m_text, 1);

    m_actionManager->addContextObject(m_context);

    m_copyCmd->setCategories({tr("Edit")});
    m_copyCmd->setDefaultShortcut(QKeySequence::Copy);

    m_text->installEventFilter(this);
    m_text->viewport()->installEventFilter(this);
    m_text->setReadOnly(true);
    m_text->setOpenLinks(false);
    m_text->setOpenExternalLinks(false);
    m_text->setFrameShape(QFrame::NoFrame);
    m_text->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_text->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_text->setUndoRedoEnabled(false);
    m_text->setContextMenuPolicy(Qt::NoContextMenu);
    m_text->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    m_text->document()->setDocumentMargin(0);

    QObject::connect(m_backgroundSource, &BackgroundImageSource::pixmapChanged, m_background,
                     &WidgetBackground::setPixmap);

    applyConfig(defaultConfig());

    QObject::connect(m_copyAction, &QAction::triggered, m_text, &QTextBrowser::copy);
    QObject::connect(m_text, &QTextBrowser::copyAvailable, this, &ScriptDisplay::updateActions);

    QObject::connect(m_scriptSubscription, &ScriptSubscription::changed, this, &ScriptDisplay::updateText);

    const auto refresh = [this] {
        m_scriptSubscription->refresh();
    };
    QObject::connect(m_playerController, &PlayerController::playStateChanged, this, refresh);
    QObject::connect(m_playerController, &PlayerController::currentTrackChanged, this, refresh);
    QObject::connect(m_trackSelection, &TrackSelectionController::displaySelectionChanged, this, refresh);

    m_settings->subscribe<Settings::Gui::RatingFullStarSymbol>(this, &ScriptDisplay::updateText);
    m_settings->subscribe<Settings::Gui::RatingHalfStarSymbol>(this, &ScriptDisplay::updateText);
    m_settings->subscribe<Settings::Gui::RatingEmptyStarSymbol>(this, &ScriptDisplay::updateText);
    m_settings->subscribe<Settings::Gui::ResolvedAppStyle>(
        this, [this, tracker = Gui::StyleChangeTracker{m_settings->value<Settings::Gui::ResolvedAppStyle>()
                                                           .value<ResolvedAppStyle>()}](const QVariant& var) mutable {
            const auto changes = tracker.update(var.value<ResolvedAppStyle>(), {u"Fooyin::ScriptDisplay"_s});
            if(changes.fonts) {
                updateText();
            }
        });

    QObject::connect(m_text, &QTextBrowser::anchorClicked, this, [this](const QUrl& url) {
        // A command can replace the link before the second click arrives
        m_linkActivated = true;
        activateLink(url.toString());
    });
    QObject::connect(m_text->verticalScrollBar(), &QScrollBar::rangeChanged, this,
                     &ScriptDisplay::updateViewportAlignment);
    QObject::connect(m_text->document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged, this,
                     &ScriptDisplay::updateViewportAlignment);

    updateActions();
}

ScriptDisplay::~ScriptDisplay() = default;

QString ScriptDisplay::name() const
{
    return tr("Script Display");
}

QString ScriptDisplay::layoutName() const
{
    return u"ScriptDisplay"_s;
}

ScriptDisplay::ConfigData ScriptDisplay::defaultConfig() const
{
    auto config{factoryConfig()};
    config.background.loadLayout(QJsonObject::fromVariantMap(m_settings->fileValue(BackgroundKey).toMap()));

    config.script          = m_settings->fileValue(ScriptKey, config.script).toString();
    config.font            = m_settings->fileValue(FontKey, config.font).toString();
    config.backgroundBrush = readBackgroundBrush(QJsonValue::fromVariant(m_settings->fileValue(BackgroundColourKey)));
    config.fgColour        = normaliseColour(m_settings->fileValue(ForegroundColourKey, {}).toString());
    config.linkColour      = normaliseColour(m_settings->fileValue(LinkColourKey, {}).toString());
    config.horizontalAlignment = m_settings->fileValue(HorizontalAlignmentKey, config.horizontalAlignment).toInt();
    config.verticalAlignment   = m_settings->fileValue(VerticalAlignmentKey, config.verticalAlignment).toInt();
    config.showScrollBar       = m_settings->fileValue(ScrollBarKey, config.showScrollBar).toBool();

    config.doubleClickAction = static_cast<ClickAction>(
        m_settings->fileValue(DoubleClickActionKey, static_cast<int>(config.doubleClickAction)).toInt());
    config.middleClickAction = static_cast<ClickAction>(
        m_settings->fileValue(MiddleClickActionKey, static_cast<int>(config.middleClickAction)).toInt());

    if(m_settings->fileContains(TrackPreferenceKey)) {
        config.trackPreference = static_cast<TrackDisplayPreference>(
            m_settings->fileValue(TrackPreferenceKey, static_cast<int>(config.trackPreference)).toInt());
    }
    else if(!m_settings->fileValue(ShowStoppedTrackKey, true).toBool()) {
        config.trackPreference = TrackDisplayPreference::PlayingTrackBlankWhenStopped;
    }

    return config;
}

ScriptDisplay::ConfigData ScriptDisplay::factoryConfig()
{
    return {
        .script = uR"(<sized=3><b>%1</b></sized>
$crlf()
<alpha=190>%2</alpha>)"_s.arg(tr("Script Display"), tr("Right-click to configure this panel.")),
        .font   = {},
        .backgroundBrush     = {},
        .fgColour            = {},
        .linkColour          = {},
        .horizontalAlignment = Qt::AlignLeft,
        .verticalAlignment   = Qt::AlignVCenter,
    };
}

const ScriptDisplay::ConfigData& ScriptDisplay::currentConfig() const
{
    return m_config;
}

void ScriptDisplay::applyConfig(const ConfigData& config)
{
    m_config.script              = config.script;
    m_config.font                = config.font;
    m_config.backgroundBrush     = config.backgroundBrush;
    m_config.fgColour            = normaliseColour(config.fgColour);
    m_config.linkColour          = normaliseColour(config.linkColour);
    m_config.horizontalAlignment = config.horizontalAlignment;
    m_config.verticalAlignment   = config.verticalAlignment;
    m_config.showScrollBar       = config.showScrollBar;
    m_config.trackPreference     = config.trackPreference;
    m_config.doubleClickAction   = config.doubleClickAction;
    m_config.middleClickAction   = config.middleClickAction;
    m_config.background          = config.background;
    m_config.background.normalise();

    applyBackground();

    m_scriptSubscription->setScript(m_config.script);

    applyAppearance();
    updateText();

    Q_EMIT configChanged();
}

void ScriptDisplay::saveDefaults(const ConfigData& config) const
{
    m_settings->fileSet(ScriptKey, config.script);
    m_settings->fileSet(FontKey, config.font);
    m_settings->fileSet(BackgroundColourKey, config.backgroundBrush
                                                 ? QVariant{brushSourceToJson(*config.backgroundBrush).toVariantMap()}
                                                 : QVariant{});
    m_settings->fileSet(ForegroundColourKey, normaliseColour(config.fgColour));
    m_settings->fileSet(LinkColourKey, normaliseColour(config.linkColour));
    m_settings->fileSet(HorizontalAlignmentKey, config.horizontalAlignment);
    m_settings->fileSet(VerticalAlignmentKey, config.verticalAlignment);
    m_settings->fileSet(ScrollBarKey, config.showScrollBar);
    m_settings->fileSet(DoubleClickActionKey, static_cast<int>(config.doubleClickAction));
    m_settings->fileSet(MiddleClickActionKey, static_cast<int>(config.middleClickAction));
    m_settings->fileSet(TrackPreferenceKey, static_cast<int>(config.trackPreference));
    m_settings->fileRemove(ShowStoppedTrackKey);

    QJsonObject background;
    config.background.saveLayout(background);
    m_settings->fileSet(BackgroundKey, background.toVariantMap());
}

void ScriptDisplay::clearSavedDefaults() const
{
    m_settings->fileRemove(ScriptKey);
    m_settings->fileRemove(FontKey);
    m_settings->fileRemove(BackgroundColourKey);
    m_settings->fileRemove(ForegroundColourKey);
    m_settings->fileRemove(LinkColourKey);
    m_settings->fileRemove(HorizontalAlignmentKey);
    m_settings->fileRemove(VerticalAlignmentKey);
    m_settings->fileRemove(ScrollBarKey);
    m_settings->fileRemove(ShowStoppedTrackKey);
    m_settings->fileRemove(DoubleClickActionKey);
    m_settings->fileRemove(MiddleClickActionKey);
    m_settings->fileRemove(TrackPreferenceKey);
    m_settings->fileRemove(BackgroundKey);
}

ScriptDisplay::ConfigData ScriptDisplay::configFromLayout(const QJsonObject& layout) const
{
    ConfigData config{defaultConfig()};
    config.background.loadLayout(layout);

    config.script              = layout.value("Script"_L1).toString(config.script);
    config.font                = layout.value("Font"_L1).toString(config.font);
    config.backgroundBrush     = readBackgroundBrush(layout.value("BackgroundColour"_L1), config.backgroundBrush);
    config.fgColour            = normaliseColour(layout.value("ForegroundColour"_L1).toString(config.fgColour));
    config.linkColour          = normaliseColour(layout.value("LinkColour"_L1).toString(config.linkColour));
    config.horizontalAlignment = layout.value("HorizontalAlignment"_L1).toInt(config.horizontalAlignment);
    config.verticalAlignment   = layout.value("VerticalAlignment"_L1).toInt(config.verticalAlignment);
    config.showScrollBar       = layout.value("ShowScrollbar"_L1).toBool(config.showScrollBar);

    config.doubleClickAction = static_cast<ClickAction>(
        layout.value("DoubleClickAction"_L1).toInt(static_cast<int>(config.doubleClickAction)));
    config.middleClickAction = static_cast<ClickAction>(
        layout.value("MiddleClickAction"_L1).toInt(static_cast<int>(config.middleClickAction)));
    if(layout.contains("TrackPreference"_L1)) {
        config.trackPreference = static_cast<TrackDisplayPreference>(layout.value("TrackPreference"_L1).toInt());
    }
    else if(layout.contains("ShowStoppedTrack"_L1)) {
        config.trackPreference = layout.value("ShowStoppedTrack"_L1).toBool()
                                   ? TrackDisplayPreference::PlayingTrack
                                   : TrackDisplayPreference::PlayingTrackBlankWhenStopped;
    }

    return config;
}

void ScriptDisplay::saveConfigToLayout(const ConfigData& config, QJsonObject& layout)
{
    config.background.saveLayout(layout);
    layout["Script"_L1] = config.script;
    layout["Font"_L1]   = config.font;
    layout["BackgroundColour"_L1]
        = config.backgroundBrush ? QJsonValue{brushSourceToJson(*config.backgroundBrush)} : QJsonValue{};
    layout["ForegroundColour"_L1]    = normaliseColour(config.fgColour);
    layout["LinkColour"_L1]          = normaliseColour(config.linkColour);
    layout["HorizontalAlignment"_L1] = config.horizontalAlignment;
    layout["VerticalAlignment"_L1]   = config.verticalAlignment;
    layout["ShowScrollbar"_L1]       = config.showScrollBar;
    layout["TrackPreference"_L1]     = static_cast<int>(config.trackPreference);
    layout["DoubleClickAction"_L1]   = static_cast<int>(config.doubleClickAction);
    layout["MiddleClickAction"_L1]   = static_cast<int>(config.middleClickAction);
    layout.remove("ShowStoppedTrack"_L1);
}

void ScriptDisplay::saveLayoutData(QJsonObject& layout)
{
    saveConfigToLayout(m_config, layout);
}

void ScriptDisplay::loadLayoutData(const QJsonObject& layout)
{
    applyConfig(configFromLayout(layout));
}

QSize ScriptDisplay::sizeHint() const
{
    return m_layout->sizeHint();
}

QSize ScriptDisplay::minimumSizeHint() const
{
    return m_layout->minimumSize();
}

bool ScriptDisplay::eventFilter(QObject* watched, QEvent* event)
{
    if((watched == m_text || watched == m_text->viewport())
       && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick)) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        auto action{ClickAction::None};
        if(event->type() == QEvent::MouseButtonPress) {
            if(mouse->button() == Qt::LeftButton) {
                m_linkActivated = false;
            }
            else if(mouse->button() == Qt::MiddleButton) {
                action = m_config.middleClickAction;
            }
        }
        else if(mouse->button() == Qt::LeftButton && !m_linkActivated) {
            action = m_config.doubleClickAction;
        }

        if(action != ClickAction::None) {
            const QPoint pos = m_text->viewport()->mapFrom(static_cast<QWidget*>(watched), mouse->pos());
            if(m_text->anchorAt(pos).isEmpty()) {
                performAction(action);
                return true;
            }
        }
    }

    return FyWidget::eventFilter(watched, event);
}

void ScriptDisplay::changeEvent(QEvent* event)
{
    FyWidget::changeEvent(event);

    if(event->type() == QEvent::PaletteChange || event->type() == QEvent::EnabledChange
       || event->type() == QEvent::ActivationChange) {
        updateHtml(UpdateReason::Palette);
    }
}

void ScriptDisplay::contextMenuEvent(QContextMenuEvent* event)
{
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    if(m_text->textCursor().hasSelection()) {
        menu->addAction(m_copyCmd->action());
        menu->addSeparator();
    }

    const auto applyAlignment = [this](const auto& update) {
        auto config{currentConfig()};
        update(config);
        applyConfig(config);
    };

    const auto addAlignmentMenu = [this, applyAlignment](QMenu* parent, const QString& title, const int currentValue,
                                                         const auto& entries, const auto& setter) {
        auto* subMenu = parent->addMenu(title);
        auto* group   = new QActionGroup(subMenu);
        group->setExclusive(true);

        for(const auto& [text, value] : entries) {
            auto* action = new QAction(text, subMenu);
            subMenu->addAction(action);
            action->setCheckable(true);
            action->setChecked(currentValue == value);
            group->addAction(action);

            QObject::connect(action, &QAction::triggered, this, [value, applyAlignment, setter] {
                applyAlignment([value, setter](ConfigData& config) { setter(config, value); });
            });
        }
    };

    auto* showScroll = menu->addAction(tr("Show scrollbar"));
    showScroll->setCheckable(true);
    showScroll->setChecked(m_config.showScrollBar);
    QObject::connect(showScroll, &QAction::triggered, this, [this](bool show) {
        auto config{currentConfig()};
        config.showScrollBar = show;
        applyConfig(config);
    });

    auto* alignMenu = menu->addMenu(tr("Align"));

    addAlignmentMenu(alignMenu, tr("Horizontal"), m_config.horizontalAlignment,
                     std::to_array<std::pair<QString, int>>({
                         {tr("Left"), Qt::AlignLeft},
                         {tr("Centre"), Qt::AlignHCenter},
                         {tr("Right"), Qt::AlignRight},
                     }),
                     [](ConfigData& config, const int value) { config.horizontalAlignment = value; });

    addAlignmentMenu(alignMenu, tr("Vertical"), m_config.verticalAlignment,
                     std::to_array<std::pair<QString, int>>({
                         {tr("Top"), Qt::AlignTop},
                         {tr("Centre"), Qt::AlignVCenter},
                         {tr("Bottom"), Qt::AlignBottom},
                     }),
                     [](ConfigData& config, const int value) { config.verticalAlignment = value; });

    menu->addSeparator();
    addConfigureAction(menu, false);
    menu->popup(event->globalPos());
}

void ScriptDisplay::openConfigDialog()
{
    showConfigDialog(new ScriptDisplayConfigDialog(this, this), Qt::NonModal);
}

void ScriptDisplay::resizeEvent(QResizeEvent* event)
{
    FyWidget::resizeEvent(event);
    updateViewportAlignment();
}

void ScriptDisplay::paintEvent(QPaintEvent* /*event*/)
{
    QPainter painter{this};
    if(m_config.backgroundBrush) {
        painter.fillRect(rect(),
                         resolveBrush(*m_config.backgroundBrush, palette(), palette().currentColorGroup(), rect()));
    }
    m_background->draw(painter);
}

void ScriptDisplay::applyBackground()
{
    m_background->setConfig(m_config.background);
    m_backgroundSource->setConfig(m_config.background);
}

void ScriptDisplay::applyAppearance()
{
    if(m_config.font.isEmpty()) {
        m_text->setFont(QFont{});
    }
    else {
        m_text->setFont(fontFromString(m_config.font));
    }

    QPalette browserPalette{m_text->palette()};
    browserPalette.setBrush(QPalette::Base, Qt::NoBrush);
    m_text->setPalette(browserPalette);
    m_text->viewport()->setAutoFillBackground(false);

    m_text->show();
    m_text->setVerticalScrollBarPolicy(m_config.showScrollBar ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
    updateViewportAlignment();
    update();
}

void ScriptDisplay::updateText()
{
    const Track track    = currentTrack();
    const auto* playlist = currentPlaylist();
    m_scriptSubscription->setScope(track, playlist ? playlist->id() : UId{});

    ScriptFormatter formatter;
    formatter.setBaseFont(m_text->font());
    if(!m_config.fgColour.isEmpty()) {
        formatter.setBaseColour(QColor{m_config.fgColour});
    }

    m_richText              = formatter.evaluate(evaluateScript());
    const bool trackChanged = std::exchange(m_lastTrack, track) != track;
    updateHtml(trackChanged ? UpdateReason::Track : UpdateReason::Content);
}

void ScriptDisplay::updateHtml(UpdateReason reason)
{
    const QColor linkColour = m_config.linkColour.isEmpty() ? QColor{} : QColor{m_config.linkColour};
    const QString body      = richTextToHtml(m_richText, linkColour, m_config.horizontalAlignment, palette());
    const QString html      = u"<html><body style=\"margin:0;text-align:%1;\">%2</body></html>"_s.arg(
        alignmentToCss(m_config.horizontalAlignment), body);

    if(html == m_lastHtml) {
        if(reason == UpdateReason::Track) {
            m_text->verticalScrollBar()->setValue(0);
        }
        return;
    }

    auto* scrollBar         = m_text->verticalScrollBar();
    const int previousValue = scrollBar->value();
    const int previousMax   = scrollBar->maximum();

    const auto cursor  = m_text->textCursor();
    const int anchor   = cursor.anchor();
    const int position = cursor.position();

    const QSignalBlocker scrollBlocker{scrollBar};
    m_text->setUpdatesEnabled(false);
    m_text->setHtml(html);
    m_lastHtml = html;

    if(reason == UpdateReason::Palette && anchor != position) {
        auto selection = m_text->textCursor();
        selection.setPosition(anchor);
        selection.setPosition(position, QTextCursor::KeepAnchor);
        m_text->setTextCursor(selection);
    }

    if(reason == UpdateReason::Track) {
        scrollBar->setValue(0);
    }
    else if(previousMax > 0) {
        const int newMax        = scrollBar->maximum();
        const int restoredValue = static_cast<int>((static_cast<qint64>(previousValue) * newMax) / previousMax);
        scrollBar->setValue(restoredValue);
    }

    updateViewportAlignment();
    updateActions();
    m_text->setUpdatesEnabled(true);
    m_text->viewport()->update();
}

void ScriptDisplay::updateActions() const
{
    m_copyAction->setEnabled(m_text->textCursor().hasSelection());
}

void ScriptDisplay::updateViewportAlignment()
{
    int topMargin{0};
    int bottomMargin{0};

    const bool hasVerticalScrollbar = m_text->verticalScrollBar()->maximum() > 0;
    if(!hasVerticalScrollbar) {
        const int availableHeight = m_text->contentsRect().height();
        const int documentHeight  = std::ceil(m_text->document()->documentLayout()->documentSize().height());
        const int extraHeight     = std::max(0, availableHeight - documentHeight - topMargin - bottomMargin);

        if((m_config.verticalAlignment & Qt::AlignBottom) != 0) {
            topMargin += extraHeight;
        }
        else if((m_config.verticalAlignment & Qt::AlignVCenter) != 0) {
            const int topExtra = extraHeight / 2;
            topMargin += topExtra;
            bottomMargin += extraHeight - topExtra;
        }
        else {
            bottomMargin += extraHeight;
        }
    }

    if(auto* label = qobject_cast<TextBrowser*>(m_text)) {
        label->setViewportMargins(0, topMargin, 0, bottomMargin);
    }
}

Track ScriptDisplay::currentTrack() const
{
    const auto source = preferredTrackSource(m_config.trackPreference, m_playerController->playState(),
                                             m_playerController->playbackStarted());
    if(source == PreferredTrackSource::None) {
        return {};
    }

    const auto playingTrack = [this] {
        if(const Track track = m_playerController->currentTrack(); track.isValid()) {
            return track;
        }
        if(const PlaylistTrack track = m_playlistHandler->currentTrack(); track.isValid()) {
            return track.track;
        }
        return Track{};
    };

    const auto selectedTrack = [this] {
        return m_trackSelection->hasDisplayTracks() ? m_trackSelection->displayTrack() : Track{};
    };

    if(source == PreferredTrackSource::Selected) {
        if(const Track track = selectedTrack(); track.isValid()) {
            return track;
        }
        return playingTrack();
    }

    if(const Track track = playingTrack(); track.isValid()) {
        return track;
    }

    return selectedTrack();
}

Playlist* ScriptDisplay::currentPlaylist() const
{
    if(const PlaylistTrack track = m_playerController->currentPlaylistTrack(); track.playlistId.isValid()) {
        if(auto* playlist = m_playlistHandler->playlistById(track.playlistId)) {
            return playlist;
        }
    }

    return nullptr;
}

QString ScriptDisplay::evaluateScript()
{
    const auto scriptData = m_scriptContext->playbackSnapshot(currentPlaylist());
    const ScriptEvaluationOptions options{.trackListContextPolicy = TrackListContextPolicy::Fallback,
                                          .escapeRichText         = true,
                                          .ratingSymbols          = Gui::ratingStarSymbols(*m_settings)};
    return m_scriptParser.evaluate(m_config.script, currentTrack(), scriptData.context(), options);
}

void ScriptDisplay::performAction(ClickAction action) const
{
    if(!m_lastTrack.isValid()) {
        return;
    }

    switch(action) {
        case ClickAction::None:
            break;
        case ClickAction::ShowTrack:
            if(const auto* command = m_actionManager->command(Constants::Actions::ShowNowPlaying)) {
                command->action()->trigger();
            }
            break;
        case ClickAction::OpenProperties:
            Q_EMIT m_trackSelection->requestPropertiesDialog({m_lastTrack});
            break;
        case ClickAction::OpenContainingFolder: {
            const QString directory
                = m_lastTrack.isInArchive() ? QFileInfo{m_lastTrack.archivePath()}.absolutePath() : m_lastTrack.path();
            if(!directory.isEmpty()) {
                Utils::File::openDirectory(directory);
            }
            break;
        }
    }
}

void ScriptDisplay::activateLink(const QString& link) const
{
    const QUrl url = QUrl::fromUserInput(link);
    if(!url.isValid()) {
        return;
    }

    if(url.scheme() == "fooyin"_L1 && url.host() == "command"_L1) {
        if(!m_commandHandler) {
            return;
        }

        const QString commandId = QUrl::fromPercentEncoding(url.path().mid(1).toUtf8());
        if(commandId.isEmpty()) {
            return;
        }

        m_commandHandler->execute(commandId);
        return;
    }

    if(url.scheme() == "fooyin"_L1 && url.host() == "application"_L1 && url.path() == "/run"_L1) {
        const QUrlQuery query{url};
        const QString application = query.queryItemValue(u"application"_s, QUrl::FullyDecoded);
        if(application.isEmpty()) {
            return;
        }

        const QString args = query.queryItemValue(u"arguments"_s, QUrl::FullyDecoded);
        const QString dir  = query.queryItemValue(u"directory"_s, QUrl::FullyDecoded);
        if(!QProcess::startDetached(application, QProcess::splitCommand(args), dir)) {
            qCWarning(SCRIPT_DISPLAY) << "Could not launch application:" << application;
        }
        return;
    }

    QDesktopServices::openUrl(url);
}
} // namespace Fooyin

#include "moc_scriptdisplay.cpp"
#include "scriptdisplay.moc"
