// Copyright (C) 2026 Advanced Micro Devices, Inc.
// SPDX-License-Identifier: BSD-3-Clause
#include "xclbin.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <set>
#include <sstream>
#include <vector>
#include <thread>
#include <sys/wait.h>
#include <unistd.h>

std::string read_text(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void write_text(const std::filesystem::path& path, const std::string& data)
{
    std::ofstream output(path, std::ios::binary);
    output.write(data.data(), data.size());
    output.close();
    if (!output)
        throw std::runtime_error("Cannot write " + path.string());
}

static std::vector<std::pair<uint64_t, uint64_t>> system_memory_regions(const std::string& iomem)
{
    std::vector<std::pair<uint64_t, uint64_t>> regions;
    std::istringstream input(iomem);
    std::string line;
    while (std::getline(input, line)) {
        std::istringstream entry(line);
        uint64_t start, end;
        char dash, colon;
        std::string label;
        entry >> std::ws;
        if (!std::isxdigit(entry.peek()) || !(entry >> std::hex >> start >> dash >> std::ws) ||
            dash != '-' || !std::isxdigit(entry.peek()) ||
            !(entry >> end >> colon >> std::ws) || colon != ':' || start > end || !end)
            continue;
        std::getline(entry, label);
        if (label == "System RAM")
            regions.emplace_back(start, end);
    }
    std::sort(regions.begin(), regions.end());
    return regions;
}

bool system_memory_contains(const std::string& iomem, uint64_t address, uint64_t size)
{
    if (!size || size - 1 > std::numeric_limits<uint64_t>::max() - address)
        return false;
    auto last = address + size - 1;
    for (const auto& region : system_memory_regions(iomem)) {
        if (region.first > address)
            break;
        if (region.second < address)
            continue;
        if (last <= region.second)
            return true;
        address = region.second + 1;
    }
    return false;
}

bool XclbinImage::is_system_memory(uint32_t index, const std::string& iomem) const
{
    xrt::xclbin binary(path.string());
    for (const auto& memory : binary.get_mems()) {
        if (memory.get_index() != index)
            continue;
        if (memory.get_tag() == "PSDDR")
            return true;
        auto regions = system_memory_regions(iomem);
        if (regions.empty())
            throw std::runtime_error("Cannot determine physical PS memory regions");
        auto start = memory.get_base_address();
        auto end = start + memory.get_size_kb() * 1024;
        return std::any_of(regions.begin(), regions.end(), [&](const auto& region) {
            return start <= region.second && region.first < end;
        });
    }
    return false;
}

XclbinImage::XclbinImage()
{
    auto pattern = (std::filesystem::temp_directory_path() / "pynq-xclbin-XXXXXX").string();
    if (!mkdtemp(pattern.data()))
        throw std::runtime_error("Cannot stage XCLBIN");
    directory = pattern;
    path = directory / "overlay.xclbin";
}

XclbinImage::~XclbinImage()
{
    std::error_code error;
    if (!firmware.empty()) {
        std::filesystem::remove(firmware, error);
        if (error)
            std::cerr << "Firmware cleanup: " << error.message() << std::endl;
    }
    std::filesystem::remove_all(directory, error);
    if (error)
        std::cerr << "XCLBIN cleanup: " << error.message() << std::endl;
}

void XclbinImage::generate(const std::string& topology, grpc::ServerContext* context)
{
    auto specification = directory / "mem.json";
    auto generated = directory / "generated.xclbin";
    write_text(specification, topology);
    auto section = "MEM_TOPOLOGY:JSON:" + specification.string();
    auto pid = fork();
    if (pid < 0)
        throw std::runtime_error("Cannot start xclbinutil");
    if (!pid) {
        execlp("xclbinutil", "xclbinutil", "--input", path.c_str(),
               "--remove-section", "GROUP_TOPOLOGY", "--replace-section", section.c_str(),
               "--skip-bank-grouping", "--output", generated.c_str(), nullptr);
        _exit(127);
    }
    int status = 0;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    for (;;) {
        auto result = waitpid(pid, &status, WNOHANG);
        if (result == pid)
            break;
        if (result < 0 && errno != EINTR)
            throw std::runtime_error("Cannot wait for xclbinutil");
        if (context->IsCancelled() || std::chrono::steady_clock::now() >= deadline) {
            kill(pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            throw std::runtime_error("XCLBIN generation cancelled or timed out");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status))
        throw std::runtime_error("xclbinutil could not generate memory topology");
    std::filesystem::rename(generated, path);
}

void XclbinImage::validate() const
{
    auto size = std::filesystem::file_size(path);
    constexpr auto start = offsetof(axlf, m_sections);
    axlf header{};
    std::ifstream input(path, std::ios::binary);
    input.read(reinterpret_cast<char*>(&header), start);
    if (!input || std::memcmp(header.m_magic, "xclbin2", sizeof(header.m_magic)) ||
        header.m_header.m_length != size || size < start ||
        header.m_header.m_numSections > (size - start) / sizeof(axlf_section_header))
        throw std::runtime_error("Invalid XCLBIN header");
    auto table_end = start + header.m_header.m_numSections * sizeof(axlf_section_header);
    std::set<uint32_t> topologies;
    for (uint32_t index = 0; index < header.m_header.m_numSections; ++index) {
        axlf_section_header section{};
        input.read(reinterpret_cast<char*>(&section), sizeof(section));
        if (!input || section.m_sectionOffset < table_end || section.m_sectionOffset > size ||
            section.m_sectionSize > size - section.m_sectionOffset)
            throw std::runtime_error("Invalid XCLBIN section bounds");
        if (section.m_sectionKind != MEM_TOPOLOGY && section.m_sectionKind != ASK_GROUP_TOPOLOGY)
            continue;
        if (!topologies.insert(section.m_sectionKind).second)
            throw std::runtime_error("Duplicate XCLBIN memory topology");
        constexpr auto entries = offsetof(mem_topology, m_mem_data);
        int32_t count = -1;
        std::ifstream topology(path, std::ios::binary);
        topology.seekg(section.m_sectionOffset);
        topology.read(reinterpret_cast<char*>(&count), sizeof(count));
        if (!topology || count < 0 || section.m_sectionSize < entries ||
            uint64_t(count) > (section.m_sectionSize - entries) / sizeof(mem_data))
            throw std::runtime_error("Invalid XCLBIN memory topology");
    }
}

std::map<uint32_t, std::pair<uint64_t, uint64_t>> XclbinImage::memories() const
{
    std::map<uint32_t, std::pair<uint64_t, uint64_t>> result;
    xrt::xclbin binary(path.string());
    for (const auto& memory : binary.get_mems()) {
        if (!memory.get_used() || !memory.get_size_kb())
            continue;
        auto base = memory.get_base_address();
        auto size_kb = memory.get_size_kb();
        if (size_kb > (std::numeric_limits<uint64_t>::max() - base) / 1024)
            throw std::runtime_error("Memory address range overflows");
        result.emplace(memory.get_index(), std::make_pair(base, size_kb * 1024));
    }
    return result;
}

std::map<uint32_t, std::string> XclbinImage::memory_topology() const
{
    validate();
    std::map<uint32_t, std::string> result;
    axlf header{};
    std::ifstream input(path, std::ios::binary);
    input.read(reinterpret_cast<char*>(&header), offsetof(axlf, m_sections));
    for (uint32_t index = 0; index < header.m_header.m_numSections; ++index) {
        axlf_section_header section{};
        input.read(reinterpret_cast<char*>(&section), sizeof(section));
        if (section.m_sectionKind != MEM_TOPOLOGY && section.m_sectionKind != ASK_GROUP_TOPOLOGY)
            continue;
        auto next = input.tellg();
        input.seekg(section.m_sectionOffset);
        std::string data(section.m_sectionSize, '\0');
        input.read(data.data(), data.size());
        if (!input)
            throw std::runtime_error("Cannot read XCLBIN memory topology");
        result.emplace(section.m_sectionKind, std::move(data));
        input.seekg(next);
    }
    return result;
}
