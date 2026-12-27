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

#include "lyricseditor.h"

#include "lyricsparser.h"
#include "lyricssaver.h"
#include "settings/lyricssettings.h"

#include <core/player/playercontroller.h>
#include <gui/guiconstants.h>
#include <gui/iconloader.h>
#include <gui/widgets/hintlabel.h>
#include <gui/widgets/slider.h>
#include <utils/settings/settingsmanager.h>
#include <utils/utils.h>

#include <QAbstractTextDocumentLayout>
#include <QComboBox>
#include <QEvent>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QTextBlock>
#include <QTextEdit>
#include <QTextFormat>

#include <array>
#include <iterator>
#include <limits>
#include <ranges>

using namespace Qt::StringLiterals;

constexpr auto TimestampRegex = R"(\[\d{2,}:\d{2}\.\d{2,3}\])";
constexpr auto OffsetRegex    = R"(\[offset:([^\]\r\n]*)\])";

const auto EditorSplitterState = u"LyricsEditor/Splitter"_s;
const auto EditorTimingStep    = u"LyricsEditor/TimingStep"_s;

namespace Fooyin::Lyrics {
namespace {
QString editorTimestamp(int64_t position, bool millisecondPrecision)
{
    const auto timestamp = static_cast<uint64_t>(std::max<int64_t>(0, position));
    return u"[%1]"_s.arg(formatTimestamp(timestamp, millisecondPrecision));
}
} // namespace

LyricsEditor::LyricsEditor(PlayerController* playerController, SettingsManager* settings, QWidget* parent)
    : LyricsEditor{playerController, settings, LayoutMode::Compact, parent}
{ }

LyricsEditor::LyricsEditor(PlayerController* playerController, SettingsManager* settings, LayoutMode layoutMode,
                           QWidget* parent)
    : QWidget{parent}
    , m_playerController{playerController}
    , m_settings{settings}
    , m_layoutMode{layoutMode}
    , m_reset{nullptr}
    , m_removeAll{nullptr}
    , m_lyricsText{nullptr}
    , m_step{nullptr}
    , m_offset{nullptr}
    , m_splitter{nullptr}
    , m_positionLabel{nullptr}
    , m_durationLabel{nullptr}
    , m_saveNotice{nullptr}
    , m_positionSlider{nullptr}
    , m_adjustmentLayout{nullptr}
    , m_compactTimingLayout{nullptr}
{
    setupUi();
    setupConnections();
    updateButtons();
}

void LyricsEditor::setTrack(const Track& track)
{
    m_track = track;
    updatePlaybackLabelWidths();
    updateButtons();
}

void LyricsEditor::setLyrics(const Lyrics& lyrics)
{
    const bool textChanged = m_lyricsText->toPlainText() != lyrics.data;

    m_lyrics = lyrics;

    if(textChanged) {
        const QSignalBlocker blocker{m_lyricsText};
        m_lyricsText->setPlainText(m_lyrics.data);
    }
    updateOffsetControl();
    rebuildTimedLines();
    updateButtons();
}

void LyricsEditor::setControlsEnabled(bool enabled)
{
    m_playPause->setEnabled(enabled);
    const bool seekable = enabled && m_playerController->currentTrackSeekable()
                       && m_playerController->playState() != Player::PlayState::Stopped;

    QTextCursor cursor = m_lyricsText->textCursor();
    cursor.select(QTextCursor::BlockUnderCursor);
    static const QRegularExpression regex{QLatin1String{TimestampRegex}};
    const bool hasTimestamp = regex.match(cursor.selectedText()).hasMatch();

    m_seek->setEnabled(seekable && hasTimestamp);
    const bool playingTrack = enabled && m_playerController->playState() != Player::PlayState::Stopped;
    m_insert->setEnabled(playingTrack);
    m_insertNext->setEnabled(playingTrack);
    m_rewind->setEnabled(hasTimestamp);
    m_forward->setEnabled(hasTimestamp);
    m_remove->setEnabled(hasTimestamp);

    if(m_positionSlider) {
        m_positionSlider->setEnabled(seekable && m_track.duration() > 0);
        if(!seekable) {
            m_positionSlider->setSliderDown(false);
        }
    }
}

void LyricsEditor::setSaveNotice(const QString& notice, const QString& path)
{
    if(m_saveNotice) {
        m_saveNotice->setText(notice);
        m_saveNotice->setToolTip(path);
        m_saveNotice->setVisible(!notice.isEmpty());
    }
}

QString LyricsEditor::text() const
{
    return m_lyricsText->toPlainText();
}

const Lyrics& LyricsEditor::currentLyrics() const
{
    return m_lyrics;
}

Lyrics LyricsEditor::editedLyrics() const
{
    Lyrics lyrics = lyricsFromText(m_lyricsText->toPlainText());

    lyrics.source   = m_lyrics.source;
    lyrics.isLocal  = m_lyrics.isLocal;
    lyrics.tag      = m_lyrics.tag;
    lyrics.filepath = m_lyrics.filepath;
    lyrics.metadata = m_lyrics.metadata;

    return lyrics;
}

void LyricsEditor::reset()
{
    m_lyricsText->setPlainText(m_lyrics.data);
    Q_EMIT resetClicked();
}

void LyricsEditor::saveState(QSettings& settings) const
{
    if(m_splitter) {
        settings.setValue(EditorSplitterState, m_splitter->saveState());
        settings.setValue(EditorTimingStep, m_step->value());
    }
}

void LyricsEditor::restoreState(const QSettings& settings)
{
    if(m_splitter) {
        if(const QByteArray splitterState = settings.value(EditorSplitterState).toByteArray();
           !splitterState.isEmpty()) {
            m_splitter->restoreState(splitterState);
        }
        m_step->setValue(settings.value(EditorTimingStep, 100).toInt());
    }
}

QSize LyricsEditor::sizeHint() const
{
    return Utils::proportionateSize(this, m_layoutMode == LayoutMode::Standalone ? 0.35 : 0.25, 0.5)
        .expandedTo(minimumSizeHint());
}

bool LyricsEditor::eventFilter(QObject* watched, QEvent* event)
{
    if(watched == m_lyricsText->viewport() && (event->type() == QEvent::Show || event->type() == QEvent::Resize)) {
        QMetaObject::invokeMethod(this, &LyricsEditor::followPlaybackLine, Qt::QueuedConnection);
    }
    return QWidget::eventFilter(watched, event);
}

void LyricsEditor::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);

    switch(event->type()) {
        case QEvent::FontChange:
        case QEvent::StyleChange:
            updateTimingButtonWidths();
            updatePlaybackLabelWidths();
            break;
        case QEvent::PaletteChange:
            updateHighlightColours();
            break;
        default:
            break;
    }
}

