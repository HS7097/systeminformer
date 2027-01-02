// SPDX-License-Identifier: MIT
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <powrprof.h>
#include <psapi.h>
#include <dxgi1_2.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <wrl/client.h>
#include <cstring>
#include <ctime>
#include <limits>
#include <string_view>

#include "sensors.hpp"
#include "readings.hpp"

#pragma comment(lib, "pdh.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "powrprof.lib")
#pragma comment(lib, "psapi.lib")

namespace dashboard
{
namespace
{
using Microsoft::WRL::ComPtr;
constexpr unsigned NoCore = ~0u;

void status(Machine& system, const std::wstring& message)
{
    if (!system.sensorStatus.empty()) system.sensorStatus += L" · ";
    system.sensorStatus += message;
}

std::vector<unsigned> topology()
{
    DWORD bytes = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
    if (!bytes) return {};
    std::vector<BYTE> buffer(bytes);
    if (!GetLogicalProcessorInformationEx(RelationProcessorCore,
        reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data()), &bytes))
        return {};

    std::vector<unsigned> mapping;
    unsigned core = 0;
    for (size_t pos = 0; pos < bytes; ++core)
    {
        auto* entry = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data() + pos);
        if (!entry->Size || entry->Size > bytes - pos) return {};
        auto& description = entry->Processor;
        for (unsigned i = 0; i < description.GroupCount; ++i)
        {
            auto& group = description.GroupMask[i];
            unsigned base = 0;
            for (WORD k = 0; k < group.Group; ++k) base += GetActiveProcessorCount(k);
            for (unsigned bit = 0; bit < sizeof(KAFFINITY) * 8; ++bit)
            {
                if (!(group.Mask & (KAFFINITY(1) << bit))) continue;
                if (mapping.size() <= base + bit) mapping.resize(base + bit + 1, NoCore);
                mapping[base + bit] = core;
            }
        }
        pos += entry->Size;
    }
    return mapping;
}

std::wstring processorName()
{
    wchar_t text[256]{};
    DWORD size = sizeof(text);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
        L"ProcessorNameString", RRF_RT_REG_SZ, nullptr, text, &size) == ERROR_SUCCESS)
        return text;
    return L"CPU";
}

void processors(Capture& frame, const std::vector<unsigned>& mapping)
{
    struct PowerInfo { ULONG index, maxMHz, mhz, limit, maxIdle, currentIdle; };
    auto& s = frame.system;
    if (mapping.size() != frame.logical.size() || mapping.empty())
    {
        status(s, L"处理器拓扑不可用");
        return;
    }
    std::vector<PowerInfo> values(mapping.size());
    bool clocks = CallNtPowerInformation(ProcessorInformation, nullptr, 0, values.data(),
        static_cast<ULONG>(values.size() * sizeof(PowerInfo))) == 0;
    double all = 0;
    unsigned n = 0;
    for (size_t i = 0; i < mapping.size(); ++i)
    {
        auto j = mapping[i];
        if (j == NoCore) continue;
        if (s.cores.size() <= j) s.cores.resize(j + 1);
        Core& c = s.cores[j];
        c.threads.push_back(frame.logical[i]);
        if (clocks && values[i].mhz)
        {
            c.mhz = std::max(c.mhz, double(values[i].mhz));
            all += values[i].mhz;
            n++;
        }
    }
    for (auto& c : s.cores)
        if (!c.threads.empty())
            c.busy = std::accumulate(c.threads.begin(), c.threads.end(), 0.) / c.threads.size();
    if (n) s.cpuMHz = all / n;
}

// English paths are translated by PDH on localized installations. Wildcard
// counters are read once per sample, not once for each visible row.
class CountersQuery
{
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER attach(PCWSTR path)
    {
        PDH_HCOUNTER counter = nullptr;
        if (!query || PdhAddEnglishCounterW(query, path, 0, &counter) != ERROR_SUCCESS) return nullptr;
        return counter;
    }
public:
    PDH_HCOUNTER reads, writes, idle, engines, gpuMemory, adapterMemory;
    CountersQuery()
    {
        if (PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS) query = nullptr;
        reads = attach(L"\\PhysicalDisk(*)\\Disk Read Bytes/sec");
        writes = attach(L"\\PhysicalDisk(*)\\Disk Write Bytes/sec");
        idle = attach(L"\\PhysicalDisk(*)\\% Idle Time");
        engines = attach(L"\\GPU Engine(*)\\Utilization Percentage");
        gpuMemory = attach(L"\\GPU Process Memory(*)\\Dedicated Usage");
        adapterMemory = attach(L"\\GPU Adapter Memory(*)\\Dedicated Usage");
    }
    ~CountersQuery() { if (query) PdhCloseQuery(query); }
    bool collect() const { return query && PdhCollectQueryData(query) == ERROR_SUCCESS; }

