// Copyright (C) 2026 Advanced Micro Devices, Inc.
// SPDX-License-Identifier: BSD-3-Clause

#include "iic.h"
#include "iic_controller.h"
#include <chrono>
#include <fcntl.h>
#include <fstream>
#include <limits>
#include <map>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>

namespace {
using Clock = std::chrono::steady_clock;
constexpr auto operation_timeout = std::chrono::seconds(5);
constexpr uint32_t max_transfer = 65536;

std::string read_text(const char* path) {
    std::ifstream file(path);
    std::string value;
    std::getline(file, value);
    return value;
}

std::string generation() {
    return read_text("/proc/sys/kernel/random/boot_id") + ":" + read_text("/tmp/pynq_pl_state");
}

struct Registers {
    void* mapping = MAP_FAILED;
    size_t size;
    volatile uint32_t* data;

    Registers(uint64_t base, uint64_t length) {
        auto page = static_cast<uint64_t>(sysconf(_SC_PAGESIZE));
        auto offset = base % page;
        size = static_cast<size_t>(offset + length);
        int fd = ::open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);
        if (fd < 0)
            throw std::runtime_error("Cannot open AXI IIC physical memory");
        mapping = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, base - offset);
        ::close(fd);
        if (mapping == MAP_FAILED)
            throw std::runtime_error("Cannot map AXI IIC registers");
        data = reinterpret_cast<volatile uint32_t*>(static_cast<char*>(mapping) + offset);
    }

    ~Registers() {
        if (mapping != MAP_FAILED)
            munmap(mapping, size);
    }
};

struct Bus {
    Registers registers;
    IicController controller;
    std::string owner;
    std::string generation;
    uint64_t length;

    Bus(uint64_t base, uint64_t length) : registers(base, length),
        controller([this](uint32_t offset) { return registers.data[offset / 4]; },
                   [this](uint32_t offset, uint32_t value) { registers.data[offset / 4] = value; }),
        generation(::generation()), length(length) {}
};

struct Session {
    grpc::ServerContext* context;
    std::shared_ptr<Bus> bus;
    std::string generation;
};
}

struct IicService::Impl {
    std::mutex mutex;
    std::map<uint64_t, std::shared_ptr<Bus>> buses;
    std::map<std::string, Session> sessions;

    void release(const std::string& owner) {
        auto found = sessions.find(owner);
        if (found == sessions.end())
            return;
        auto& bus = *found->second.bus;
        if (bus.owner == owner) {
            // Never touch mappings after an externally replaced overlay.
            if (found->second.generation == generation())
                bus.controller.reset();
            bus.owner.clear();
        }
        sessions.erase(found);
        for (auto it = buses.begin(); it != buses.end();) {
            if (it->second.use_count() == 1)
                it = buses.erase(it);
            else
                ++it;
        }
    }
};

IicService::IicService() : impl_(std::make_unique<Impl>()) {}
IicService::~IicService() = default;

std::unique_lock<std::mutex> IicService::reconfigure() {
    std::unique_lock<std::mutex> lock(impl_->mutex);
    for (auto& item : impl_->buses) {
        if (!item.second->owner.empty() && item.second->generation == generation())
            item.second->controller.reset();
    }
    impl_->sessions.clear();
    impl_->buses.clear();
    return lock;
}

grpc::Status IicService::open(grpc::ServerContext* context, const iic::OpenRequest* request,
                              grpc::ServerWriter<iic::OpenResponse>* writer) {
    auto owner = request->owner();
    auto base = request->base_address(), length = request->length();
    if (owner.empty() || owner.size() > 128 || base % 4 || length < 0x124 || length > 65536 ||
        base > uint64_t(std::numeric_limits<off_t>::max()) - length)
        return {grpc::StatusCode::INVALID_ARGUMENT, "Invalid AXI IIC owner or register region"};
    const auto expected = request->boot_id() + ":" + request->overlay_marker();
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (expected != generation())
            return {grpc::StatusCode::FAILED_PRECONDITION, "AXI IIC overlay changed"};
        if (impl_->sessions.count(owner))
            return {grpc::StatusCode::ALREADY_EXISTS, "AXI IIC owner already exists"};
        try {
            auto& bus = impl_->buses[base];
            if (bus && bus->generation != expected)
                bus.reset();
            if (!bus)
                bus = std::make_shared<Bus>(base, length);
            if (bus->length != length)
                return {grpc::StatusCode::INVALID_ARGUMENT, "AXI IIC region conflicts with an existing mapping"};
            impl_->sessions.emplace(owner, Session{context, bus, expected});
        } catch (const std::exception& error) {
            impl_->buses.erase(base);
            return {grpc::StatusCode::INTERNAL, error.what()};
        }
    }
    iic::OpenResponse response;
    bool connected = writer->Write(response);
    while (connected && !context->IsCancelled()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (!impl_->sessions.count(owner) || expected != generation())
            break;
    }
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->release(owner);
    }
    return context->IsCancelled() ? grpc::Status::OK
        : grpc::Status(grpc::StatusCode::FAILED_PRECONDITION, "AXI IIC controller lease ended");
}

grpc::Status IicService::transfer(grpc::ServerContext* context, const iic::TransferRequest* request,
                                  iic::TransferResponse* response) {
    auto operation = request->operation();
    if (request->address() > 0x7f || operation < iic::TransferRequest::SEND ||
        operation > iic::TransferRequest::WAIT ||
        (operation != iic::TransferRequest::WAIT && (!request->length() || request->length() > max_transfer)) ||
        (operation == iic::TransferRequest::SEND && request->data().size() != request->length()))
        return {grpc::StatusCode::INVALID_ARGUMENT, "Invalid AXI IIC transaction"};
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto found = impl_->sessions.find(request->owner());
    if (found == impl_->sessions.end())
        return {grpc::StatusCode::FAILED_PRECONDITION, "AXI IIC controller lease ended"};
    auto& session = found->second;
    if (session.generation != generation())
        return {grpc::StatusCode::FAILED_PRECONDITION, "AXI IIC overlay changed"};
    auto& bus = *session.bus;
    if (!bus.owner.empty() && bus.owner != request->owner())
        return {grpc::StatusCode::RESOURCE_EXHAUSTED, "AXI IIC bus is held by another client"};
    bus.owner = request->owner();
    auto deadline = Clock::now() + operation_timeout;
    auto check = [&] {
        if (context->IsCancelled() || session.context->IsCancelled())
            throw std::runtime_error("AXI IIC transaction cancelled");
        if (Clock::now() >= deadline)
            throw std::runtime_error("Timed out waiting for AXI IIC controller");
    };
    try {
        if (operation == iic::TransferRequest::SEND)
            bus.controller.send(request->address(), request->data(), request->repeated_start(), check);
        else if (operation == iic::TransferRequest::RECEIVE)
            response->set_data(bus.controller.receive(request->address(), request->length(), request->repeated_start(), check));
        else
            bus.controller.wait(check);
        if (!request->repeated_start())
            bus.owner.clear();
        response->set_transferred(request->length());
        return grpc::Status::OK;
    } catch (const IicController::BusError& error) {
        bus.controller.reset();
        bus.owner.clear();
        if (!error.transferred)
            return {grpc::StatusCode::ABORTED, error.what()};
        response->set_transferred(error.transferred);
        response->set_data(error.data);
        return grpc::Status::OK;
    } catch (const std::exception& error) {
        bus.controller.reset();
        bus.owner.clear();
        return {grpc::StatusCode::ABORTED, error.what()};
    }
}
