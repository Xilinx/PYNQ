#include <iostream>
#include <memory>
#include <string>
#include <fstream>
#include <sys/mman.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstdint>
#include <cmath>
#include <vector>
#include <stdexcept>
#include <cstring>
#include <sys/types.h> // For off_t
#include <ctime>
#include <cstdlib>
#include <unordered_map>
#include <grpcpp/ext/proto_server_reflection_plugin.h>
#include <grpcpp/grpcpp.h>
#include <grpcpp/health_check_service_interface.h>
#include <numeric>
#include <sstream>
#include <filesystem>
#include <cerrno>
#include <mutex>
#include <chrono>
#include <functional>
#include <map>


#include <remote_device.grpc.pb.h>
#include <mmio.grpc.pb.h>
#include <buffer.grpc.pb.h>
#include <gpio.grpc.pb.h>
#ifdef RFSOC
#include <xrfclk.grpc.pb.h>
#include <xrfdc.grpc.pb.h>
#endif

#include "buffer.cc"
#include "mmio.h"
#include "device.h"
#include "interrupt.h"
#include "gpio.h"
#include "iic.h"
#include "xclbin.h"
#ifdef RFSOC
#include "xrfclk.h"
#include "xrfdc.h"
#endif

#include <xrt/xrt_bo.h>
#include <xrt/xrt_device.h>

// Namespaces from grpc.pb.h to simplify code
using buffer::AddressRequest;
using buffer::AddressResponse;
using buffer::AllocateRequest;
using buffer::AllocateResponse;
using buffer::BufferReadRequest;
using buffer::BufferReadResponse;
using buffer::BufferWriteRequest;
using buffer::BufferWriteResponse;
using buffer::CacheableRequest;
using buffer::CacheableResponse;
using buffer::FlushRequest;
using buffer::FlushResponse;
using buffer::FreeBufferRequest;
using buffer::FreeBufferResponse;
using buffer::InvalidateRequest;
using buffer::InvalidateResponse;
using buffer::RemoteBuffer;
using grpc::Server;
using grpc::ServerBuilder;
using grpc::ServerContext;
using grpc::ServerReader;
using grpc::ServerWriter;
using grpc::Status;
using mmio::GetMmioRequest;
using mmio::GetMmioResponse;
using mmio::Mmio;
using mmio::ReadRequest;
using mmio::ReadResponse;
using mmio::ReleaseMmioRequest;
using mmio::ReleaseMmioResponse;
using mmio::WriteRequest;
using mmio::WriteResponse;
using remote_device::DownloadRequest;
using remote_device::DownloadResponse;
using remote_device::RemoteDevice;
using remote_device::SetBitstreamAttrsRequest;
using remote_device::SetBitstreamAttrsResponse;
using remote_device::SetPlClkRequest;
using remote_device::SetPlClkResponse;
using remote_device::ShutdownRequest;
using remote_device::ShutdownResponse;
using remote_device::ReadFileRequest;
using remote_device::ReadFileResponse;
using remote_device::WriteFileRequest;
using remote_device::WriteFileResponse;
using remote_device::ExistsFileRequest;
using remote_device::ExistsFileResponse;
using remote_device::MakeDirRequest;
using remote_device::MakeDirResponse;
using remote_device::RemoveDirRequest;
using remote_device::RemoveDirResponse;
using gpio::GetGpioRequest;
using gpio::GetGpioResponse;
using gpio::GpioReadRequest;
using gpio::GpioReadResponse;
using gpio::GpioWriteRequest;
using gpio::GpioWriteResponse;
using gpio::GpioUnexportRequest;
using gpio::GpioUnexportResponse;
using gpio::GpioIsExportedRequest;
using gpio::GpioIsExportedResponse;
using gpio::GetGpioBasePathRequest;
using gpio::GetGpioBasePathResponse;
using gpio::GetGpioNPinsRequest;
using gpio::GetGpioNPinsResponse;
using gpio::Gpio;
#ifdef RFSOC
using xrfclk::FindDevicesRequest;
using xrfclk::FindDevicesResponse;
using xrfclk::WriteLmkRegsRequest;
using xrfclk::WriteLmkRegsResponse;
using xrfclk::WriteLmxRegsRequest;
using xrfclk::WriteLmxRegsResponse;
using xrfclk::Xrfclk;
using xrfdc::CfgInitializeRequest;
using xrfdc::CfgInitializeResponse;
using xrfdc::GetIPStatusRequest;
using xrfdc::GetIPStatusResponse;
using xrfdc::TileControlRequest;
using xrfdc::TileControlResponse;
using xrfdc::SetupFIFORequest;
using xrfdc::DynamicPLLConfigRequest;
using xrfdc::GetFabRdVldWordsResponse;
using xrfdc::GetFabWrVldWordsResponse;
using xrfdc::GetDitherResponse;
using xrfdc::GetDecoderModeResponse;
using xrfdc::GetOutputCurrResponse;
using xrfdc::GetInvSincFIRResponse;
using xrfdc::GetDataPathModeResponse;
using xrfdc::GetIMRPassModeResponse;
using xrfdc::GetDACCompModeResponse;
#endif

#define DEBUG

static std::string new_resource_session()
{
    std::ifstream source("/proc/sys/kernel/random/uuid");
    std::string session;
    if (!(source >> session))
        throw std::runtime_error("Cannot create remote resource session");
    return session;
}

class BufferImpl final : public RemoteBuffer::Service
{
private:
    xrt::device device;
    XrtBufferManager manager;
    std::recursive_mutex mutex_;
    std::unique_ptr<XclbinImage> active_xclbin_;
    std::map<uint32_t, std::pair<uint64_t, uint64_t>> memory_groups_;
    std::string active_marker_;
    bool valid_ = true;
    std::unordered_map<std::string, std::unique_ptr<BufferRemote>> buffers_;
    const std::string session_ = new_resource_session();
    uint64_t next_buffer_ = 0;

    bool ready()
    {
        valid_ = valid_ && (!active_xclbin_ || read_text("/tmp/pynq_pl_state") == active_marker_);
        return valid_;
    }

