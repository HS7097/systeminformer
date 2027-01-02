// SPDX-License-Identifier: MIT
#include "panel.hpp"

namespace dashboard
{
namespace
{
constexpr wchar_t DashboardClass[] = L"SiMonitorDashboard";

LRESULT CALLBACK searchProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR user)
{
    auto* panel = reinterpret_cast<Panel*>(user);
    if (msg == WM_KEYDOWN && (wp == VK_ESCAPE || wp == VK_RETURN))
    {
        if (wp == VK_ESCAPE) SetWindowTextW(hwnd, L"");
        SetFocus(panel->hwnd);
        return 0;
    }
    if (msg == WM_CHAR && (wp == VK_ESCAPE || wp == VK_RETURN)) return 0;
    return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto panel = reinterpret_cast<Panel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE)
    {
        panel = static_cast<Panel*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        panel->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(panel));
    }
    if (msg == WM_NCDESTROY)
    {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        if (panel) panel->hwnd = nullptr;
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    if (panel)
    {
        try { return panel->message(msg, wp, lp); }
        catch (...)
        {
            panel->runtimeError = true;
            panel->redraw();
            OutputDebugStringW(L"System Informer: monitor panel operation failed.\n");
            return msg == WM_CREATE ? -1 : 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void WINAPI saveOwner(void* context, DWORD tid, DWORD pid)
{
    auto frame = static_cast<Capture*>(context);
    frame->owners[tid] = pid;
}
}

Panel::Panel(const SI_DASH_SETTINGS& settings) : prefs(settings)
{
    if (settings.SensorCsv) source = settings.SensorCsv;
    prefs.SensorCsv = nullptr;
    if (prefs.Split < 20 || prefs.Split > 80) prefs.Split = 50;
    if (prefs.Span != 30 && prefs.Span != 60 && prefs.Span != 120) prefs.Span = 60;
    setColumns(prefs.Columns);
    Gdiplus::GdiplusStartupInput init;
    if (Gdiplus::GdiplusStartup(&gdiplus, &init, nullptr) != Gdiplus::Ok)
        throw std::runtime_error("GDI+ unavailable");
}

Panel::~Panel()
{
    if (hwnd) DestroyWindow(hwnd);
    dropBuffer();
    if (editBrush) DeleteObject(editBrush);
    if (gdiplus) Gdiplus::GdiplusShutdown(gdiplus);
}

void Panel::setLight(bool lightMode)
{
    prefs.Light = lightMode;
    if (editBrush) DeleteObject(editBrush);
    editBrush = CreateSolidBrush(color(Theme::get(lightMode).soft));
    if (search) InvalidateRect(search, nullptr, TRUE);
    redraw();
}

void Panel::configure()
{
    SensorOptions options;
    options.visible = active && !paused;
    options.csv = source;
    options.perCore = selectedCore != AllCores && !layers.empty();
    options.perDisk = drive != AllDisks && !layers.empty();
    stream.configure(options);
}

void Panel::update()
{
    auto sample = stream.take();
    if (!paused && active && sample)
    {
        const bool firstFrame = history.frames.empty();
        history.push(std::move(*sample));
        if (firstFrame)
            SetWindowTextW(hwnd, L"监控面板 · 应用、CPU、显卡、内存、已提交、磁盘、网络、功耗与句柄数");
        auto& current = history.frames.back();
        if (drive != AllDisks && !current.system.drive(drive)) drive = AllDisks;
        if (selectedCore >= 0 && static_cast<size_t>(selectedCore) >= current.system.cores.size())
            selectedCore = AllCores;
        for (auto it = expanded.begin(); it != expanded.end();)
            if (!history.find(*it)) it = expanded.erase(it); else ++it;
        reload();
    }
    redraw();
}

void Panel::reload()
{
    visible = history.filter(grouped, query, order, descending, expanded);
    scroll = std::clamp(scroll, 0, std::max(0, static_cast<int>(visible.size()) - area.visibleRows));
    redraw();
}

void Panel::resizeSearch()
{
    if (!search) return;
    const bool display = !chartsOnly && expandedChart < 0 && !detail && area.width >= 490;
    if (display)
    {
        auto px = [&](int v) { return MulDiv(v, dpi, 96); };
        int left = area.width >= 850 ? 267 : 215;
        int available = area.width - left - (area.width >= 850 ? 383 : 105);
        int width = std::clamp(available, 106, 440);
        int icon = width>=176 ? 40 : 7;
        int shortcut = width>=232 ? 60 : 6;
        MoveWindow(search, px(left + icon), px(12), px(width-icon-shortcut), px(23), TRUE);
        SendMessageW(search, WM_SETFONT, reinterpret_cast<WPARAM>(fonts.get(px(14),false)), TRUE);
    }
    ShowWindow(search, display ? SW_SHOWNOACTIVATE : SW_HIDE);
}

void Panel::resize()
{
    RECT client{};
    GetClientRect(hwnd, &client);
    const int nextDpi = static_cast<int>(GetDpiForWindow(hwnd));
    if (nextDpi > 0 && dpi != nextDpi)
    {
        dpi = nextDpi;
        fonts.clear();
        icons.clear();
    }
    area.width = MulDiv(client.right, 96, dpi);
    area.height = MulDiv(client.bottom, 96, dpi);
    area.margin = area.width < 850 ? 8 : 16;
    area.bottom = area.height - 36;
    area.row = prefs.Compact ? 25 : 32;
    const int space = std::max(0, area.bottom - 8);
    const int minimum = std::min(135, space / 2);
    const int maximum = std::max(space / 2, space - 207);
    area.divider = chartsOnly ? 0 : std::clamp(int(prefs.Split) * space / 100, minimum, maximum);
    area.top = area.stripe + area.header;
    area.listHeight = std::max(0, area.divider - area.top);
    area.visibleRows = std::max(1, area.listHeight / area.row);
    area.cardTop = area.divider + (chartsOnly ? 0 : 8) + 42;
    resizeSearch();
    scroll = std::clamp(scroll, 0, std::max(0, int(visible.size()) - area.visibleRows));
    redraw();
}

void Panel::toggle(Id id)
{
    auto it = std::find_if(layers.begin(),layers.end(),[&](const Layer& s){return s.id == id;});
    if (it != layers.end())
    {
        if (focus == id) focus = 0;
        if (hovered == id) hovered = 0;
        layers.erase(it);
    }
    else if (auto* row = history.find(id))
    {
        std::vector<Rgb> dark, day;
        std::set<unsigned> used;
        for (auto& s : layers)
        {
            used.insert(s.shape);
            dark.push_back(s.dark);
            day.push_back(s.light);
        }
        unsigned shape = 0;
        while (used.count(shape)) ++shape;
        auto ico = image(row->icon);
        const auto colors = ico ? ico->palette : std::vector<Rgb>{};
        auto label = row->name;
        if (!row->isGroup()) label += L" · " + std::to_wstring(row->pid);
        layers.push_back({id, label, shape, seriesColor(colors,dark,false), seriesColor(colors,day,true)});
        legendStart = std::max(0,int(layers.size()) - std::max(1,(area.width - 560) / 140));
    }
    legendStart = std::clamp(legendStart,0,std::max(0,int(layers.size())-1));
    configure();
    redraw();
}

void Panel::chooseCsv()
{
    wchar_t location[32768]{};
    OPENFILENAMEW open{};
    open.lStructSize = sizeof(open);
    open.hwndOwner = hwnd;
    open.lpstrFilter = L"HWiNFO 传感器日志 (*.csv)\0*.csv\0";
    open.lpstrTitle = L"选择正在写入的传感器 CSV（记住选择，跟随同目录的时间戳轮换）";
    open.lpstrFile = location;
    open.nMaxFile = ARRAYSIZE(location);
    open.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    if (GetOpenFileNameW(&open))
    {
        source = location;
        configure();
    }
    else if (CommDlgExtendedError())
        MessageBoxW(hwnd,L"打开传感器日志选择器失败。",L"监控面板",MB_ICONERROR);
}

void Panel::setColumns(unsigned columns)
{
    prefs.Columns = restoreColumns(columns);
    if (!(prefs.Columns & columnBit(order)))
    {
        order = (prefs.Columns & columnBit(Column::Cpu)) ? Column::Cpu : Column::Name;
        descending = order == Column::Cpu;
    }
}

void Panel::menu(bool storage, Rect anchor)
{
    HMENU popup = CreatePopupMenu();
    if (!popup) return;
    auto add = [&](UINT command, const Text& name, bool check = false) {
        AppendMenuW(popup, MF_STRING | (check ? MF_CHECKED : 0), command, name.c_str());
    };
    if (storage)
    {
        if (!history.frames.empty())
        {
            auto& disks = history.frames[history.cursor].system.disks;
            for (unsigned i=0; i<disks.size(); ++i)
                add(i+1,disks[i].label,disks[i].number == drive);
        }
    }
    else
    {
        for (const auto& column : TableColumns)
        {
            if (column.id == Column::Name) continue;
            add(static_cast<UINT>(column.id), column.id == Column::WorkingSet ? L"内存（私有工作集）" : column.title,
                (prefs.Columns & columnBit(column.id)) != 0);
        }
        add(20,L"重置显示列");
        AppendMenuW(popup,MF_SEPARATOR,0,nullptr);
        add(21,L"紧凑行距",prefs.Compact!=0);
        add(22,L"OLED 纯黑",!light());
        add(23,L"均分布局");
        AppendMenuW(popup,MF_SEPARATOR,0,nullptr);
        add(24,L"连接传感器日志…",!source.empty());
        add(25,L"改用共享传感器并忘记日志",source.empty());
    }
    POINT point{MulDiv(anchor.x,dpi,96),MulDiv(anchor.bottom(),dpi,96)};
    ClientToScreen(hwnd,&point);
    auto command = TrackPopupMenu(popup, TPM_RETURNCMD | TPM_RIGHTBUTTON,
        point.x,point.y,0,hwnd,nullptr);
    DestroyMenu(popup);
    if (!command) return;
    if (storage)
    {
        auto& drives = history.frames[history.cursor].system.disks;
        auto i = static_cast<size_t>(command-1);
        if (i < drives.size()) drive = drives[i].number;
        configure();
    }
    else if (command >= 1 && command < static_cast<int>(Column::Count))
        setColumns(prefs.Columns ^ (1u << command));
    else if (command == 20) setColumns(DefaultColumns);
    else if (command == 21) prefs.Compact = !prefs.Compact;
    else if (command == 22) setLight(!light());
    else if (command == 23) { chartsOnly = false; prefs.Split = 50; }
    else if (command == 24) chooseCsv();
    else if (command == 25) { source.clear(); configure(); }

    resize();
    reload();
}

bool Panel::processMenu(UINT msg, POINT point)
{
    Hit row;
    if (msg==WM_RBUTTONUP)
    {
        row=std::exchange(pressedRow,{});
        if (!row.targets) return true;
        if (!ReleaseCapture()) return false;
    }
    if (runtimeError || dragging!=Action::None) return true;

    const bool keyboard=msg==WM_CONTEXTMENU && point.x==-1 && point.y==-1;
    if (msg==WM_CONTEXTMENU && !keyboard && !ScreenToClient(hwnd,&point)) return false;
    const int x=MulDiv(point.x,96,dpi), y=MulDiv(point.y,96,dpi);
    if (row.targets)
    {
        // Releasing outside the pressed row cancels; a re-sort cannot redirect the click.
        if (!row.r.contains(x,y)) return true;
    }
    else
    {
        // The full row includes the expander and comparison button for right clicks.
        for (const auto& item:hits)
            if (item.targets && (keyboard ? item.id==selected : item.r.contains(x,y)))
            {
                row=item;
                break;
            }
        if (!row.targets) return true;
    }

    selected=row.id;
    SetFocus(hwnd);
    redraw();
    if (msg==WM_RBUTTONDOWN || msg==WM_RBUTTONDBLCLK)
    {
        SetCapture(hwnd);
        if (GetCapture()!=hwnd) return false;
        pressedRow=std::move(row);
        return true;
    }

    if (keyboard) point={MulDiv(row.r.midX(),dpi,96),MulDiv(row.r.midY(),dpi,96)};
    return ClientToScreen(hwnd,&point) &&
        SiDashboardProcessMenu(hwnd,row.targets->data(),static_cast<ULONG>(row.targets->size()),point);
}

void Panel::setCursor(size_t pos)
{
    if (history.frames.empty()) return;
    if (!paused)
    {
        paused = true;
        configure();
    }
    history.select(std::min(pos,history.frames.size()-1));
    reload();
}

void Panel::seek(int x)
{
    if (history.frames.empty()) return;
    for (const auto& item : hits)
    {
        if (item.action != Action::Seek || !item.r.w) continue;
        auto t = double(std::clamp(x-item.r.x,0,item.r.w))/item.r.w;
        setCursor(static_cast<size_t>(std::round(t*(history.frames.size()-1))));
        return;
    }
}

void Panel::changeSpan(unsigned seconds)
{
    prefs.Span = seconds;
    redraw();
}

void Panel::act(Hit h, int x, int y)
{
    clearHover();
    switch (h.action)
    {
    case Action::Group:
    case Action::Processes:
        grouped = h.action == Action::Group;
        scroll = 0;
        selected = 0;
        reload();
        break;
    case Action::Header:
        if (order == static_cast<Column>(h.data)) descending = !descending;
        else
        {
            order = static_cast<Column>(h.data);
            descending = order != Column::Name && order != Column::Pid && order != Column::Description;
        }
        scroll = 0;
        reload();
        break;
    case Action::Row:
        if (comparing) toggle(h.id);
        else if (history.find(h.id))
        {
            selected = h.id;
            detail = h.id;
            detailColumn = Column::Cpu;
            resizeSearch();
        }
        break;
    case Action::Expand:
        if (!expanded.erase(h.id)) expanded.insert(h.id);
        reload();
        break;
    case Action::CompareRow:
        toggle(h.id);
        break;
    case Action::Divider:
    case Action::Seek:
    case Action::Scroll:
        dragging = h.action;
        dragOffset = y-h.r.y;
        SetCapture(hwnd);
        if (dragging == Action::Seek) seek(x);
        break;
    case Action::Compare:
        if (chartsOnly) { chartsOnly=false; resize(); }
        comparing = !comparing;
        break;
    case Action::Focus: focus = focus==h.id ? 0 : h.id; break;
    case Action::Remove: toggle(h.id);break;
    case Action::Clear:
        layers.clear(); legendStart=0; focus=hovered=0; configure();
        break;
    case Action::Density: prefs.Compact = !prefs.Compact;resize();break;
    case Action::Reset: chartsOnly=false; prefs.Split=50;resize();break;
    case Action::Theme: setLight(!light());break;
    case Action::Columns: menu(false,h.r);break;
    case Action::Disks: menu(true,h.r);break;
    case Action::Sensor: chooseCsv();break;
    case Action::Span: changeSpan(static_cast<unsigned>(h.data));break;
    case Action::Panel: chartsOnly=!chartsOnly; resize();break;
    case Action::Cores: selectedCore=h.data;configure();break;
    case Action::Vram: memory=h.data!=0;break;
    case Action::Chart:
    case Action::Plot: expandedChart=h.data;resizeSearch();break;
    case Action::SelectCore:
        if (expandedChart == int(Chart::Cpu)) selectedCore=h.data;
        expandedChart=int(Chart::Cpu);
        configure();resizeSearch();break;
    case Action::CoreBack: selectedCore=CoreGrid;configure();break;
    case Action::Pause:
    case Action::Current:
        paused = h.action==Action::Pause && !paused;
        if (!paused && !history.frames.empty())
        {
            history.select(history.frames.size()-1);
            reload();
        }
        configure();
        break;
    case Action::PageUp:
    case Action::PageDown:
        if (h.data)
            legendStart = std::clamp(legendStart+(h.action==Action::PageUp?-1:1),0,std::max(0,int(layers.size())-1));
        else
            scroll=std::clamp(scroll+(h.action==Action::PageUp?-1:1)*area.visibleRows,0,std::max(0,int(visible.size())-area.visibleRows));
        break;
    case Action::Close: detail=0;expandedChart=-1;resizeSearch();break;
    case Action::Next:
    case Action::Previous:
        if (detail)
        {
            static const Column cols[] = {Column::Cpu,Column::Gpu,Column::PrivateBytes,Column::Io};
            detailColumn = cols[h.data];
        }
        else
        {
            auto current=std::find(ChartOrder.begin(),ChartOrder.end(),static_cast<Chart>(expandedChart));
            if (current==ChartOrder.end()) throw std::logic_error("Unknown dashboard chart");
            const auto index=static_cast<size_t>(current-ChartOrder.begin());
            const auto step=h.action==Action::Next?1:ChartOrder.size()-1;
            expandedChart=int(ChartOrder[(index+step)%ChartOrder.size()]);
        }
        break;
    case Action::Properties:
        if (auto r = history.find(h.id); !r || !r->pid || !SiDashboardProperties(r->pid,r->created))
            MessageBoxW(hwnd,L"进程已退出或 PID 已被复用。",L"监控面板",MB_ICONINFORMATION);
        break;
    default: break;
    }
    redraw();
}

void Panel::clearHover()
{
    hovered=0;
    hoverCore=-1;
    mouseX=mouseY=-1;
    hoverPosition=-1;
}

void Panel::move(int x, int y)
{
    if (dragging == Action::Divider && area.bottom > 8)
    {
        prefs.Split=std::clamp(MulDiv(y-dragOffset,100,area.bottom-8),20,80);
        resize();
        return;
    }
    if (dragging == Action::Seek) { seek(x);return; }
    if (dragging == Action::Scroll)
    {
        scroll=std::clamp(MulDiv(y-area.top-dragOffset,static_cast<int>(visible.size()),area.listHeight),
            0,std::max(0,int(visible.size())-area.visibleRows));
        redraw();
        return;
    }
    auto prev=at(mouseX,mouseY);
    const auto next=at(x,y);
    const auto previousPoint=point();
    mouseX=x;mouseY=y;
    hovered=next.action==Action::Focus ? next.id : 0;
    hoverCore=next.action==Action::SelectCore ? next.data : -1;
    const bool onChart=next.action==Action::Plot || next.action==Action::SelectCore;
    hoverPosition=onChart && next.r.w>1 ?
        std::clamp(double(x-next.r.x)/(next.r.w-1),0.,1.) : -1.;
    if (previousPoint!=point() || prev.action!=next.action || prev.id!=next.id || prev.data!=next.data)
        redraw();
}

void Panel::key(WPARAM code)
{
    if (code==VK_ESCAPE)
    {
        if (detail || expandedChart>=0) act({{},Action::Close},0,0);
        else if (comparing) comparing=false;
        else if (!query.empty()) SetWindowTextW(search,L"");
        else if (chartsOnly) { chartsOnly=false; resize(); }
        else focus=0;
    }
    else if (code==VK_SPACE) act({{},Action::Pause},0,0);
    else if (code=='K' && GetKeyState(VK_CONTROL)<0 && IsWindowVisible(search))
    {
        SetFocus(search);
        SendMessageW(search,EM_SETSEL,0,-1);
    }
    else if (code==VK_LEFT || code==VK_RIGHT)
    {
        if (expandedChart>=0) act({{},code==VK_LEFT?Action::Previous:Action::Next},0,0);
        else if (!detail && !history.frames.empty())
            setCursor(code==VK_LEFT ? (history.cursor ? history.cursor-1:0) : history.cursor+1);
    }
    else if (!detail && expandedChart<0 && !visible.empty())
    {
        auto it=std::find_if(visible.begin(),visible.end(),[&](size_t i){return history.rows[i].id==selected;});
        int i=it==visible.end()?scroll:static_cast<int>(it-visible.begin());
        if (code==VK_UP) --i;
        else if (code==VK_DOWN) ++i;
        else if (code==VK_HOME) i=0;
        else if (code==VK_END) i=int(visible.size())-1;
        else if (code==VK_PRIOR) i-=area.visibleRows;
        else if (code==VK_NEXT) i+=area.visibleRows;
        else if (code==VK_RETURN) { act({{},Action::Row,history.rows[visible[i]].id},0,0);return; }
        else return;
        i=std::clamp(i,0,int(visible.size())-1);
        selected=history.rows[visible[i]].id;
        if (i<scroll) scroll=i;
        if (i>=scroll+area.visibleRows) scroll=i-area.visibleRows+1;
    }
    redraw();
}

LRESULT Panel::message(UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_CREATE:
        search=CreateWindowExW(0,L"EDIT",L"",WS_CHILD|WS_TABSTOP|ES_AUTOHSCROLL,0,0,0,0,
            hwnd,reinterpret_cast<HMENU>(1),GetModuleHandleW(nullptr),nullptr);
        if (!search || !SetWindowSubclass(search,searchProc,1,reinterpret_cast<DWORD_PTR>(this))) return -1;
        SendMessageW(search,EM_SETLIMITTEXT,256,0);
        SendMessageW(search,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"名称、PID 或说明"));
        setLight(light());
        resize();
        return 0;
    case WM_SIZE:
    case WM_DPICHANGED_AFTERPARENT:
        resize();
        return 0;
    case WM_COMMAND:
        if (reinterpret_cast<HWND>(lp)==search && HIWORD(wp)==EN_CHANGE)
        {
            wchar_t text[257]{};
            GetWindowTextW(search,text,ARRAYSIZE(text));
            query=text;scroll=0;reload();
            return 0;
        }
        break;
    case WM_CTLCOLOREDIT:
        if (reinterpret_cast<HWND>(lp)==search)
        {
            auto dc=reinterpret_cast<HDC>(wp);
            auto theme=Theme::get(light());
            SetTextColor(dc,color(theme.ink)); SetBkColor(dc,color(theme.soft));
            return reinterpret_cast<LRESULT>(editBrush);
        }
        break;
    case FrameReady:
        update();return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC dc=BeginPaint(hwnd,&ps);
            try { paint(dc); }
            catch (...) { EndPaint(hwnd,&ps);throw; }
            EndPaint(hwnd,&ps);
        }
        return 0;
    case WM_PRINTCLIENT:
        paint(reinterpret_cast<HDC>(wp));
        return 0;
    case WM_MOUSEMOVE:
        {
            TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT),TME_LEAVE,hwnd,0};
            TrackMouseEvent(&tracking);
            move(MulDiv(GET_X_LPARAM(lp),96,dpi),MulDiv(GET_Y_LPARAM(lp),96,dpi));
        }
        return 0;
    case WM_MOUSELEAVE: clearHover();redraw();return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp)==HTCLIENT)
        {
            auto h=at(mouseX,mouseY);
            auto type=dragging==Action::Divider||h.action==Action::Divider ? IDC_SIZENS :
                h.action==Action::Plot || h.action==Action::SelectCore ? IDC_CROSS :
                h.action==Action::None||h.action==Action::Scroll ? IDC_ARROW : IDC_HAND;
            SetCursor(LoadCursorW(nullptr,type));
            return TRUE;
        }
        break;
    case WM_MOUSEWHEEL:
        wheelRemainder+=GET_WHEEL_DELTA_WPARAM(wp);
        if (int lines=wheelRemainder/WHEEL_DELTA)
        {
            wheelRemainder%=WHEEL_DELTA;
            if (mouseY>=area.cardTop-42 && mouseY<area.cardTop && !layers.empty())
                legendStart=std::clamp(legendStart-lines,0,int(layers.size())-1);
            else if (!detail && expandedChart<0)
                scroll=std::clamp(scroll-3*lines,0,std::max(0,int(visible.size())-area.visibleRows));
            redraw();
        }
        return 0;
    case WM_CONTEXTMENU:
        if (reinterpret_cast<HWND>(wp)!=hwnd) break;
        [[fallthrough]];
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK:
    case WM_RBUTTONUP:
        if (!processMenu(msg,{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)}))
            MessageBoxW(hwnd,L"无法打开进程菜单，请重试。",L"监控面板",MB_ICONERROR);
        return 0;
    case WM_LBUTTONDBLCLK:
    case WM_LBUTTONDOWN:
        {
            SetFocus(hwnd);
            int x=MulDiv(GET_X_LPARAM(lp),96,dpi), y=MulDiv(GET_Y_LPARAM(lp),96,dpi);
            Hit h=at(x,y);
            if (msg==WM_LBUTTONDBLCLK && h.action==Action::Divider) h.action=Action::Reset;
            act(h,x,y);
        }
        return 0;
    case WM_LBUTTONUP:
        if (GetCapture()==hwnd) ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
    case WM_CANCELMODE:
        pressedRow={};
        dragging=Action::None;
        redraw();
        break; // DefWindowProc releases capture on WM_CANCELMODE.
    case WM_KEYDOWN:
        key(wp);return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
}