    template<class Callback>
    static bool read(PDH_HCOUNTER counter, Callback callback)
    {
        if (!counter) return false;
        DWORD bytes = 0, count = 0;
        constexpr DWORD flags = PDH_FMT_DOUBLE | PDH_FMT_NOCAP100;
        if (PdhGetFormattedCounterArrayW(counter, flags, &bytes, &count, nullptr) != PDH_MORE_DATA ||
            !bytes || bytes > 32 * 1024 * 1024) return false;
        std::vector<BYTE> storage(bytes);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(storage.data());
        if (PdhGetFormattedCounterArrayW(counter, flags, &bytes, &count, items) != ERROR_SUCCESS)
            return false;
        bool valid = false;
        for (DWORD i = 0; i < count; ++i)
        {
            const auto& item = items[i];
            if (item.szName && item.FmtValue.CStatus <= PDH_CSTATUS_NEW_DATA && known(item.FmtValue.doubleValue))
            {
                callback(item.szName, item.FmtValue.doubleValue);
                valid = true;
            }
        }
        return valid;
    }
};

void readDisks(Machine& machine, const CountersQuery& query)
{
    std::map<unsigned, Drive> disks;
    auto collect = [&](PDH_HCOUNTER counter, int field) {
        return query.read(counter, [&](PCWSTR name, double value) {
            if (!iswdigit(*name)) return;
            unsigned id = wcstoul(name, nullptr, 10);
            auto& d = disks[id];
            d.number = id;
            d.label = L"磁盘 " + std::wstring(name);
            if (field == 0) d.read = value;
            if (field == 1) d.write = value;
            if (field == 2) d.busy = std::clamp(100.0 - value, 0., 100.);
        });
    };
    bool read = collect(query.reads, 0);
    bool written = collect(query.writes, 1);
    bool idle = collect(query.idle, 2);
    if (!read || !written || !idle) status(machine, L"磁盘计数器未就绪");
    Drive total{AllDisks, L"全部磁盘", 0, 0, Missing};
    if (disks.empty()) return;
    for (auto& [id, disk] : disks)
    {
        total.read = sum(total.read, disk.read);
        total.write = sum(total.write, disk.write);
        machine.disks.push_back(std::move(disk));
    }
    machine.disks.insert(machine.disks.begin(), total);
}

class Network
{
    std::map<ULONG64, std::pair<ULONG64, ULONG64>> previous;
    Millis last = 0;
public:
    void read(Capture& frame)
    {
        PMIB_IF_TABLE2 table = nullptr;
        if (GetIfTable2Ex(MibIfTableNormal, &table) != NO_ERROR)
        {
            status(frame.system, L"无法读取网络接口");
            return;
        }
        std::unique_ptr<MIB_IF_TABLE2, decltype(&FreeMibTable)> owned(table, FreeMibTable);
        std::map<ULONG64, std::pair<ULONG64, ULONG64>> next;
        double in = 0, out = 0;
        bool have = false;
        for (ULONG i = 0; i < table->NumEntries; ++i)
        {
            const auto& row = table->Table[i];
            if (row.OperStatus != IfOperStatusUp || row.Type == IF_TYPE_SOFTWARE_LOOPBACK ||
                row.Type == IF_TYPE_TUNNEL || !row.InterfaceAndOperStatusFlags.HardwareInterface)
                continue;
            const auto key = row.InterfaceLuid.Value;
            auto it = previous.find(key);
            if (it != previous.end() && frame.time > last && frame.time - last <= 10000)
            {
                double r = rate(row.InOctets, it->second.first, frame.time - last);
                double w = rate(row.OutOctets, it->second.second, frame.time - last);
                if (known(r) && known(w)) { in += r; out += w; have = true; }
            }
            next[key] = {row.InOctets, row.OutOctets};
        }
        if (have) { frame.system.download = in; frame.system.upload = out; }
        else status(frame.system, next.empty() ? L"没有活动物理网卡" : L"网络计数器预热");
        previous.swap(next);
        last = frame.time;
    }
};

struct Adapter
{
    uint64_t key = 0, dedicated = 0;
    UINT vendor = 0;
    std::wstring name;
};