    template <typename Operation>
    Status use(const std::string &id, Operation operation)
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        try {
            if (!ready())
                return Status(grpc::StatusCode::FAILED_PRECONDITION,
                              "The overlay has changed; reload its metadata");
            auto found = buffers_.find(id);
            if (found == buffers_.end())
                return Status(grpc::StatusCode::NOT_FOUND, "Buffer not found");
            return operation(*found->second);
        } catch (const std::exception &error) {
            return Status(grpc::StatusCode::INTERNAL, error.what());
        }
    }

    Status write_buffer(ServerContext *context, ServerReader<BufferWriteRequest> *reader,
                        bool synchronize)
    {
        BufferWriteRequest request;
        if (!reader->Read(&request))
            return Status(grpc::StatusCode::INVALID_ARGUMENT, "Buffer write is empty");
        const auto id = request.buffer_id();
        return use(id, [&](BufferRemote &buffer) {
            size_t position = 0;
            do {
                if (context->IsCancelled())
                    return Status(grpc::StatusCode::CANCELLED, "Buffer write cancelled");
                if (request.buffer_id() != id)
                    return Status(grpc::StatusCode::INVALID_ARGUMENT, "Buffer changed during write");
                const bool explicit_range = synchronize || request.end();
                const uint64_t start = explicit_range ? request.start() : position;
                const uint64_t size = request.data().size();
                if (start > buffer.size_ || size > buffer.size_ - start ||
                    (explicit_range && (request.end() < start || request.end() - start != size)))
                    return Status(grpc::StatusCode::INVALID_ARGUMENT, "Write exceeds the buffer range");
                if (synchronize && size)
                    buffer.invalidate(size, start);
                std::memcpy(buffer.data_ + start, request.data().data(), size);
                if (synchronize && size)
                    buffer.flush(size, start);
                position = start + size;
            } while (reader->Read(&request));
            if (context->IsCancelled())
                return Status(grpc::StatusCode::CANCELLED, "Buffer write cancelled");
            return Status::OK;
        });
    }

    Status read_buffer(ServerContext *context, const BufferReadRequest *request,
                       ServerWriter<BufferReadResponse> *writer, bool synchronize)
    {
        return use(request->buffer_id(), [&](BufferRemote &buffer) {
            const uint64_t start = request->start();
            const uint64_t end = (synchronize || request->end()) ? request->end() : buffer.size_;
            if (start > end || end > buffer.size_)
                return Status(grpc::StatusCode::INVALID_ARGUMENT, "Read exceeds the buffer range");
            if (synchronize && end > start)
                buffer.invalidate(end - start, start);
            for (uint64_t offset = start; offset < end;) {
                if (context->IsCancelled())
                    return Status(grpc::StatusCode::CANCELLED, "Buffer read cancelled");
                const auto size = std::min<uint64_t>(end - offset, 1024 * 1024);
                BufferReadResponse response;
                response.set_data(buffer.data_ + offset, size);
                if (!writer->Write(response))
                    return Status(grpc::StatusCode::CANCELLED, "Buffer read cancelled");
                offset += size;
            }
            return Status::OK;
        });
    }

