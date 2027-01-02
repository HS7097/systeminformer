// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <cwctype>
#include <deque>
#include <map>
#include <numeric>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace dashboard
{
using Id = uint64_t;
using Millis = uint64_t;
constexpr double Missing = -1.0;
constexpr double MiB = 1024.0 * 1024.0;
constexpr unsigned AllDisks = ~0u;
constexpr int AllCores = -1;
constexpr int CoreGrid = -2;

inline bool known(double v) { return v >= 0 && std::isfinite(v); }
inline double pct(double x, double total)
{
    return known(x) && total > 0 ? 100.0 * x / total : Missing;
}
inline double sum(double x, double y)
{
    return known(x) && known(y) ? x + y : Missing;
}
inline double rate(uint64_t current, uint64_t previous, Millis elapsed)
{
    return elapsed && current >= previous ? (current - previous) * 1000.0 / elapsed : Missing;
}
inline std::wstring lower(std::wstring s)
{
    for (wchar_t& c : s)
        c = static_cast<wchar_t>(std::towlower(c));
    return s;
}
inline std::wstring folder(const std::wstring& path)
{
    const auto slash = path.find_last_of(L"\\/");
    return slash == path.npos ? std::wstring() : path.substr(0, slash);
}

struct Counters
{
    uint64_t read = 0, write = 0, diskRead = 0, diskWrite = 0, receive = 0, send = 0;
    bool diskValid = false, netValid = false;
};

// Percentages, bytes, bytes/s and counts. Unknown values never masquerade as zero.
struct Usage
{
    double cpu = Missing, gpu = Missing, resident = Missing, vram = Missing;
    double commit = Missing, io = Missing, disk = Missing, net = Missing;
    double handles = Missing;
    unsigned threads = 0;

    void accumulate(const Usage& next)
    {
        auto add = [](double& dst, double src) {
            if (known(src)) dst = (known(dst) ? dst : 0.0) + src;
        };
        add(cpu, next.cpu); add(gpu, next.gpu); add(resident, next.resident);
        add(vram, next.vram); add(commit, next.commit); add(io, next.io);
        add(disk, next.disk); add(net, next.net); add(handles, next.handles);
        threads += next.threads;
    }
};

struct Process
{
    unsigned pid = 0, parent = 0, icon = 0;
    uint64_t created = 0;
    std::wstring name, product, company, path, description;
    Counters counters;
    Usage load;
};

struct Core
{
    double busy = Missing, mhz = Missing;
    std::vector<double> threads;
};
struct Drive
{
    unsigned number = AllDisks;
    std::wstring label;
    double read = Missing, write = Missing, busy = Missing;
};

struct Machine
{
    double cpu = Missing, cpuMHz = Missing, cpuTemp = Missing;
    double gpu = Missing, gpuMHz = Missing, gpuTemp = Missing;
    double vram = Missing, vramTotal = Missing, memoryMHz = Missing;
    double ram = Missing, ramTotal = Missing;
    double commit = Missing, commitLimit = Missing, handles = Missing;
    double cpuWatts = Missing, gpuWatts = Missing;
    double download = Missing, upload = Missing;
    std::vector<Core> cores;
    std::vector<Drive> disks;
    std::wstring cpuName, gpuName, sensorStatus, powerStatus;
    uint64_t gpuKey = 0;
    const Drive* drive(unsigned n) const
    {
        for (auto& d : disks) if (d.number == n) return &d;
        return nullptr;
    }
};

// Optional scheduler/disk samples. The monitor retains totals only, not events.
struct Attribution
{
    std::map<unsigned, double> cores;
    std::map<unsigned, double> disks;
    void merge(const Attribution& a)
    {
        for (auto& [i, v] : a.cores) cores[i] += v;
        for (auto& [i, v] : a.disks) disks[i] += v;
    }
};
struct Capture
{
    Millis time = 0;
    std::chrono::system_clock::time_point wallClock = std::chrono::system_clock::now();
    Machine system;
    std::vector<Process> processes;
    std::vector<double> logical;
    std::unordered_map<unsigned, unsigned> owners;
    std::unordered_map<unsigned, Attribution> attribution;
    bool diskSampled = false;
};

struct Row
{
    Id id = 0;
    unsigned pid = 0, icon = 0;
    uint64_t created = 0;
    std::wstring name, description;
    std::vector<size_t> children;
    bool isGroup() const { return !children.empty(); }
};

enum class Chart { Cpu, Gpu, Memory, Disk, Network, Power, Commit, Handles, Count };
struct View
{
    Chart chart = Chart::Cpu;
    int core = AllCores;
    bool memory = false;
    unsigned drive = AllDisks;
};

struct Tick
{
    Millis time = 0;
    std::chrono::system_clock::time_point wallClock;
    Machine system;
    std::unordered_map<Id, Usage> loads;
    // Links are cheap to retain; names and descriptions are interned once per lifetime.
    std::vector<std::pair<Id, Id>> members;
    std::unordered_map<Id, Attribution> attribution;
    double gpuSum = 0;
    bool diskSampled = false;

    const Usage* get(Id id) const
    {
        auto p = loads.find(id);
        return p == loads.end() ? nullptr : &p->second;
    }

    double total(View view) const
    {
        auto& s = system;
        switch (view.chart)
        {
        case Chart::Cpu:
            if (view.core < 0) return s.cpu;
            return static_cast<size_t>(view.core) < s.cores.size() ? s.cores[view.core].busy : Missing;
        case Chart::Gpu: return view.memory ? pct(s.vram, s.vramTotal) : s.gpu;
        case Chart::Memory: return pct(s.ram, s.ramTotal);
        case Chart::Commit: return pct(s.commit, s.commitLimit);
        case Chart::Handles: return s.handles;
        case Chart::Disk:
            if (auto d = s.drive(view.drive)) return sum(d->read, d->write);
            return Missing;
        case Chart::Network: return sum(s.download, s.upload);
        case Chart::Power: return sum(s.cpuWatts, s.gpuWatts);
        case Chart::Count: break;
        }
        return Missing;
    }

    double frequency(View view) const
    {
        if (view.chart == Chart::Gpu) return view.memory ? system.memoryMHz : system.gpuMHz;
        if (view.chart != Chart::Cpu) return Missing;
        if (view.core < 0) return system.cpuMHz;
        return static_cast<size_t>(view.core) < system.cores.size() ? system.cores[view.core].mhz : Missing;
    }

    double application(Id id, View view) const
    {
        const auto* value = get(id);
        if (!value) return Missing;
        auto part = attribution.find(id);
        switch (view.chart)
        {
        case Chart::Cpu:
            if (view.core < 0) return value->cpu;
            if (part == attribution.end() || part->second.cores.empty()) return Missing;
            if (auto it = part->second.cores.find(static_cast<unsigned>(view.core)); it != part->second.cores.end())
                return std::min(it->second, 100.0);
            return 0;
        case Chart::Gpu: return view.memory ? pct(value->vram, system.vramTotal) : value->gpu;
        case Chart::Memory: return pct(value->resident, system.ramTotal);
        case Chart::Commit: return pct(value->commit, system.commitLimit);
        case Chart::Handles: return value->handles;
        case Chart::Network: return value->net;
        case Chart::Disk:
            if (view.drive == AllDisks) return value->disk;
            if (!diskSampled || !system.drive(view.drive)) return Missing;
            if (part == attribution.end()) return 0;
            if (auto it = part->second.disks.find(view.drive); it != part->second.disks.end())
                return it->second;
            return 0;
        case Chart::Power:
            // Attribute the two sensors separately. This includes base power;
            // it is neither marginal power nor a reading from a wall meter.
            if (!known(total(view)) || !known(value->cpu) || !known(value->gpu) || !known(system.cpu))
                return Missing;
            return (system.cpu > 0 ? system.cpuWatts * std::min(1., value->cpu / system.cpu) : 0) +
                (gpuSum > 0 ? system.gpuWatts * std::min(1., value->gpu / gpuSum) : 0);
        case Chart::Count: break;
        }
        return Missing;
    }
};

struct GroupKey
{
    std::wstring identity;
    std::wstring name;
};

inline GroupKey applicationKey(const Process& p)
{
    auto path = lower(p.path);
    auto dir = folder(path);
    auto product = lower(p.product);
    // Do not collapse unrelated OS executables or installations just because
    // they have the same vendor or generic Windows version information.
    if (!dir.empty() && !p.product.empty() && !p.company.empty() &&
        dir.find(L"\\windows\\") == dir.npos && product.find(L"windows") == product.npos &&
        dir.find(L"\\system32") == dir.npos)
    {
        return {L"app:" + dir + L"|" + lower(p.company) + L"|" + product, p.product};
    }
    return {path.empty() ? L"image:" + lower(p.name) : L"path:" + path, p.name};
}

// Ordinals are persisted as bits; display order is independent of this list.
enum class Column { Name, Pid, Cpu, Gpu, PrivateBytes, Io, Threads, Description, WorkingSet, Handles, Count };
constexpr unsigned columnBit(Column column) { return 1u << static_cast<unsigned>(column); }
constexpr unsigned ColumnsV2 = 1u << 16;
constexpr unsigned DefaultColumns = ColumnsV2 | (columnBit(Column::Count) - 1);

constexpr unsigned restoreColumns(unsigned saved)
{
    // A legacy mask and a new mask with both new columns hidden would otherwise
    // be indistinguishable. Migrate only once, retaining every original bit.
    if (!(saved & ColumnsV2))
        saved |= columnBit(Column::WorkingSet) | columnBit(Column::Handles);
    return (saved & DefaultColumns) | ColumnsV2 | columnBit(Column::Name);
}

inline double columnValue(Column col, const Usage& u)
{
    switch (col)
    {
    case Column::Cpu: return u.cpu;
    case Column::Gpu: return u.gpu;
    case Column::WorkingSet: return u.resident;
    case Column::PrivateBytes: return u.commit;
    case Column::Io: return u.io;
    case Column::Threads: return u.threads;
    case Column::Handles: return u.handles;
    default: return Missing;
    }
}

class History
{
    struct Identity { Id id; Millis seen; };
    std::unordered_map<std::wstring, Identity> identities;
    std::unordered_map<Id, Counters> previous;
    std::unordered_map<Id, Row> metadata;
    Id sequence = 0;

    Id identify(const std::wstring& key, Millis now)
    {
        auto [it, fresh] = identities.try_emplace(key, Identity{0, now});
        if (fresh) it->second.id = ++sequence;
        it->second.seen = now;
        return it->second.id;
    }

public:
    std::deque<Tick> frames;
    std::vector<Row> rows;
    size_t processes = 0;
    size_t cursor = 0;
    std::unordered_map<Id, size_t> index;

    void push(Capture sample)
    {
        if (!frames.empty() && sample.time <= frames.back().time) return;
        Millis span = frames.empty() ? 0 : sample.time - frames.back().time;
        const bool gap = span > 10000;
        if (gap) frames.clear();
        const auto now = sample.time;
        const size_t count = sample.processes.size();
        Tick tick;
        tick.time = now;
        tick.wallClock = sample.wallClock;
        tick.system = std::move(sample.system);
        tick.diskSampled = sample.diskSampled;
        std::unordered_map<Id, Counters> next;
        tick.loads.reserve(count * 2);
        next.reserve(count);
        rows.clear();
        index.clear();
        rows.reserve(count * 2);
        for (auto& p : sample.processes)
        {
            const auto id = identify(L"pid:" + std::to_wstring(p.pid) + L":" + std::to_wstring(p.created), now);
            auto before = previous.find(id);
            auto& c = p.counters;
            auto& u = p.load;
            if (!gap && before != previous.end())
            {
                auto& old = before->second;
                u.io = sum(rate(c.read, old.read, span), rate(c.write, old.write, span));
                if (c.diskValid && old.diskValid)
                    u.disk = sum(rate(c.diskRead, old.diskRead, span), rate(c.diskWrite, old.diskWrite, span));
                if (c.netValid && old.netValid)
                    u.net = sum(rate(c.receive, old.receive, span), rate(c.send, old.send, span));
            }
            next.emplace(id, c);
            index.emplace(id, rows.size());
            rows.push_back({id, p.pid, p.icon, p.created, p.name, p.description, {}});
            tick.loads.emplace(id, u);
            metadata[id] = rows.back();
            if (known(u.gpu)) tick.gpuSum += u.gpu;
            if (!gap)
            {
                if (auto it = sample.attribution.find(p.pid); it != sample.attribution.end())
                    tick.attribution.emplace(id, std::move(it->second));
            }
        }
        processes = rows.size();
        for (size_t i = 0; i < processes; ++i)
        {
            auto group = applicationKey(sample.processes[i]);
            auto id = identify(group.identity, now);
            auto [entry, inserted] = index.try_emplace(id, rows.size());
            const auto& p = rows[i];
            if (inserted) rows.push_back({id, p.pid, p.icon, p.created, group.name, p.name, {}});
            auto& parent = rows[entry->second];
            if (inserted) metadata[id] = parent;
            tick.members.emplace_back(p.id, id);
            parent.children.push_back(i);
            if (parent.children.size() > 1) parent.pid = 0;
            if (!parent.icon && p.icon) parent.icon = p.icon;
            tick.loads[id].accumulate(tick.loads.at(p.id));
            if (auto it = tick.attribution.find(p.id); it != tick.attribution.end())
            {
                const auto& child = it->second;
                tick.attribution[id].merge(child);
            }
        }
        previous.swap(next);
        frames.push_back(std::move(tick));
        while (frames.size() > 1 && (frames.size() > 241 || now - frames.front().time > 120000))
            frames.pop_front();
        cursor = frames.size() - 1;
        for (auto it = identities.begin(); it != identities.end();)
        {
            if (it->second.seen < frames.front().time)
            {
                metadata.erase(it->second.id);
                it = identities.erase(it);
            }
            else ++it;
        }
    }

    void select(size_t pos)
    {
        if (pos >= frames.size() || pos == cursor) return;
        const auto& links = frames[pos].members;
        rows.clear();
        index.clear();
        rows.reserve(links.size() * 2);
        for (const auto& link : links)
        {
            index[link.first] = rows.size();
            rows.push_back(metadata.at(link.first));
        }
        processes = rows.size();
        for (size_t i = 0; i < links.size(); ++i)
        {
            const auto id = links[i].second;
            auto [it, inserted] = index.try_emplace(id, rows.size());
            if (inserted) rows.push_back(metadata.at(id));
            auto& group = rows[it->second];
            group.children.push_back(i);
            group.pid = group.children.size() == 1 ? rows[i].pid : 0;
            group.created = rows[i].created;
        }
        cursor = pos;
    }

    const Row* find(Id id) const
    {
        auto item = index.find(id);
        return item == index.end() ? nullptr : &rows[item->second];
    }

    size_t first(unsigned seconds) const
    {
        size_t i = 0;
        while (i < cursor && frames[cursor].time - frames[i].time > 1000ull * seconds) ++i;
        return i;
    }

    std::vector<size_t> filter(bool grouped, const std::wstring& search, Column sort,
        bool descending, const std::set<Id>& expanded) const
    {
        const auto needle = lower(search);
        std::vector<size_t> result;
        if (frames.empty()) return result;
        const auto& tick = frames[cursor];
        auto matches = [&](size_t i) {
            auto& r = rows[i];
            return needle.empty() || lower(r.name).find(needle) != needle.npos ||
                lower(r.description).find(needle) != needle.npos ||
                (r.pid && std::to_wstring(r.pid).find(needle) != needle.npos);
        };
        auto compare = [&](size_t a, size_t b) {
            const Row& left = rows[a];
            const Row& right = rows[b];
            if (sort == Column::Name || sort == Column::Description)
            {
                int cmp = sort == Column::Name ? left.name.compare(right.name) :
                    left.description.compare(right.description);
                if (cmp) return descending ? cmp > 0 : cmp < 0;
            }
            else
            {
                double x = sort == Column::Pid ? left.pid : columnValue(sort, tick.loads.at(left.id));
                double y = sort == Column::Pid ? right.pid : columnValue(sort, tick.loads.at(right.id));
                if (known(x) != known(y)) return known(x);
                if (x != y) return descending ? x > y : x < y;
            }
            return left.id < right.id;
        };
        for (size_t i = grouped ? processes : 0; i < (grouped ? rows.size() : processes); ++i)
        {
            if (matches(i) || std::any_of(rows[i].children.begin(), rows[i].children.end(), matches))
                result.push_back(i);
        }
        std::sort(result.begin(), result.end(), compare);
        if (!grouped) return result;
        std::vector<size_t> tree;
        for (size_t i : result)
        {
            tree.push_back(i);
            const auto& r = rows[i];
            const bool autoExpand = !needle.empty() && !matches(i);
            if (autoExpand || expanded.count(r.id))
            {
                auto pos = tree.size();
                for (size_t j : r.children) if (!autoExpand || matches(j)) tree.push_back(j);
                std::sort(tree.begin() + pos, tree.end(), compare);
            }
        }
        return tree;
    }
};
}
