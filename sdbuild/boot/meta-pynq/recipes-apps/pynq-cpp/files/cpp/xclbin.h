// Copyright (C) 2026 Advanced Micro Devices, Inc.
// SPDX-License-Identifier: BSD-3-Clause
#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <grpcpp/server_context.h>
#include <experimental/xrt_xclbin.h>

std::string read_text(const std::filesystem::path& path);
void write_text(const std::filesystem::path& path, const std::string& data);
bool system_memory_contains(const std::string& iomem, uint64_t address, uint64_t size);

class XclbinImage {
public:
    std::filesystem::path directory;
    std::filesystem::path path;
    std::filesystem::path firmware;

    XclbinImage();
    ~XclbinImage();
    void generate(const std::string& topology, grpc::ServerContext* context);
    void validate() const;
    bool is_system_memory(uint32_t index, const std::string& iomem) const;
    std::map<uint32_t, std::string> memory_topology() const;
    std::map<uint32_t, std::pair<uint64_t, uint64_t>> memories() const;
};