public:
    std::unique_lock<std::recursive_mutex> invalidate()
    {
        std::unique_lock<std::recursive_mutex> lock(mutex_);
        valid_ = false;
        write_text("/tmp/pynq_pl_state", "invalid");
        return lock;
    }

    Status load_xclbin(ServerContext* context,
                       ServerReader<remote_device::XclbinRequest>* reader,
                       remote_device::XclbinResponse* response,
                       const std::function<Status(bool)>& prepare, bool& programmed)
    {
        remote_device::XclbinRequest header, chunk;
        if (!reader->Read(&header))
            return {grpc::StatusCode::INVALID_ARGUMENT, "Missing XCLBIN request"};
        try {
            auto candidate = std::make_unique<XclbinImage>();
            std::ofstream metadata(candidate->path, std::ios::binary);
            std::ofstream firmware(candidate->directory / "firmware", std::ios::binary);
            while (reader->Read(&chunk)) {
                metadata.write(chunk.data().data(), chunk.data().size());
                firmware.write(chunk.firmware_data().data(), chunk.firmware_data().size());
                if (!metadata || !firmware)
                    throw std::runtime_error("Cannot stage XCLBIN upload");
            }
            metadata.close();
            firmware.close();
            if (!metadata || !firmware)
                throw std::runtime_error("Cannot close XCLBIN upload");
            if (context->IsCancelled())
                return {grpc::StatusCode::CANCELLED, "XCLBIN upload cancelled"};
            candidate->validate();
            if (!header.topology().empty()) {
                candidate->generate(header.topology(), context);
                candidate->validate();
            }
            auto groups = candidate->memories();
            if (header.prepare_only()) {
                if (!header.topology().empty())
                    response->set_data(read_text(candidate->path));
                return Status::OK;
            }
            auto name = header.firmware_name();
            if (name.empty() || std::filesystem::path(name).filename() != name ||
                name == "." || name == ".." || header.marker().empty() ||
                !std::filesystem::file_size(candidate->directory / "firmware"))
                return {grpc::StatusCode::INVALID_ARGUMENT, "Missing firmware image or generation"};
            candidate->firmware = std::filesystem::path("/lib/firmware") /
                (candidate->directory.filename().string() + "-" + name);
            std::filesystem::copy_file(candidate->directory / "firmware", candidate->firmware);
            std::filesystem::remove(candidate->directory / "firmware");
            std::lock_guard<std::recursive_mutex> lock(mutex_);
            if (read_text("/tmp/pynq_pl_state") != header.expected_marker())
                return {grpc::StatusCode::FAILED_PRECONDITION, "Another client changed the overlay"};
            if (header.partial() && (!ready() || !active_xclbin_ || candidate->memory_topology() != active_xclbin_->memory_topology()))
                return {grpc::StatusCode::FAILED_PRECONDITION, "Partial overlay changes memory topology"};
            if (header.partial() && !buffers_.empty())
                return {grpc::StatusCode::FAILED_PRECONDITION, "Free remote buffers before downloading a partial overlay"};
            if (context->IsCancelled())
                return {grpc::StatusCode::CANCELLED, "Overlay loading cancelled"};
            auto status = prepare(!header.partial());
            if (!status.ok())
                return status;
            valid_ = false;
            write_text("/tmp/pynq_pl_state", "invalid");
            for (auto address : header.shutdown_addresses()) {
                MMIO control(address, sizeof(uint32_t));
                if (!control.contains(0, sizeof(uint32_t)))
                    throw std::runtime_error("Cannot map overlay shutdown controller");
                control.write(1, 0);
                auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
                while (control.read(0) != 0x0f) {
                    if (context->IsCancelled() || std::chrono::steady_clock::now() >= deadline)
                        throw std::runtime_error("Overlay shutdown cancelled or timed out");
                }
            }
            write_text("/sys/class/fpga_manager/fpga0/flags", header.partial() ? "1" : "0");
            programmed = true;
            write_text("/sys/class/fpga_manager/fpga0/firmware", candidate->firmware.filename().string());
            // Keep the old buffers until their programmable logic has stopped.
            buffers_.clear();
            for (const auto& update : header.registers()) {
                MMIO reg(update.address(), sizeof(uint32_t));
                if (!reg.contains(0, sizeof(uint32_t)))
                    throw std::runtime_error("Cannot map AXI configuration register");
                reg.write(update.value(), 0);
                if (reg.read(0) != update.value())
                    throw std::runtime_error("AXI configuration readback failed");
            }
            if (!header.partial()) {
                device.load_xclbin(candidate->path.string());
                active_xclbin_ = std::move(candidate);
                memory_groups_ = std::move(groups);
                active_marker_ = header.marker();
            }
            write_text("/tmp/pynq_pl_state", header.partial() ? header.expected_marker() : header.marker());
            valid_ = true;
            response->set_loaded(true);
            return Status::OK;
        } catch (const std::exception& error) {
            return {grpc::StatusCode::INTERNAL, error.what()};
        }
    }

    std::string device_name;

    BufferImpl() : device("0"), manager(device)
    {
        device_name = device.get_info<xrt::info::device::name>();
    }

    Status allocate(ServerContext *, const AllocateRequest *request, AllocateResponse *response) override
    {
        if (request->size() <= 0)
            return {grpc::StatusCode::INVALID_ARGUMENT, "Buffer size must be positive"};
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        try {
            if (!ready() || request->overlay_marker() != read_text("/tmp/pynq_pl_state"))
                return {grpc::StatusCode::FAILED_PRECONDITION, "The overlay has changed; reload its metadata"};
            const bool named = request->has_memory_group();
            if (named && !active_xclbin_)
                return {grpc::StatusCode::FAILED_PRECONDITION, "Load an overlay before selecting a memory"};
            const auto group = named ? request->memory_group() : 0;
            if (active_xclbin_ && !memory_groups_.count(group))
                return {grpc::StatusCode::INVALID_ARGUMENT, "Memory group is not available"};
            const auto size = static_cast<size_t>(request->size());
            auto buffer = std::make_unique<BufferRemote>(
                size, request->dtype(), manager, request->cacheable(), group);
            if (named) {
                const auto& region = memory_groups_.at(group);
                const auto address = buffer->physical_address();
                if (address < region.first || address - region.first > region.second ||
                    size > region.second - (address - region.first))
                    return {grpc::StatusCode::FAILED_PRECONDITION, "XRT allocated outside the selected memory; check the image memory reservations"};
            }
            if (active_xclbin_) {
                const auto iomem = read_text("/proc/iomem");
                if (active_xclbin_->is_system_memory(group, iomem) &&
                    !system_memory_contains(iomem, buffer->physical_address(), size))
                    return {grpc::StatusCode::FAILED_PRECONDITION, "XRT allocated outside physical PS memory; check the image memory reservations"};
            }
            const auto id = session_ + ":" + std::to_string(next_buffer_++);
            buffers_.emplace(id, std::move(buffer));
            response->set_buffer_id(id);
            if (named)
                response->set_memory_group(group);
            return Status::OK;
        } catch (const std::exception &error) {
            return {grpc::StatusCode::RESOURCE_EXHAUSTED, error.what()};
        }
    }

    Status write(ServerContext *context, ServerReader<BufferWriteRequest> *reader,
                 BufferWriteResponse *) override
    {
        return write_buffer(context, reader, false);
    }

    Status write_ranges(ServerContext *context, ServerReader<BufferWriteRequest> *reader,
                        BufferWriteResponse *) override
    {
        return write_buffer(context, reader, true);
    }

    Status read(ServerContext *context, const BufferReadRequest *request,
                ServerWriter<BufferReadResponse> *writer) override
    {
        return read_buffer(context, request, writer, false);
    }

    Status read_ranges(ServerContext *context, const BufferReadRequest *request,
                       ServerWriter<BufferReadResponse> *writer) override
    {
        return read_buffer(context, request, writer, true);
    }

    Status freebuffer(ServerContext *, const FreeBufferRequest *request, FreeBufferResponse *) override
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        buffers_.erase(request->buffer_id());
        return Status::OK;
    }

    Status flush(ServerContext *, const FlushRequest *request, FlushResponse *) override
    {
        return use(request->buffer_id(), [](BufferRemote &buffer) {
            buffer.flush();
            return Status::OK;
        });
    }

    Status invalidate(ServerContext *, const InvalidateRequest *request, InvalidateResponse *) override
    {
        return use(request->buffer_id(), [](BufferRemote &buffer) {
            buffer.invalidate();
            return Status::OK;
        });
    }

    Status physical_address(ServerContext *, const AddressRequest *request, AddressResponse *response) override
    {
        return use(request->buffer_id(), [&](BufferRemote &buffer) {
            response->set_address(buffer.physical_address());
            return Status::OK;
        });
    }

    Status virtual_address(ServerContext *, const AddressRequest *request, AddressResponse *response) override
    {
        return use(request->buffer_id(), [&](BufferRemote &buffer) {
            response->set_address(buffer.virtual_address());
            return Status::OK;
        });
    }

    Status cacheable(ServerContext *, const CacheableRequest *request, CacheableResponse *response) override
    {
        return use(request->buffer_id(), [&](BufferRemote &buffer) {
            response->set_cacheable(buffer.cacheable());
            return Status::OK;
        });
    }
};

class MMIOImpl final : public Mmio::Service
{
    /**
     * @class MMIOImpl
     * @brief Implements the gRPC service for managing MMIO objects.
     */
private:
    struct Mapping {
        std::unique_ptr<MMIO> mmio;
        size_t handles = 0;
        std::string legacy_handle;
    };
    std::map<std::pair<uint64_t, uint64_t>, Mapping> mappings_;
    std::unordered_map<std::string, decltype(mappings_)::iterator> handles_;
    std::mutex mmio_mutex_;
    const std::string session_ = new_resource_session();
    uint64_t next_handle_ = 0;

