/*
 * Fooyin
 * Copyright © 2025, Luke Taylor <luket@pm.me>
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

#include "lyricsmodel.h"

#include <QSize>

#include <algorithm>
#include <utility>

constexpr uint64_t ProgressUpdateIntervalMs = 33;

namespace Fooyin::Lyrics {
LyricsModel::LyricsModel(GuiStyleProvider* styleProvider, QObject* parent)
    : QAbstractListModel{parent}
    , m_topViewportPadding{0}
    , m_bottomViewportPadding{0}
    , m_alignment{Qt::AlignCenter}
    , m_lineSpacing{5}
    , m_currentTime{0}
    , m_lastProgressUpdateTime{0}
    , m_currentLine{-1}
    , m_currentLineEnd{-1}
    , m_currentWord{-1}
    , m_styleProvider{styleProvider}
    , m_baseFont{Lyrics::defaultFont(*m_styleProvider)}
    , m_lineFont{m_baseFont}
    , m_wordLineFont{m_lineFont}
    , m_wordFont{m_wordLineFont}
    , m_progressMode{ProgressMode::Off}
{ }

void LyricsModel::setLyrics(const Lyrics& lyrics)
{
    beginResetModel();

    m_lyrics                 = lyrics;
    m_currentLine            = -1;
    m_currentLineEnd         = -1;
    m_currentWord            = -1;
    m_currentTime            = 0;
    m_lastProgressUpdateTime = 0;

    endResetModel();
}

void LyricsModel::setTrackDuration(uint64_t duration)
{
    if(!m_lyrics.isSynced() || m_lyrics.lines.empty()) {
        return;
    }

    const uint64_t lastTimestamp = m_lyrics.lines.back().timestamp;
    if(duration <= lastTimestamp) {
        return;
    }

    const auto firstLastLine = std::ranges::lower_bound(m_lyrics.lines, lastTimestamp, {}, &ParsedLine::timestamp);
    const int firstIndex     = static_cast<int>(std::distance(m_lyrics.lines.begin(), firstLastLine));

    for(auto line = firstLastLine; line != m_lyrics.lines.end(); ++line) {
        line->duration = duration - line->timestamp;

        if(m_lyrics.type == Lyrics::Type::SyncedWords && !line->words.empty()) {
            auto& lastWord = line->words.back();
            if(duration > lastWord.timestamp) {
                lastWord.duration = duration - lastWord.timestamp;
            }
        }
    }

    Q_EMIT dataChanged(index(firstIndex + 1, 0), index(static_cast<int>(m_lyrics.lines.size()), 0),
                       {WordFormatsRole, LineColourRole, DurationRole, WordsRole, CurrentTimeRole});
}

Lyrics LyricsModel::lyrics() const
{
    return m_lyrics;
}

void LyricsModel::setMargins(const QMargins& margins)
{
    if(m_margins == margins) {
        return;
    }

    m_margins = margins;

    // Update padding rows
    if(rowCount({}) > 0) {
        Q_EMIT dataChanged(index(0, 0), index(0, 0));
        Q_EMIT dataChanged(index(rowCount({}) - 1, 0), index(rowCount({}) - 1, 0));
    }
}

void LyricsModel::setViewportPadding(int topPadding, int bottomPadding)
{
    topPadding    = std::max(topPadding, 0);
    bottomPadding = std::max(bottomPadding, 0);
    if(m_topViewportPadding == topPadding && m_bottomViewportPadding == bottomPadding) {
        return;
    }

    m_topViewportPadding    = topPadding;
    m_bottomViewportPadding = bottomPadding;

    if(rowCount({}) > 0) {
        Q_EMIT dataChanged(index(0, 0), index(0, 0));
        Q_EMIT dataChanged(index(rowCount({}) - 1, 0), index(rowCount({}) - 1, 0));
    }
}

void LyricsModel::setAlignment(Qt::Alignment alignment)
{
    m_alignment = alignment;
}

void LyricsModel::setLineSpacing(int spacing)
{
    m_lineSpacing = spacing;
}

void LyricsModel::setColours(const Colours& colours)
{
    m_colours = colours;

    if(!m_lyrics.lines.empty()) {
        Q_EMIT dataChanged(index(1, 0), index(static_cast<int>(m_lyrics.lines.size()), 0),
                           {LineColourRole, ProgressColourRole});
    }
}

const Colours& LyricsModel::colours() const
{
    return m_colours;
}

const BrushSource& LyricsModel::backgroundBrush() const
{
    return m_colours.backgroundBrush();
}

void LyricsModel::setFonts(const QString& baseFont, const QString& lineFont, const QString& wordLineFont,
                           const QString& wordFont)
{
    const auto previousBaseFont     = m_baseFont;
    const auto previousLineFont     = m_lineFont;
    const auto previousWordLineFont = m_wordLineFont;
    const auto previousWordFont     = m_wordFont;

    if(baseFont.isEmpty() || !m_baseFont.fromString(baseFont)) {
        m_baseFont = Lyrics::defaultFont(*m_styleProvider);
    }

    if(lineFont.isEmpty() || !m_lineFont.fromString(lineFont)) {
        m_lineFont = m_baseFont;
    }

    if(wordLineFont.isEmpty() || !m_wordLineFont.fromString(wordLineFont)) {
        m_wordLineFont = m_lineFont;
    }

    if(wordFont.isEmpty() || !m_wordFont.fromString(wordFont)) {
        m_wordFont = m_wordLineFont;
    }

    if(previousBaseFont == m_baseFont && previousLineFont == m_lineFont && previousWordLineFont == m_wordLineFont
       && previousWordFont == m_wordFont) {
        return;
    }

    beginResetModel();
    endResetModel();
}

void LyricsModel::setProgressMode(ProgressMode mode)
{
    if(std::exchange(m_progressMode, mode) == mode) {
        return;
    }

    if(m_currentLine >= 0) {
        Q_EMIT dataChanged(index(m_currentLine + 1, 0), index(m_currentLineEnd + 1, 0),
                           {WordFormatsRole, CurrentTimeRole, LineColourRole, ProgressColourRole});
    }
}

void LyricsModel::setCurrentTime(uint64_t time)
{
    m_currentTime = time;

    const int prevLine    = m_currentLine;
    const int prevLineEnd = m_currentLineEnd;

    updateCurrentLine();

    if(!shouldFillProgress() || m_currentLine < 0 || prevLine != m_currentLine || prevLineEnd != m_currentLineEnd) {
        m_lastProgressUpdateTime = time;
        return;
    }

    const uint64_t timeDiff
        = time > m_lastProgressUpdateTime ? time - m_lastProgressUpdateTime : m_lastProgressUpdateTime - time;
    if(timeDiff < ProgressUpdateIntervalMs) {
        return;
    }

    m_lastProgressUpdateTime = time;
    Q_EMIT dataChanged(index(m_currentLine + 1, 0), index(m_currentLineEnd + 1, 0), {CurrentTimeRole});
}

uint64_t LyricsModel::currentTime() const
{
    return m_currentTime;
}

int LyricsModel::currentLineIndex() const
{
    if(m_currentLine >= 0) {
        return m_currentLine + 1;
    }

    return -1;
}

int LyricsModel::currentLineLastIndex() const
{
    if(m_currentLineEnd >= 0) {
        return m_currentLineEnd + 1;
    }

    return -1;
}

int LyricsModel::rowCount(const QModelIndex& parent) const
{
    if(parent.isValid()) {
        return 0;
    }

    if(m_lyrics.lines.empty()) {
        return 0;
    }

    // Add padding rows
    return static_cast<int>(m_lyrics.lines.size()) + 2;
}

QVariant LyricsModel::data(const QModelIndex& index, int role) const
{
    if(!index.isValid() || index.row() < 0 || index.row() >= rowCount({})) {
        return {};
    }

    const int row              = index.row();
    const bool isTopPadding    = (row == 0);
    const bool isBottomPadding = (row == rowCount({}) - 1);
    const bool isPadding       = isTopPadding || isBottomPadding;

    if(role == IsPaddingRole) {
        return isPadding;
    }
    if(isPadding) {
        if(role == Qt::SizeHintRole) {
            if(isTopPadding) {
                return QSize(0, m_margins.top() + m_topViewportPadding);
            }
            return QSize(0, m_margins.bottom() + m_bottomViewportPadding);
        }
        return {};
    }

    const int lineIndex = row - 1; // Account for top padding row
    if(lineIndex < 0 || std::cmp_greater_equal(lineIndex, m_lyrics.lines.size())) {
        return {};
    }

    const auto& line = m_lyrics.lines.at(lineIndex);

    switch(role) {
        case Qt::DisplayRole:
            return line.joinedWords();
        case Qt::FontRole:
            return Lyrics::defaultFont(*m_styleProvider);
        case Qt::TextAlignmentRole:
            return QVariant::fromValue(m_alignment);
        case WordFormatsRole:
            return QVariant::fromValue(formatsForLine(line));
        case TimestampRole:
            return QVariant::fromValue(line.timestamp);
        case DurationRole:
            return QVariant::fromValue(line.duration);
        case WordsRole:
            return QVariant::fromValue(line.words);
        case MarginsRole:
            return QVariant::fromValue(m_margins);
        case LineSpacingRole:
            return QVariant::fromValue(m_lineSpacing);
        case CurrentTimeRole:
            return QVariant::fromValue(m_currentTime);
        case LyricsTypeRole:
            return QVariant::fromValue(static_cast<int>(m_lyrics.type));
        case LineColourRole:
            if(m_lyrics.type == Lyrics::Type::Unsynced) {
                return QVariant::fromValue(Colours::Type::LineUnsynced);
            }
            if(isLineHighlighted(line)) {
                if(m_lyrics.type == Lyrics::Type::SyncedWords) {
                    return QVariant::fromValue(Colours::Type::WordLineSynced);
                }
                if(!shouldFillLineProgress() || !line.duration) {
                    return QVariant::fromValue(Colours::Type::LineSynced);
                }
                return QVariant::fromValue(Colours::Type::LineUnplayed);
            }
            return QVariant::fromValue(line.timestamp < m_currentTime ? Colours::Type::LinePlayed
                                                                      : Colours::Type::LineUnplayed);
        case ProgressColourRole:
            if(!shouldFillProgress() || !isLineHighlighted(line)) {
                return {};
            }
            return QVariant::fromValue(m_lyrics.type == Lyrics::Type::SyncedWords ? Colours::Type::WordSynced
                                                                                  : Colours::Type::LineSynced);
        default:
            return {};
    }
}

void LyricsModel::updateCurrentLine()
{
    const bool isSynced = m_lyrics.type == Lyrics::Type::Synced || m_lyrics.type == Lyrics::Type::SyncedWords;

    if(!isSynced) {
        return;
    }

    int newLine{-1};
    int newLineEnd{-1};
    int newWord{-1};

    const auto [first, last] = m_lyrics.lineRange(m_currentTime);
    if(first != last) {
        newLine         = static_cast<int>(first);
        newLineEnd      = static_cast<int>(last - 1);
        const auto line = m_lyrics.lines.cbegin() + newLine;

        if(m_lyrics.type == Lyrics::Type::SyncedWords) {
            const auto word = wordForTimestamp(*line, m_currentTime);

            if(word != line->words.cend()) {
                newWord = static_cast<int>(std::distance(line->words.cbegin(), word));
            }
        }
    }

    const int prevLine    = std::exchange(m_currentLine, newLine);
    const int prevLineEnd = std::exchange(m_currentLineEnd, newLineEnd);
    const int prevWord    = std::exchange(m_currentWord, newWord);

    if(prevLine != m_currentLine || prevLineEnd != m_currentLineEnd || prevWord != m_currentWord) {
        int changedStart{-1};
        int changedEnd{-1};

        if(prevLine >= 0) {
            changedStart = prevLine;
            changedEnd   = prevLineEnd;
        }

        if(m_currentLine >= 0) {
            changedStart = changedStart < 0 ? m_currentLine : std::min(changedStart, m_currentLine);
            changedEnd   = std::max(changedEnd, m_currentLineEnd);
        }

        if(changedStart >= 0 && std::cmp_less(changedEnd, m_lyrics.lines.size())) {
            Q_EMIT dataChanged(index(changedStart + 1, 0), index(changedEnd + 1, 0),
                               {WordFormatsRole, LineColourRole, ProgressColourRole});
        }
    }
}

bool LyricsModel::isLineHighlighted(const ParsedLine& line) const
{
    return m_currentLine >= 0 && std::cmp_less(m_currentLine, m_lyrics.lines.size())
        && line.timestamp == m_lyrics.lines.at(m_currentLine).timestamp;
}

std::vector<LyricsModel::WordFormat> LyricsModel::formatsForLine(const ParsedLine& line) const
{
    const bool highlightLine = isLineHighlighted(line);
    const bool wordSynced    = highlightLine && m_lyrics.type == Lyrics::Type::SyncedWords;
    const bool fillWords     = shouldFillWordProgress();

    std::vector<WordFormat> formats;
    formats.reserve(line.words.size());
    for(const auto& word : line.words) {
        WordFormat format{.length = static_cast<int>(word.word.size()),
                          .font   = highlightLine ? m_lineFont : m_baseFont};
        if(wordSynced) {
            const bool current = word.isCurrent(m_currentTime);
            format.font        = current ? m_wordFont : m_wordLineFont;
            format.highlighted = fillWords ? !current && word.timestamp < m_currentTime : current;
        }
        formats.push_back(format);
    }

    return formats;
}

bool LyricsModel::shouldFillLineProgress() const
{
    return m_lyrics.type == Lyrics::Type::Synced
        && (m_progressMode == ProgressMode::SyncedLines || m_progressMode == ProgressMode::AllSynced);
}

bool LyricsModel::shouldFillWordProgress() const
{
    return m_lyrics.type == Lyrics::Type::SyncedWords
        && (m_progressMode == ProgressMode::SyncedWords || m_progressMode == ProgressMode::AllSynced);
}

bool LyricsModel::shouldFillProgress() const
{
    return shouldFillLineProgress() || shouldFillWordProgress();
}

std::vector<ParsedWord>::const_iterator LyricsModel::wordForTimestamp(const ParsedLine& line, uint64_t timestamp) const
{
    if(line.words.empty()) {
        return line.words.cend();
    }

    auto word = std::ranges::lower_bound(line.words, timestamp, {}, &Fooyin::Lyrics::ParsedWord::endTimestamp);
    if(word == line.words.cbegin() && word->timestamp > timestamp) {
        return line.words.cend();
    }

    if(word == line.words.cend() || word->timestamp > timestamp) {
        --word;
    }

    return word;
}
} // namespace Fooyin::Lyrics