int64_t LyricsEditor::currentOffset() const
{
    static const QRegularExpression regex{QLatin1String{OffsetRegex}};
    auto matches = regex.globalMatch(m_lyricsText->toPlainText());

    int64_t offset{0};
    while(matches.hasNext()) {
        offset = matches.next().captured(1).toLongLong();
    }
    return offset;
}

Lyrics LyricsEditor::lyricsFromText(const QString& text) const
{
    Lyrics lyrics = parse(text);
    lyrics.data   = text;
    return lyrics;
}

void LyricsEditor::setupUi()
{
    setWindowTitle(tr("Lyrics Editor"));

    m_playPause  = new QPushButton(this);
    m_seek       = new QPushButton(tr("Seek to line"), this);
    m_insert     = new QPushButton(tr("Set timestamp"), this);
    m_insertNext = new QPushButton(tr("Set timestamp and advance"), this);
    m_rewind     = new QPushButton(tr("Earlier"), this);
    m_forward    = new QPushButton(tr("Later"), this);
    m_remove     = new QPushButton(tr("Remove timestamp"), this);

    Gui::setThemeIcon(m_rewind, ::Fooyin::Constants::Icons::Subtract);
    Gui::setThemeIcon(m_forward, ::Fooyin::Constants::Icons::Add);

    m_adjustmentLayout = new QGridLayout();
    m_adjustmentLayout->addWidget(m_rewind, 0, 0);
    m_adjustmentLayout->addWidget(m_forward, 0, 1);
    m_adjustmentLayout->setColumnStretch(0, 1);
    m_adjustmentLayout->setColumnStretch(1, 1);

    m_lyricsText = new QTextEdit(this);
    m_lyricsText->setAcceptRichText(false);
    m_lyricsText->setTabChangesFocus(true);

    m_precision = new QComboBox(this);
    m_precision->addItem(tr("10 ms"), 10);
    m_precision->addItem(tr("1 ms"), 1);
    m_precision->setToolTip(tr("Precision used for generated timestamps: two or three decimal places."));
    const auto options = static_cast<LyricsSaver::SaveOptions>(m_settings->fileValue(Settings::SaveOptions, 0).toInt());
    m_precision->setCurrentIndex(options.testFlag(LyricsSaver::MillisecondPrecision) ? 1 : 0);

    m_seek->setShortcut(Qt::CTRL | Qt::Key_J);
    m_seek->setToolTip(
        tr("Seek to the current line’s timestamp (%1)").arg(m_seek->shortcut().toString(QKeySequence::NativeText)));
    m_insert->setShortcut(Qt::CTRL | Qt::Key_T);
    m_insert->setToolTip(tr("Set the current line’s timestamp to the playback position (%1)")
                             .arg(m_insert->shortcut().toString(QKeySequence::NativeText)));
    m_insertNext->setShortcut(Qt::CTRL | Qt::Key_Return);
    m_insertNext->setToolTip(tr("Set the timestamp and move to the next line (%1)")
                                 .arg(m_insertNext->shortcut().toString(QKeySequence::NativeText)));

    if(m_layoutMode == LayoutMode::Standalone) {
        setupStandaloneUi();
    }
    else {
        setupCompactUi();
    }

    for(auto* button :
        {m_playPause, m_seek, m_reset, m_insert, m_insertNext, m_rewind, m_forward, m_remove, m_removeAll}) {
        if(button) {
            button->setAutoDefault(false);
        }
    }

    setFocusProxy(m_lyricsText);
    updateTimingButtonWidths();
    updateHighlightColours();
}

