// SPDX-License-Identifier: MIT
// Hidden native test host. Only generated fixtures are rendered to images.
#include "../../../SystemInformer/dashboard/panel.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>

using namespace dashboard;

extern "C" HICON WINAPI SiDashboardIcon(ULONG)
{
    return CopyIcon(LoadIconW(nullptr,IDI_APPLICATION));
}
extern "C" BOOL WINAPI SiDashboardProperties(DWORD, ULONG64) { return FALSE; }
extern "C" void WINAPI SiDashboardThreads(void*,SI_DASH_THREAD_CALLBACK) {}

using Targets = std::vector<std::pair<DWORD,ULONG64>>;
static struct
{
    unsigned calls = 0;
    HWND owner = nullptr;
    POINT point{};
    Targets targets;
    std::function<void()> onShow;
} menu;

// Substitute the host: never open a real process or execute any menu command.
extern "C" BOOL WINAPI SiDashboardProcessMenu(HWND owner, const SI_DASH_TARGET* targets, ULONG count, POINT point)
{
    ++menu.calls;
    menu.owner=owner;
    menu.point=point;
    if (menu.onShow) menu.onShow(); // A modal menu can pump a repaint before consuming its targets.
    menu.targets.clear();
    for (ULONG i=0;i<count;++i) menu.targets.emplace_back(targets[i].Pid,targets[i].Created);
    return TRUE;
}

static Capture fixture(int step, Millis start)
{
    Capture f;
    f.time=start+1000ull*step;
    static const auto epoch = std::chrono::system_clock::now() - std::chrono::seconds(121);
    f.wallClock = epoch + std::chrono::seconds(step);
    auto& s=f.system;
    const double angle=step*.24;
    s.cpu=37+14*std::sin(angle)+8*std::cos(2.3*angle);
    s.gpu=29+11*std::sin(1.6*angle)+7*std::cos(3.1*angle);
    s.ramTotal=32768*MiB;
    s.ram=(15000+step*30+300*std::sin(angle))*MiB;
    s.commitLimit=49152*MiB;
    s.commit=(25000+step*16+1100*std::cos(angle*.55))*MiB;
    s.handles=25000+step*6+std::round(800*std::sin(angle));
    s.vramTotal=8192*MiB;
    s.vram=(3800+850*std::cos(angle))*MiB;
    s.cpuMHz=4030+320*std::cos(angle);
    s.gpuMHz=1890+122*std::sin(angle);
    s.memoryMHz=1800+35*std::cos(angle);
    s.cpuTemp=55+8*std::sin(angle);
    s.gpuTemp=47+4*std::cos(angle);
    s.cpuWatts=37+s.cpu;
    s.gpuWatts=55+1.8*s.gpu;
    s.cpuName=L"测试处理器";
    s.gpuName=L"测试显示适配器";
    s.download=(1+std::abs(3*std::sin(angle)))*MiB;
    s.upload=(2+std::cos(1.7*angle))*MiB;
    s.disks={{AllDisks,L"全部磁盘",(20+6*std::sin(angle))*MiB,(12+7*std::cos(angle))*MiB,50},
        {0,L"磁盘 0",10*MiB,5*MiB,35}};
    for (int i=0;i<16;++i)
    {
        const auto usage=std::clamp(s.cpu+21*std::sin(i+angle),1.,97.);
        s.cores.push_back({usage,s.cpuMHz+13*i,{usage-1,usage+1}});
    }
    for (int i=0;i<1000;++i)
    {
        Process p;
        p.pid=100+i;
        p.created=100+i;
        p.name=i<4?L"Editor.exe":i<6?L"Render.exe":L"Worker"+std::to_wstring(i/3)+L".exe";
        p.product=i<4?L"文档编辑器":i<6?L"渲染器":L"";
        p.company=L"Demo";
        p.description=L"演示进程";
        p.path=L"\\Volume\\Programs\\"+p.name;
        p.icon=1+i%4;
        p.load.cpu=i<4?s.cpu*.08:i<6?s.cpu*.22:0.016;
        p.load.gpu=i<4?s.gpu*.06:i<6?s.gpu*.30:0.;
        p.load.resident=(i<4?516.:i<6?684.:3.)*MiB;
        p.load.commit=(i<4?800.:i<6?2200.+step*2:4.)*MiB;
        p.load.handles=i<4?210:i<6?1300+step:8;
        p.load.vram=i<6?s.vram*.1:0;
        p.load.threads=4;
        p.counters.diskValid=p.counters.netValid=true;
        p.counters.read=p.counters.diskRead=uint64_t(step)*(i<6?1048576u:1024u);
        p.counters.receive=uint64_t(step)*(i<6?256000:16);
        if (i<6) for (unsigned j=0;j<16;j++) f.attribution[p.pid].cores[j]=s.cores[j].busy*.08;
        f.processes.push_back(std::move(p));
    }
    return f;
}

