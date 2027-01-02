// SPDX-License-Identifier: MIT
#include "panel.hpp"
#include <stdexcept>
#include <ctime>
#include <cwchar>

namespace dashboard
{
void Panel::dropBuffer()
{
    if (buffer && previousBitmap) SelectObject(buffer,previousBitmap);
    if (bitmap) DeleteObject(bitmap);
    if (buffer) DeleteDC(buffer);
    buffer = nullptr;
    bitmap = nullptr;
    previousBitmap = nullptr;
}

void Panel::paint(HDC dest)
{
    RECT rc{};
    GetClientRect(hwnd,&rc);
    if (!dest || !rc.right || !rc.bottom) return;
    if (runtimeError)
    {
        FillRect(dest,&rc,reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        SetTextColor(dest,RGB(255,200,150));
        SetBkMode(dest,TRANSPARENT);
        DrawTextW(dest,L"监控面板绘制失败，请查看原生进程树。",-1,&rc,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        return;
    }
    if (!buffer || bufferWidth!=rc.right || bufferHeight!=rc.bottom)
    {
        dropBuffer();
        buffer = CreateCompatibleDC(dest);
        bitmap = CreateCompatibleBitmap(dest,rc.right,rc.bottom);
        if (!buffer || !bitmap)
        {
            dropBuffer();
            throw std::runtime_error("Unable to allocate dashboard surface");
        }
        previousBitmap = SelectObject(buffer,bitmap);
        bufferWidth=rc.right;
        bufferHeight=rc.bottom;
    }
    Canvas g(fonts,buffer,dpi,light());
    g.fill({0,0,area.width+1,area.height+1},g.theme.back);
    draw(g);
    BitBlt(dest,0,0,rc.right,rc.bottom,buffer,0,0,SRCCOPY);
}

void Panel::hit(Rect r, Action action, Id id, int data)
{
    if (r.w>0 && r.h>0) hits.push_back({r,action,id,data});
}

Hit Panel::at(int x, int y) const
{
    for (auto it=hits.rbegin();it!=hits.rend();++it)
        if (it->r.contains(x,y)) return *it;
    return {};
}

void Panel::button(Canvas& g, Rect r, const Text& title, Action action, bool on, Id id, int data)
{
    const auto& t=g.theme;
    const bool over=r.contains(mouseX,mouseY);
    const auto bg=on?t.tint:over?blend(t.paper,t.muted,.12):t.paper;
    g.box(r,bg,on?blend(t.accent,bg,.36):t.line,5);
    g.text(r.inset(3,0),title,on?t.accent:t.ink,12,on,DT_CENTER);
    hit(r,action,id,data);
}

const Icon* Panel::image(unsigned index)
{
    if (!index || index==MAXDWORD) return nullptr;
    auto found=icons.find(index);
    if (found!=icons.end()) return &found->second;
    // Bound live icon handles independently of process count/churn.
    if (icons.size()>=192) icons.erase(icons.begin());
    auto& item=icons[index];
    item.image=SiDashboardIcon(index);
    if (item.image) item.palette=iconColors(item.image);
    return &item;
}

const Layer* Panel::tracked(Id id) const
{
    for (auto& s:layers) if (id==s.id) return &s;
    return nullptr;
}

std::vector<const Layer*> Panel::orderedLayers() const
{
    std::vector<const Layer*> orderList;
    const auto priority=hovered?hovered:focus;
    if (auto firstItem=tracked(priority)) orderList.push_back(firstItem);
    for (auto& item:layers) if (item.id!=priority) orderList.push_back(&item);
    return orderList;
}

Rgb Panel::seriesInk(const Layer& s, const Theme& theme) const
{
    auto priority=hovered?hovered:focus;
    auto ink=s.pen(light());
    return priority && s.id!=priority ? blend(ink,theme.paper,.67) : ink;
}

void Panel::draw(Canvas& g)
{
    hits.clear();
    if (area.width<400 || area.height<240)
    {
        g.text({8,0,area.width-16,area.height},L"请放大监控面板",g.theme.ink,14,false,DT_CENTER);
        return;
    }
    if (expandedChart>=0 || detail)
        details(g);
    else
    {
        if (!chartsOnly)
        {
            toolbar(g);
            table(g);
            Rect grip{0,area.divider,area.width,8};
            g.fill(grip,g.theme.soft);
            g.fill({0,grip.y,grip.w,1},g.theme.line);
            g.fill({0,grip.bottom()-1,grip.w,1},g.theme.line);
            g.fill({grip.midX()-25,grip.y+3,50,2},
                grip.contains(mouseX,mouseY)||dragging==Action::Divider?g.theme.accent:g.theme.faint);
            hit(grip,Action::Divider);
        }
        compareBar(g);
        charts(g);
    }
    footer(g);
}

void Panel::toolbar(Canvas& g)
{
    auto& t=g.theme;
    int w=area.width, y=area.stripe;
    g.fill({0,0,w,y},t.paper);
    int x=area.margin;
    auto tab=[&](const Text& text, int width, bool on, Action action) {
        Rect r{x,0,width,y};
        g.text(r,text,on?t.accent:t.muted,13,on,DT_CENTER);
        if (on) g.fill({x,y-3,width,3},t.accent);
        hit(r,action);
        x+=width+10;
    };
    tab(L"按应用分组  "+std::to_wstring(history.rows.size()-history.processes),121,grouped,Action::Group);
    tab(L"进程  "+std::to_wstring(history.processes),72,!grouped,Action::Processes);

    if (w>=490)
    {
        int left=w>=850?267:215;
        int width=std::clamp(w-left-(w>=850?383:105),106,440);
        g.box({left,7,width,32},t.soft,t.line);
        if (width>=176) g.text({left+7,7,30,32},L"搜索",t.muted,12,false,DT_CENTER);
        if (width>=232)
        {
            Rect shortcut{left+width-55,13,47,20};
            g.box(shortcut,t.paper,t.line,4);
            g.text(shortcut,L"Ctrl+K",t.muted,11,false,DT_CENTER);
        }
    }
    int right=w-area.margin;
    auto tool=[&](Text label,int width,Action action,bool on=false) {
        right-=width;
        button(g,{right,9,width,28},label,action,on);
        right-=7;
    };
    tool(L"列 / 选项",74,Action::Columns);
    if (w>=850)
    {
        tool(light()?L"纯黑":L"浅色",53,Action::Theme);
        tool(L"均分布局",75,Action::Reset);
        tool(prefs.Compact?L"标准":L"紧凑",52,Action::Density,prefs.Compact!=0);
        tool(L"传感器",63,Action::Sensor,!source.empty());
    }
}

void Panel::table(Canvas& g)
{
    auto& t=g.theme;
    const int w=area.width, top=area.top;
    const int barWidth=visible.size()>static_cast<size_t>(area.visibleRows)?10:0;
    const int right=w-barWidth;
    g.fill({0,area.stripe,w,area.header},t.soft);
    g.fill({0,top,w,area.listHeight},t.paper);
    g.fill({0,area.stripe,w,1},t.line);
    g.fill({0,top-1,w,1},t.line);

    // Fit the enabled columns, keeping the current sort key and the working set
    // visible as the window narrows. Temporary omissions never change the mask.
    std::array<int,static_cast<size_t>(Column::Count)> widths{};
    auto columnWidth=[&](Column id) -> int& { return widths[static_cast<size_t>(id)]; };
    const int padding=right<850?6:10;
    int remaining=right;
    for (const auto& column:TableColumns)
    {
        if (!(prefs.Columns & columnBit(column.id))) continue;
        columnWidth(column.id)=right<850?column.narrow:column.width;
        remaining-=columnWidth(column.id);
    }
    const int minName=std::clamp(right/4,136,188);
    for (auto id:{Column::Description,Column::Threads,Column::Io,Column::Pid,
        Column::Handles,Column::Gpu,Column::PrivateBytes,Column::Cpu})
    {
        if (remaining>=minName) break;
        if (id!=order) remaining+=std::exchange(columnWidth(id),0);
    }
    if (columnWidth(Column::Description) && remaining>320)
    {
        int extra=(remaining-320)/2;
        columnWidth(Column::Description)+=extra;
        remaining-=extra;
    }
    const int nameWidth=remaining;
    columnWidth(Column::Name)=nameWidth;
    int x=0;
    for (const auto& column:TableColumns)
    {
        const auto id=column.id;
        if (!columnWidth(id)) continue;
        Rect r{x,area.stripe+1,columnWidth(id),area.header-2};
        bool sorted=order==id;
        if (sorted) g.fill(r,t.tint);
        Text name=id==Column::Name?(grouped?L"应用名称":L"进程名称"):column.title;
        if (sorted) name+=descending?L" ↓":L" ↑";
        g.text(r.inset(padding,0),name,sorted?t.accent:t.muted,12,sorted,
            id==Column::Name || id==Column::Description?DT_LEFT:DT_RIGHT);
        hit(r,Action::Header,0,static_cast<int>(id));
        x+=r.w;
    }
    if (history.frames.empty() || visible.empty())
    {
        g.text({10,top,w-20,area.listHeight},history.frames.empty()?L"正在读取进程…":L"没有匹配的应用或进程",
            t.muted,14,false,DT_CENTER);
        return;
    }
    auto& current=history.frames[history.cursor];
    for (int position=0;position<area.visibleRows && scroll+position<int(visible.size());++position)
    {
        const auto& row=history.rows[visible[scroll+position]];
        const auto& load=current.loads.at(row.id);
        const auto* track=tracked(row.id);
        int y=top+position*area.row;
        Rect line{0,y,right,area.row};
        const bool hot=line.contains(mouseX,mouseY);
        Rgb bg=row.id==selected?t.tint:hot?blend(t.paper,t.accent,.09):grouped&&!row.isGroup()?t.soft:t.paper;
        g.fill(line,bg);
        g.fill({0,line.bottom()-1,right,1},t.rule);
        if (track) g.fill({0,line.y,3,line.h-1},track->pen(light()));
        auto targets=std::make_shared<std::vector<SI_DASH_TARGET>>();
        if (row.isGroup())
        {
            targets->reserve(row.children.size());
            for (auto index:row.children)
            {
                const auto& child=history.rows[index];
                targets->push_back({child.pid,child.created});
            }
        }
        else targets->push_back({row.pid,row.created});
        hits.push_back({line,Action::Row,row.id,0,std::move(targets)});
        int start=area.margin;
        if (row.isGroup())
        {
            if (row.children.size()>1)
            {
                Rect expand{start-6,y,23,area.row};
                g.text(expand,expanded.count(row.id)?L"▾":L"▸",t.muted,15,false,DT_CENTER);
                hit(expand,Action::Expand,row.id);
            }
            start+=18;
        }
        else if (grouped) start+=34;
        if (auto ico=image(row.icon); ico && ico->image)
            g.icon({start,line.midY()-9,18,18},ico->image);
        else
            g.box({start+2,line.midY()-7,14,14},t.tint,t.accent,3);
        start+=25;
        Text title=row.name;
        if (row.children.size()>1) title+=L" ("+std::to_wstring(row.children.size())+L")";
        g.text({start,y,nameWidth-start-32,area.row},title,track?track->pen(light()):t.ink,13,row.isGroup());
        if (hot || comparing || track)
        {
            Rect check{nameWidth-29,y,28,area.row};
            if (track) g.point(check.midX(),check.midY(),track->pen(light()),track->shape,5);
            else g.text(check,L"＋",t.accent,15,true,DT_CENTER);
            hit(check,Action::CompareRow,row.id);
        }

        x=nameWidth;
        for (const auto& column:TableColumns)
        {
            const auto id=column.id;
            if (id==Column::Name || !columnWidth(id)) continue;
            Rect r{x,y,columnWidth(id),area.row};
            Text text;
            if (id==Column::Pid) text=row.pid?std::to_wstring(row.pid):L"—";
            else if (id==Column::Threads) text=std::to_wstring(load.threads);
            else if (id==Column::Description) text=row.description;
            else
            {
                auto value=columnValue(id,load);
                if (!known(value)) text=L"—";
                else if (id==Column::Cpu || id==Column::Gpu) text=value<.005?L"0%":percent(value,2);
                else if (id==Column::Handles) text=digits(value,0);
                else text=bytes(value,id==Column::Io);
                if (value>0 && column.scale>0)
                {
                    int width=int((r.w-12)*std::min(1.,value/column.scale));
                    if (width>1)
                    {
                        Rgb fill=blend(bg,t.plots[static_cast<size_t>(column.chart)],light()?.13:.22);
                        g.box({r.right()-6-width,y+4,width,area.row-8},fill,fill,3);
                    }
                }
            }
            bool secondary=id==Column::Pid || id==Column::Description || text==L"—" || text==L"0%";
            g.text(r.inset(padding,0),text,secondary?t.muted:t.ink,13,false,id==Column::Description?DT_LEFT:DT_RIGHT);
            x+=r.w;
        }
    }
    if (barWidth)
    {
        int height=area.listHeight;
        int handle=std::max(15,MulDiv(height,area.visibleRows,static_cast<int>(visible.size())));
        int y=top+MulDiv(height-handle,scroll,static_cast<int>(visible.size())-area.visibleRows);
        g.box({right+2,y,barWidth-4,handle},t.faint,t.faint,3);
        hit({right,top,barWidth,y-top},Action::PageUp);
        hit({right,y,barWidth,handle},Action::Scroll);
        hit({right,y+handle,barWidth,top+height-y-handle},Action::PageDown);
    }
}

void Panel::compareBar(Canvas& g)
{
    int y=area.cardTop-42;
    int left=area.margin;
    int right=area.width-area.margin;
    auto& t=g.theme;
    if (area.width>920)
    {
        g.text({left,y,80,42},L"硬件监控",t.ink,15,true);
        left+=86;
    }
    button(g,{right-54,y+7,54,28},chartsOnly?L"还原":L"展开",Action::Panel);
    right-=62;
    for (unsigned seconds:{120u,60u,30u})
    {
        right-=48;
        const Text label=seconds==30?L"30 秒":seconds==60?L"1 分":L"2 分";
        button(g,{right,y+7,46,28},label,Action::Span,seconds==prefs.Span,0,seconds);
    }
    right-=7;
    Text count=layers.empty()?L"":L" "+std::to_wstring(layers.size());
    button(g,{left,y+7,94,28},comparing?L"完成选择":L"应用对比"+count,Action::Compare,comparing);
    left+=101;
    if (layers.empty())
    {
        g.text({left,y,right-left,42},comparing?L"点选上方多行加入对比":L"选取应用或 PID，叠加八张图",t.muted,12);
        return;
    }
    button(g,{right-27,y+7,27,28},L"×",Action::Clear);
    right-=32;
    if (legendStart)
    {
        button(g,{left,y+7,20,28},L"‹",Action::PageUp,false,0,1);
        left+=25;
    }
    for (int i=legendStart;i<int(layers.size());++i)
    {
        const auto& s=layers[i];
        int room=right-left;
        bool more=i+1<int(layers.size());
        int width=std::min(g.width(s.name,12)+54,165);
        if (room<width+(more?24:0) && room<94)
        {
            if (i>legendStart && more) button(g,{left,y+7,20,28},L"›",Action::PageDown,false,0,1);
            break;
        }
        width=std::min(width,room-(more?28:2));
        Rect chip{left,y+7,width,28};
        auto ink=s.pen(light());
        g.box(chip,t.paper,focus==s.id||hovered==s.id?ink:t.line);
        g.point(left+13,y+21,ink,s.shape);
        g.text({left+24,y+7,width-45,28},s.name,ink,12,true);
        hit(chip,Action::Focus,s.id);
        Rect close{chip.right()-22,y+8,22,25};
        g.text(close,L"×",t.muted,13,false,DT_CENTER);
        hit(close,Action::Remove,s.id);
        left+=width+6;
        if (more && right-left<98)
        {
            button(g,{left,y+7,20,28},L"›",Action::PageDown,false,0,1);
            break;
        }
    }
}

Text Panel::timeAt(size_t offset, bool withDate) const
{
    if (history.frames.empty()) return L"";
    // Use monotonic time for deltas, but always display the time recorded
    // with the sample, including when the machine clock changes during review.
    auto wall = std::chrono::system_clock::to_time_t(history.frames[offset].wallClock);
    std::tm local{};
    wchar_t label[48]{};
    if (localtime_s(&local, &wall) != 0 ||
        !std::wcsftime(label, ARRAYSIZE(label), withDate ? L"%Y-%m-%d %H:%M:%S" : L"%H:%M:%S", &local))
        return L"—";
    return label;
}

void Panel::footer(Canvas& g)
{
    auto& t=g.theme;
    int y=area.bottom,left=area.margin;
    g.fill({0,y,area.width,36},t.paper);
    g.fill({0,y,area.width,1},t.line);
    button(g,{left,y+5,69,26},paused?L"继续":L"暂停",Action::Pause);
    left+=79;
    if (history.frames.empty() || stream.hasFailed() || captureFailed)
    {
        const bool error=stream.hasFailed()||captureFailed;
        g.text({left,y,area.width-left,36},error?L"采样失败，面板已停止。":L"等待首个样本…",
            error?t.plots[5]:t.muted,12);
        return;
    }
    auto moment=point();
    Text time=(paused?L"回看 ":moment!=history.cursor?L"对照 ":L"实时 ")+timeAt(moment);
    g.text({left,y,126,36},time,t.muted,12);
    left+=115;
    int right=area.width-area.margin;
    button(g,{right-56,y+5,56,26},L"最新",Action::Current);
    right-=68;
    if (area.width>=840)
    {
        auto note=history.frames[history.cursor].system.sensorStatus;
        if (note.empty()) note=L"空格暂停 · 拖动时间轴回看";
        int width=std::min(area.width/3,g.width(note,12)+12);
        g.text({right-width,y,width,36},note,t.muted,12,false,DT_RIGHT);
        right-=width+12;
    }
    int length=std::max(10,right-left);
    int pos=history.frames.size()>1 ? MulDiv(length,int(history.cursor),int(history.frames.size()-1)) : length;
    g.fill({left,y+17,length,3},t.line);
    g.fill({left,y+17,pos,3},t.accent);
    g.point(left+pos,y+18,t.accent,0,5);
    hit({left,y+5,length,26},Action::Seek);
}
}