uint64_t luidKey(LUID id)
{
    return (uint64_t(static_cast<uint32_t>(id.HighPart)) << 32) | id.LowPart;
}

Adapter physicalAdapter()
{
    // Mirrored and indirect outputs can report the same device ID and memory
    // size as the real GPU. Prefer the PCI adapter and key counters by LUID.
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return {};
    Adapter best;
    int bestScore = -1;
    for (UINT i = 0; ; ++i)
    {
        ComPtr<IDXGIAdapter1> item;
        if (factory->EnumAdapters1(i, &item) != S_OK) break;
        DXGI_ADAPTER_DESC1 d{};
        if (FAILED(item->GetDesc1(&d)) || (d.Flags & (DXGI_ADAPTER_FLAG_SOFTWARE | DXGI_ADAPTER_FLAG_REMOTE)))
            continue;
        DISPLAYCONFIG_ADAPTER_NAME path{};
        path.header.size = sizeof(path);
        path.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME;
        path.header.adapterId = d.AdapterLuid;
        int score = 0;
        if (DisplayConfigGetDeviceInfo(&path.header) == ERROR_SUCCESS)
        {
            auto device = lower(path.adapterDevicePath);
            if (device.find(L"pci#") != device.npos) score = 4;
            else if (device.find(L"root#display#") != device.npos) continue;
        }
        if (d.DedicatedVideoMemory > 512 * MiB) ++score;
        if (score > bestScore || (score == bestScore && best.dedicated < d.DedicatedVideoMemory))
        {
            bestScore = score;
            best = {luidKey(d.AdapterLuid), d.DedicatedVideoMemory, d.VendorId, d.Description};
        }
    }
    return best;
}

class VendorSensors
{
    using Device = void*;
    using Result = int;
    HMODULE library = nullptr;
    bool initialized = false;
    Device device = nullptr;
    using Shutdown = Result (__cdecl*)();
    using Clock = Result (__cdecl*)(Device, unsigned, unsigned*);
    using Power = Result (__cdecl*)(Device, unsigned*);
    struct Load { unsigned gpu; unsigned memory; };
    using Utilization = Result (__cdecl*)(Device, Load*);
    struct Memory { unsigned long long total, free, used; };
    using MemoryInfo = Result (__cdecl*)(Device, Memory*);
    Shutdown shutdown = nullptr;
    Clock clockInfo = nullptr, temperature = nullptr;
    Power power = nullptr;
    Utilization utilization = nullptr;
    MemoryInfo memoryInfo = nullptr;

    template<class Fn> Fn symbol(PCSTR name) const
    {
        auto proc = GetProcAddress(library, name);
        Fn fn = nullptr;
        static_assert(sizeof(fn) == sizeof(proc));
        std::memcpy(&fn, &proc, sizeof(fn));
        return fn;
    }
public:
    explicit VendorSensors(const Adapter& gpu)
    {
        if (gpu.vendor != 0x10de) return;
        library = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library) return;
        auto init = symbol<Result (__cdecl*)()>("nvmlInit_v2");
        auto count = symbol<Result (__cdecl*)(unsigned*)>("nvmlDeviceGetCount_v2");
        auto get = symbol<Result (__cdecl*)(unsigned, Device*)>("nvmlDeviceGetHandleByIndex_v2");
        auto luid = symbol<Result (__cdecl*)(Device, char*, unsigned*)>("nvmlDeviceGetLuid");
        shutdown = symbol<Shutdown>("nvmlShutdown");
        if (!init || !shutdown || !count || !get || init() != 0) return;
        initialized = true;
        unsigned n = 0;
        if (count(&n) != 0) return;
        for (unsigned i = 0; i < n; ++i)
        {
            Device d = nullptr;
            if (get(i, &d) != 0) continue;
            LUID id{};
            unsigned mask = 0;
            if (luid && luid(d, reinterpret_cast<char*>(&id), &mask) == 0)
            {
                if (luidKey(id) != gpu.key) continue;
            }
            else if (n != 1) continue;
            device = d;
            break;
        }
        clockInfo = symbol<Clock>("nvmlDeviceGetClockInfo");
        temperature = symbol<Clock>("nvmlDeviceGetTemperature");
        power = symbol<Power>("nvmlDeviceGetPowerUsage");
        utilization = symbol<Utilization>("nvmlDeviceGetUtilizationRates");
        memoryInfo = symbol<MemoryInfo>("nvmlDeviceGetMemoryInfo");
    }
    ~VendorSensors()
    {
        if (initialized) shutdown();
        if (library) FreeLibrary(library);
    }
    void read(Machine& m) const
    {
        if (!device) return;
        unsigned v;
        if (clockInfo && clockInfo(device, 0, &v) == 0) m.gpuMHz = v;
        if (clockInfo && clockInfo(device, 2, &v) == 0) m.memoryMHz = v;
        if (temperature && temperature(device, 0, &v) == 0) m.gpuTemp = v;
        if (power && power(device, &v) == 0) m.gpuWatts = v / 1000.;
        Load utilizationData{};
        if (utilization && utilization(device, &utilizationData) == 0) m.gpu = utilizationData.gpu;
        Memory memory{};
        if (memoryInfo && memoryInfo(device, &memory) == 0)
        {
            m.vramTotal = static_cast<double>(memory.total);
            m.vram = static_cast<double>(memory.used);
        }
    }
};

