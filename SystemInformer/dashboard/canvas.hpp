// SPDX-License-Identifier: MIT
#pragma once

#include "palette.hpp"
#include <cstdio>
#include <memory>
#include <string>
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <unknwn.h>
#include <objidl.h>

// Some Windows SDK GDI+ headers use unqualified min and max.
using std::min;
using std::max;
#include <gdiplus.h>
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "msimg32.lib")

namespace dashboard
{
using Text = std::wstring;
inline Text digits(double n, int decimals = 1)
{
    if (!known(n)) return L"—";
    wchar_t buffer[64]{};
    swprintf_s(buffer, L"%.*f", decimals, n);
    return buffer;
}
inline Text unit(double n, PCWSTR suffix, int decimals = 1)
{
    return known(n) ? digits(n, decimals) + suffix : L"—";
}
inline Text percent(double v, int decimals = 1) { return unit(v, L"%", decimals); }
inline Text bytes(double n, bool speed = false)
{
    if (!known(n)) return L"—";
    static const wchar_t* const units[] = {L" B", L" KB", L" MB", L" GB", L" TB"};
    unsigned k = 0;
    while (n >= 1024 && k < 4) { n /= 1024; ++k; }
    return digits(n, !k || n >= 100 ? 0 : n >= 10 ? 1 : 2) + units[k] + (speed ? L"/s" : L"");
}
inline Text hz(double v) { return unit(v, L" MHz", 0); }

struct Rect
{
    int x, y, w, h;
    int right() const { return x + w; }
    int bottom() const { return y + h; }
    int midX() const { return x + w / 2; }
    int midY() const { return y + h / 2; }
    Rect inset(int dx, int dy) const { return {x + dx, y + dy, w - dx * 2, h - dy * 2}; }
    bool contains(int px, int py) const { return px >= x && py >= y && px < right() && py < bottom(); }
};

struct Theme
{
    Rgb paper, back, ink, muted, faint, rule, line, soft, accent, tint;
    std::array<Rgb, static_cast<size_t>(Chart::Count)> plots;
    static Theme get(bool light)
    {
        if (light)
            return {{255,255,255}, {244,246,249}, {20,33,57}, {79,98,122}, {119,134,156},
                {234,239,244}, {211,220,230}, {246,248,251}, {34,95,215}, {234,241,255},
                {{{35,109,243}, {0,141,126}, {132,77,216}, {201,120,23},
                  {0,126,180}, {213,63,92}, {178,64,150}, {88,125,24}}}};
        return {{0,0,0}, {0,0,0}, {241,241,241}, {185,185,185}, {147,147,147}, {29,29,29},
            {51,51,51}, {10,10,10}, {132,186,255}, {25,25,25},
            {{{98,168,255}, {41,219,177}, {179,139,255}, {255,164,84},
              {78,198,255}, {255,130,154}, {242,146,224}, {183,220,102}}}};
    }
};
inline COLORREF color(Rgb c) { return RGB(c.r,c.g,c.b); }
inline Gdiplus::Color argb(Rgb c, BYTE alpha = 255)
{
    return Gdiplus::Color(alpha, static_cast<BYTE>(c.r), static_cast<BYTE>(c.g), static_cast<BYTE>(c.b));
}

class Fonts
{
    std::map<int, HFONT> objects;
public:
    Fonts() = default;
    Fonts(const Fonts&) = delete;
    Fonts& operator=(const Fonts&) = delete;
    void clear()
    {
        for (auto [key, font] : objects) DeleteObject(font);
        objects.clear();
    }
    ~Fonts() { clear(); }
    HFONT get(int height, bool bold)
    {
        int key = bold ? -height : height;
        auto it = objects.find(key);
        if (it == objects.end())
        {
            HFONT font = CreateFontW(-height, 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE,
                FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
            if (!font) return reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
            it = objects.emplace(key, font).first;
        }
        return it->second;
    }
};

class Canvas
{
    Fonts& fonts;
public:
    HDC dc;
    int dpi;
    Theme theme;
    Canvas(Fonts& store, HDC dest, int scale, bool light)
        : fonts(store), dc(dest), dpi(scale), theme(Theme::get(light)) { SetBkMode(dc, TRANSPARENT); }
    int px(int n) const { return MulDiv(n, dpi, 96); }
    int logical(int n) const { return MulDiv(n, 96, dpi); }
    RECT pixel(Rect r) const { return {px(r.x), px(r.y), px(r.right()), px(r.bottom())}; }

