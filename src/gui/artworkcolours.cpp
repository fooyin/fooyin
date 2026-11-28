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

#include <gui/artworkcolours.h>

#include <QImage>

#include <cmath>
#include <limits>
#include <random>
#include <ranges>
#include <vector>

namespace Fooyin::Gui {
namespace {
struct OklabColour
{
    double lightness{0.0};
    double a{0.0};
    double b{0.0};
};

struct ColourCluster
{
    OklabColour colour;
    size_t count{0};
};

double linearSrgb(double channel)
{
    return channel <= 0.04045 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
}

QColor fromOklab(const OklabColour& colour)
{
    const auto cube = [](double value) {
        return value * value * value;
    };

    const double l = cube(colour.lightness + (0.3963377774 * colour.a) + (0.2158037573 * colour.b));
    const double m = cube(colour.lightness - (0.1055613458 * colour.a) - (0.0638541728 * colour.b));
    const double s = cube(colour.lightness - (0.0894841775 * colour.a) - (1.2914855480 * colour.b));

    const auto toSrgb = [](double channel) {
        channel = std::clamp(channel, 0.0, 1.0);
        return channel <= 0.0031308 ? channel * 12.92 : (1.055 * std::pow(channel, 1.0 / 2.4)) - 0.055;
    };

    return QColor::fromRgbF(toSrgb((4.0767416621 * l) - (3.3077115913 * m) + (0.2309699292 * s)),
                            toSrgb((-1.2684380046 * l) + (2.6097574011 * m) - (0.3413193965 * s)),
                            toSrgb((-0.0041960863 * l) - (0.7034186147 * m) + (1.7076147010 * s)));
}

double colourDistanceSquared(const OklabColour& first, const OklabColour& second)
{
    const double lightness = first.lightness - second.lightness;
    const double a         = first.a - second.a;
    const double b         = first.b - second.b;
    return (lightness * lightness) + (a * a) + (b * b);
}

std::vector<ColourCluster> artworkPalette(const std::vector<OklabColour>& samples, size_t maxColours, double minChroma)
{
    if(samples.empty()) {
        return {};
    }

    std::vector<size_t> seeds;
    for(size_t i{0}; i < samples.size(); ++i) {
        if(std::hypot(samples[i].a, samples[i].b) >= minChroma) {
            seeds.push_back(i);
        }
    }
    if(seeds.empty()) {
        for(size_t i{0}; i < samples.size(); ++i) {
            seeds.push_back(i);
        }
    }

    // A fixed seed keeps the extracted colours stable when the same artwork is loaded again
    std::mt19937 random{0};
    const auto first = seeds[std::uniform_int_distribution<size_t>{0, seeds.size() - 1}(random)];
    std::vector<ColourCluster> clusters{{.colour = samples[first]}};
    std::vector distances(samples.size(), std::numeric_limits<double>::max());

    std::vector<double> seedDistances(seeds.size());
    while(clusters.size() < maxColours) {
        double totalDistance{0.0};
        for(size_t i{0}; i < samples.size(); ++i) {
            distances[i] = std::min(distances[i], colourDistanceSquared(samples[i], clusters.back().colour));
        }
        for(size_t i{0}; i < seeds.size(); ++i) {
            seedDistances[i] = distances[seeds[i]];
            totalDistance += seedDistances[i];
        }
        if(totalDistance <= 1e-12) {
            break;
        }

        const auto next = seeds[std::discrete_distribution<size_t>{seedDistances.begin(), seedDistances.end()}(random)];
        clusters.emplace_back(samples[next]);
    }

    std::vector assignments(samples.size(), clusters.size());
    std::vector<ColourCluster> sums(clusters.size());
    for(int iteration{0}; iteration < 64; ++iteration) {
        std::ranges::fill(sums, ColourCluster{});
        bool changed{false};

        for(size_t i{0}; i < samples.size(); ++i) {
            const auto& sample = samples[i];

            size_t nearest{0};
            double distance = colourDistanceSquared(sample, clusters.front().colour);
            for(size_t j{1}; j < clusters.size(); ++j) {
                if(const double candidate = colourDistanceSquared(sample, clusters[j].colour); candidate < distance) {
                    nearest  = j;
                    distance = candidate;
                }
            }

            changed        = changed || assignments[i] != nearest;
            assignments[i] = nearest;

            auto& [colour, count] = sums[nearest];
            colour.lightness += sample.lightness;
            colour.a += sample.a;
            colour.b += sample.b;

            ++count;
        }

        for(size_t i{0}; i < clusters.size(); ++i) {
            const auto& [colour, count] = sums[i];
            clusters[i].count           = count;
            if(count > 0) {
                const auto c       = static_cast<double>(count);
                clusters[i].colour = {.lightness = colour.lightness / c, .a = colour.a / c, .b = colour.b / c};
            }
        }
        if(!changed) {
            break;
        }
    }

    std::ranges::stable_sort(clusters, [](const auto& left, const auto& right) { return left.count > right.count; });
    return clusters;
}

// OKLAB transforms: https://bottosson.github.io/posts/oklab/
OklabColour toOklab(QRgb pixel)
{
    const double red   = linearSrgb(qRed(pixel) / 255.0);
    const double green = linearSrgb(qGreen(pixel) / 255.0);
    const double blue  = linearSrgb(qBlue(pixel) / 255.0);

    const double l = std::cbrt((0.4122214708 * red) + (0.5363325363 * green) + (0.0514459929 * blue));
    const double m = std::cbrt((0.2119034982 * red) + (0.6806995451 * green) + (0.1073969566 * blue));
    const double s = std::cbrt((0.0883024619 * red) + (0.2817188376 * green) + (0.6299787005 * blue));

    return {.lightness = (0.2104542553 * l) + (0.7936177850 * m) - (0.0040720468 * s),
            .a         = (1.9779984951 * l) - (2.4285922050 * m) + (0.4505937099 * s),
            .b         = (0.0259040371 * l) + (0.7827717662 * m) - (0.8086757660 * s)};
}

} // namespace

std::vector<ArtworkColour> artworkColourScheme(const QImage& source, int maxColours, double minChroma)
{
    if(source.isNull() || maxColours < 1 || maxColours > 256 || !std::isfinite(minChroma) || minChroma < 0.0) {
        return {};
    }
    const auto image  = source.convertToFormat(QImage::Format_ARGB32);
    const auto pixels = static_cast<size_t>(image.width()) * image.height();
    const auto stride = std::max(size_t{1}, static_cast<size_t>(std::llround(static_cast<double>(pixels) / 50000.0)));

    std::vector<OklabColour> samples;
    samples.reserve((pixels + stride - 1) / stride);

    for(size_t i{0}; i < pixels; i += stride) {
        const auto* row  = reinterpret_cast<const QRgb*>(image.constScanLine(static_cast<int>(i / image.width())));
        const auto pixel = row[i % image.width()];
        if(qAlpha(pixel) < 128) {
            continue;
        }
        samples.push_back(toOklab(pixel));
    }

    std::vector<ArtworkColour> colours;
    for(const auto& [colour, count] : artworkPalette(samples, static_cast<size_t>(maxColours), minChroma)) {
        if(count > 0) {
            colours.emplace_back(fromOklab(colour), static_cast<double>(count) / static_cast<double>(samples.size()));
        }
    }
    return colours;
}
} // namespace Fooyin::Gui