void gpuCounters(Capture& frame, const CountersQuery& query, const Adapter& adapter)
{
    std::unordered_map<unsigned, double> loads, memory;
    auto& system = frame.system;
    std::map<unsigned, double> engines;
    auto engineValid = query.read(query.engines, [&](PCWSTR name, double v) {
        unsigned pid, hi, lo, phys, engine;
        if (swscanf_s(name, L"pid_%u_luid_0x%x_0x%x_phys_%u_eng_%u", &pid, &hi, &lo, &phys, &engine) == 5 &&
            ((uint64_t(hi) << 32) | lo) == adapter.key)
        {
            loads[pid] += v;
            engines[engine] += v;
        }
    });
    auto memoryValid = query.read(query.gpuMemory, [&](PCWSTR name, double v) {
        unsigned pid, hi, lo;
        if (swscanf_s(name, L"pid_%u_luid_0x%x_0x%x", &pid, &hi, &lo) == 3 &&
            ((uint64_t(hi) << 32) | lo) == adapter.key) memory[pid] += v;
    });
    if (!known(system.vram))
        query.read(query.adapterMemory, [&](PCWSTR name, double v) {
            unsigned hi, lo;
            if (swscanf_s(name, L"luid_0x%x_0x%x", &hi, &lo) == 2 &&
                ((uint64_t(hi) << 32) | lo) == adapter.key) system.vram = v;
        });
    if (!known(system.gpu))
        for (const auto& entry : engines) system.gpu = std::max(system.gpu, std::min(100., entry.second));
    if (!engineValid || engines.empty()) status(system, L"进程 GPU 计数器未就绪");
    for (auto& p : frame.processes)
    {
        if (engineValid && !engines.empty()) p.load.gpu = loads[p.pid];
        if (memoryValid && !memory.empty()) p.load.vram = memory[p.pid];
    }
}

std::wstring decode(const char* p, size_t count)
{
    if (!count || count > 1024 * 1024) return {};
    const int n = static_cast<int>(count);
    for (UINT page : {UINT(CP_UTF8), UINT(CP_ACP)})
    {
        int len = MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, p, n, nullptr, 0);
        if (len <= 0) continue;
        std::wstring result(static_cast<size_t>(len), L'\0');
        if (MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, p, n, result.data(), len) == len)
            return result;
    }
    return {};
}

// Read the optional local sensor mapping without depending on any vendor
// header, executable, service, or installation path. The record stride may
// grow when new fields are appended. Reject stale and inconsistent mappings.
Readings sharedReadings()
{
    Readings data;
    HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, L"Global\\HWiNFO_SENS_SM2");
    if (!mapping) return data;
    const auto* view = static_cast<const BYTE*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
    CloseHandle(mapping);
    if (!view) return data;
    std::unique_ptr<const void, decltype(&UnmapViewOfFile)> guard(view, UnmapViewOfFile);
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(view, &mbi, sizeof(mbi)) || mbi.RegionSize < 44) return data;

    auto field = [view](size_t offset) {
        uint32_t val;
        std::memcpy(&val, view + offset, sizeof(val));
        return val;
    };
    if (field(0) != 0x53695748 || !field(4)) return data;
    int64_t timestamp;
    std::memcpy(&timestamp, view + 12, sizeof(timestamp));
    const auto age = static_cast<int64_t>(std::time(nullptr)) - timestamp;
    if (age < -5 || age > 30) return data;

    size_t start = field(32), stride = field(36), count = field(40);
    if (start < 44 || start > mbi.RegionSize || stride < 292 ||
        count > 65536 || count > (mbi.RegionSize - start) / stride) return data;
    for (size_t i = 0; i < count; ++i)
    {
        const BYTE* entry = view + start + i * stride;
        const char* key = reinterpret_cast<const char*>(entry + 12);
        const auto len = strnlen_s(key, 128);
        if (!len || len == 128) continue;
        double value;
        std::memcpy(&value, entry + 284, sizeof(value));
        data.accept(decode(key, len), value);
    }
    int64_t check;
    std::memcpy(&check, view + 12, sizeof(check));
    return check == timestamp ? data : Readings{};
}