void LyricsEditor::setupCompactUi()
{
    m_reset     = new QPushButton(tr("Reset Changes"), this);
    m_removeAll = new QPushButton(tr("Remove all timestamps"), this);
    m_rewind->setToolTip(tr("Move the current line’s timestamp earlier by 100 ms"));
    m_forward->setToolTip(tr("Move the current line’s timestamp later by 100 ms"));

    auto* playbackLayout = new QGridLayout();

    int row{0};
    playbackLayout->addWidget(m_playPause, row, 0);
    playbackLayout->addWidget(m_seek, row, 1);
    playbackLayout->addWidget(m_reset, row, 3);
    playbackLayout->setColumnStretch(2, 1);

    auto* precisionLayout = new QGridLayout();
    precisionLayout->addWidget(new QLabel(tr("Timestamp precision") + u":"_s, this), 0, 0);
    precisionLayout->addWidget(m_precision, 0, 1);

    auto* timingGroup     = new QGroupBox(this);
    m_compactTimingLayout = new QGridLayout(timingGroup);

    row = 0;
    m_compactTimingLayout->addWidget(m_insert, row, 0);
    m_compactTimingLayout->addWidget(m_insertNext, row, 1);
    m_compactTimingLayout->addLayout(m_adjustmentLayout, row++, 2);
    m_compactTimingLayout->addWidget(m_remove, row, 0);
    m_compactTimingLayout->addWidget(m_removeAll, row, 1);
    m_compactTimingLayout->addLayout(precisionLayout, row, 2);
    m_compactTimingLayout->setColumnStretch(0, 1);
    m_compactTimingLayout->setColumnStretch(1, 1);

    auto* layout = new QGridLayout(this);

    row = 0;
    layout->addLayout(playbackLayout, row++, 0);
    layout->setRowStretch(row, 1);
    layout->addWidget(m_lyricsText, row++, 0);
    layout->addWidget(timingGroup, row, 0);
}