    MMIO *findMMIO(const std::string &mmio_id)
    {
        auto handle = handles_.find(mmio_id);
        return handle == handles_.end() ? nullptr : handle->second->second.mmio.get();
    }

public:
    /**
     * @brief Handles the GetMmio gRPC request.
     * Creates or reuses the requested physical mapping and returns its identifier.
     * @param context Server context for the request.
     * @param request GetMmioRequest message.
     * @param response GetMmioResponse message.
     * @return gRPC status.
     */
    Status get_mmio(ServerContext *context, const GetMmioRequest *request, GetMmioResponse *response) override
    {
        #ifdef DEBUG
        std::cout << "Function: get_mmio, "
                  << "base_addr=" << request->base_addr() << ", "
                  << "length=" << request->length()
                  << std::endl;
        #endif
        if (request->length() == 0)
            return Status(grpc::StatusCode::INVALID_ARGUMENT, "MMIO length must be positive.");
        const auto key = std::make_pair(request->base_addr(), request->length());
        std::lock_guard<std::mutex> lock(mmio_mutex_);
        auto mapping = mappings_.find(key);
        if (mapping == mappings_.end())
        {
            auto mmio = std::make_unique<MMIO>(request->base_addr(), request->length());
            if (!mmio->contains(0, 0))
                return Status(grpc::StatusCode::INTERNAL, "Cannot map MMIO region.");
            mapping = mappings_.emplace(key, Mapping{std::move(mmio)}).first;
        }
        auto &legacy_handle = mapping->second.legacy_handle;
        if (!request->releasable() && !legacy_handle.empty())
        {
            response->set_mmio_id(legacy_handle);
            return grpc::Status::OK;
        }
        const auto mmio_id = session_ + ":" + std::to_string(next_handle_++);
        handles_.emplace(mmio_id, mapping);
        ++mapping->second.handles;
        if (!request->releasable())
            legacy_handle = mmio_id;
        response->set_mmio_id(mmio_id);
        return grpc::Status::OK;
    }

    Status release_mmio(ServerContext *, const ReleaseMmioRequest *request, ReleaseMmioResponse *) override
    {
        std::lock_guard<std::mutex> lock(mmio_mutex_);
        auto handle = handles_.find(request->mmio_id());
        if (handle != handles_.end())
        {
            auto mapping = handle->second;
            if (mapping->second.legacy_handle == handle->first)
                return grpc::Status::OK;
            handles_.erase(handle);
            if (--mapping->second.handles == 0)
                mappings_.erase(mapping);
        }
        return grpc::Status::OK;
    }

    /**
     * @brief Handles the Read gRPC request.
     * Reads data from the specified MMIO object and returns it in the response.
     * @param context Server context for the request.
     * @param request ReadRequest message.
     * @param response ReadResponse message.
     * @return gRPC status.
     */
    Status read(ServerContext *context, const ReadRequest *request, ReadResponse *response) override
    {
        std::lock_guard<std::mutex> lock(mmio_mutex_);
        MMIO *mmio = findMMIO(request->mmio_id());
        if (!mmio)
        {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "MMIO Object not found.");
        }
        if (request->offset() % sizeof(uint32_t))
        {
            return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "MMIO reads must be word-aligned.");
        }
        if (!mmio->contains(request->offset(), sizeof(uint32_t)))
        {
            return grpc::Status(grpc::StatusCode::OUT_OF_RANGE, "MMIO read exceeds the mapped region.");
        }
        uint32_t data = mmio->read(request->offset());
        #ifdef DEBUG
        std::cout << "Function: read, "
                  << "mmio_id=" << request->mmio_id() << ", "
                  << "offset=" << request->offset()
                  << "Data=" << data
                  << std::endl;
        #endif
        response->set_data(data);
        return grpc::Status::OK;
    }

    /**
     * @brief Handles the Write gRPC request.
     * Writes data to the specified MMIO object based on the request parameters.
     * @param context Server context for the request.
     * @param request WriteRequest message.
     * @param response WriteResponse message.
     * @return gRPC status.
     */
    Status write(ServerContext *context, const WriteRequest *request, WriteResponse *response) override
    {
        #ifdef DEBUG
        std::cout << "Function: write, "
                  << "mmio_id=" << request->mmio_id() << ", "
                  << "offset=" << request->offset() << ", "
                  << "bytes=" << request->data().size()
                  << std::dec
                  << std::endl;
        #endif
        std::lock_guard<std::mutex> lock(mmio_mutex_);
        MMIO *mmio = findMMIO(request->mmio_id());
        if (!mmio)
        {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "MMIO Object not found.");
        }
        const auto &data = request->data();
        if (request->offset() % sizeof(uint32_t) || data.size() % sizeof(uint32_t))
        {
            return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "MMIO writes must be word-aligned.");
        }
        if (!mmio->contains(request->offset(), data.size()))
        {
            return grpc::Status(grpc::StatusCode::OUT_OF_RANGE, "MMIO write exceeds the mapped region.");
        }
        for (size_t position = 0; position < data.size(); position += sizeof(uint32_t))
        {
            uint32_t value;
            std::memcpy(&value, data.data() + position, sizeof(value));
            mmio->write(value, request->offset() + position);
        }
        return grpc::Status::OK;
    }
};

class GPIOImpl final : public Gpio::Service
{
    /**
     * @class GPIOImpl
     * @brief Implements the gRPC service for managing GPIO objects.
     */
private:
    std::unordered_map<int32_t, std::shared_ptr<GPIO>> pins_;
    std::unordered_map<std::string, std::shared_ptr<GPIO>> gpios_;
    std::mutex gpio_mutex_;
    const std::string session_ = new_resource_session();
    uint64_t next_handle_ = 0;

