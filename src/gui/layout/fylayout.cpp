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

#include <gui/layout/fylayout.h>

#include <gui/theme/fytheme.h>
#include <utils/utils.h>

#include <QJsonDocument>
#include <QLoggingCategory>
#include <QMainWindow>

Q_LOGGING_CATEGORY(LAYOUT, "fy.layout")

using namespace Qt::StringLiterals;

constexpr auto RevisionKey        = "Revision"_L1;
constexpr auto OptionsKey         = "Options"_L1;
constexpr auto ShowInMenuKey      = "ShowInMenu"_L1;
constexpr auto ApplyThemeKey      = "ApplyTheme"_L1;
constexpr auto ApplyWindowSizeKey = "ApplyWindowSize"_L1;
constexpr auto ThemeOptionsKey    = "ThemeOptions"_L1;

namespace {
struct ReadResult
{
    QString name;
    QJsonObject json;
};

ReadResult readLayout(const QByteArray& json)
{
    const auto doc = QJsonDocument::fromJson(json);

    if(doc.isEmpty() || !doc.isObject()) {
        return {};
    }

    const auto layoutObject = doc.object();

    if(layoutObject.empty() || !layoutObject.contains(u"Name"_s)) {
        return {};
    }

    const QString name = layoutObject.value(u"Name"_s).toString();

    if(name.isEmpty()) {
        return {};
    }

    return {.name = name, .json = layoutObject};
}

bool optionValue(const QJsonObject& json, QLatin1StringView key, bool defaultValue)
{
    const auto options = json.value(OptionsKey).toObject();
    return options.value(key).toBool(defaultValue);
}

void setOptionValue(QJsonObject& json, QLatin1StringView key, bool enabled)
{
    auto options     = json.value(OptionsKey).toObject();
    options[key]     = enabled;
    json[OptionsKey] = options;
}
} // namespace

namespace Fooyin {
FyLayout::FyLayout(QString name, QJsonObject json)
    : m_name{std::move(name)}
    , m_json{std::move(json)}
{ }

FyLayout::FyLayout(const QByteArray& file)
{
    const auto result = readLayout(file);

    m_name = result.name;
    m_json = result.json;
}

bool FyLayout::isValid() const
{
    return !m_name.isEmpty() && !m_json.isEmpty();
}

QString FyLayout::name() const
{
    return m_name;
}

QJsonObject FyLayout::json() const
{
    return m_json;
}

int FyLayout::revision() const
{
    return m_json.value(RevisionKey).toInt();
}

void FyLayout::setRevision(int revision)
{
    if(revision > 0) {
        m_json[RevisionKey] = revision;
    }
    else {
        m_json.remove(RevisionKey);
    }
}

bool FyLayout::isShownInMenu() const
{
    return optionValue(m_json, ShowInMenuKey, true);
}

void FyLayout::setShownInMenu(bool shown)
{
    setOptionValue(m_json, ShowInMenuKey, shown);
}

bool FyLayout::appliesWindowSize() const
{
    return optionValue(m_json, ApplyWindowSizeKey, true);
}

void FyLayout::setAppliesWindowSize(bool enabled)
{
    setOptionValue(m_json, ApplyWindowSizeKey, enabled);
}

void FyLayout::saveWindowSize()
{
    const auto* window = Utils::getMainWindow();
    if(!window) {
        return;
    }

    const auto size = window->size();
    QJsonObject jsonSize;
    jsonSize["Width"_L1]    = size.width();
    jsonSize["Height"_L1]   = size.height();
    m_json["WindowSize"_L1] = jsonSize;
    setAppliesWindowSize(true);
}

void FyLayout::removeWindowSize()
{
    m_json.remove("WindowSize"_L1);
    setAppliesWindowSize(false);
}

void FyLayout::loadWindowSize() const
{
    if(!m_json.contains("WindowSize"_L1)) {
        return;
    }

    auto* window = Utils::getMainWindow();
    if(!window) {
        return;
    }

    const auto sizeVal = m_json.value("WindowSize"_L1);
    if(!sizeVal.isObject()) {
        qCWarning(LAYOUT) << "Invalid WindowSize value";
        return;
    }

    const auto sizeObj = sizeVal.toObject();

    QSize size;
    if(sizeObj.contains("Width"_L1)) {
        size.setWidth(sizeObj.value("Width"_L1).toInt());
    }
    if(sizeObj.contains("Height"_L1)) {
        size.setHeight(sizeObj.value("Height"_L1).toInt());
    }

    if(size.isValid()) {
        window->resize(size);
    }
}

bool FyLayout::appliesTheme() const
{
    return optionValue(m_json, ApplyThemeKey, false);
}

void FyLayout::setAppliesTheme(bool enabled)
{
    setOptionValue(m_json, ApplyThemeKey, enabled);
    if(!enabled) {
        auto options = m_json.value(OptionsKey).toObject();
        options.remove(ThemeOptionsKey);
        m_json[OptionsKey] = options;
    }
}

FyLayout::ThemeOptions FyLayout::themeOptions() const
{
    if(!appliesTheme()) {
        return {};
    }

    const auto options = m_json.value(OptionsKey).toObject();
    if(options.contains(ThemeOptionsKey)) {
        return ThemeOptions::fromInt(options.value(ThemeOptionsKey).toInt());
    }

    const FyTheme theme = loadTheme();
    if(!theme.isValid()) {
        return ThemeOptions{All};
    }

    ThemeOptions inferred;
    inferred.setFlag(SaveColours, !theme.colours.empty());
    inferred.setFlag(SaveFonts, !theme.fonts.empty());
    return inferred;
}

void FyLayout::setThemeOptions(ThemeOptions themeOptions)
{
    auto options             = m_json.value(OptionsKey).toObject();
    options[ThemeOptionsKey] = static_cast<int>(themeOptions.toInt());
    m_json[OptionsKey]       = options;
    setAppliesTheme(themeOptions != ThemeOptions{});
}

void FyLayout::saveTheme(const FyTheme& theme, ThemeOptions options)
{
    if(!theme.isValid()) {
        return;
    }

    FyTheme saveTheme{theme};

    if(!(options & SaveColours)) {
        saveTheme.colours.clear();
    }
    if(!(options & SaveFonts)) {
        saveTheme.fonts.clear();
    }

    QByteArray currTheme;
    QDataStream stream{&currTheme, QDataStream::WriteOnly};
    stream.setVersion(QDataStream::Qt_6_0);

    stream << saveTheme;
    m_json["Theme"_L1] = QString::fromUtf8(currTheme.toBase64());
    setThemeOptions(options);
}

void FyLayout::removeTheme()
{
    m_json.remove("Theme"_L1);
    setAppliesTheme(false);
}

FyTheme FyLayout::loadTheme() const
{
    if(!m_json.contains("Theme"_L1)) {
        return {};
    }

    FyTheme theme;

    auto data = QByteArray::fromBase64(m_json.value("Theme"_L1).toString().toUtf8());
    QDataStream stream{&data, QDataStream::ReadOnly};
    stream.setVersion(QDataStream::Qt_6_0);

    stream >> theme;

    return theme;
}
} // namespace Fooyin