void LyricsEditor::setupStandaloneUi()
{
    m_splitter = new QSplitter(Qt::Horizontal, this);
    m_splitter->setChildrenCollapsible(false);
    m_lyricsText->setMinimumWidth(m_lyricsText->fontMetrics().averageCharWidth() * 32);
    m_splitter->addWidget(m_lyricsText);

    auto* timingGroup  = new QGroupBox(tr("Line timing"), this);
    auto* timingLayout = new QGridLayout(timingGroup);

    int row{0};
    timingLayout->addWidget(m_insert, row++, 0, 1, 2);
    timingLayout->addWidget(m_insertNext, row++, 0, 1, 2);
    timingLayout->addLayout(m_adjustmentLayout, row++, 0, 1, 2);

    m_step = new QSpinBox(timingGroup);
    m_step->setRange(1, 60000);
    m_step->setSingleStep(10);
    m_step->setSuffix(tr(" ms"));
    m_step->setValue(100);
    m_step->setKeyboardTracking(false);

    timingLayout->addWidget(new QLabel(tr("Timestamp precision") + u":"_s, timingGroup), row, 0);
    timingLayout->addWidget(m_precision, row++, 1);
    timingLayout->addWidget(new QLabel(tr("Adjustment step") + u":"_s, timingGroup), row, 0);
    timingLayout->addWidget(m_step, row++, 1);
    timingLayout->addWidget(m_seek, row++, 0, 1, 2);
    timingLayout->addWidget(m_remove, row, 0, 1, 2);

    m_offset = new QSpinBox(this);
    m_offset->setRange(std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
    m_offset->setSingleStep(100);
    m_offset->setSuffix(tr(" ms"));
    m_offset->setKeyboardTracking(false);

    auto* offsetGroup  = new QGroupBox(tr("Global offset"), this);
    auto* offsetLayout = new QGridLayout(offsetGroup);

    row = 0;
    offsetLayout->addWidget(new QLabel(tr("Offset") + u":"_s, offsetGroup), row, 0);
    offsetLayout->addWidget(m_offset, row++, 1);
    offsetLayout->addWidget(new HintLabel(tr("+ shifts lyrics earlier\n− shifts lyrics later"), offsetGroup), row, 0, 1,
                            3);

    m_removeAll = new QPushButton(tr("Remove all timestamps"), this);

    auto* actionsGroup  = new QGroupBox(tr("Actions"), this);
    auto* actionsLayout = new QGridLayout(actionsGroup);
    actionsLayout->addWidget(m_removeAll, 0, 0);

    auto* tools       = new QWidget(m_splitter);
    auto* toolsLayout = new QGridLayout(tools);
    toolsLayout->setContentsMargins({});

    m_saveNotice = new HintLabel(tools);
    m_saveNotice->setTextFormat(Qt::PlainText);
    m_saveNotice->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_saveNotice->hide();

    row = 0;
    toolsLayout->addWidget(timingGroup, row++, 0);
    toolsLayout->addWidget(offsetGroup, row++, 0);
    toolsLayout->addWidget(actionsGroup, row++, 0);
    toolsLayout->addWidget(m_saveNotice, row++, 0);
    toolsLayout->setRowStretch(row, 1);

    m_splitter->addWidget(tools);
    m_splitter->setStretchFactor(0, 1);
    m_splitter->setStretchFactor(1, 0);
    m_splitter->setSizes({m_lyricsText->minimumWidth(), tools->minimumSizeHint().width()});

    m_positionLabel  = new QLabel(this);
    m_durationLabel  = new QLabel(this);
    m_positionSlider = new Slider(Qt::Horizontal, this);

    auto* layout = new QGridLayout(this);
    layout->setContentsMargins({});

    row = 0;
    layout->addWidget(m_playPause, row, 0);
    layout->addWidget(m_positionLabel, row, 1);
    layout->addWidget(m_positionSlider, row, 2);
    layout->addWidget(m_durationLabel, row++, 3);
    layout->addWidget(m_splitter, row, 0, 1, 4);
    layout->setColumnStretch(2, 1);
    layout->setRowStretch(row, 1);
}

void LyricsEditor::setupConnections()
{
    m_lyricsText->viewport()->installEventFilter(this);

    QObject::connect(m_lyricsText->document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged,
                     this, &LyricsEditor::followPlaybackLine, Qt::QueuedConnection);
    QObject::connect(m_lyricsText, &QTextEdit::textChanged, this, &LyricsEditor::updateOffsetControl);
    QObject::connect(m_lyricsText, &QTextEdit::textChanged, this, &LyricsEditor::rebuildTimedLines);
    QObject::connect(m_lyricsText, &QTextEdit::textChanged, this, &LyricsEditor::updateButtons);
    QObject::connect(m_lyricsText, &QTextEdit::textChanged, this, &LyricsEditor::textEdited);
    QObject::connect(m_lyricsText, &QTextEdit::cursorPositionChanged, this, &LyricsEditor::highlightCurrentLine);
    QObject::connect(m_lyricsText, &QTextEdit::cursorPositionChanged, this, &LyricsEditor::updateButtons);
    QObject::connect(m_playPause, &QPushButton::clicked, m_playerController, &PlayerController::playPause);
    QObject::connect(m_seek, &QPushButton::clicked, this, &LyricsEditor::seek);
    QObject::connect(m_insert, &QPushButton::clicked, this, &LyricsEditor::insertOrUpdateTimestamp);
    QObject::connect(m_insertNext, &QPushButton::clicked, this, &LyricsEditor::insertOrUpdateTimestampAndGotoNextLine);
    QObject::connect(m_rewind, &QPushButton::clicked, this, &LyricsEditor::adjustTimestamp);
    QObject::connect(m_forward, &QPushButton::clicked, this, &LyricsEditor::adjustTimestamp);
    QObject::connect(m_remove, &QPushButton::clicked, this, &LyricsEditor::removeTimestamp);
    QObject::connect(m_removeAll, &QPushButton::clicked, this, &LyricsEditor::removeAllTimestamps);

    m_settings->subscribe(Settings::EditorEditingColour, this, &LyricsEditor::updateHighlightColours);
    m_settings->subscribe(Settings::EditorPlaybackColour, this, &LyricsEditor::updateHighlightColours);
    m_settings->subscribe(Settings::EditorFollowPlayback, this, &LyricsEditor::followPlaybackLine);

    if(m_reset) {
        QObject::connect(m_reset, &QPushButton::clicked, this, &LyricsEditor::reset);
    }

    QObject::connect(m_precision, &QComboBox::currentIndexChanged, this, [this] {
        auto options = static_cast<LyricsSaver::SaveOptions>(m_settings->fileValue(Settings::SaveOptions, 0).toInt());
        options.setFlag(LyricsSaver::MillisecondPrecision, m_precision->currentData().toInt() == 1);
        m_settings->fileSet(Settings::SaveOptions, static_cast<int>(options));
        updateTimestampPrecision();
    });

    if(m_offset) {
        QObject::connect(m_offset, &QSpinBox::valueChanged, this, &LyricsEditor::setOffset);
        QObject::connect(m_step, &QSpinBox::valueChanged, this, &LyricsEditor::updateTimestampPrecision);
        QObject::connect(m_positionSlider, &QSlider::valueChanged, this, [this](int value) {
            if(m_positionSlider->isEnabled() && !m_positionSlider->isSliderDown()) {
                m_playerController->seek(static_cast<uint64_t>(value));
            }
        });
        QObject::connect(m_positionSlider, &QSlider::sliderReleased, this, [this] {
            if(m_positionSlider->isEnabled()) {
                m_playerController->seek(static_cast<uint64_t>(m_positionSlider->value()));
            }
        });
        QObject::connect(m_positionSlider, &QSlider::sliderMoved, this, [this](int value) {
            m_positionLabel->setText(formatTimestamp(value, m_precision->currentData().toInt() == 1));
        });
    }

    QObject::connect(m_playerController, &PlayerController::positionChanged, this, &LyricsEditor::updateButtons);
    QObject::connect(m_playerController, &PlayerController::positionMoved, this, &LyricsEditor::updateButtons);
    QObject::connect(m_playerController, &PlayerController::playStateChanged, this, &LyricsEditor::updateButtons);
    QObject::connect(m_playerController, &PlayerController::currentTrackChanged, this, &LyricsEditor::updateButtons);
    QObject::connect(m_playerController, &PlayerController::currentTrackUpdated, this, &LyricsEditor::updateButtons);
    QObject::connect(m_playerController, &PlayerController::currentTrackSeekableChanged, this,
                     &LyricsEditor::updateButtons);

    updateTimestampPrecision();
}

void LyricsEditor::updateTimestampPrecision()
{
    const int precision = m_precision->currentData().toInt();
    if(m_step) {
        const QSignalBlocker blocker{m_step};
        m_step->setMinimum(precision);
        m_step->setSingleStep(precision);
        m_step->setValue((m_step->value() / precision) * precision);
        m_offset->setSingleStep(m_step->value());
    }
    updatePlaybackLabelWidths();
    updateButtons();
}

void LyricsEditor::updateTimingButtonWidths()
{
    if(!m_adjustmentLayout) {
        return;
    }

    const int width = std::max(m_rewind->sizeHint().width(), m_forward->sizeHint().width());
    m_adjustmentLayout->setColumnMinimumWidth(0, width);
    m_adjustmentLayout->setColumnMinimumWidth(1, width);

    if(m_compactTimingLayout) {
        const int actionWidth = std::max({m_insert->sizeHint().width(), m_insertNext->sizeHint().width(),
                                          m_remove->sizeHint().width(), m_removeAll->sizeHint().width()});
        m_compactTimingLayout->setColumnMinimumWidth(0, actionWidth);
        m_compactTimingLayout->setColumnMinimumWidth(1, actionWidth);
    }
}

void LyricsEditor::updatePlaybackLabelWidths()
{
    if(!m_positionLabel) {
        return;
    }

    for(auto* label : {m_positionLabel, m_durationLabel}) {
        const QFontMetrics fm{label->fontMetrics()};
        QChar widestDigit{u'0'};
        for(auto digit{u'1'}; digit <= u'9'; ++digit) {
            if(fm.horizontalAdvance(QChar{digit}) > fm.horizontalAdvance(widestDigit)) {
                widestDigit = QChar{digit};
            }
        }

        QString widthText = formatTimestamp(m_track.duration(), m_precision->currentData().toInt() == 1);
        for(QChar& ch : widthText) {
            if(ch.isDigit()) {
                ch = widestDigit;
            }
        }

        const auto margins = label->contentsMargins();
        label->setFixedWidth(fm.horizontalAdvance(widthText) + margins.left() + margins.right() + (2 * label->margin())
                             + 2);
    }
}

void LyricsEditor::seek()
{
    QTextCursor cursor = m_lyricsText->textCursor();
    cursor.select(QTextCursor::BlockUnderCursor);
    const QString currentLine = cursor.selectedText();

    static const QRegularExpression regex{QLatin1String{TimestampRegex}};
    const QRegularExpressionMatch match = regex.match(currentLine);
    if(match.hasMatch()) {
        const auto rawTimestamp = static_cast<int64_t>(timestampToMs(match.captured(0)));
        const auto pos          = static_cast<uint64_t>(std::max<int64_t>(0, rawTimestamp - currentOffset()));
        m_playerController->seek(pos);
    }
}

void LyricsEditor::updateButtons()
{
    const bool currentTrack = m_track.isValid() && m_track.sameIdentityAs(m_playerController->currentTrack());
    setControlsEnabled(currentTrack);

    const auto position    = currentTrack ? m_playerController->currentPosition() : 0;
    const bool msPrecision = m_precision->currentData().toInt() == 1;
    const auto time        = u" [%1]"_s.arg(formatTimestamp(position, msPrecision));

    switch(m_playerController->playState()) {
        case Player::PlayState::Playing:
            m_playPause->setText(tr("Pause"));
            break;
        case Player::PlayState::Paused:
        case Player::PlayState::Stopped:
            m_playPause->setText(tr("Play"));
            break;
    }

    if(m_positionSlider) {
        const QSignalBlocker blocker{m_positionSlider};
        m_positionSlider->setRange(
            0, static_cast<int>(std::min<uint64_t>(m_track.duration(), std::numeric_limits<int>::max())));
        m_positionSlider->setSingleStep(1000);
        m_positionSlider->setPageStep(5000);
        if(!m_positionSlider->isSliderDown()) {
            m_positionSlider->setValue(static_cast<int>(std::min<uint64_t>(position, m_positionSlider->maximum())));
            m_positionLabel->setText(formatTimestamp(position, msPrecision));
        }
        m_durationLabel->setText(formatTimestamp(m_track.duration(), msPrecision));
    }
    else {
        m_playPause->setText(m_playPause->text() + time);
    }

    const QString text = m_lyricsText->toPlainText();

    static const QRegularExpression regex{QLatin1String{TimestampRegex}};
    const bool hasTimestamp = regex.match(text).hasMatch();

    m_removeAll->setEnabled(hasTimestamp);
    if(m_reset) {
        m_reset->setEnabled(text != m_lyrics.data);
    }
    updatePlaybackLine();
}

void LyricsEditor::rebuildTimedLines()
{
    m_timedLines.clear();

    const QString offset = u"[offset:%1]\n"_s.arg(currentOffset());

    for(QTextBlock block = m_lyricsText->document()->begin(); block.isValid(); block = block.next()) {
        if(const Lyrics lyrics = parse(offset + block.text()); lyrics.isSynced()) {
            for(const auto& line : lyrics.lines) {
                m_timedLines.emplace_back(line.timestamp, block.blockNumber());
            }
        }
    }
    std::ranges::stable_sort(m_timedLines, {}, &TimedLine::timestamp);

    m_playbackRange = {};
    updatePlaybackLine();
    highlightCurrentLine();
}

void LyricsEditor::updatePlaybackLine()
{
    std::pair<size_t, size_t> range{};

    if(m_track.isValid() && m_track.sameIdentityAs(m_playerController->currentTrack())
       && m_playerController->playState() != Player::PlayState::Stopped) {
        const auto next = std::ranges::upper_bound(m_timedLines.cbegin(), m_timedLines.cend(),
                                                   m_playerController->currentPosition(), {}, &TimedLine::timestamp);
        if(next != m_timedLines.cbegin()) {
            const auto timestamp = std::prev(next)->timestamp;
            const auto first
                = std::ranges::lower_bound(m_timedLines.cbegin(), next, timestamp, {}, &TimedLine::timestamp);
            range = {static_cast<size_t>(std::distance(m_timedLines.cbegin(), first)),
                     static_cast<size_t>(std::distance(m_timedLines.cbegin(), next))};
        }
    }
    if(range != m_playbackRange) {
        m_playbackRange = std::move(range);
        highlightCurrentLine();
        followPlaybackLine();
    }
}

void LyricsEditor::followPlaybackLine()
{
    if(!m_settings->value(Settings::EditorFollowPlayback).toBool() || !m_lyricsText->isVisible()
       || m_playbackRange.first == m_playbackRange.second) {
        return;
    }

    const QTextBlock block
        = m_lyricsText->document()->findBlockByNumber(m_timedLines[m_playbackRange.first].blockNumber);
    if(!block.isValid()) {
        return;
    }

    const QRect rect = m_lyricsText->cursorRect(QTextCursor{block});
    const int height = m_lyricsText->viewport()->height();
    const int margin = std::min(m_lyricsText->fontMetrics().lineSpacing(), height / 4);
    auto* scrollBar  = m_lyricsText->verticalScrollBar();

    if(rect.top() < 0) {
        scrollBar->setValue(scrollBar->value() + rect.top() - margin);
    }
    else if(rect.bottom() >= height) {
        scrollBar->setValue(scrollBar->value() + rect.bottom() - height + 1 + margin);
    }
}

void LyricsEditor::updateHighlightColours()
{
    if(!m_lyricsText) {
        return;
    }

    m_currentLineColour = m_settings->value(Settings::EditorEditingColour).value<QColor>();
    if(!m_currentLineColour.isValid()) {
        m_currentLineColour = Defaults::editorEditingColour(palette());
    }

    m_playbackLineColour = m_settings->value(Settings::EditorPlaybackColour).value<QColor>();
    if(!m_playbackLineColour.isValid()) {
        m_playbackLineColour = Defaults::editorPlaybackColour(palette());
    }

    highlightCurrentLine();
}

void LyricsEditor::highlightCurrentLine()
{
    const QColor editingColour{m_currentLineColour};
    const QColor playbackColour{m_playbackLineColour};

    const QTextCursor editingCursor = m_lyricsText->textCursor();

    QList<QTextEdit::ExtraSelection> selections;
    bool editingLinePlaying{false};
    for(size_t i{m_playbackRange.first}; i < m_playbackRange.second; ++i) {
        const QTextBlock block = m_lyricsText->document()->findBlockByNumber(m_timedLines[i].blockNumber);
        const bool editingLine = block == editingCursor.block();
        editingLinePlaying |= editingLine;

        QTextEdit::ExtraSelection playback;
        playback.cursor = QTextCursor{block};
        playback.format.setBackground(editingLine ? editingColour : playbackColour);
        playback.format.setProperty(QTextFormat::FullWidthSelection, true);
        selections.push_back(playback);
    }

    if(editingLinePlaying) {
        m_lyricsText->setExtraSelections(selections);
        return;
    }

    QTextEdit::ExtraSelection selection;
    selection.format.setBackground(editingColour);
    selection.format.setProperty(QTextFormat::FullWidthSelection, true);
    selection.cursor = editingCursor;
    selection.cursor.clearSelection();

    selections.push_back(selection);
    m_lyricsText->setExtraSelections(selections);
}

void LyricsEditor::insertOrUpdateTimestamp()
{
    QTextCursor cursor = m_lyricsText->textCursor();
    cursor.movePosition(QTextCursor::StartOfBlock);
    cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
    QString currentLine = cursor.selectedText();

    const auto position        = static_cast<int64_t>(m_playerController->currentPosition()) + currentOffset();
    const QString newTimestamp = editorTimestamp(position, m_precision->currentData().toInt() == 1);

    static const QRegularExpression regex{QLatin1String{TimestampRegex}};
    if(regex.match(currentLine).hasMatch()) {
        currentLine.replace(regex, newTimestamp);
    }
    else {
        currentLine = newTimestamp + currentLine;
    }

    cursor.insertText(currentLine);
}

void LyricsEditor::insertOrUpdateTimestampAndGotoNextLine()
{
    LyricsEditor::insertOrUpdateTimestamp();

    QTextCursor cursor = m_lyricsText->textCursor();
    cursor.movePosition(QTextCursor::NextBlock);
    cursor.movePosition(QTextCursor::StartOfBlock);
    m_lyricsText->setTextCursor(cursor);
    m_lyricsText->setFocus();
}

void LyricsEditor::adjustTimestamp()
{
    QTextCursor cursor = m_lyricsText->textCursor();
    cursor.select(QTextCursor::BlockUnderCursor);
    QString currentLine = cursor.selectedText();

    static const QRegularExpression regex{QLatin1String{TimestampRegex}};
    const QRegularExpressionMatch match = regex.match(currentLine);

    if(match.hasMatch()) {
        const int step         = m_step ? m_step->value() : 100;
        const auto adjustment  = sender() == m_rewind ? -step : step;
        const auto timestamp   = static_cast<int64_t>(timestampToMs(match.captured(0)));
        const auto rawPosition = std::max<int64_t>(0, timestamp + adjustment);

        const QString newTimeStamp = editorTimestamp(rawPosition, m_precision->currentData().toInt() == 1);
        currentLine.replace(regex, newTimeStamp);
        cursor.insertText(currentLine);

        if(m_track.isValid() && m_track.sameIdentityAs(m_playerController->currentTrack())
           && m_playerController->currentTrackSeekable()
           && m_playerController->playState() != Player::PlayState::Stopped) {
            const auto position     = static_cast<uint64_t>(std::max<int64_t>(0, rawPosition - currentOffset()));
            const uint64_t duration = m_track.duration();
            // Avoid advancing to another track while correcting its final line
            if(duration > 0 && position >= duration - std::min<uint64_t>(duration, 1000)) {
                m_playerController->pause();
            }
            else {
                m_playerController->seek(position);
            }
        }
    }
}

void LyricsEditor::removeTimestamp()
{
    QTextCursor cursor = m_lyricsText->textCursor();
    cursor.select(QTextCursor::BlockUnderCursor);
    QString currentLine = cursor.selectedText();

    static const QRegularExpression regex{QLatin1String{TimestampRegex}};
    currentLine.remove(regex);

    cursor.insertText(currentLine);
}

void LyricsEditor::removeAllTimestamps()
{
    static const QRegularExpression regex{QLatin1String{TimestampRegex}};
    auto matches = regex.globalMatch(m_lyricsText->toPlainText());

    std::vector<QRegularExpressionMatch> timestamps;
    while(matches.hasNext()) {
        timestamps.push_back(matches.next());
    }

    QTextCursor cursor{m_lyricsText->document()};
    cursor.beginEditBlock();
    for(const auto& match : timestamps | std::views::reverse) {
        cursor.setPosition(static_cast<int>(match.capturedStart()));
        cursor.setPosition(static_cast<int>(match.capturedEnd()), QTextCursor::KeepAnchor);
        cursor.removeSelectedText();
    }
    cursor.endEditBlock();
}

void LyricsEditor::updateOffsetControl()
{
    if(m_offset) {
        const QSignalBlocker blocker{m_offset};
        m_offset->setValue(
            static_cast<int>(std::clamp<int64_t>(currentOffset(), m_offset->minimum(), m_offset->maximum())));
    }
}

void LyricsEditor::setOffset(int offset)
{
    const QString text = m_lyricsText->toPlainText();

    static const QRegularExpression regex{QLatin1String{OffsetRegex}};
    auto matches = regex.globalMatch(text);

    std::vector<QRegularExpressionMatch> tags;
    while(matches.hasNext()) {
        tags.push_back(matches.next());
    }

    QTextCursor cursor{m_lyricsText->document()};
    cursor.beginEditBlock();
    for(const auto& match : tags | std::views::reverse) {
        const int start = static_cast<int>(match.capturedStart());
        int end         = static_cast<int>(match.capturedEnd());
        if((start == 0 || text.at(start - 1) == u'\n') && end < text.size() && text.at(end) == u'\n') {
            ++end;
        }
        cursor.setPosition(start);
        cursor.setPosition(end, QTextCursor::KeepAnchor);
        cursor.removeSelectedText();
    }
    cursor.movePosition(QTextCursor::Start);
    cursor.insertText(u"[offset:%1]\n"_s.arg(offset));
    cursor.endEditBlock();
}
} // namespace Fooyin::Lyrics