uint64_t stamp(FILETIME t)
{
    return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime;
}

bool recent(FILETIME last, FILETIME now)
{
    return stamp(now) <= stamp(last) + 300000000ull && stamp(last) <= stamp(now) + 50000000ull;
}

// A selected file is normally an exact path. Only follow sibling files in
// the same timestamped series: <prefix>-YYYYMMDD-HHMMSS-<8 hex digits>.csv.
bool timestamped(std::wstring_view name)
{
    constexpr std::wstring_view suffix = L"-dddddddd-dddddd-hhhhhhhh.csv";
    if (name.size() <= suffix.size()) return false;
    name.remove_prefix(name.size() - suffix.size());
    for (size_t i = 0; i < suffix.size(); ++i)
    {
        const wchar_t c = name[i], pattern = suffix[i];
        if (pattern == L'd' ? !(c >= L'0' && c <= L'9') :
            pattern == L'h' ? !iswxdigit(c) : towlower(c) != pattern)
            return false;
    }
    return true;
}

std::wstring rotatedLog(const std::wstring& selected, const std::wstring& active, std::wstring& error)
{
    const auto slash = selected.find_last_of(L"\\/");
    if (slash == selected.npos || slash < 2 || selected[1] != L':' ||
        !timestamped(std::wstring_view(selected).substr(slash + 1))) return {};

    constexpr std::wstring_view mask = L"-????????-??????-????????.csv";
    const auto pattern = selected.substr(0, selected.size() - mask.size()) + mask.data();
    WIN32_FIND_DATAW entry{};
    HANDLE search = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &entry, FindExSearchNameMatch, nullptr, 0);
    if (search == INVALID_HANDLE_VALUE)
    {
        DWORD code = GetLastError();
        if (code != ERROR_FILE_NOT_FOUND && code != ERROR_PATH_NOT_FOUND)
            error = L"查找轮换日志失败 (" + std::to_wstring(code) + L")";
        return {};
    }
    std::unique_ptr<void, decltype(&FindClose)> guard(search, FindClose);
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    uint64_t newest = 0;
    std::wstring result;
    do
    {
        if ((entry.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
            !timestamped(entry.cFileName) || !recent(entry.ftLastWriteTime, now) ||
            stamp(entry.ftLastWriteTime) <= newest) continue;
        auto next = selected.substr(0, slash + 1) + entry.cFileName;
        if (_wcsicmp(next.c_str(), active.c_str()) == 0) continue;
        newest = stamp(entry.ftLastWriteTime);
        result = std::move(next);
    } while (FindNextFileW(search, &entry));
    const DWORD code = GetLastError();
    if (code != ERROR_NO_MORE_FILES)
    {
        error = L"查找轮换日志失败 (" + std::to_wstring(code) + L")";
        return {};
    }
    return result;
}

