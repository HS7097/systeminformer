// SPDX-License-Identifier: MIT
#pragma once

#include "model.hpp"
#include <cwchar>

namespace dashboard
{
struct Readings
{
    double cpuTemp = Missing, cpuWatts = Missing, gpuTemp = Missing, gpuWatts = Missing;
    double gpuMHz = Missing, vramMHz = Missing, cpuMHz = Missing;
    std::map<unsigned, double> clocks;

    bool any() const
    {
        return known(cpuTemp) || known(cpuWatts) || known(gpuTemp) || known(gpuWatts) ||
            known(cpuMHz) || known(gpuMHz) || known(vramMHz) || !clocks.empty();
    }

    // Match sensor names, never fixed column positions, device models or local paths.
    void accept(std::wstring name, double value)
    {
        if (!known(value)) return;
        const auto bar = name.rfind(L'|');
        if (bar != name.npos) name.erase(0, bar + 1);
        auto unit = name.rfind(L" [");
        if (unit != name.npos) name.resize(unit);
        name = lower(name);
        if (name == L"cpu package power" || name == L"cpu 封装功率" || name == L"cpu package power (smu)")
            cpuWatts = value;
        else if (!known(cpuWatts) && name == L"cpu ppt")
            cpuWatts = value;
        else if (name == L"cpu (tctl/tdie)" || name == L"cpu package" || name == L"cpu 封装")
            cpuTemp = value;
        else if (name == L"gpu power" || name == L"gpu 功率" || name == L"gpu total board power")
            gpuWatts = value;
        else if (name == L"gpu temperature" || name == L"gpu 温度")
            gpuTemp = value;
        else if (name == L"gpu clock" || name == L"gpu 频率")
            gpuMHz = value;
        else if (name == L"gpu memory clock" || name == L"显存频率")
            vramMHz = value;
        else if (name == L"core clocks (avg)" || name == L"核心频率 (avg)")
            cpuMHz = value;
        else if (name.compare(0, 5, L"core ") == 0 && name.size() > 6 && iswdigit(name[5]))
        {
            wchar_t* tail = nullptr;
            unsigned long core = wcstoul(name.c_str() + 5, &tail, 10);
            if (core < 4096 && (wcsncmp(tail, L" clock", 6) == 0 || wcsncmp(tail, L" 频率", 3) == 0))
                clocks[core] = value;
        }
    }

    void apply(Machine& m) const
    {
        auto fill = [](double& dest, double value) { if (!known(dest) && known(value)) dest = value; };
        fill(m.cpuTemp, cpuTemp);
        fill(m.cpuWatts, cpuWatts);
        fill(m.gpuTemp, gpuTemp);
        fill(m.gpuWatts, gpuWatts);
        fill(m.gpuMHz, gpuMHz);
        fill(m.memoryMHz, vramMHz);
        if (known(cpuMHz)) m.cpuMHz = cpuMHz;
        for (auto& [n, mhz] : clocks)
            if (n < m.cores.size()) m.cores[n].mhz = mhz;
    }
};

inline std::vector<std::wstring> splitCsv(const std::wstring& line, wchar_t delimiter)
{
    std::vector<std::wstring> cells(1);
    bool quoted = false;
    for (size_t i = 0; i < line.size(); i++)
    {
        auto c = line[i];
        if (c == L'"')
        {
            if (quoted && i + 1 < line.size() && line[i + 1] == c)
            {
                cells.back().push_back(c);
                ++i;
            }
            else quoted = !quoted;
        }
        else if (c == delimiter && !quoted) cells.emplace_back();
        else if (c != L'\r' && c != L'\n') cells.back() += c;
    }
    if (quoted) return {};
    return cells;
}

inline Readings parseCsv(const std::wstring& header, const std::wstring& line)
{
    const wchar_t sep = std::count(header.begin(), header.end(), L';') >
        std::count(header.begin(), header.end(), L',') ? L';' : L',';
    auto names = splitCsv(header, sep);
    auto values = splitCsv(line, sep);
    Readings result;
    if (names.size() != values.size()) return result;
    for (size_t i = 0; i < names.size(); ++i)
    {
        if (values[i].empty()) continue;
        if (sep == L';') std::replace(values[i].begin(), values[i].end(), L',', L'.');
        wchar_t* end = nullptr;
        double d = wcstod(values[i].c_str(), &end);
        if (end != values[i].c_str() && *end == 0)
            result.accept(names[i], d);
    }
    return result;
}
}
