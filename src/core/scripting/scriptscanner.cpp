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

#include <core/scripting/scriptscanner.h>

using namespace Qt::StringLiterals;

namespace {
bool isLiteral(QChar ch)
{
    switch(ch.unicode()) {
        case u'%':
        case u'<':
        case u'>':
        case u'$':
        case u',':
        case u'"':
        case u'(':
        case u')':
        case u'[':
        case u']':
        case u'/':
        case u':':
        case u'=':
        case u'!':
        case u'*':
        case u'+':
        case u'-':
        case u'\\':
        case u'\0':
            return false;
        default:
            return true;
    }
}

bool isStartOfKeyword(QChar ch)
{
    switch(ch.unicode()) {
        case u'A':
        case u'B':
        case u'D':
        case u'E':
        case u'G':
        case u'H':
        case u'I':
        case u'L':
        case u'M':
        case u'N':
        case u'O':
        case u'P':
        case u'S':
        case u'W':
        case u'X':
        case u'Y':
            return true;
        default:
            return false;
    }
}

bool isWhitespace(QChar ch)
{
    switch(ch.unicode()) {
        case ' ':
        case '\n':
        case '\r':
        case '\t':
            return true;
        default:
            return false;
    }
}

bool isLayoutWhitespace(QChar ch)
{
    switch(ch.unicode()) {
        case '\n':
        case '\r':
        case '\t':
            return true;
        default:
            return false;
    }
}

bool isKeyword(QChar ch)
{
    return ch.isUpper() && (isLiteral(ch) || isStartOfKeyword(ch)) && !isWhitespace(ch);
}
} // namespace