// Bound each read even if a long-running logger has created a very large file.
Readings csvReadings(const std::wstring& path, std::wstring& error, bool& rotate)
{
    rotate = false;
    error.clear();
    HANDLE raw = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (raw == INVALID_HANDLE_VALUE)
    {
        const DWORD code = GetLastError();
        rotate = code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND;
        error = rotate ? L"未找到传感器日志" : L"无法打开传感器日志 (" + std::to_wstring(code) + L")";
        return {};
    }
    std::unique_ptr<void, decltype(&CloseHandle)> file(raw, CloseHandle);
    LARGE_INTEGER size{};
    FILETIME last{}, now{};
    if (!GetFileSizeEx(raw, &size) || !GetFileTime(raw, nullptr, nullptr, &last))
    {
        error = L"无法读取日志属性 (" + std::to_wstring(GetLastError()) + L")";
        return {};
    }
    GetSystemTimeAsFileTime(&now);
    if (!recent(last, now))
    {
        rotate = true;
        error = stamp(last) > stamp(now) ? L"日志时间超前" : L"日志超过 30 秒未更新";
        return {};
    }
    constexpr DWORD bytes = 128 * 1024;
    error = L"等待完整的传感器记录";
    auto read = [&](LONGLONG position) {
        LARGE_INTEGER offset{};
        offset.QuadPart = position;
        std::string block(bytes, '\0');
        DWORD got = 0;
        if (!SetFilePointerEx(raw, offset, nullptr, FILE_BEGIN) ||
            !ReadFile(raw, block.data(), bytes, &got, nullptr))
        {
            error = L"传感器日志读取失败 (" + std::to_wstring(GetLastError()) + L")";
            return std::string();
        }
        block.resize(got);
        return block;
    };
    auto header = read(0);
    auto split = header.find('\n');
    if (split == std::string::npos) return {};
    auto tail = size.QuadPart > bytes ? read(size.QuadPart - bytes) : header;
    auto lastComplete = tail.rfind('\n');
    if (lastComplete == tail.npos || lastComplete == 0) return {};
    auto preceding = tail.rfind('\n', lastComplete - 1);
    if (preceding == tail.npos) return {};
    auto values = parseCsv(decode(header.data(), split),
        decode(tail.data() + preceding + 1, lastComplete - preceding - 1));
    if (!values.any()) error = L"未识别到传感器数据";
    else if (!known(values.cpuWatts)) error = L"日志缺少 CPU 封装功率";
    else error.clear();
    return values;
}
}

void SensorLog::apply(const std::wstring& path, Machine& system)
{
    if (selected != path)
    {
        selected = active = path;
        nextLookup = 0;
    }
    Readings values;
    if (path.empty())
    {
        values = sharedReadings();
        if (!known(values.cpuWatts))
            system.powerStatus = values.any() ? L"共享数据缺少 CPU 功耗" : L"未连接共享传感器 · 选择日志";
    }
    else
    {
        bool rotate = false;
        values = csvReadings(active, system.powerStatus, rotate);
        const auto now = GetTickCount64();
        if (rotate && now >= nextLookup)
        {
            nextLookup = now + 5000;
            auto next = rotatedLog(selected, active, system.powerStatus);
            if (!next.empty())
            {
                values = csvReadings(next, system.powerStatus, rotate);
                if (values.any()) active = std::move(next);
            }
        }
    }
    values.apply(system);
    if (!system.powerStatus.empty()) status(system, system.powerStatus);
}

struct Sensors::Impl
{
    std::vector<unsigned> mapping = topology();
    std::wstring name = processorName();
    Adapter adapter = physicalAdapter();
    VendorSensors vendor{adapter};
    CountersQuery query;
    Network network;
    SensorLog log;
    AttributionTrace trace;
};

Sensors::Sensors() : impl(std::make_unique<Impl>()) {}
Sensors::~Sensors() = default;

void Sensors::collect(Capture& frame, const SensorOptions& options)
{
    auto& s = frame.system;
    s.cpuName = impl->name;
    processors(frame, impl->mapping);
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem))
    {
        s.ramTotal = static_cast<double>(mem.ullTotalPhys);
        s.ram = static_cast<double>(mem.ullTotalPhys - mem.ullAvailPhys);
    }
    PERFORMANCE_INFORMATION perf{};
    perf.cb = sizeof(perf);
    if (GetPerformanceInfo(&perf, perf.cb))
    {
        s.handles = perf.HandleCount;
        if (perf.PageSize && perf.CommitLimit)
        {
            const double pageSize = static_cast<double>(perf.PageSize);
            s.commit = static_cast<double>(perf.CommitTotal) * pageSize;
            s.commitLimit = static_cast<double>(perf.CommitLimit) * pageSize;
        }
        else status(s, L"系统页大小或提交上限不可用");
    }
    else status(s, L"无法读取系统提交量和句柄数，错误 " + std::to_wstring(GetLastError()));
    impl->network.read(frame);
    const auto& a = impl->adapter;
    s.gpuName = a.name;
    s.gpuKey = a.key;
    if (a.dedicated) s.vramTotal = static_cast<double>(a.dedicated);
    impl->vendor.read(s);
    if (impl->query.collect())
    {
        readDisks(s, impl->query);
        if (a.key) gpuCounters(frame, impl->query, a);
        else status(s, L"未找到可用显卡");
    }
    else status(s, L"系统性能计数器不可用");

    impl->log.apply(options.csv, s);
    impl->trace.collect(frame, impl->mapping, options);
}
}
