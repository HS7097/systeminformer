// SPDX-License-Identifier: MIT
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#include <memory>
#include <stdexcept>
#include "canvas.hpp"
#include "host.h"
#include "stream.hpp"

namespace dashboard
{
enum class Action
{
    None, Group, Processes, Columns, Density, Reset, Theme, Sensor, Header, Row,
    Expand, CompareRow, Divider, Compare, Focus, Remove, Clear, Span, Panel,
    Chart, Plot, Cores, SelectCore, Vram, Disks, Pause, Seek, Current,
    Close, Previous, Next, Properties, PageUp, PageDown, Scroll, CoreBack
};

struct Hit
{
    Rect r{};
    Action action = Action::None;
    Id id = 0;
    int data = 0;
    // Row hits own the displayed membership, even across a repaint or a modal menu.
    std::shared_ptr<const std::vector<SI_DASH_TARGET>> targets;
};

// Match the navigation order to the cards, keeping both memory measurements adjacent.
inline constexpr std::array ChartOrder{
    Chart::Cpu, Chart::Gpu, Chart::Memory, Chart::Commit,
    Chart::Disk, Chart::Network, Chart::Power, Chart::Handles
};
static_assert(ChartOrder.size()==static_cast<size_t>(Chart::Count));

struct Layer
{
    Id id;
    Text name;
    unsigned shape;
    Rgb dark, light;
    Rgb pen(bool day) const { return day ? light : dark; }
};

struct Icon
{
    HICON image = nullptr;
    std::vector<Rgb> palette;
    Icon() = default;
    Icon(const Icon&) = delete;
    Icon& operator=(const Icon&) = delete;
    ~Icon() { if (image) DestroyIcon(image); }
};

struct Layout
{
    int width = 0, height = 0, stripe = 46, header = 31, row = 30;
    int top = 0, listHeight = 0, divider = 0, visibleRows = 0;
    int margin = 14, cardTop = 0, bottom = 0;
};

struct TableColumn
{
    Column id;
    PCWSTR title;
    int width, narrow;
    Chart chart = Chart::Count;
    double scale = 0;
};

inline constexpr TableColumn TableColumns[] = {
    {Column::Name, L"名称", 0, 0},
    {Column::Pid, L"PID", 74, 70},
    {Column::Cpu, L"CPU", 80, 70, Chart::Cpu, 10},
    {Column::Gpu, L"GPU", 80, 70, Chart::Gpu, 20},
    {Column::WorkingSet, L"内存", 96, 88, Chart::Memory, 8192*MiB},
    {Column::PrivateBytes, L"私有字节", 105, 90, Chart::Commit, 8192*MiB},
    {Column::Io, L"I/O 速率", 106, 102, Chart::Disk, 50*MiB},
    {Column::Threads, L"线程", 64, 60},
    {Column::Handles, L"句柄数", 77, 72, Chart::Handles, 4096},
    {Column::Description, L"说明", 140, 126}
};

class Panel
{
public:
    HWND hwnd = nullptr;
    HWND search = nullptr;
    Stream stream;
    SI_DASH_SETTINGS prefs{};
    History history;
    Layout area;
    Fonts fonts;
    int dpi = 96;
    int scroll = 0, wheelRemainder = 0, dragOffset = 0, legendStart = 0;
    int selectedCore = AllCores, expandedChart = -1, hoverCore = -1;
    int mouseX = -1, mouseY = -1;
    double hoverPosition = -1;
    Id selected = 0, focus = 0, hovered = 0, detail = 0;
    bool grouped = true, comparing = false, active = false, paused = false, chartsOnly = false;
    bool descending = true, memory = false, runtimeError = false;
    Column order = Column::Cpu, detailColumn = Column::Cpu;
    unsigned drive = AllDisks;
    Text query, source;
    std::set<Id> expanded;
    std::map<unsigned, Icon> icons;
    std::vector<size_t> visible;
    std::vector<Layer> layers;
    std::vector<Hit> hits;
    Hit pressedRow;
    Action dragging = Action::None;
    std::atomic<Millis> lastPublished{0};
    std::atomic<bool> captureFailed{false};
    ULONG_PTR gdiplus = 0;
    HBRUSH editBrush = nullptr;
    HDC buffer = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ previousBitmap = nullptr;
    int bufferWidth = 0, bufferHeight = 0;

    explicit Panel(const SI_DASH_SETTINGS& settings);
    ~Panel();
    void dropBuffer();
    void paint(HDC dest);
    void draw(Canvas& g);
    void resize();
    void resizeSearch();
    void table(Canvas& g);
    void toolbar(Canvas& g);
    void charts(Canvas& g);
    void chart(Canvas& g, Rect r, View view, bool large);
    void coreGrid(Canvas& g, Rect r, bool large);
    void footer(Canvas& g);
    void details(Canvas& g);
    void compareBar(Canvas& g);
    void configure();
    void update();
    void reload();
    void chooseCsv();
    void setColumns(unsigned columns);
    void menu(bool storage, Rect anchor);
    bool processMenu(UINT msg, POINT point);
    void toggle(Id id);
    void act(Hit hit, int x, int y);
    void move(int x, int y);
    void seek(int x);
    void setCursor(size_t pos);
    void changeSpan(unsigned seconds);
    void clearHover();
    void setLight(bool light);
    void key(WPARAM code);
    void redraw() const { InvalidateRect(hwnd, nullptr, FALSE); }
    void hit(Rect r, Action action, Id id = 0, int data = 0);
    Hit at(int x, int y) const;
    void button(Canvas& g, Rect r, const Text& title, Action action, bool on = false, Id id = 0, int data = 0);
    const Icon* image(unsigned index);
    const Layer* tracked(Id id) const;
    Text timeAt(size_t index, bool date = false) const;
    std::vector<const Layer*> orderedLayers() const;
    View viewFor(Chart kind) const { return {kind,selectedCore,memory,drive}; }
    size_t first() const { return history.first(prefs.Span); }
    size_t point() const;
    bool light() const { return prefs.Light != 0; }
    Rgb seriesInk(const Layer& s, const Theme& theme) const;
    LRESULT message(UINT msg, WPARAM wp, LPARAM lp);
};
}
