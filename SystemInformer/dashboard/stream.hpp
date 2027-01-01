// SPDX-License-Identifier: MIT
#pragma once

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>
#include "sensors.hpp"

namespace dashboard
{
constexpr UINT FrameReady = WM_APP + 1301;

// One pending provider tick and one UI delivery slot. A slow device cannot queue
// an unbounded stream of stale frames, or block the provider or message pump.
class Stream
{
    std::mutex mutex;
    std::condition_variable changed;
    bool stop = false, optionsChanged = false;
    std::optional<Capture> pending, completed;
    SensorOptions options;
    HWND window = nullptr;
    std::thread worker;
    std::atomic<bool> wanted{false}, detail{false}, failed{false};

    void run()
    {
        try
        {
            std::unique_ptr<Sensors> sensors;
            for (;;)
            {
                SensorOptions request;
                std::optional<Capture> sample;
                {
                    std::unique_lock<std::mutex> lock(mutex);
                    changed.wait(lock, [&] { return stop || optionsChanged || pending.has_value(); });
                    if (stop) return;
                    optionsChanged = false;
                    request = options;
                    sample.swap(pending);
                }
                if (!request.visible)
                {
                    sensors.reset();
                    continue;
                }
                if (!sensors) sensors = std::make_unique<Sensors>();
                if (!sample) continue;
                sensors->collect(*sample, request);
                bool wake;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    if (stop) return;
                    if (!options.visible) continue;
                    wake = !completed;
                    completed = std::move(sample);
                }
                if (wake && !PostMessageW(window, FrameReady, 0, 0)) fail();
            }
        }
        catch (...) { fail(); }
    }

public:
    void start(HWND host)
    {
        window = host;
        worker = std::thread([this] { run(); });
    }
    ~Stream()
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stop = true;
        }
        changed.notify_one();
        if (worker.joinable()) worker.join();
    }
    void configure(const SensorOptions& request)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            options = request;
            optionsChanged = true;
            detail = request.visible && (request.perCore || request.perDisk);
            wanted = request.visible;
            if (!request.visible)
            {
                pending.reset();
                completed.reset();
            }
        }
        changed.notify_one();
    }
    bool listening() const { return wanted && !failed; }
    bool needOwners() const { return detail; }
    void submit(Capture input)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            pending = std::move(input);
        }
        changed.notify_one();
    }
    std::optional<Capture> take()
    {
        std::optional<Capture> output;
        std::lock_guard<std::mutex> lock(mutex);
        output.swap(completed);
        return output;
    }
    bool hasFailed() const { return failed; }
    void fail() noexcept
    {
        failed = true;
        OutputDebugStringW(L"System Informer: dashboard sampling stopped unexpectedly.\n");
        PostMessageW(window, FrameReady, 0, 0);
    }
};
}
