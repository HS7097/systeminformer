// SPDX-License-Identifier: MIT
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <evntrace.h>
#include <evntcons.h>
#include <objbase.h>
#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>
#include "sensors.hpp"

#pragma comment(lib, "advapi32.lib")

namespace dashboard
{
// System-wide totals do not need ETW. Request an in-memory session only while
// comparing apps on a specific disk or CPU core. Never join, modify or stop
// another profiler's session. We retain counts, not paths or instruction pointers.
struct AttributionTrace::Impl
{
    struct TraceConfig
    {
        EVENT_TRACE_PROPERTIES props{};
        wchar_t name[100]{};
    } config;
    std::wstring label;
    TRACEHANDLE session = 0, consumer = INVALID_PROCESSTRACE_HANDLE;
    std::thread reader;
    std::atomic<ULONG> error{0};
    std::atomic<bool> closing{false};
    ULONG flags = 0;
    Millis previous = 0;
    std::mutex guard;
    using Counts = std::unordered_map<uint64_t, uint64_t>;
    Counts cpu, disk;
    std::unordered_map<unsigned, unsigned> owners;

    ~Impl() { close(); }

    static DWORD word(const BYTE* p)
    {
        DWORD result;
        std::memcpy(&result, p, sizeof(result));
        return result;
    }

    static void WINAPI onEvent(PEVENT_RECORD e)
    {
        static const GUID perf = {0xce1dbfb4,0x137e,0x4da6,{0x87,0xb0,0x3f,0x59,0xaa,0x10,0x2c,0xbc}};
        static const GUID disks = {0x3d6fa8d4,0xfe05,0x11d0,{0x9d,0xda,0x00,0xc0,0x4f,0xd7,0xba,0x90}};
        auto* self = static_cast<Impl*>(e->UserContext);
        if (!self || self->closing.load() || self->error.load()) return;
        const auto& header = e->EventHeader;
        const auto opcode = header.EventDescriptor.Opcode;
        auto p = static_cast<const BYTE*>(e->UserData);
        if (!p) return;
        const unsigned width = (header.Flags & EVENT_HEADER_FLAG_32_BIT_HEADER) ? 4 : 8;
        unsigned tid, index, value;
        Counts* target;
        if (opcode == 46 && IsEqualGUID(header.ProviderId, perf) && e->UserDataLength >= width + 4)
        {
            tid = word(p + width);
            index = (header.Flags & EVENT_HEADER_FLAG_PROCESSOR_INDEX) ?
                e->BufferContext.ProcessorIndex : e->BufferContext.ProcessorNumber;
            value = 1;
            target = &self->cpu;
        }
        else if ((opcode == EVENT_TRACE_TYPE_IO_READ || opcode == EVENT_TRACE_TYPE_IO_WRITE) &&
            IsEqualGUID(header.ProviderId, disks) && header.EventDescriptor.Version >= 3 &&
            e->UserDataLength >= 36 + width * 2)
        {
            tid = word(p + 32 + width * 2);
            index = word(p);
            value = word(p + 8);
            target = &self->disk;
        }
        else return;

        if (!tid || tid == MAXDWORD) return;
        try
        {
            std::lock_guard<std::mutex> lock(self->guard);
            if (target->size() > 262144) self->error = ERROR_BUFFER_OVERFLOW;
            else (*target)[(uint64_t(tid) << 32) | index] += value;
        }
        catch (...) { self->error = ERROR_NOT_ENOUGH_MEMORY; }
    }

    void close()
    {
        closing = true;
        if (session)
        {
            ULONG result = ControlTraceW(session, nullptr, &config.props, EVENT_TRACE_CONTROL_STOP);
            if (result && result != ERROR_WMI_INSTANCE_NOT_FOUND)
            {
                OutputDebugStringW(L"System Informer: unable to stop dashboard ETW session.\n");
                error = result;
            }
            session = 0;
        }
        if (consumer != INVALID_PROCESSTRACE_HANDLE)
        {
            CloseTrace(consumer);
            consumer = INVALID_PROCESSTRACE_HANDLE;
        }
        if (reader.joinable()) reader.join();
        previous = 0;
        owners.clear();
        cpu.clear();
        disk.clear();
    }