    /**
     * @brief Finds a GPIO object by its ID.
     * Searches the internal map for a GPIO object with the given identifier.
     * @param gpio_id Identifier for the GPIO object.
     * @return Pointer to the GPIO object, or nullptr if not found.
     */
    GPIO *findGPIO(const std::string &gpio_id)
    {
        auto it = gpios_.find(gpio_id);
        if (it != gpios_.end())
        {
            return it->second.get();
        }
        return nullptr;
    }

public:
    /**
     * @brief Handles the GetGpio gRPC request.
     * Creates a new GPIO object based on the request parameters and returns its identifier.
     * @param context Server context for the request.
     * @param request GetGpioRequest message.
     * @param response GetGpioResponse message.
     * @return gRPC status. 
     */
    Status get_gpio(ServerContext *context, const GetGpioRequest *request, GetGpioResponse *response) override
    {
        #ifdef DEBUG
        std::cout << "Function: get_gpio, "
                  << "index=" << request->index() << ", "
                  << "direction=" << request->direction()
                  << std::endl;
        #endif
        if (request->index() < 0 || (request->direction() != "in" && request->direction() != "out"))
            return Status(grpc::StatusCode::INVALID_ARGUMENT, "GPIO requires a nonnegative index and an in or out direction.");
        std::lock_guard<std::mutex> lock(gpio_mutex_);
        auto pin = pins_.find(request->index());
        if (pin == pins_.end())
        {
            try
            {
                auto gpio = std::make_shared<GPIO>(request->index(), request->direction());
                pin = pins_.emplace(request->index(), std::move(gpio)).first;
            }
            catch (const std::runtime_error &error)
            {
                return Status(grpc::StatusCode::FAILED_PRECONDITION, error.what());
            }
        }
        if (pin->second->get_direction() != request->direction())
            return Status(grpc::StatusCode::FAILED_PRECONDITION, "GPIO is already in use in the other direction.");
        auto gpio_id = session_ + ":" + std::to_string(next_handle_++);
        gpios_.emplace(gpio_id, pin->second);
        response->set_gpio_id(gpio_id);
        response->set_shared_ownership(true);
        return grpc::Status::OK;
    }

    /**
     * @brief Handles the Read gRPC request.
     * Reads data from the specified GPIO object and returns it in the response.
     * @param context Server context for the request.
     * @param request GpioReadRequest message.
     * @param response GpioReadResponse message.
     * @return gRPC status.
     */
    Status read(ServerContext *context, const GpioReadRequest *request, GpioReadResponse *response) override
    {
        std::lock_guard<std::mutex> lock(gpio_mutex_);
        GPIO *gpio = findGPIO(request->gpio_id());
        if (!gpio)
        {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "GPIO Object not found.");
        }
        uint32_t data = gpio->read();
        #ifdef DEBUG
        std::cout << "Function: read, "
                  << "gpio_id=" << request->gpio_id() << ", "
                  << "Data=" << data
                  << std::endl;
        #endif
        response->set_value(data);
        return grpc::Status::OK;
    }

    /**
     * @brief Handles the Write gRPC request.
     * Writes the value (0,1) to the specified GPIO object based on the request parameters.
     * @param context Server context for the request.
     * @param request GpioWriteRequest message.
     * @param response GpioWriteResponse message.
     * @return gRPC status.
     */
    Status write(ServerContext *context, const GpioWriteRequest *request, GpioWriteResponse *response) override
    {
        #ifdef DEBUG
        std::cout << "Function: write, "
                  << "gpio_id=" << request->gpio_id() << ", "
                  << "data=" << request->value()
                  << std::dec
                  << std::endl;
        #endif
        std::lock_guard<std::mutex> lock(gpio_mutex_);
        GPIO *gpio = findGPIO(request->gpio_id());
        if (!gpio)
        {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "GPIO Object not found.");
        }
        gpio->write(request->value());
        return grpc::Status::OK;
    }

    /**
     * @brief Handles the Unexport gRPC request.
     * Releases the specified GPIO object based on the request parameters.
     * @param context Server context for the request.
     * @param request GpioUnexportRequest message.
     * @param response GpioUnexportResponse message.
     * @return gRPC status.
     */
    Status unexport(ServerContext *context, const GpioUnexportRequest *request, GpioUnexportResponse *response) override
    {
        #ifdef DEBUG
        std::cout << "Function: unexport, "
                  << "gpio_id=" << request->gpio_id()
                  << std::dec
                  << std::endl;
        #endif
        std::lock_guard<std::mutex> lock(gpio_mutex_);
        auto handle = gpios_.find(request->gpio_id());
        if (handle == gpios_.end())
            return grpc::Status::OK;
        // The pin registry and this handle are the last owners.
        if (handle->second.use_count() == 2)
        {
            if (!handle->second->unexport_owned())
                return Status(grpc::StatusCode::INTERNAL, "Cannot unexport GPIO.");
            pins_.erase(handle->second->get_index());
        }
        gpios_.erase(handle);
        return grpc::Status::OK;
    }

    /**
     * @brief Handles the IsExported gRPC request.
     * Checks if the specified GPIO object is exported based on the request parameters.
     * @param context Server context for the request.
     * @param request GpioIsExportedRequest message.
     * @param response GpioIsExportedResponse message.
     * @return gRPC status.
     */
    Status is_exported(ServerContext *context, const GpioIsExportedRequest *request, GpioIsExportedResponse *response) override
    {
        #ifdef DEBUG
        std::cout << "Function: is_exported, "
                  << "gpio_id=" << request->gpio_id()
                  << std::dec
                  << std::endl;
        #endif
        std::lock_guard<std::mutex> lock(gpio_mutex_);
        GPIO *gpio = findGPIO(request->gpio_id());
        response->set_is_exported(gpio != nullptr && gpio->is_exported());
        return grpc::Status::OK;
    }

    /**
     * @brief Handles the GetGpioBasePath gRPC request.
     * Retrieves the base path of the specified GPIO object based on the request parameters.
     * @param context Server context for the request.
     * @param request GetGpioBasePathRequest message.
     * @param response GetGpioBasePathResponse message.
     * @return gRPC status.
     */
    Status get_gpio_base_path(ServerContext *context, const GetGpioBasePathRequest *request, GetGpioBasePathResponse *response) override
    {
        #ifdef DEBUG
        std::cout << "Function: get_gpio_base_path, "
                    << "target_label=" << request->target_label()
                    << std::dec
                    << std::endl;
        #endif

        std::string base_path;
        if (request->has_target_label()) {
            base_path = ::get_gpio_base_path(request->target_label());
        } else {
            base_path = ::get_gpio_base_path();
        }
        response->set_base_path(base_path);
        return grpc::Status::OK;
    }

    /**
     * @brief Handles the GetGpioNPins gRPC request.
     * Retrieves the number of pins of the specified GPIO object based on the request parameters.
     * @param context Server context for the request.
     * @param request GetGpioNPinsRequest message.
     * @param response GetGpioNPinsResponse message.
     * @return gRPC status.
     */
    Status get_gpio_npins(ServerContext *context, const GetGpioNPinsRequest *request, GetGpioNPinsResponse *response) override
    {
        #ifdef DEBUG
        std::cout << "Function: get_gpio_npins, "
                    << "target_label=" << request->target_label()
                    << std::dec
                    << std::endl;
        #endif

        uint32_t npins;
        if (request->has_target_label()) {
            npins = ::get_gpio_npins(request->target_label());
        } else {
            npins = ::get_gpio_npins();
        }
        response->set_npins(npins);
        return grpc::Status::OK;
    }
};