using namespace dashboard;

extern "C" HWND WINAPI SiDashboardCreate(HWND parent, void** context, const SI_DASH_SETTINGS* settings)
{
    try
    {
        WNDCLASSW wc{};
        wc.hInstance=GetModuleHandleW(nullptr);
        wc.style=CS_DBLCLKS;
        wc.lpfnWndProc=windowProc;
        wc.lpszClassName=DashboardClass;
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return nullptr;

        auto panel=std::make_unique<Panel>(*settings);
        auto child=CreateWindowExW(WS_EX_CONTROLPARENT,DashboardClass,L"监控面板",
            WS_CHILD|WS_CLIPCHILDREN|WS_CLIPSIBLINGS|WS_TABSTOP,0,0,0,0,parent,nullptr,wc.hInstance,panel.get());
        if (!child) return nullptr;
        panel->stream.start(child);
        *context=panel.release();
        return child;
    }
    catch (...) { return nullptr; }
}

extern "C" void WINAPI SiDashboardActive(void* context, BOOL selected)
{
    auto& panel=*static_cast<Panel*>(context);
    panel.active=selected!=FALSE;
    try { panel.configure();panel.resize(); }
    catch (...) { panel.stream.fail(); }
}

extern "C" void WINAPI SiDashboardSettings(void* context, SI_DASH_SETTINGS* settings)
{
    auto& panel=*static_cast<Panel*>(context);
    *settings=panel.prefs;
    settings->SensorCsv=panel.source.c_str();
}