struct Surface
{
    HDC dc;
    HBITMAP image;
    HGDIOBJ original;
    int width, height;

    Surface(HWND hwnd,int w,int h) : width(w), height(h)
    {
        SetWindowPos(hwnd,nullptr,0,0,w,h,SWP_NOZORDER|SWP_NOACTIVATE);
        HDC screen=GetDC(hwnd);
        dc=CreateCompatibleDC(screen);
        image=CreateCompatibleBitmap(screen,w,h);
        ReleaseDC(hwnd,screen);
        if (!dc || !image) throw std::runtime_error("No drawing surface");
        original=SelectObject(dc,image);
    }

    void render(Panel& panel)
    {
        SendMessageW(panel.hwnd,WM_PRINTCLIENT,reinterpret_cast<WPARAM>(dc),PRF_CLIENT);
        if (panel.runtimeError || panel.hits.size()<5)
            throw std::runtime_error("No interactive panel");
    }
    void save(PCWSTR filename)
    {
        const CLSID png={0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
        SelectObject(dc,original);
        {
            Gdiplus::Bitmap screenshot(image,nullptr);
            if (screenshot.Save(filename,&png)!=Gdiplus::Ok)
                throw std::runtime_error("PNG write failed");
        }
        SelectObject(dc,image);
    }
    ~Surface()
    {
        SelectObject(dc,original);DeleteObject(image);DeleteDC(dc);
    }
};

static void testSensorLog()
{
    namespace fs = std::filesystem;
    const auto folder = fs::absolute(L"sensor-fixture");
    if (!fs::create_directory(folder)) throw std::runtime_error("Expected a clean fixture folder");
    const auto selected = folder / L"sample-20010101-120000-1234abcd.csv";
    const auto current = folder / L"sample-20010102-120000-cdef3456.csv";
    const auto other = folder / L"another-20010102-120000-1234abcd.csv";
    const auto fixed = folder / L"fixed.csv";
    auto write = [](const fs::path& file, const char* text) {
        std::ofstream stream(file, std::ios::binary);
        stream.exceptions(std::ios::failbit | std::ios::badbit);
        stream << text;
        stream.close();
    };
    auto expire = [](const fs::path& file) {
        fs::last_write_time(file, fs::file_time_type::clock::now() - std::chrono::minutes(2));
    };
    write(selected, "Time,\"Test, CPU|CPU 封装功率 [W]\",GPU Power [W]\r\n1,45,80\r\n2,60,");
    SensorLog log;
    Machine live;
    live.gpuWatts = 50;
    log.apply(selected.wstring(), live);
    assert(live.cpuWatts == 45 && live.gpuWatts == 50 && live.powerStatus.empty());

    expire(selected);
    write(current, "Time;CPU Package Power [W]\n1;72,5\n");
    write(other, "Time,CPU Package Power [W]\n1,99\n");
    Machine rotated;
    log.apply(selected.wstring(), rotated);
    assert(rotated.cpuWatts == 72.5 && rotated.powerStatus.empty());
    fs::remove(selected);
    Machine restarted;
    SensorLog{}.apply(selected.wstring(), restarted);
    assert(restarted.cpuWatts == 72.5);

    expire(current);
    Machine stopped;
    log.apply(selected.wstring(), stopped);
    assert(!known(stopped.cpuWatts) && stopped.powerStatus.find(L"30") != std::wstring::npos);
    Machine missing;
    SensorLog{}.apply(selected.wstring(), missing);
    assert(!known(missing.cpuWatts) && !missing.powerStatus.empty());
    write(fixed, "Time,GPU Power [W]\n1,16\n");
    Machine partial;
    log.apply(fixed.wstring(), partial);
    assert(!known(partial.cpuWatts) && partial.gpuWatts == 16 && partial.powerStatus.find(L"CPU") != std::wstring::npos);
    fs::remove(fixed);
    fs::remove(current);
    fs::remove(other);
    fs::remove(folder);
    std::cout << "CSV selection, rotation, partial row, stale and missing samples: OK" << std::endl;
}

static int testWindow()
{
    testSensorLog();
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    HWND parent=CreateWindowExW(0,L"STATIC",L"Test",WS_OVERLAPPEDWINDOW,
        0,0,1600,950,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if (!parent) return 1;
    SI_DASH_SETTINGS settings{50,0,60,0,255,L"selected.csv"};
    void* instance=nullptr;
    HWND child=SiDashboardCreate(parent,&instance,&settings);
    if (!child || !instance) return 2;
    auto& panel=*static_cast<Panel*>(instance);
    assert(panel.source == L"selected.csv");
    SI_DASH_SETTINGS saved{};
    SiDashboardSettings(instance,&saved);
    assert(panel.source == saved.SensorCsv);
    assert(saved.Columns==DefaultColumns);
    panel.source.clear();
    SiDashboardSettings(instance,&saved);
    assert(saved.SensorCsv && !*saved.SensorCsv);
    const auto start=GetTickCount64();
    for (int i=0;i<121;++i) panel.history.push(fixture(i,start));
    panel.reload();
    Surface s(child,1380,960);
    s.render(panel);
    assert(panel.grouped && panel.visible.size()>300 && panel.visible.size()<500);
    assert(panel.area.divider*2+8==panel.area.bottom);
    assert(panel.timeAt(panel.first()) != panel.timeAt(panel.history.cursor));
    assert(panel.timeAt(panel.first()).size() == 8);
    auto find=[&](Action action,int data=INT_MIN) {
        for (auto& item:panel.hits)
            if (item.action==action && (data==INT_MIN || item.data==data)) return item;
        throw std::runtime_error("Missing action "+std::to_string(static_cast<int>(action)));
    };
    auto click=[&](Hit h) {
        std::cout<<"Check action "<<static_cast<int>(h.action)<<", mode "<<h.data<<std::endl;
        int x=MulDiv(h.r.midX(),panel.dpi,96);
        int y=MulDiv(h.r.midY(),panel.dpi,96);
        SendMessageW(child,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(x,y));
        SendMessageW(child,WM_LBUTTONUP,0,MAKELPARAM(x,y));
        s.render(panel);
    };
    auto checkCards=[&] {
        std::set<int> kinds, rows;
        std::vector<Rect> cards;
        for (const auto& item:panel.hits)
        {
            if (item.action!=Action::Chart) continue;
            assert(item.data>=0 && item.data<int(Chart::Count));
            kinds.insert(item.data);
            const auto r=item.r;
            assert(r.x>=0 && r.right()<=panel.area.width);
            assert(r.y>=panel.area.cardTop && r.bottom()<=panel.area.bottom);
            for (const auto& other:cards)
                assert(other.right()<=r.x || other.x>=r.right() || other.bottom()<=r.y || other.y>=r.bottom());
            cards.push_back(r);
            rows.insert(r.y);
        }
        assert(kinds.size()==8 && cards.size()==kinds.size());
        if (panel.area.width>=1024) assert(rows.size()==2);
        auto ram=find(Action::Chart,int(Chart::Memory)).r;
        auto commit=find(Action::Chart,int(Chart::Commit)).r;
        assert(ram.y==commit.y && ram.right()<commit.x);
    };
    const auto initial=panel.visible.size();
    click(find(Action::Expand));
    assert(panel.visible.size()>initial);
    click(find(Action::Expand));
    assert(panel.visible.size()==initial);
    click(find(Action::Compare));
    click(find(Action::Row));
    auto first=panel.layers.at(0).id;
    for (auto item:panel.hits)
    {
        if (item.action==Action::Row && item.id!=first)
        {
            click(item);break;
        }
    }
    click(find(Action::Compare));
    assert(panel.layers.size()==2);
    assert(!(panel.layers[0].dark==panel.layers[1].dark));
    assert(GetPixel(s.dc,1,1)==RGB(0,0,0));
    checkCards();
    s.save(L"overview.png");
    const auto editorId=panel.layers[1].id;
    auto working=find(Action::Header,int(Column::WorkingSet));
    assert(working.r.right()==find(Action::Header,int(Column::PrivateBytes)).r.x);
    click(working);
    assert(panel.order==Column::WorkingSet && panel.descending && find(Action::Row).id==editorId);
    click(working);
    assert(!panel.descending && find(Action::Row).id!=editorId);
    click(find(Action::Header,int(Column::PrivateBytes)));
    assert(panel.order==Column::PrivateBytes && find(Action::Row).id==first);
    click(find(Action::Header,int(Column::Handles)));
    assert(panel.order==Column::Handles && find(Action::Row).id==first);
    panel.setColumns(DefaultColumns & ~columnBit(Column::Handles));
    assert(panel.order==Column::Cpu && panel.descending);
    panel.setColumns(DefaultColumns);
    panel.reload();
    s.render(panel);

    click(find(Action::Plot,int(Chart::Commit)));
    assert(panel.expandedChart==int(Chart::Commit));
    s.save(L"commit.png");
    click(find(Action::Previous));
    assert(panel.expandedChart==int(Chart::Memory));
    click(find(Action::Close));
    click(find(Action::Plot,int(Chart::Handles)));
    assert(panel.expandedChart==int(Chart::Handles));
    s.save(L"handles.png");
    click(find(Action::Next));
    assert(panel.expandedChart==int(Chart::Cpu));
    SendMessageW(child,WM_KEYDOWN,VK_LEFT,0);
    s.render(panel);
    assert(panel.expandedChart==int(Chart::Handles));
    click(find(Action::Close));
    click(find(Action::Processes));
    assert(panel.visible.size()==1000);
    SetWindowTextW(panel.search,L"Editor");
    s.render(panel);
    assert(panel.visible.size()==4);
    SetWindowTextW(panel.search,L"");
    s.render(panel);
    click(find(Action::Group));
    click(find(Action::Cores,CoreGrid));
    assert(panel.selectedCore==CoreGrid);
    click(find(Action::SelectCore,3));
    assert(panel.expandedChart==int(Chart::Cpu));
    s.save(L"cores.png");
    auto cell=find(Action::SelectCore,7);
    panel.move(cell.r.midX(),cell.r.midY());
    s.render(panel);
    const auto midway=panel.point();
    assert(panel.hoverCore==7 && midway>panel.first() && midway<panel.history.cursor);
    cell=find(Action::SelectCore,11);
    panel.move(cell.r.midX(),cell.r.midY());
    assert(panel.hoverCore==11 && panel.point()==midway && !panel.paused);
    s.render(panel);
    click(find(Action::SelectCore,7));
    assert(panel.selectedCore==7);
    click(find(Action::Close));
    click(find(Action::Vram,1));
    assert(panel.memory);
    click(find(Action::Theme));
    assert(panel.light());
    s.save(L"light.png");

    auto h=find(Action::Plot,int(Chart::Gpu));
    panel.move(h.r.midX(),h.r.midY());
    auto point=panel.point();
    assert(point<panel.history.cursor);
    auto hovered=panel.history.frames[point].time;
    auto incoming = fixture(121,start);
    incoming.processes[0].created = 500;
    panel.history.push(std::move(incoming));
    panel.reload();
    s.render(panel);
    assert(!panel.paused && panel.history.frames[panel.point()].time>hovered);
    panel.detail = panel.history.rows[0].id;
    panel.hoverPosition = 0;
    assert(!panel.history.frames[panel.point()].get(panel.detail));
    s.render(panel);
    click(find(Action::Close));
    panel.clearHover();
    panel.key(VK_SPACE);
    assert(panel.paused);
    panel.key(VK_LEFT);
    assert(panel.history.cursor+2==panel.history.frames.size());
    panel.key(VK_SPACE);
    assert(!panel.paused && panel.history.cursor+1==panel.history.frames.size());

    auto divider=find(Action::Divider);
    panel.act(divider,divider.r.x,divider.r.y);
    panel.move(10,268);
    SendMessageW(child,WM_LBUTTONUP,0,MAKELPARAM(10,268));
    assert(panel.prefs.Split<40);
    panel.act({{},Action::Reset},0,0);
    assert(panel.prefs.Split==50);

    DWORD objects=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
    for (int i=0;i<50;i++)
    {
        panel.scroll=i*5;
        s.render(panel);
    }
    DWORD after=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
    std::cout<<"1000 processes, 121 samples; GDI: "<<objects<<" -> "<<after<<std::endl;
    assert(after<=objects+8);

    auto rightClick=[&](Rect r, const Targets& expected, std::function<void()> whileHeld={}) {
        const auto calls=menu.calls;
        POINT screen{MulDiv(r.midX(),panel.dpi,96),MulDiv(r.midY(),panel.dpi,96)};
        const auto pos=MAKELPARAM(screen.x,screen.y);
        if (!ClientToScreen(child,&screen)) throw std::runtime_error("Menu coordinate conversion failed");
        SendMessageW(child,WM_RBUTTONDOWN,MK_RBUTTON,pos);
        assert(menu.calls==calls);
        if (whileHeld) whileHeld();
        SendMessageW(child,WM_RBUTTONUP,0,pos);
        assert(!panel.runtimeError && !panel.detail && GetCapture()!=child);
        if (expected.empty()) assert(menu.calls==calls);
        else
        {
            assert(menu.calls==calls+1 && menu.owner==child && menu.targets==expected);
            assert(menu.point.x==screen.x && menu.point.y==screen.y);
        }
    };
    click(find(Action::Group));
    rightClick(find(Action::Header).r,{});
    rightClick(find(Action::Scroll).r,{});
    rightClick(find(Action::Row).r,{},[&] { SendMessageW(child,WM_CANCELMODE,0,0); });
    rightClick(find(Action::Expand).r,{{104,104},{105,105}});
    rightClick(find(Action::CompareRow).r,{{104,104},{105,105}});
    assert(panel.expanded.empty() && panel.layers.size()==2);
    click(find(Action::Expand));
    auto secondChild=find(Action::Row).r;
    secondChild.y+=2*secondChild.h;
    rightClick(secondChild,{{105,105}});
    click(find(Action::Expand));
    SetWindowTextW(panel.search,L"Worker333.exe");
    s.render(panel);
    rightClick(find(Action::Row).r,{{1099,1099}});

    // Searching a child PID shows a filtered tree, but the group still denotes every member.
    SetWindowTextW(panel.search,L"103");
    s.render(panel);
    const auto editor=find(Action::Row).r;
    auto match=editor;
    match.y+=match.h;
    rightClick(match,{{103,103}});
    // Same group ID, replaced PID: update before mouse-down, repaint while held and again in the menu.
    auto replacement=fixture(122,start);
    replacement.processes[0].created=0x100000001ull;
    panel.history.push(std::move(replacement));
    panel.reload();
    menu.onShow=[&] { SetWindowTextW(panel.search,L"Render"); s.render(panel); };
    rightClick(editor,{{100,500},{101,101},{102,102},{103,103}},[&] { s.render(panel); });
    menu.onShow={};

    click(find(Action::Processes));
    SetWindowTextW(panel.search,L"100");
    s.render(panel);
    const Targets current{{100,0x100000001ull}};
    rightClick(find(Action::Row).r,current);
    const auto calls=menu.calls;
    SendMessageW(child,WM_CONTEXTMENU,reinterpret_cast<WPARAM>(child),MAKELPARAM(menu.point.x,menu.point.y));
    assert(menu.calls==calls+1 && menu.targets==current);
    SendMessageW(child,WM_CONTEXTMENU,reinterpret_cast<WPARAM>(child),-1);
    assert(menu.calls==calls+2 && menu.targets==current);
    panel.key(VK_LEFT);
    s.render(panel);
    rightClick(find(Action::Row).r,{{100,500}});
    panel.key(VK_SPACE);
    SetWindowTextW(panel.search,L"");
    s.render(panel);
    click(find(Action::Header,int(Column::Pid)));
    SendMessageW(child,WM_MOUSEWHEEL,MAKEWPARAM(0,-WHEEL_DELTA),0);
    s.render(panel);
    assert(panel.scroll==3);
    rightClick(find(Action::Row).r,{{103,103}});
    std::cout<<"Process menu hits, groups, filtering, scrolling, PID reuse and modal refresh: OK"<<std::endl;

    for (auto [w,hgt]:{std::pair{560,760},std::pair{800,600},std::pair{860,820},
        std::pair{1024,720},std::pair{1920,1040}})
    {
        Surface sizes(child,w,hgt);
        sizes.render(panel);
        checkCards();
    }
    std::cout<<"Working set, private bytes, handles, eight charts and navigation: OK"<<std::endl;
    SiDashboardDestroy(instance);
    DestroyWindow(parent);
    std::cout<<"Native UI, overlays, scale, timeline and handle checks passed"<<std::endl;
    return 0;
}

int main()
{
    try
    {
        return testWindow();
    }
    catch (const std::exception& ex)
    {
        std::cerr << "Window test failed: " << ex.what() << std::endl;
        return 1;
    }
}
