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

#include <core/track.h>

#include <QFuture>
#include <QtPlugin>

#include <functional>
#include <map>
#include <vector>

namespace Fooyin {
struct ConversionOutput
{
    Track track;
    //! True only when conversion preserved the original audio, irrespective of tag transfer.
    bool audioPreserved{false};
};

struct ConversionActionChoice
{
    QString id;
    QString name;
};

struct ConversionActionOption
{
    QString id;
    QString name;
    //! The first choice is the default.
    std::vector<ConversionActionChoice> choices;
};

using ConversionActionValues = std::map<QString, QString>;

struct ConversionActionWarning
{
    QString outputPath;
    QString message;
};

struct ConversionAction
{
    //! Action IDs must be globally unique, as presets store option and choice IDs verbatim.
    QString id;
    QString name;
    QString toolTip;
    std::vector<ConversionActionOption> options;

    //! Called on the GUI thread once per batch of unique, successful outputs.
    //! Return immediately and report progress, cancellation and per-file warnings through the future.
    //! Values map each option ID to its selected choice ID.
    std::function<QFuture<ConversionActionWarning>(const std::vector<ConversionOutput>&, const ConversionActionValues&)>
        run;
};

class ConversionActionPlugin
{
public:
    virtual ~ConversionActionPlugin() = default;

    [[nodiscard]] virtual std::vector<ConversionAction> conversionActions() const = 0;
};
} // namespace Fooyin

Q_DECLARE_INTERFACE(Fooyin::ConversionActionPlugin, "org.fooyin.fooyin.plugin.conversionaction")