namespace Fooyin {
ScriptScanner::ScriptScanner()
    : m_start{nullptr}
    , m_current{nullptr}
    , m_lastToken{nullptr}
    , m_currentTokenIndex{0}
    , m_whitespaceMode{WhitespaceMode::Preserve}
{ }

void ScriptScanner::setup(const QString& input)
{
    m_input   = input;
    m_start   = m_input.cbegin();
    m_current = m_start;

    m_tokens.clear();
    m_tokens.reserve(m_input.size());

    m_currentTokenIndex = 0;
    m_lastToken         = nullptr;

    bool insideQuote{false};
    bool escapeNext{false};

    while(!isAtEnd()) {
        if(!insideQuote && shouldSkipWhitespace(peek())) {
            advance();
            m_start = m_current;
            continue;
        }

        const Token token = scanNext(insideQuote);
        if(m_lastToken && m_lastToken->type == TokLiteral && token.type == TokLiteral
           && m_lastToken->value.cend() == token.value.cbegin()) {
            m_lastToken->value = QStringView{m_lastToken->value.data(), m_lastToken->value.size() + token.value.size()};
        }
        else {
            m_lastToken = &m_tokens.emplace_back(token);
        }

        if(escapeNext) {
            escapeNext = false;
        }
        else if(insideQuote && token.type == TokEscape) {
            escapeNext = true;
        }
        else if(token.type == TokQuote) {
            insideQuote = !insideQuote;
        }
    }
}

ScriptScanner::Token ScriptScanner::next()
{
    if(m_currentTokenIndex < 0 || std::cmp_greater_equal(m_currentTokenIndex, m_tokens.size())) {
        return makeToken(TokEos);
    }

    return m_tokens[m_currentTokenIndex++];
}

ScriptScanner::Token ScriptScanner::peekNext(int delta)
{
    const int next = m_currentTokenIndex + delta - 1;

    if(next < 0 || std::cmp_greater_equal(next, m_tokens.size())) {
        return makeToken(TokEos);
    }

    return m_tokens[next];
}

void ScriptScanner::setWhitespaceMode(WhitespaceMode mode)
{
    m_whitespaceMode = mode;
}

ScriptScanner::Token ScriptScanner::scanNext(bool insideQuote)
{
    m_start = m_current;

    const QChar c = advance();
    if(isStartOfKeyword(c)) {
        return keyword();
    }

    switch(c.unicode()) {
        case u'%':
            return makeToken(TokVar);
        case u'<':
            return makeToken(TokLeftAngle);
        case u'>':
            return makeToken(TokRightAngle);
        case u'$':
            return makeToken(TokFunc);
        case u',':
            return makeToken(TokComma);
        case u'"':
            return makeToken(TokQuote);
        case u'(':
            return makeToken(TokLeftParen);
        case u')':
            return makeToken(TokRightParen);
        case u'[':
            return makeToken(TokLeftSquare);
        case u']':
            return makeToken(TokRightSquare);
        case u'/': {
            const bool atLineStart = m_start == m_input.cbegin() || std::prev(m_start)->unicode() == u'\n'
                                  || std::prev(m_start)->unicode() == u'\r';
            if(!insideQuote && atLineStart && peek() == u'/') {
                return comment();
            }
            return makeToken(TokSlash);
        }
        case u':':
            return makeToken(TokContains);
        case u'=':
            return makeToken(TokEquals);
        case u'!':
            return makeToken(TokNot);
        case u'*':
            return makeToken(TokAll);
        case u'+':
            return makeToken(TokPlus);
        case u'-':
            return makeToken(TokMinus);
        case u'\\':
            return makeToken(TokEscape);
        default:
            break;
    }

    return literal();
}

ScriptScanner::Token ScriptScanner::makeToken(TokenType type) const
{
    Token token;
    token.type     = type;
    token.value    = QStringView{m_start, currentLength()};
    token.position = static_cast<int>(m_start - m_input.cbegin());
    return token;
}

ScriptScanner::Token ScriptScanner::comment()
{
    advance();
    while(!isAtEnd() && peek() != u'\n' && peek() != u'\r') {
        advance();
    }

    return makeToken(TokComment);
}

ScriptScanner::Token ScriptScanner::literal()
{
    while(isLiteral(peek()) && !isStartOfKeyword(peek())
          && !(m_whitespaceMode == WhitespaceMode::IgnoreLayout && isLayoutWhitespace(peek())) && !isAtEnd()) {
        advance();
    }

    return makeToken(TokLiteral);
}

ScriptScanner::Token ScriptScanner::keyword()
{
    while(isKeyword(peek()) && !isAtEnd()) {
        advance();
    }

    const auto isPlural = [this](int pos) {
        return currentLength() > pos && m_start[pos].unicode() == u'S';
    };

    switch(m_start->unicode()) {
        case u'A': {
            if(currentLength() > 1) {
                switch(m_start[1].unicode()) {
                    case u'F':
                        return checkKeyword(2, "TER"_L1, TokAfter);
                    case u'N':
                        if(currentLength() > 2) {
                            switch(m_start[2].unicode()) {
                                case u'D':
                                    return checkKeyword(3, ""_L1, TokAnd);
                                case u'Y':
                                    return checkKeyword(3, ""_L1, TokAny);
                                default:
                                    break;
                            }
                        }
                        break;
                    case u'L':
                        return checkKeyword(2, "L"_L1, TokAll);
                    case u'S':
                        return checkKeyword(2, "CENDING"_L1, TokAscending);
                    default:
                        break;
                }
            }
            break;
        }
        case u'B':
            if(currentLength() > 1) {
                switch(m_start[1].unicode()) {
                    case u'E':
                        if(currentLength() > 2) {
                            switch(m_start[2].unicode()) {
                                case u'F':
                                    return checkKeyword(3, "ORE"_L1, TokBefore);
                                case u'T':
                                    return checkKeyword(3, "WEEN"_L1, TokBetween);
                                default:
                                    break;
                            }
                        }
                        break;
                    default:
                        break;
                }
            }
            return checkKeyword(1, "Y"_L1, TokBy);
        case u'D':
            if(currentLength() > 1) {
                switch(m_start[1].unicode()) {
                    case u'A':
                        return checkKeyword(2, isPlural(3) ? "YS"_L1 : "Y"_L1, TokDay);
                    case u'E':
                        return checkKeyword(2, "SCENDING"_L1, TokDescending);
                    case u'U':
                        return checkKeyword(2, "RING"_L1, TokDuring);
                    default:
                        break;
                }
            }
            break;
        case u'E':
            if(currentLength() > 1) {
                switch(m_start[1].unicode()) {
                    case u'N':
                        return checkKeyword(2, "DS"_L1, TokEnds);
                    case u'Q':
                        return checkKeyword(2, "UAL"_L1, TokEquals);
                    default:
                        break;
                }
            }
            break;
        case u'G':
            return checkKeyword(1, "REATER"_L1, TokRightAngle);
        case u'H':
            if(currentLength() > 1) {
                switch(m_start[1].unicode()) {
                    case u'A':
                        return checkKeyword(2, "S"_L1, TokContains);
                    case u'O':
                        return checkKeyword(2, isPlural(4) ? "URS"_L1 : "UR"_L1, TokHour);
                    default:
                        break;
                }
            }
            break;
        case u'I':
            if(currentLength() > 1) {
                switch(m_start[1].unicode()) {
                    case u'N':
                        return checkKeyword(2, ""_L1, TokIn);
                    case u'S':
                        return checkKeyword(2, ""_L1, TokEquals);
                    default:
                        break;
                }
            }
            break;
        case u'L':
            if(currentLength() > 1) {
                switch(m_start[1].unicode()) {
                    case u'A':
                        return checkKeyword(2, "ST"_L1, TokLast);
                    case u'E':
                        return checkKeyword(2, "SS"_L1, TokLeftAngle);
                    case u'I':
                        return checkKeyword(2, "MIT"_L1, TokLimit);
                    default:
                        break;
                }
            }
            break;
        case u'M':
            if(currentLength() > 1) {
                switch(m_start[1].unicode()) {
                    case u'I':
                        if(currentLength() > 2) {
                            switch(m_start[2].unicode()) {
                                case u'N':
                                    return checkKeyword(3, isPlural(6) ? "UTES"_L1 : "UTE"_L1, TokMinute);
                                case u'S':
                                    return checkKeyword(3, "SING"_L1, TokMissing);
                                default:
                                    break;
                            }
                        }
                        break;
                    case u'O':
                        return checkKeyword(2, isPlural(5) ? "NTHS"_L1 : "NTH"_L1, TokMonth);
                    default:
                        break;
                }
            }
            break;
        case u'N':
            return checkKeyword(1, "OT"_L1, TokNot);
        case u'O':
            return checkKeyword(1, "R"_L1, TokOr);
        case u'P':
            return checkKeyword(1, "RESENT"_L1, TokPresent);
        case u'S':
            if(currentLength() > 1) {
                switch(m_start[1].unicode()) {
                    case u'E':
                        return checkKeyword(2, isPlural(6) ? "CONDS"_L1 : "COND"_L1, TokSecond);
                    case u'I':
                        return checkKeyword(2, "NCE"_L1, TokSince);
                    case u'O':
                        return checkKeyword(2, "RT"_L1, TokSort);
                    case u'T':
                        return checkKeyword(2, "ARTS"_L1, TokStarts);
                    default:
                        break;
                }
            }
            break;
        case u'W':
            if(currentLength() > 1) {
                switch(m_start[1].unicode()) {
                    case u'E':
                        return checkKeyword(2, isPlural(4) ? "EKS"_L1 : "EK"_L1, TokWeek);
                    case u'I':
                        return checkKeyword(2, "TH"_L1, TokWith);
                    case u'O':
                        return checkKeyword(2, "RD"_L1, TokWord);
                    default:
                        break;
                }
            }
            break;
        case u'X':
            return checkKeyword(1, "OR"_L1, TokXOr);
        case u'Y':
            return checkKeyword(1, isPlural(4) ? "EARS"_L1 : "EAR"_L1, TokYear);
        default:
            break;
    }

    return literal();
}

ScriptScanner::Token ScriptScanner::checkKeyword(int start, QAnyStringView rest, TokenType type)
{
    if(currentLength() != start + rest.length()) {
        return literal();
    }

    const QAnyStringView keyword{m_start + start, rest.length()};
    if(keyword == rest) {
        return makeToken(type);
    }
    return literal();
}

bool ScriptScanner::isAtEnd() const
{
    return peek().isNull();
}

bool ScriptScanner::shouldSkipWhitespace(QChar ch) const
{
    switch(m_whitespaceMode) {
        case WhitespaceMode::Preserve:
            return false;
        case WhitespaceMode::IgnoreLayout:
            return isLayoutWhitespace(ch);
        case WhitespaceMode::IgnoreAll:
            return isWhitespace(ch);
    }

    return false;
}

QChar ScriptScanner::advance()
{
    std::advance(m_current, 1);
    return *std::prev(m_current);
}

QChar ScriptScanner::peek() const
{
    return m_current == m_input.cend() ? QChar{} : *m_current;
}

int ScriptScanner::currentLength() const
{
    const int len = static_cast<int>(m_current - m_start);
    return len;
}
} // namespace Fooyin