class RemoteDeviceImpl final : public RemoteDevice::Service
{
    /**
     * @class RemoteDeviceImpl
     * @brief Implements the gRPC service for managing remote devices.
     */
private:
    const std::string FIRMWARE = "/lib/firmware/";                               ///< Directory for bitstream files
    Device remote_device_;
    InterruptManager interrupt_manager_;
    std::mutex reconfiguration_mutex_;
    IicService* iic_service_ = nullptr;
    BufferImpl* buffers_ = nullptr;
    std::mutex device_tree_mutex_;
    static constexpr size_t max_device_tree_size_ = 1024 * 1024;
    const std::filesystem::path device_tree_root_ = "/sys/kernel/config/device-tree/overlays";
    const std::string device_tree_prefix_ = "pynq-remote-";

    Status clear_device_trees()
    {
        std::error_code error;
        std::vector<std::filesystem::path> pending;
        std::filesystem::directory_iterator entries(device_tree_root_, error);
        if (error == std::errc::no_such_file_or_directory)
            return Status::OK;
        if (error)
            return Status(grpc::StatusCode::INTERNAL, error.message());
        for (const auto &entry : entries)
            if (entry.path().filename().string().rfind(device_tree_prefix_, 0) == 0)
                pending.push_back(entry.path());
        while (!pending.empty())
        {
            const auto previous_size = pending.size();
            for (auto entry = pending.begin(); entry != pending.end();)
            {
                if (::rmdir(entry->c_str()) == 0 || errno == ENOENT)
                    entry = pending.erase(entry);
                else
                    ++entry;
            }
            if (pending.size() == previous_size)
                return Status(grpc::StatusCode::INTERNAL, "Unable to remove remote device-tree overlays.");
        }
        return Status::OK;
    }
#ifdef RFSOC
    XrfdcImpl* xrfdc_service_ = nullptr;   ///< Notified on bitstream download so it can drop its stale RFDC mapping.
    XrfclkImpl* xrfclk_service_ = nullptr; ///< Notified on bitstream download so it can drop its cached clock-device state.
#endif

public:
    void set_buffer_service(BufferImpl* buffers) { buffers_ = buffers; }

    Status load_xclbin(ServerContext* context,
                       ServerReader<remote_device::XclbinRequest>* reader,
                       remote_device::XclbinResponse* response) override
    {
        std::lock_guard<std::mutex> lock(reconfiguration_mutex_);
        std::string generation;
        bool programmed = false;
        std::unique_lock<std::mutex> iic_guard;
        auto status = buffers_->load_xclbin(context, reader, response, [&](bool full) {
            generation = interrupt_manager_.invalidate();
            iic_guard = iic_service_->reconfigure();
            if (!full)
                return Status::OK;
            std::lock_guard<std::mutex> lock(device_tree_mutex_);
            return clear_device_trees();
        }, programmed);
#ifdef RFSOC
        if (programmed) {
            if (xrfdc_service_) xrfdc_service_->invalidate();
            if (xrfclk_service_) xrfclk_service_->invalidate();
        }
#endif
        if (status.ok() && programmed) {
            if (!interrupt_manager_.resume(generation))
                return Status(grpc::StatusCode::FAILED_PRECONDITION, "Overlay changed during download");
            response->set_interrupt_generation(generation);
        }
        return status;
    }

    std::string device_name = "";
    Status interrupt_state(ServerContext *, const remote_device::InterruptStateRequest *,
                           remote_device::InterruptStateResponse *response) override
    {
        response->set_generation(interrupt_manager_.generation());
        if (response->generation().empty())
            return Status(grpc::StatusCode::FAILED_PRECONDITION,
                          "Interrupts unavailable during or after incomplete reconfiguration");
        return Status::OK;
    }

    Status interrupts(ServerContext *context,
        grpc::ServerReaderWriter<remote_device::InterruptResponse,
                                 remote_device::InterruptRequest> *stream) override
    {
        return interrupt_manager_.serve(context, stream);
    }