    void start(ULONG request)
    {
        close();
        flags = request;
        error = ERROR_SUCCESS;
        if (!request) return;
        closing = false;
        config = {};
        auto& props = config.props;
        if (FAILED(CoCreateGuid(&props.Wnode.Guid)))
        {
            error = ERROR_GEN_FAILURE;
            return;
        }
        label = L"SystemInformerDashboard-" + std::to_wstring(GetCurrentProcessId());
        props.Wnode.BufferSize = sizeof(config);
        props.Wnode.Flags = WNODE_FLAG_TRACED_GUID;
        props.Wnode.ClientContext = 1;
        props.BufferSize = 64;
        props.MinimumBuffers = 8;
        props.MaximumBuffers = 128;
        props.LogFileMode = EVENT_TRACE_REAL_TIME_MODE | EVENT_TRACE_SYSTEM_LOGGER_MODE;
        props.EnableFlags = request | EVENT_TRACE_FLAG_NO_SYSCONFIG;
        props.LoggerNameOffset = offsetof(TraceConfig, name);
        props.FlushTimer = 1;
        TRACEHANDLE own = 0;
        ULONG result = StartTraceW(&own, label.c_str(), &props);
        if (result != ERROR_SUCCESS)
        {
            error = result;
            return;
        }
        session = own;
        EVENT_TRACE_LOGFILEW log{};
        log.LoggerName = label.data();
        log.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
        log.EventRecordCallback = onEvent;
        log.Context = this;
        consumer = OpenTraceW(&log);
        if (consumer == INVALID_PROCESSTRACE_HANDLE)
        {
            error = GetLastError();
            close();
            return;
        }
        reader = std::thread([this, handle = consumer]() mutable {
            const auto rc = ProcessTrace(&handle, 1, nullptr, nullptr);
            if (!closing.load()) error = rc ? rc : ERROR_CANCELLED;
        });
    }

    void read(Capture& frame, const std::vector<unsigned>& mapping, const SensorOptions& options)
    {
        ULONG request = options.visible ? (options.perCore ? EVENT_TRACE_FLAG_PROFILE : 0) |
            (options.perDisk ? EVENT_TRACE_FLAG_DISK_IO : 0) : 0;
        if (request != flags) start(request);
        if (!request) return;
        if (error.load() || frame.owners.empty())
        {
            auto& note = frame.system.sensorStatus;
            if (!note.empty()) note += L" · ";
            note += L"细分采样不可用（";
            note += error ? std::to_wstring(error.load()) : L"线程数据缺失";
            note += L"）";
            if (error.load() && session) close();
            return;
        }
        Counts profile, disks;
        {
            std::lock_guard<std::mutex> lock(guard);
            profile.swap(cpu);
            disks.swap(disk);
        }
        auto span = frame.time - previous;
        previous = frame.time;
        auto old = std::move(owners);
        owners = std::move(frame.owners);
        if (old.empty() || !span || span > 10000) return;
        auto process = [&](uint64_t key) {
            unsigned tid = static_cast<unsigned>(key >> 32);
            auto a = old.find(tid);
            auto b = owners.find(tid);
            return a != old.end() && b != owners.end() && a->second == b->second ? a->second : 0u;
        };
        std::unordered_map<unsigned, double> totals;
        for (auto [key, count] : profile)
        {
            unsigned pid = process(key);
            unsigned lp = static_cast<unsigned>(key);
            if (!pid || lp >= mapping.size() || mapping[lp] >= frame.system.cores.size()) continue;
            frame.attribution[pid].cores[mapping[lp]] += static_cast<double>(count);
            totals[pid] += static_cast<double>(count);
        }
        for (auto& p : frame.processes)
        {
            auto it = frame.attribution.find(p.pid);
            if (it == frame.attribution.end()) continue;
            for (auto& [core, hits] : it->second.cores)
            {
                auto threads = frame.system.cores[core].threads.size();
                hits = threads ? p.load.cpu * frame.logical.size() * hits / (totals[p.pid] * threads) : Missing;
            }
        }
        for (auto [key, count] : disks)
        {
            if (auto pid = process(key))
                frame.attribution[pid].disks[static_cast<unsigned>(key)] += count * 1000.0 / span;
        }
        frame.diskSampled = options.perDisk;
    }
};

AttributionTrace::AttributionTrace() : impl(std::make_unique<Impl>()) {}
AttributionTrace::~AttributionTrace() = default;

void AttributionTrace::collect(Capture& frame, const std::vector<unsigned>& mapping, const SensorOptions& options)
{
    impl->read(frame, mapping, options);
}
}
