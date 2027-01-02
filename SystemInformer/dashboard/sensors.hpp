// SPDX-License-Identifier: MIT
#pragma once
#include "model.hpp"
#include <memory>

namespace dashboard
{
// All potentially blocking queries run on the dashboard sampler thread.
struct SensorOptions
{
    std::wstring csv;
    bool perCore = false;
    bool perDisk = false;
    bool visible = false;
};

// One reader per sampler. Retain the user's original selection, not just the
// last rotated file: a later launch may find that both files were archived.
class SensorLog
{
    std::wstring selected, active;
    uint64_t nextLookup = 0;
public:
    void apply(const std::wstring& path, Machine& system);
};

class Sensors
{
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    Sensors();
    ~Sensors();
    void collect(Capture& frame, const SensorOptions& options);
};

class AttributionTrace
{
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    AttributionTrace();
    ~AttributionTrace();
    void collect(Capture& frame, const std::vector<unsigned>& cpuToCore, const SensorOptions& options);
};
}