    Status complete_download(ServerContext *, const remote_device::CompleteDownloadRequest *request,
                             remote_device::CompleteDownloadResponse *) override
    {
        std::lock_guard<std::mutex> lock(reconfiguration_mutex_);
        if (!interrupt_manager_.resume(request->generation()))
            return Status(grpc::StatusCode::FAILED_PRECONDITION,
                          "Overlay changed before download setup completed");
        return Status::OK;
    }
    void set_iic_service(IicService* service) { iic_service_ = service; }
    Status set_device_tree(ServerContext *, const remote_device::DeviceTreeRequest *request,
                           remote_device::DeviceTreeResponse *response) override
    {
        std::lock_guard<std::mutex> lock(device_tree_mutex_);
        if (request->clear())
            return clear_device_trees();
        const auto &name = request->name();
        if (name.empty() || name == "." || name == ".." ||
            name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") != std::string::npos)
        {
            return Status(grpc::StatusCode::INVALID_ARGUMENT, "Invalid device-tree name.");
        }
        if (!request->remove() && (request->data().empty() || request->data().size() > max_device_tree_size_))
        {
            return Status(grpc::StatusCode::INVALID_ARGUMENT, "Device-tree data must contain 1 to 1048576 bytes.");
        }
        const auto directory = device_tree_root_ / (device_tree_prefix_ + name);
        if (request->remove())
        {
            if (::rmdir(directory.c_str()) != 0 && errno != ENOENT)
                return Status(grpc::StatusCode::INTERNAL, std::strerror(errno));
            response->set_applied(false);
            return Status::OK;
        }
        std::error_code error;
        if (!std::filesystem::create_directory(directory, error))
            return Status(grpc::StatusCode::FAILED_PRECONDITION, error ? error.message() : "Device-tree entry already exists.");
        const auto attribute = directory / "dtbo";
        int fd = ::open(attribute.c_str(), O_WRONLY);
        if (fd < 0)
        {
            const std::string message = std::strerror(errno);
            if (::rmdir(directory.c_str()) != 0 && errno != ENOENT)
                return Status(grpc::StatusCode::INTERNAL,
                              message + "; cleanup failed: " + std::strerror(errno));
            return Status(grpc::StatusCode::INTERNAL, message);
        }
        const auto written = ::write(fd, request->data().data(), request->data().size());
        ::close(fd);
        bool verified = false;
        if (written == static_cast<ssize_t>(request->data().size()))
        {
            fd = ::open(attribute.c_str(), O_RDONLY);
            if (fd >= 0)
            {
                // Configfs requires the entire DTBO to be read in one syscall.
                std::vector<char> data(max_device_tree_size_);
                const auto count = ::read(fd, data.data(), data.size());
                ::close(fd);
                verified = count == written && std::memcmp(data.data(), request->data().data(), written) == 0;
            }
        }
        std::ifstream status_file(directory / "status");
        std::string status;
        status_file >> status;
        if (!verified || status != "applied")
        {
            if (::rmdir(directory.c_str()) != 0 && errno != ENOENT)
                return Status(grpc::StatusCode::INTERNAL,
                              std::string("Device-tree insertion failed; cleanup failed: ") + std::strerror(errno));
            return Status(grpc::StatusCode::INTERNAL, "Device-tree insertion or readback failed.");
        }
        response->set_applied(true);
        return Status::OK;
    }
    /**
     * @brief Constructor for RemoteDeviceImpl.
     * Checks if the /lib/firmware/ directory exists and creates it if it does not.
     */
    RemoteDeviceImpl()
    {
        if (!std::filesystem::exists(FIRMWARE))
        {
            std::filesystem::create_directories(FIRMWARE);
            std::cout << "Created directory: " << FIRMWARE << std::endl;
        }
    }

#ifdef RFSOC
    /**
     * @brief Register the xrfdc/xrfclk service impls so download() can invalidate
     * their cached state after the PL is reprogrammed. Both pointers are non-owning;
     * the services outlive this object (they live in RunServer's stack frame).
     */
    void set_rfsoc_services(XrfdcImpl* xrfdc, XrfclkImpl* xrfclk)
    {
        xrfdc_service_ = xrfdc;
        xrfclk_service_ = xrfclk;
    }
#endif

    /**
     * @brief Handles the SetBitstreamAttrs gRPC request.
     * Sets attributes for the bitstream file based on the request parameters.
     * @param context Server context for the request.
     * @param request SetBitstreamAttrsRequest message. request Contains std::string binfile_name, bool partial
     * @param response SetBitstreamAttrsResponse message. Contains bool status
     * @return gRPC status.
     */
    Status set_bitstream_attrs(ServerContext *context, const SetBitstreamAttrsRequest *request, SetBitstreamAttrsResponse *response) override
    {
        std::lock_guard<std::mutex> lock(reconfiguration_mutex_);
        interrupt_manager_.invalidate();
        remote_device_.set_bitstream_attrs(request->binfile_name(), request->partial());
        return grpc::Status::OK;
    }

    /**
     * @brief Handles the Download gRPC request.
     * Receives bitstream data in 1MB chunks and writes it to the FIRMWARE path (/lib/firmware) using binfile_name set using SetBitstreamAttrs.
     * @param context Server context for the request.
     * @param reader ServerReader for DownloadRequest messages. Processes stream of requests containing std::string buffer
     * @param reply DownloadResponse message. Contains bool status
     * @return gRPC status.
     */
    Status download(ServerContext *context, ServerReader<DownloadRequest> *reader, DownloadResponse *reply) override
    {
        std::lock_guard<std::mutex> lock(reconfiguration_mutex_);
        const auto generation = interrupt_manager_.invalidate();
        auto iic_guard = iic_service_->reconfigure();
        auto reconfiguration = buffers_->invalidate();
        std::ofstream file(FIRMWARE + remote_device_.get_bitstream_attrs().first);
        DownloadRequest request;
        int chunk_count = 0;
        while (reader->Read(&request))
        {
            chunk_count++;
            file << request.buffer();
        }
        file.close();
        if (!remote_device_.download(remote_device_.get_bitstream_attrs().first))
            return Status(grpc::StatusCode::INTERNAL, "FPGA download failed");
        if (!interrupt_manager_.resume(generation))
            return Status(grpc::StatusCode::FAILED_PRECONDITION, "Overlay changed during download");

#ifdef RFSOC
        // The PL has been reprogrammed, so any cached RFDC/clock state on the
        // server now points at the old overlay. Tell the dependent services to
        // drop it; the client is expected to re-run xrfdc.CfgInitialize and
        // xrfclk programming against the new bitstream.
        if (xrfdc_service_) {
            xrfdc_service_->invalidate();
        }
        if (xrfclk_service_) {
            xrfclk_service_->invalidate();
        }
#endif

        return grpc::Status::OK;
    }
    /**
     * @brief Handles the ExistsFile gRPC request.
     * Checks if the specified file exists.
     * @param context Server context for the request.
     * @param request ExistsFileRequest message containing the file path.
     * @param reply ExistsFileResponse message containing the existence status.
     * @return gRPC status.
     */
    Status existsfile(ServerContext *context, const ExistsFileRequest *request, ExistsFileResponse *reply) override
    {
        #ifdef DEBUG
        std::cout << "ExistsFile Request Received: " << request->file_path() << std::endl;
        #endif
        reply->set_exists(std::filesystem::exists(request->file_path()));
        return grpc::Status::OK;
    }

    /**
     * @brief Handles the ReadFile gRPC request.
     * Reads the file specified by file_path and streams its content back to the client.
     * @param context Server context for the request.
     * @param request ReadFileRequest message containing the file path.
     * @param writer ServerWriter for ReadFileResponse messages. Streams the file content back to the client.
     * @return gRPC status.
     */
    Status readfile(ServerContext *context, const ReadFileRequest *request, ServerWriter<ReadFileResponse> *writer) override
    {
        #ifdef DEBUG
        std::cout << "ReadFile Request Received: " << request->file_path() << std::endl;
        #endif
        if (request->file_path() == "xrt_device")
        {
            ReadFileResponse response;
            response.set_data(device_name);
            writer->Write(response);
            return grpc::Status::OK;
        }

        int fd = ::open(request->file_path().c_str(), O_RDONLY);
        if (fd < 0)
        {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "File not found");
        }

        ReadFileResponse response;
        // Configfs DTBO attributes require a buffer for the full blob (up to 1 MiB).
        std::vector<char> buffer(1024 * 1024);
        ssize_t count;
        while ((count = ::read(fd, buffer.data(), buffer.size())) != 0)
        {
            if (count < 0)
            {
                if (errno == EINTR)
                    continue;
                std::string error = std::strerror(errno);
                ::close(fd);
                return grpc::Status(grpc::StatusCode::INTERNAL, error);
            }
            response.set_data(buffer.data(), count);
            if (!writer->Write(response))
            {
                ::close(fd);
                return grpc::Status(grpc::StatusCode::CANCELLED, "File read cancelled");
            }
        }
        ::close(fd);
        return grpc::Status::OK;
    }
    /**
     * @brief Handles the WriteFile gRPC request.
     * Receives file data in chunks and writes it to the specified file path.
     * @param context Server context for the request.
     * @param reader ServerReader for WriteFileRequest messages. Processes stream of requests containing file path and data.
     * @param reply WriteFileResponse message.
     * @return gRPC status.
     */
    Status writefile(ServerContext *context, ServerReader<WriteFileRequest> *reader, WriteFileResponse *reply) override
    {
        #ifdef DEBUG
        std::cout << "WriteFile Request Received" << std::endl;
        #endif
        WriteFileRequest request;
        if (!reader->Read(&request))
        {
            return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "No file path provided");
        }