extern "C" void WINAPI SiDashboardDestroy(void* context)
{
    delete static_cast<Panel*>(context);
}

extern "C" BOOL WINAPI SiDashboardListening(void* context, ULONGLONG timestamp)
{
    auto& panel=*static_cast<Panel*>(context);
    return panel.stream.listening() && timestamp-panel.lastPublished.load()>=500;
}

extern "C" void WINAPI SiDashboardPublish(void* context, const SI_DASH_ROW* rows, ULONG count,
    FLOAT cpu, const FLOAT* kernel, const FLOAT* user, ULONG processors, ULONGLONG timestamp)
{
    auto& panel=*static_cast<Panel*>(context);
    if (!SiDashboardListening(context,timestamp)) return;
    panel.lastPublished=timestamp;
    try
    {
        Capture frame;
        frame.time=timestamp;
        frame.system.cpu=cpu*100.;
        frame.logical.reserve(processors);
        if (kernel && user)
            for (ULONG i=0;i<processors;++i)
                frame.logical.push_back((kernel[i]+user[i])*100.);
        frame.processes.reserve(count);
        for (ULONG i=0;i<count;++i)
        {
            const auto& raw=rows[i];
            Process p;
            p.pid=raw.Pid;p.parent=raw.Parent;p.created=raw.Created;p.icon=raw.Icon;
            p.name=raw.Image;p.product=raw.Product;p.company=raw.Company;
            p.description=raw.Description;p.path=raw.FileName;
            p.load.cpu=raw.Cpu*100.;
            p.load.threads=raw.Threads;
            p.load.handles=raw.Handles;
            p.load.commit=static_cast<double>(raw.PrivateBytes);
            p.load.resident=static_cast<double>(raw.WorkingSet);
            p.counters={raw.Read,raw.Write,raw.DiskRead,raw.DiskWrite,raw.Received,raw.Sent,
                raw.HasDisk!=FALSE, raw.HasNetwork!=FALSE};
            frame.processes.push_back(std::move(p));
        }
        if (panel.stream.needOwners()) SiDashboardThreads(&frame,saveOwner);
        panel.stream.submit(std::move(frame));
    }
    catch (...) { panel.stream.fail(); }
}
