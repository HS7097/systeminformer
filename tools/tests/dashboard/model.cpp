// SPDX-License-Identifier: MIT
#include "../../../SystemInformer/dashboard/model.hpp"
#include "../../../SystemInformer/dashboard/palette.hpp"
#include "../../../SystemInformer/dashboard/readings.hpp"
#include <cassert>
#include <iostream>

using namespace dashboard;

static Process task(unsigned pid, uint64_t since, std::wstring exe, double cpu)
{
    Process p;
    p.name = exe;
    p.pid = pid;
    p.created = since;
    p.path = L"\\Device\\Volume\\Editor\\" + exe;
    p.company = L"Example";
    p.product = L"Editor";
    p.load.cpu = cpu;
    p.load.gpu = cpu / 2;
    p.load.resident = 128;
    p.load.vram = 64;
    p.load.threads = 4;
    p.counters.diskValid = true;
    p.counters.netValid = true;
    return p;
}

static void replay()
{
    Capture a;
    a.time = 5000;
    a.system.ramTotal = 1024;
    a.system.vramTotal = 1024;
    a.system.cpu = 50;
    a.system.cpuWatts = 40;
    a.system.gpuWatts = 60;
    a.system.disks.push_back({7, L"SSD", 50, 100, 25});
    a.diskSampled = true;
    a.processes = {task(11, 100, L"Editor.exe", 12), task(12, 101, L"Worker.exe", 8),
        task(21, 102, L"Editor.exe", 0)};
    a.processes[2].path = L"\\Device\\Other\\Editor.exe";
    a.attribution[11].cores[1] = 45;
    a.attribution[11].disks[7] = 50;
    a.attribution[12].cores[1] = 10;
    a.attribution[12].disks[7] = 100;

    History h;
    h.push(a);
    assert(h.processes == 3);
    assert(h.rows.size() == 5);
    Id group = h.rows[3].id;
    Id child = h.rows[0].id;
    assert(!known(h.frames.back().get(group)->io));
    a.processes[0].counters.read += 1000;
    a.processes[1].counters.write += 3000;
    a.processes[1].counters.diskWrite += 200;
    a.processes[1].counters.receive += 800;
    a.time += 2000;
    h.push(a);
    assert(h.frames.size() == 2);
    const Tick& now = h.frames.back();
    const auto* u = now.get(group);
    assert(u && u->cpu == 20 && u->gpu == 10 && u->io == 2000 && u->resident == 256);
    assert(u->threads == 8 && u->net == 400 && u->disk == 100);
    assert(now.application(group, { Chart::Power }) == 76);
    assert(now.application(group, { Chart::Memory }) == 25);
    assert(now.application(group, { Chart::Gpu, AllCores, true }) == 12.5);
    assert(now.application(group, { Chart::Cpu, 1 }) == 55);
    assert(now.application(group, { Chart::Disk, AllCores, false, 7 }) == 150);
    assert(!known(now.application(group, { Chart::Disk, AllCores, false, 3 })));
    assert(h.filter(true, L"", Column::Cpu, true, {}).size() == 2);
    assert(h.filter(true, L"", Column::Cpu, true, {group}).size() == 4);
    auto search = h.filter(true, L"12", Column::Cpu, true, {});
    assert(search.size() == 2 && h.rows[search[1]].pid == 12);
    assert(h.filter(false, L"editor", Column::Pid, false, {}).size() == 2);

    // PID reuse and a warm-up tick must never inherit another process's rate.
    a.processes[0].created = 500;
    a.time += 2000;
    h.push(a);
    assert(h.rows[0].id != child && !h.frames.back().get(child));
    assert(!known(h.frames.back().get(h.rows[0].id)->io));
    assert(h.frames.front().get(child)->cpu == 12);
    h.select(0);
    assert(h.find(child) && h.find(child)->created == 100);
    assert(h.find(group)->children.size() == 2);
    h.select(2);
    assert(!h.find(child));
    assert(h.find(group)->children.size() == 2);
    assert(!known(rate(1, 10, 1000)));
    for (int i = 0; i < 150; i++)
    {
        a.time += 1000;
        h.push(a);
    }
    assert(h.frames.size() == 121);
    assert(h.first(30) == 90);
    assert(h.first(60) == 60);
    a.time += 60000;
    h.push(a);
    assert(h.frames.size() == 1 && !known(h.frames.back().get(group)->io));
}

static void sensors()
{
    auto values = parseCsv(L"Time,\"CPU, package|CPU 封装功率 [W]\",GPU 功率 [W],Core 3 频率 (perf #4) [MHz],显存频率 [MHz]",
        L"12:30:00,48.1,70.4,4182.0,1783.0");
    assert(values.cpuWatts == 48.1 && values.gpuWatts == 70.4);
    assert(values.clocks.at(3) == 4182 && values.vramMHz == 1783);
    auto regional = parseCsv(L"Time;CPU Package Power [W];GPU Temperature [C]", L"07:28;34,2;60,1");
    assert(regional.cpuWatts == 34.2 && regional.gpuTemp == 60.1);
    assert(!parseCsv(L"Time;CPU PPT [W]",L"07:28;bad").any());
    assert(!parseCsv(L"Time;CPU PPT [W]",L"07:28;\"12").any());
    Tick unknown;
    unknown.system.cpuWatts = 0;
    assert(!known(unknown.total({Chart::Power})));
    assert(!known(unknown.total({Chart::Memory})));
    assert(!known(unknown.total({Chart::Cpu, 10})));
    assert(!known(unknown.application(5,{Chart::Disk})));
}

static void colors()
{
    Histogram icon;
    for (int i = 0; i < 80; i++)
    {
        icon.add({255,255,255},0);
        icon.add({90,160,247},1);
    }
    for (int i = 0; i < 15; i++) icon.add({241,98,58},1);
    auto colors = icon.palette();
    assert(colors.size() == 2);
    const auto first = seriesColor(colors,{},false);
    const auto other = seriesColor(colors,{first},false);
    assert(first.b > first.r && other.r > other.b);
    assert((brightness(first)+.05)/.05 >= 4.5);
    assert(1.05/(brightness(seriesColor(colors,{},true))+.05) >= 4.5);
}

int main()
{
    sensors();
    colors();
    replay();
    std::cout << "Grouping, rates, attribution, filtering, PID reuse, history: pass\n";
}