        const bool firmware = std::filesystem::path(request.file_path()).lexically_normal() ==
                              "/sys/class/fpga_manager/fpga0/firmware";
        std::unique_lock<std::mutex> lock(reconfiguration_mutex_, std::defer_lock);
        if (firmware) lock.lock();
        const bool defer_interrupts = request.defer_interrupts();
        const auto generation = firmware ? interrupt_manager_.invalidate() : "";
        std::unique_lock<std::mutex> iic_guard;
        if (firmware)
            iic_guard = iic_service_->reconfigure();

        std::unique_lock<std::recursive_mutex> reconfiguration;
        if (firmware)
            reconfiguration = buffers_->invalidate();
        std::ofstream file(request.file_path(), std::ios::binary);
        if (!file.is_open())
        {
            return grpc::Status(grpc::StatusCode::INTERNAL, "Failed to open file for writing");
        }

        do
        {
            file.write(request.data().data(), request.data().size());
            if (!file)
                return grpc::Status(grpc::StatusCode::INTERNAL, "Failed to write file");
        } while (reader->Read(&request));

        file.close();
        if (!file)
            return grpc::Status(grpc::StatusCode::INTERNAL, "Failed to close file after writing");
        if (firmware)
        {
            reply->set_interrupt_generation(generation);
            if (!defer_interrupts && !interrupt_manager_.resume(generation))
                return Status(grpc::StatusCode::FAILED_PRECONDITION, "Overlay changed during download");
        }
        return grpc::Status::OK;
    }

    /**
     * @brief Handles the MakeDir gRPC request.
     * Creates the directory specified by dir_path, including any missing parents.
     * @param context Server context for the request.
     * @param request MakeDirRequest message containing the directory path.
     * @param reply MakeDirResponse message.
     * @return gRPC status.
     */
    Status makedir(ServerContext *context, const MakeDirRequest *request, MakeDirResponse *reply) override
    {
        #ifdef DEBUG
        std::cout << "MakeDir Request Received: " << request->dir_path() << std::endl;
        #endif
        std::error_code ec;
        std::filesystem::create_directories(request->dir_path(), ec);
        if (ec)
        {
            return grpc::Status(grpc::StatusCode::INTERNAL, ec.message());
        }
        return grpc::Status::OK;
    }

    /**
     * @brief Handles the RemoveDir gRPC request.
     * Removes the directory specified by dir_path. Configfs directories are
     * removed with their attributes; any other directory must be empty.
     * @param context Server context for the request.
     * @param request RemoveDirRequest message containing the directory path.
     * @param reply RemoveDirResponse message.
     * @return gRPC status.
     */
    Status removedir(ServerContext *context, const RemoveDirRequest *request, RemoveDirResponse *reply) override
    {
        #ifdef DEBUG
        std::cout << "RemoveDir Request Received: " << request->dir_path() << std::endl;
        #endif
        std::error_code ec;
        if (!std::filesystem::is_directory(request->dir_path(), ec))
        {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "Directory not found");
        }
        std::filesystem::remove(request->dir_path(), ec);
        if (ec)
        {
            return grpc::Status(grpc::StatusCode::INTERNAL, ec.message());
        }
        return grpc::Status::OK;
    }
};

/**
 * @brief Runs the gRPC server.
 * Sets up and starts the gRPC server on the specified port.
 * @param port Port number for the server.
 */
void RunServer(uint16_t port)
{
    // Server runs locally on port assigned via absl::flag.
    std::string server_address = "0.0.0.0:" + std::to_string(port);
    RemoteDeviceImpl remote_device_service; // Create remote_device rpc handler
    MMIOImpl mmio_service;                  // Create MMIO rpc handler
    BufferImpl buffer_service;              // Create Buffer rpc handler
    GPIOImpl gpio_service;                  // Create Gpio rpc handler
    IicService iic_service;
    remote_device_service.set_iic_service(&iic_service);
#ifdef RFSOC
    XrfclkImpl xrfclk_service;              // Create Xrfclk rpc handler
    XrfdcImpl xrfdc_service;                // Create Xrfdc rpc handler
    remote_device_service.set_rfsoc_services(&xrfdc_service, &xrfclk_service);
#endif
    remote_device_service.device_name = buffer_service.device_name;
    remote_device_service.set_buffer_service(&buffer_service);

    grpc::EnableDefaultHealthCheckService(true);
    grpc::reflection::InitProtoReflectionServerBuilderPlugin();
    ServerBuilder builder;
    builder.AddListeningPort(server_address, grpc::InsecureServerCredentials());
    builder.RegisterService(&remote_device_service); // Add to RPC running server.
    builder.RegisterService(&mmio_service);
    builder.RegisterService(&buffer_service);
    builder.RegisterService(&gpio_service);
    builder.RegisterService(&iic_service);
#ifdef RFSOC
    builder.RegisterService(&xrfclk_service);
    builder.RegisterService(&xrfdc_service);
#endif

    std::unique_ptr<Server> server(builder.BuildAndStart());
    std::cout << "Server listening on " << server_address << std::endl;
    // Wait for the server to shutdown. Note that some other thread must be
    // responsible for shutting down the server for this call to ever return.
    server->Wait();
}

int main(int argc, char **argv)
{
    RunServer(7967);
    return 0;
}
