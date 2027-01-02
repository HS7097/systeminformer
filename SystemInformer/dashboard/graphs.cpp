// SPDX-License-Identifier: MIT
#include "panel.hpp"

namespace dashboard
{
namespace
{
constexpr PCWSTR names[] = {L"处理器",L"显卡",L"内存",L"磁盘",L"网络",L"功耗",L"已提交",L"句柄数"};
static_assert(ARRAYSIZE(names)==ChartOrder.size());
struct Line
{
    Rgb ink;
    std::vector<double> values;
    bool fill = false, dashed = false;
    double scale = 0;
    int shape = -1;
};

Text valueFor(Chart type, double value)
{
    if (type==Chart::Handles) return digits(value,0);
    if (type==Chart::Power) return unit(value,L" W");
    if (type==Chart::Disk || type==Chart::Network) return bytes(value,true);
    return percent(value);
}

double ceiling(double v)
{
    if (!known(v) || v<=0) return 1;
    double base=std::pow(10.,std::floor(std::log10(v)));
    for (double factor:{1.,1.5,2.,2.5,3.,4.,5.,6.,8.,10.})
        if (factor*base>=v) return factor*base;
    return v;
}

double peak(const std::vector<double>& values)
{
    return values.empty()?Missing:*std::max_element(values.begin(),values.end());
}
Text summary(const std::vector<double>& values, Chart kind, bool byteValues=false)
{
    double total=0;
    int count=0;
    for (double v:values) if (known(v)) {total+=v;count++;}
    if (!count) return L"本时间范围没有可用样本";
    auto print=[&](double v) {return byteValues?bytes(v):valueFor(kind,v);};
    return L"当前  "+print(values.back())+L"      平均  "+print(total/count)+L"      峰值  "+print(peak(values));
}

// Discontinuities represent missing measurements, not zero. Frequency uses
// its own dashed scale; the resource and comparison lines always share a scale.
void plot(Canvas& g, Rect r, const std::vector<Line>& series, double high,
    size_t cursor, bool showCursor, bool mini=false)
{
    if (r.w<5 || r.h<4 || series.empty()) return;
    RECT device=g.pixel(r);
    const float width=float(device.right-device.left),height=float(device.bottom-device.top);
    if (width<=2 || height<=2) return;
    Gdiplus::Graphics graphics(g.dc);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.TranslateTransform(float(device.left),float(device.top));
    float dpi=g.dpi/96.f;
    float offset=std::min(height*.15f,mini?dpi:3*dpi);
    auto xx=[&](size_t i,size_t n) {return n>1?offset+(width-2*offset)*float(i)/float(n-1):width-offset;};
    if (!mini)
    {
        Gdiplus::Pen grid(argb(g.theme.rule),std::max(1.f,dpi*.75f));
        for (int i=0;i<=4;i++)
        {
            float y=offset+(height-2*offset)*i/4;
            graphics.DrawLine(&grid,0.f,y,width,y);
        }
        for (int i=0;i<=8;i++)
        {
            float x=offset+(width-2*offset)*i/8;
            graphics.DrawLine(&grid,x,offset,x,height-offset);
        }
    }
    if (showCursor)
    {
        float x=xx(cursor,series[0].values.size());
        Gdiplus::Pen indicator(argb(g.theme.faint),dpi);
        indicator.SetDashStyle(Gdiplus::DashStyleDot);
        graphics.DrawLine(&indicator,x,0.f,x,height);
    }
    std::vector<Gdiplus::PointF> points;
    for (auto& line:series)
    {
        const double maxValue=line.scale>0?line.scale:std::max(.0001,high);
        const bool app=line.shape>=0;
        auto yy=[&](double v){return height-offset-(height-2*offset)*float(std::clamp(v/maxValue,0.,1.));};
        auto& values=line.values;
        if (values.empty()) continue;
        Gdiplus::Pen pen(argb(line.ink),dpi*(mini?1.f:app?1.85f:line.dashed?1.1f:1.6f));
        pen.SetLineJoin(Gdiplus::LineJoinRound);
        if (line.dashed) pen.SetDashStyle(app?Gdiplus::DashStyleDash:Gdiplus::DashStyleDot);
        points.clear();
        for (size_t i=0;i<=values.size();++i)
        {
            if (i<values.size() && known(values[i]))
            {
                points.emplace_back(xx(i,values.size()),yy(values[i]));
                continue;
            }
            if (points.size()>=2)
            {
                int count=static_cast<int>(points.size());
                if (line.fill)
                {
                    Gdiplus::LinearGradientBrush gradient(Gdiplus::PointF(0,0),
                        Gdiplus::PointF(0,height),argb(line.ink,63),argb(line.ink,8));
                    points.emplace_back(points.back().X,height-offset);
                    points.emplace_back(points.front().X,height-offset);
                    graphics.FillPolygon(&gradient,points.data(),count+2);
                }
                graphics.DrawLines(&pen,points.data(),count);
            }
            else if (points.size()==1)
            {
                Gdiplus::SolidBrush brush(argb(line.ink));
                graphics.FillEllipse(&brush,points[0].X-dpi,points[0].Y-dpi,2*dpi,2*dpi);
            }
            points.clear();
        }
        if (!mini && cursor<values.size() && known(values[cursor]))
        {
            const float radius=dpi*(line.dashed&&!app?1.8f:3.f);
            const float x=xx(cursor,values.size()),y=yy(values[cursor]);
            Gdiplus::SolidBrush marker(argb(line.ink));
            switch (line.shape%4)
            {
            case 1: graphics.FillRectangle(&marker,x-radius,y-radius,2*radius,2*radius); break;
            case 2:
            case 3:
                {
                    Gdiplus::PointF corners[]={{x,y-radius},{x+radius,y},{x,y+radius},{x-radius,y}};
                    if (line.shape%4==3) corners[1].Y=corners[3].Y=y+radius;
                    graphics.FillPolygon(&marker,corners,4);
                }
                break;
            default: graphics.FillEllipse(&marker,x-radius,y-radius,2*radius,2*radius);break;
            }
        }
    }
}

struct Readout
{
    Text value, first, second;
};

Readout reading(const Tick& f, View view)
{
    auto& m=f.system;
    const auto total=f.total(view);
    Readout s{valueFor(view.chart,total),L"",L""};
    switch (view.chart)
    {
    case Chart::Cpu:
        s.first=(view.core>=0?L"C"+std::to_wstring(view.core)+L"  ":Text(L"均频  "))+hz(f.frequency(view));
        s.second=unit(m.cpuTemp,L" °C");
        if (view.core>=0 && size_t(view.core)<m.cores.size())
        {
            const auto& threads=m.cores[view.core].threads;
            s.second.clear();
            for (size_t i=0;i<threads.size();i++)
                s.second+=L" T"+std::to_wstring(i)+L" "+percent(threads[i],0);
        }
        break;
    case Chart::Gpu:
        s.first=L"核心 "+hz(m.gpuMHz)+L"  "+percent(m.gpu);
        s.second=L"显存 "+hz(m.memoryMHz)+L"  "+percent(pct(m.vram,m.vramTotal));
        break;
    case Chart::Memory:
        s.first=bytes(m.ram)+L" / "+bytes(m.ramTotal);
        if (known(m.ram)) s.second=L"可用 "+bytes(m.ramTotal-m.ram);
        break;
    case Chart::Commit:
        s.first=bytes(m.commit)+L" / "+bytes(m.commitLimit);
        if (known(m.commit) && known(m.commitLimit)) s.second=L"余量 "+bytes(m.commitLimit-m.commit);
        break;
    case Chart::Handles:
        break;
    case Chart::Disk:
        if (const auto* disk=m.drive(view.drive))
        {
            s.first=L"读取 "+bytes(disk->read,true);
            s.second=L"写入 "+bytes(disk->write,true);
        }
        else s.first=L"等待磁盘数据";
        break;
    case Chart::Network:
        s.first=L"下载 "+bytes(m.download,true);
        s.second=L"上传 "+bytes(m.upload,true);
        break;
    case Chart::Power:
        s.first=L"CPU "+unit(m.cpuWatts,L" W");
        s.second=L"GPU "+unit(m.gpuWatts,L" W");
        if (!known(total)) s.value=L"暂无合计";
        break;
    case Chart::Count: throw std::logic_error("Unknown dashboard chart");
    }
    return s;
}

template<class Fn>
std::vector<double> samples(const History& h, size_t start, Fn lookup)
{
    std::vector<double> v;
    v.reserve(h.cursor-start+1);
    for (size_t i=start;i<=h.cursor;++i)
        v.push_back(lookup(h.frames[i]));
    return v;
}

Text appReadout(const Tick& tick, Id id, View view)
{
    const Usage* u=tick.get(id);
    if (!u) return L"无样本";
    if (view.chart==Chart::Memory) return bytes(columnValue(Column::WorkingSet,*u));
    if (view.chart==Chart::Commit) return bytes(columnValue(Column::PrivateBytes,*u));
    if (view.chart==Chart::Gpu && view.memory) return bytes(u->vram);
    const auto value=tick.application(id,view);
    if (known(value) && (view.chart==Chart::Power || (view.chart==Chart::Cpu && view.core>=0)))
        return L"≈ "+valueFor(view.chart,value);
    return valueFor(view.chart,value);
}
}

size_t Panel::point() const
{
    if (hoverPosition<0 || history.frames.empty()) return history.cursor;
    size_t from=first();
    return from+static_cast<size_t>(std::llround(hoverPosition*(history.cursor-from)));
}

void Panel::charts(Canvas& g)
{
    const int height=area.bottom-area.cardTop;
    const int gap=height<125?3:area.width>=950?11:6;
    const int width=area.width-2*area.margin+gap;
    const int cols=area.width>=940 || (area.width>=800 && height<265) || height<120 ? 4 :
        area.width>=670 || height<175 ? 3 : 2;
    const int count=int(ChartOrder.size());
    const int rows=(count+cols-1)/cols;
    int index=0;
    for (int row=0;row<rows;++row)
    {
        // In three-column layouts the wider first row gives the CPU/GPU controls room.
        int n=row==0?count-(rows-1)*cols:cols;
        for (int col=0;col<n;++col)
        {
            Rect r{area.margin+width*col/n,area.cardTop+height*row/rows,
                width*(col+1)/n-width*col/n-gap,height*(row+1)/rows-height*row/rows-gap};
            chart(g,r,viewFor(ChartOrder[index++]),false);
        }
    }
}

void Panel::chart(Canvas& g, Rect r, View view, bool large)
{
    if (r.h<22 || r.w<85) return;
    auto k=view.chart;
    const int kind=int(k);
    auto& t=g.theme;
    Rgb primary=t.plots[kind];
    if (!large)
    {
        g.box(r,t.paper,r.contains(mouseX,mouseY)?blend(primary,t.line,.5):t.line,9);
        hit(r,Action::Chart,0,kind);
        if (r.h<38 || r.w<150)
        {
            Text label=names[kind];
            if (!history.frames.empty())
            {
                auto value=valueFor(k,history.frames[point()].total(view));
                if (g.width(label+L"  "+value,11,true)<=r.w-8) label+=L"  "+value;
            }
            g.text(r.inset(4,0),label,primary,11,true,DT_CENTER);
            return;
        }
    }
    auto inner=r.inset(r.w>340?13:8,r.h>120?9:4);
    const int y=inner.y;
    const int head=inner.h<80?19:26;
    int right=inner.right();
    g.fill({inner.x,y+(head-13)/2,3,13},primary);
    g.text({inner.x+8,y,53,head},names[kind],t.ink,inner.w<250?12:14,true);
    int x=inner.x+58;
    auto mode=[&](PCWSTR label,Action action,bool on,int data) {
        int w=inner.w<250?31:40;
        button(g,{x,y+1,w,head-2},label,action,on,0,data);
        x+=w+3;
    };
    if (inner.w>=175 && k==Chart::Cpu)
    {
        mode(L"总览",Action::Cores,view.core==AllCores,AllCores);
        mode(L"分核",Action::Cores,view.core==CoreGrid,CoreGrid);
    }
    if (inner.w>=175 && k==Chart::Gpu)
    {
        mode(L"核心",Action::Vram,!memory,0);
        mode(L"显存",Action::Vram,memory,1);
    }
    if (history.frames.empty()) return;
    auto& f=history.frames[point()];
    auto& system=f.system;
    auto info=reading(f,view);
    if ((k==Chart::Memory || k==Chart::Commit) && !layers.empty() && inner.w>=250)
        info.value=L"全机 "+info.value;
    if (k==Chart::Disk && !system.disks.empty())
    {
        Text title=L"全部";
        if (auto item=system.drive(view.drive); item && view.drive!=AllDisks)
            title=item->label;
        int width=std::min(105,std::max(44,inner.w-190));
        button(g,{x,y+1,width,head-2},title+L" ▾",Action::Disks,drive!=AllDisks);
        x+=width+2;
    }
    int valueFont = inner.w>=335 ? 20 : inner.w<235 ? 13 : 16;
    while (valueFont>10 && g.width(info.value,valueFont,true)>right-x) --valueFont;
    g.text({x,y,right-x,head},info.value,t.ink,valueFont,true,DT_RIGHT);
    const bool grid=k==Chart::Cpu && view.core==CoreGrid;
    Text caption;
    if (k==Chart::Cpu)
    {
        caption=std::to_wstring(system.cores.size())+L" 核心";
        if (large) caption=system.cpuName+L"  ·  "+caption;
        if (grid && hoverCore>=0 && size_t(hoverCore)<system.cores.size())
        {
            auto& core=system.cores[hoverCore];
            info.first=L"C"+std::to_wstring(hoverCore)+L"  "+hz(core.mhz);
            info.second=percent(core.busy);
        }
    }
    else if (k==Chart::Gpu)
        caption=large?system.gpuName+L"  ·  "+bytes(system.vram)+L" / "+bytes(system.vramTotal)+L"  ·  "+unit(system.gpuTemp,L" °C"):
            bytes(system.vram)+L" / "+bytes(system.vramTotal);
    else if (k==Chart::Disk)
    {
        if (auto d=system.drive(drive); d && known(d->busy)) caption=L"活动时间 "+percent(d->busy);
        else caption=L"物理磁盘";
    }
    else if (k==Chart::Memory) caption=layers.empty()?L"物理内存":L"应用：私有工作集";
    else if (k==Chart::Commit) caption=layers.empty()?L"系统提交量":L"应用：私有字节";
    else if (k==Chart::Handles) caption=L"系统总数";
    else if (k==Chart::Network) caption=L"物理网卡";
    else if (known(f.total(view))) caption=L"CPU + GPU";
    else if (&f!=&history.frames.back() && known(history.frames.back().total(view)))
        caption=L"此时尚无功耗合计";
    else if (!system.powerStatus.empty()) caption=system.powerStatus;
    else caption=known(system.cpuWatts)?L"缺少显卡功耗":L"请选择传感器日志";

    int top=y+head;
    const int font=inner.w<325?11:12;
    const bool counter=k==Chart::Memory || k==Chart::Commit || k==Chart::Handles;
    if (counter)
    {
        const int space=right-x-g.width(info.value,valueFont,true)-6;
        if (g.width(caption,font)>space && !layers.empty() && k!=Chart::Handles)
            caption=k==Chart::Memory?L"私有工作集":L"私有字节";
        g.text({x,y,space,head},caption,t.muted,font);
    }
    bool pair=k==Chart::Network || k==Chart::Power || k==Chart::Disk;
    auto secondary=k==Chart::Power?t.plots[0]:k==Chart::Network?t.plots[1]:t.plots[2];
    if (k!=Chart::Handles && (large || inner.h>=(counter && !layers.empty()?84:58)))
    {
        int split=counter?std::min(inner.w,g.width(info.first,font)+6):inner.w/2;
        g.text({inner.x,top,split,18},info.first,pair?primary:t.muted,font);
        if (!counter || g.width(info.second,font)<=inner.w-split)
            g.text({inner.x+split,top,inner.w-split,18},info.second,pair?secondary:t.muted,font,false,DT_RIGHT);
        top+=18;
    }
    auto tracks=orderedLayers();
    int avail=right;
    View key=view;
    if (grid && hoverCore>=0) key.core=hoverCore;
    auto namedValue=[&](Rect item, const Layer& layer, int size) {
        auto ink=seriesInk(layer,t);
        g.point(item.x+7,item.midY(),ink,layer.shape);
        Text value=appReadout(f,layer.id,key);
        int width=g.width(value,size,true)+8;
        int room=item.w-18-width;
        Text name=layer.name;
        if (g.width(name,size)>room)
            if (auto row=history.find(layer.id); row && !row->isGroup())
                name=L"PID "+std::to_wstring(row->pid);
        g.text({item.x+18,item.y,room,item.h},name,t.muted,size);
        g.text({item.right()-width,item.y,width,item.h},value,ink,size,true,DT_RIGHT);
    };
    if (counter && !large)
    {
        // Keep the same prioritized application visible on both memory cards.
        const int room=inner.bottom()-top-(inner.h>=132?17:0)-std::max(22,inner.h/3);
        int count=std::min(int(tracks.size()),std::clamp(room/18,0,2));
        for (int i=0;i<count;++i)
        {
            Rect item{inner.x,top,inner.w,18};
            if (i==count-1 && count<int(tracks.size()))
            {
                Text extra=L"+"+std::to_wstring(tracks.size()-count);
                g.text(item,extra,t.faint,font,false,DT_RIGHT);
                item.w-=g.width(extra,font)+8;
            }
            namedValue(item,*tracks[i],font);
            top+=18;
        }
    }
    else if (!counter && ((inner.h>=92 && !grid) || large))
    {
        if (!large)
        {
            int count=std::min<int>(int(tracks.size()),std::max(1,inner.w/110));
            if (count<int(tracks.size()))
            {
                avail-=29;
                g.text({avail,top,29,17},L"+"+std::to_wstring(tracks.size()-count),t.faint,11,false,DT_RIGHT);
            }
            for (int i=count-1;i>=0;--i)
            {
                auto& layer=*tracks[i];
                Text value=appReadout(f,layer.id,key);
                int span=g.width(value,font,true)+19;
                if (avail-span<inner.x) break;
                avail-=span;
                g.point(avail+5,top+8,seriesInk(layer,t),layer.shape,3);
                g.text({avail+13,top,span-12,17},value,seriesInk(layer,t),font,true);
            }
        }
        if (k==Chart::Power && !known(f.total(view)) && !known(history.frames.back().total(view)))
            hit({inner.x,top,avail-inner.x,18},Action::Sensor);
        g.text({inner.x,top,avail-inner.x,17},caption,t.muted,font);
        top+=18;
    }

    auto start=first();
    auto sample=[&](auto fn){return samples(history,start,fn);};
    int bottom=inner.bottom();
    if (large ? bottom-top>=50 : !grid && inner.h>=132)
    {
        bottom-=17;
        g.text({inner.x,bottom,70,17},timeAt(start),t.faint,11);
        g.text({right-70,bottom,70,17},timeAt(history.cursor),t.faint,11,false,DT_RIGHT);
        if (inner.w>200)
            g.text({inner.x+68,bottom,inner.w-136,17},hoverPosition>=0?timeAt(point()):
                k==Chart::Cpu||k==Chart::Gpu?L"虚线 · 频率":k==Chart::Power?L"虚线 · 估算":L"",
                t.muted,11,false,DT_CENTER);
    }
    if (large && bottom-top>=60)
    {
        auto totals=sample([&](const Tick& tick){return tick.total(view);});
        bottom-=27;
        g.text({inner.x,bottom,inner.w,27},summary(totals,k),t.ink,13,true);
        int cols=std::max(1,inner.w/255),n=0;
        int maxLines=std::min(std::max(1,(inner.h-130)/45),(bottom-top-30)/25);
        bottom-=std::min(maxLines,(int(tracks.size())+cols-1)/cols)*25;
        for (const auto* layer:tracks)
        {
            int col=n%cols,row=n/cols;
            if (row>=maxLines) break;
            Rect item{inner.x+col*inner.w/cols,bottom+row*25,inner.w/cols-4,24};
            // Hover changes drawing priority, not the identity beneath the pointer.
            if (int(tracks.size())<=maxLines*cols) layer=&layers[n];
            namedValue(item,*layer,12);
            hit(item,Action::Focus,layer->id);
            ++n;
        }
    }
    Rect graph{inner.x,top+2,inner.w,bottom-top-2};
    if (graph.h<5) return;
    if (grid)
    {
        coreGrid(g,graph,large);
        return;
    }
    hit(graph,Action::Plot,0,kind);
    std::vector<Line> lines;
    auto curve=[&](auto fn, Rgb ink) { lines.push_back({ink,sample(fn),true}); };
    if (k==Chart::Power)
    {
        curve([](const Tick& tick){return tick.system.cpuWatts;},primary);
        curve([](const Tick& tick){return tick.system.gpuWatts;},secondary);
    }
    else if (k==Chart::Network)
    {
        curve([](const Tick& tick){return tick.system.download;},primary);
        curve([](const Tick& tick){return tick.system.upload;},secondary);
    }
    else if (k==Chart::Disk)
    {
        for (bool read:{true,false})
            curve([&](const Tick& tick) {
                auto d=tick.system.drive(drive);
                return d?(read?d->read:d->write):Missing;
            },read?primary:secondary);
    }
    else curve([&](const Tick& tick){return tick.total(view);},primary);

    const bool autoScale=pair || k==Chart::Handles;
    double high=autoScale?0.:100.;
    bool have=false;
    for (auto& line:lines)
    {
        high=std::max(high,peak(line.values));
        if (known(peak(line.values))) have=true;
    }
    if (k==Chart::Cpu || k==Chart::Gpu)
    {
        auto clocks=sample([&](const Tick& tick){return tick.frequency(view);});
        double freqMax=std::max(1000.,ceiling(peak(clocks)*1.03));
        lines.push_back({t.muted,std::move(clocks),false,true,freqMax});
    }
    for (auto it=tracks.rbegin();it!=tracks.rend();++it)
    {
        const auto& layer=**it;
        auto vals=sample([&](const Tick& tick){return tick.application(layer.id,view);});
        high=std::max(high,peak(vals));
        lines.push_back({seriesInk(layer,t),std::move(vals),false,k==Chart::Power,0,int(layer.shape)});
    }
    plot(g,graph,lines,autoScale?ceiling(high*1.05):high,point()-start,hoverPosition>=0);
    if (!have)
        g.text(graph,k==Chart::Power?L"连接硬件传感器":L"等待有效样本",t.muted,12,false,DT_CENTER);
}

void Panel::coreGrid(Canvas& g, Rect r, bool large)
{
    auto& t=g.theme;
    const auto& cores=history.frames[point()].system.cores;
    auto count=static_cast<int>(cores.size());
    if (!count)
    {
        g.text(r,L"无处理器拓扑数据",t.muted,12,false,DT_CENTER);
        return;
    }
    int cols=std::clamp(int(std::ceil(std::sqrt(count*r.w/double(std::max(1,r.h))*0.30))),1,count);
    if (count==16) cols=r.w>=690 && r.h<158?8:4;
    int rows=(count+cols-1)/cols;
    int gap=large?6:2;
    const auto start=first();
    const auto tracks=orderedLayers();
    // The expanded grid uses one MHz scale so that equal heights on
    // different cores mean the same clock. Keep tiny overview cells clear.
    double maxMHz=0;
    if (large)
    {
        for (size_t i=start;i<=history.cursor;++i)
            for (const auto& core:history.frames[i].system.cores)
                if (known(core.mhz)) maxMHz=std::max(maxMHz,core.mhz);
    }
    const double scaleMHz=std::max(1000.,ceiling(maxMHz*1.03));
    for (int j=0;j<count;++j)
    {
        int col=j%cols,row=j/cols;
        Rect cell{r.x+col*(r.w+gap)/cols,r.y+row*(r.h+gap)/rows,
            (r.w+gap)/cols-gap,(r.h+gap)/rows-gap};
        if (cell.w<=1 || cell.h<=1) continue;
        g.box(cell,t.paper,j==hoverCore?t.accent:t.line,3);
        hit(cell,Action::SelectCore,0,j);
        auto ink=t.plots[(j/8)%2];
        auto view=viewFor(Chart::Cpu);
        view.core=j;
        bool caption=cell.h>=36;
        Rect chart=cell.inset(2,1);
        if (caption) {chart.y+=17;chart.h-=17;}
        std::vector<Line> lines;
        auto load=samples(history,start,[&](const Tick& f){return f.total(view);});
        lines.push_back({ink,std::move(load),true});
        if (maxMHz>0)
        {
            auto clocks=samples(history,start,[&](const Tick& f){return f.frequency(view);});
            lines.push_back({t.muted,std::move(clocks),false,true,scaleMHz});
        }
        for (auto it=tracks.rbegin();it!=tracks.rend();++it)
        {
            const auto& layer=**it;
            auto values=samples(history,start,[&](const Tick& f){return f.application(layer.id,view);});
            lines.push_back({seriesInk(layer,t),std::move(values),false,false,0,int(layer.shape)});
        }
        plot(g,chart,lines,100,point()-start,hoverPosition>=0,true);
        int font=cell.h>=20?11:9;
        Rect label{cell.x+4,cell.y,cell.w-8,caption?18:cell.h};
        if (label.w>29) g.text(label,L"C"+std::to_wstring(j),t.ink,font,true);
        if (label.w>63)
            g.text(label,percent(cores[j].busy,0),t.ink,font,true,DT_RIGHT);
        if (label.w>=91)
            g.text(label,label.w>122?hz(cores[j].mhz):unit(cores[j].mhz/1000.,L"G",2),t.muted,font,false,DT_CENTER);
    }
}

void Panel::details(Canvas& g)
{
    int w=area.width;
    int x=area.margin;
    const int bottom=area.bottom;
    auto& t=g.theme;
    g.fill({0,0,w,bottom},t.paper);
    button(g,{x,8,72,28},L"‹  返回",Action::Close);
    if (history.frames.empty()) return;
    auto& f=history.frames[point()];
    if (detail)
    {
        const auto* r=history.find(detail);
        if (!r)
        {
            g.text({x,55,w-2*x,32},L"该进程已经退出，或应用组已不存在。",t.muted);
            return;
        }
        g.text({x+86,5,w-2*x-250,34},r->name,t.ink,17,true);
        if (r->pid) button(g,{w-x-110,8,108,28},L"原生进程属性",Action::Properties, false,r->id);
        // A pointer may be over a sample from before this process started.
        const auto* u=f.get(detail);
        const Text threads=u ? std::to_wstring(u->threads)+L" 线程" : L"此时无样本";
        g.text({x,43,w-x*2,24},(r->pid?L"PID "+std::to_wstring(r->pid):std::to_wstring(r->children.size())+L" 个进程")+
            L"  ·  "+threads+L"   "+r->description,t.muted);
        constexpr Column columns[]={Column::Cpu,Column::Gpu,Column::PrivateBytes,Column::Io};
        const Text labels[]={L"CPU",L"GPU",L"私有字节",L"I/O 速率"};
        int left=x;
        int chosen=0;
        for(int i=0;i<4;++i)
        {
            int size=i>=2?80:59;
            button(g,{left,76,size,28},labels[i],Action::Next,columns[i]==detailColumn,0,i);
            if (columns[i]==detailColumn) chosen=i;
            left+=size+6;
        }
        bool narrow=w<545;
        button(g,{narrow?x:w-x-120,narrow?110:76,120,28},tracked(detail)?L"移除对比":L"加入八图对比",
            Action::CompareRow,tracked(detail)!=nullptr,detail);
        auto start=first();
        auto v=samples(history,start,[&](const Tick& frame){
            auto m=frame.get(detail);
            return m?columnValue(detailColumn,*m):Missing;
        });
        double high=ceiling(peak(v)*1.08);
        auto type=chosen<2?Chart::Cpu:Chart::Disk;
        g.text({x,bottom-40,w-2*x,34},summary(v,type,chosen==2),t.ink,13,true);
        Rect graph{x,narrow?150:118,w-2*x,bottom-(narrow?221:189)};
        const auto ink=t.plots[chosen==2?int(Chart::Commit):chosen];
        plot(g,graph,{{ink,std::move(v),true}},high,point()-start,hoverPosition>=0);
        g.text({x,graph.bottom(),w-2*x,20},timeAt(start),t.faint,11);
        g.text({x,graph.bottom(),w-2*x,20},timeAt(history.cursor),t.faint,11,false,DT_RIGHT);
        auto current=u?columnValue(detailColumn,*u):Missing;
        g.text({x+64,graph.bottom(),w-2*x-128,20},timeAt(point())+L"  "+(chosen<2?percent(current,2):bytes(current,chosen==3)),
            t.ink,12,true,DT_CENTER);
        // A process graph has no deeper view when clicked.
        hit(graph,Action::Plot,0,-1);
        return;
    }
    auto kind=static_cast<Chart>(expandedChart);
    auto view=viewFor(kind);
    g.text({x+92,4,w-2*x-290,35},Text(names[expandedChart])+L"趋势",t.ink,16,true);
    int right=w-x;
    for (unsigned seconds:{120u,60u,30u})
    {
        right-=50;
        Text value=seconds==30?L"30 秒":seconds==60?L"1 分":L"2 分";
        button(g,{right,8,46,28},value,Action::Span,prefs.Span==seconds,0,seconds);
    }
    chart(g,{x,46,w-2*x,bottom-108},view,true);
    Text note;
    switch (kind)
    {
    case Chart::Cpu:
        note=selectedCore==CoreGrid?L"点击核心查看线程、频率与占用。应用分核值按采样估算。":
            L"百分比为使用率；灰色虚线为独立刻度的频率。";
        break;
    case Chart::Gpu: note=L"按显卡标识匹配引擎；共享显存可能在多个进程中重复计数。";break;
    case Chart::Memory: note=L"全机为已用物理内存；应用为表中「内存」（私有工作集）。曲线按物理容量计算占比。";break;
    case Chart::Commit: note=L"全机为系统提交量；应用为表中「私有字节」。曲线按系统提交上限计算占比。";break;
    case Chart::Handles: note=L"全机和应用均为句柄数量。应用组显示组内各进程的句柄数之和。";break;
    case Chart::Disk: note=L"应用为物理读写合计；选择单个磁盘需要可用的 ETW 采样。";break;
    case Chart::Network: note=L"全机统计物理网卡；应用收发口径可能包含虚拟接口。";break;
    case Chart::Power: note=L"仅 CPU 封装与显卡之和；应用按占比分摊估算，不是墙插功率。";break;
    case Chart::Count: throw std::logic_error("Unknown dashboard chart");
    }
    if (kind==Chart::Power)
        button(g,{x,bottom-60,130,24},L"连接传感器日志…",Action::Sensor);
    const int indent=kind==Chart::Power?140:0;
    g.text({x+indent,bottom-60,w-x*2-indent,22},note,t.muted,12);
    button(g,{x,bottom-33,78,25},L"‹ 上一项",Action::Previous);
    button(g,{w-78-x,bottom-33,78,25},L"下一项 ›",Action::Next);
    g.text({x+84,bottom-33,w-2*x-168,25},f.system.sensorStatus,t.muted,11,false,DT_CENTER);
}
}
