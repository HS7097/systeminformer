// SPDX-License-Identifier: MIT
#pragma once
#include "model.hpp"

namespace dashboard
{
struct Rgb
{
    int r = 0, g = 0, b = 0;
    bool operator==(Rgb rhs) const { return r == rhs.r && g == rhs.g && b == rhs.b; }
};
inline Rgb blend(Rgb a, Rgb b, double fraction)
{
    const double t = std::clamp(fraction, 0., 1.);
    auto mix = [t](int x, int y) { return int(std::lround(x + (y - x) * t)); };
    return {mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b)};
}
inline double brightness(Rgb c)
{
    auto linear = [](double v) {
        v /= 255;
        return v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4);
    };
    return .2126 * linear(c.r) + .7152 * linear(c.g) + .0722 * linear(c.b);
}
inline double distance(Rgb a, Rgb b)
{
    auto square = [](double x) { return x * x; };
    return std::sqrt(2 * square(a.r - b.r) + 4 * square(a.g - b.g) + 3 * square(a.b - b.b));
}
inline Rgb visible(Rgb color, bool light)
{
    // Match at least 4.5:1 contrast on the selected panel background.
    auto c = color;
    for (int i = 1; i <= 40; ++i)
    {
        const double y = brightness(c);
        if ((light ? 1.05 / (y + .05) : (y + .05) / .05) >= 4.6) break;
        c = blend(color, light ? Rgb{} : Rgb{255,255,255}, i / 40.);
    }
    return c;
}

class Histogram
{
    struct Bin { double weight = 0, r = 0, g = 0, b = 0, area = 0; };
    std::array<Bin, 24> bins{};
public:
    void add(Rgb rgb, double alpha)
    {
        if (alpha < .4) return;
        const int high = std::max({rgb.r, rgb.g, rgb.b});
        const int diff = high - std::min({rgb.r, rgb.g, rgb.b});
        double hue = 0;
        if (diff > 0)
        {
            if (rgb.r == high) hue = double(rgb.g - rgb.b) / diff;
            else if (rgb.g == high) hue = 2 + double(rgb.b - rgb.r) / diff;
            else hue = 4 + double(rgb.r - rgb.g) / diff;
        }
        int index = diff < 20 ? 20 + high / 64 : (int((hue + 6) * 20 / 6 + .5) % 20);
        double w = alpha * alpha * (diff < 20 ? .045 : .08 + diff / 160.);
        auto& bin = bins[index];
        bin.weight += w;
        bin.r += w * rgb.r;
        bin.g += w * rgb.g;
        bin.b += w * rgb.b;
        bin.area += alpha;
    }

    std::vector<Rgb> palette() const
    {
        auto ranked = bins;
        std::sort(ranked.begin(), ranked.end(), [](const Bin& a, const Bin& b) {
            return a.weight > b.weight;
        });
        std::vector<Rgb> result;
        for (const auto& bin : ranked)
        {
            if (bin.area < 2 || bin.weight < ranked.front().weight * .055) continue;
            Rgb c{int(bin.r / bin.weight), int(bin.g / bin.weight), int(bin.b / bin.weight)};
            if (std::none_of(result.begin(), result.end(), [c](Rgb v) { return distance(v, c) < 92; }))
                result.push_back(c);
            if (result.size() == 6) break;
        }
        return result;
    }
};

inline Rgb seriesColor(const std::vector<Rgb>& icon, const std::vector<Rgb>& used, bool light)
{
    static constexpr Rgb alternatives[] = {
        {72,154,255}, {237,114,59}, {25,196,151}, {177,121,237}, {235,180,25},
        {228,85,128}, {48,193,217}, {136,185,43}, {152,152,152}
    };
    auto gap = [&](Rgb color) {
        double value = 1000;
        for (auto other : used) value = std::min(value, distance(color, other));
        return value;
    };
    Rgb best{};
    double score = -1;
    for (auto c : icon)
    {
        c = visible(c, light);
        double d = gap(c);
        if (d >= 155) return c;
        if (d > score) { score = d; best = c; }
    }
    if (score >= 115) return best;
    if (!icon.empty())
    {
        for (auto tint : alternatives)
        {
            auto c = visible(blend(icon.front(), tint, .45), light);
            auto d = gap(c);
            if (d > score) { score = d; best = c; }
        }
        if (score >= 105) return best;
    }
    for (auto c : alternatives)
    {
        c = visible(c, light);
        const double d = gap(c);
        if (d > score) { score = d; best = c; }
    }
    return best;
}
}