    void fill(Rect r, Rgb c)
    {
        if (r.w <= 0 || r.h <= 0) return;
        auto rc = pixel(r);
        SetDCBrushColor(dc, color(c));
        FillRect(dc, &rc, reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    }
    void box(Rect r, Rgb bg, Rgb line, int radius = 6)
    {
        if (r.w <= 0 || r.h <= 0) return;
        auto rc = pixel(r);
        auto pen = SelectObject(dc, GetStockObject(DC_PEN));
        auto brush = SelectObject(dc, GetStockObject(DC_BRUSH));
        SetDCPenColor(dc, color(line)); SetDCBrushColor(dc, color(bg));
        RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, px(radius * 2), px(radius * 2));
        SelectObject(dc, brush); SelectObject(dc, pen);
    }
    void text(Rect r, const Text& value, Rgb c, int size = 13, bool bold = false, UINT align = DT_LEFT)
    {
        if (r.w <= 0 || r.h <= 0 || value.empty()) return;
        RECT rc = pixel(r);
        auto previous = SelectObject(dc, fonts.get(px(size), bold));
        SetTextColor(dc, color(c));
        DrawTextW(dc, value.c_str(), static_cast<int>(value.size()), &rc,
            align | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, previous);
    }
    int width(const Text& value, int size = 13, bool bold = false)
    {
        auto previous = SelectObject(dc, fonts.get(px(size), bold));
        SIZE sz{};
        GetTextExtentPoint32W(dc, value.c_str(), static_cast<int>(value.size()), &sz);
        SelectObject(dc, previous);
        return logical(sz.cx);
    }
    void icon(Rect r, HICON handle)
    {
        if (handle) DrawIconEx(dc, px(r.x), px(r.y), handle, px(r.w), px(r.h), 0, nullptr, DI_NORMAL);
    }
    void point(int x, int y, Rgb c, unsigned shape, int radius = 4)
    {
        Rect r{x - radius,y - radius,2 * radius,2 * radius};
        if (shape % 4 == 0) { box(r,c,c,radius); return; }
        if (shape % 4 == 1) { fill(r,c); return; }
        POINT pts[] = {{px(x),px(y-radius)}, {px(x+radius),px(y)}, {px(x),px(y+radius)}, {px(x-radius),px(y)}};
        if (shape % 4 == 3) pts[1].y = pts[3].y = px(y+radius);
        auto old = SelectObject(dc, GetStockObject(DC_BRUSH));
        auto pen = SelectObject(dc, GetStockObject(NULL_PEN));
        SetDCBrushColor(dc,color(c));
        Polygon(dc,pts,4);
        SelectObject(dc,pen); SelectObject(dc,old);
    }
};

// Derive coverage from two mattes. This works with mask-only and alpha icons,
// without keeping bitmaps or looking up the executable again.
inline std::vector<Rgb> iconColors(HICON icon)
{
    if (!icon) return {};
    constexpr int side = 32;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = side * 2;
    info.bmiHeader.biHeight = -side;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    auto dc = CreateCompatibleDC(nullptr);
    if (!dc) return {};
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    Histogram histogram;
    if (bmp && bits)
    {
        auto prev = SelectObject(dc, bmp);
        PatBlt(dc, 0, 0, side, side, BLACKNESS);
        PatBlt(dc, side, 0, side, side, WHITENESS);
        if (DrawIconEx(dc,0,0,icon,side,side,0,nullptr,DI_NORMAL) &&
            DrawIconEx(dc,side,0,icon,side,side,0,nullptr,DI_NORMAL))
        {
            GdiFlush();
            auto data = static_cast<RGBQUAD*>(bits);
            for (int i = 0; i < side * side * 2; ++i)
            {
                if (i % (side * 2) >= side) continue;
                auto& a = data[i]; auto& b = data[i+side];
                double coverage = std::clamp(1. - (b.rgbGreen - a.rgbGreen) / 255., 0., 1.);
                if (coverage < .4) continue;
                auto channel = [coverage](BYTE v) { return std::min(255,int(v / coverage)); };
                histogram.add({channel(a.rgbRed),channel(a.rgbGreen),channel(a.rgbBlue)},coverage);
            }
        }
        SelectObject(dc,prev);
    }
    if (bmp) DeleteObject(bmp);
    DeleteDC(dc);
    return histogram.palette();
}
}
