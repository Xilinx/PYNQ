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
    const std::string session_ = read_text("/proc/sys/kernel/random/uuid");
    uint64_t next_buffer_ = 0;
    std::unordered_map<std::string, std::unique_ptr<BufferRemote>> buffers_;

    std::string generate_unique_id(const std::unique_ptr<BufferRemote> &buffer)
    {
        return session_ + ":" + std::to_string(++next_buffer_);
    }

    bool ready()
    {
        valid_ = valid_ && (!active_xclbin_ || read_text("/tmp/pynq_pl_state") == active_marker_);
        return valid_;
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
                       const std::function<Status()>& prepare, bool& programmed)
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
            if (!header.partial()) {
                auto status = prepare();
                if (!status.ok())
                    return status;
            }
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

    std::string device_name = "";
    // Constructor with member initialization list
    BufferImpl()
        : device(open_device("0")), // Initialize device using open_device method
          manager(device)           // Initialize manager with the created device
    {
        if (session_.empty())
            throw std::runtime_error("Cannot obtain a unique buffer session");
        device_name = device.get_info<xrt::info::device::name>();
        std::cout << "device name: " << device_name << "\n";
    }

private:
    // Helper method to open the device
    xrt::device open_device(std::string index)
    {
        try
        {
            xrt::device device(index); // Attempt to open the device at the given index
            return device;
        }
        catch (const std::exception &e)
        {
            std::cerr << "Failed to open device: " << e.what() << std::endl;
            throw; // Re-throw to handle the exception further up
        }
    }
    /**
     * @brief Handles allocation requests from the client.
     *
     * This function processes an allocation request by creating a new BufferRemote object
     * and storing it in the buffers_ map with a unique identifier. The identifier is then
     * sent back to the client in the response.
     *
     * @param context The server context for the RPC call.
     * @param request The allocation request containing the size, data type, and cacheable flag.
     * @param response The response to be sent back to the client, containing the buffer ID and status.
     * @return grpc::Status indicating the success or failure of the RPC call.
     */
    Status allocate(ServerContext *context, const AllocateRequest *request, AllocateResponse *response) override
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        #ifdef DEBUG
        std::cout << "Allocate Request Received: "
                  << "size=" << static_cast<size_t>(request->size()) << ", "
                  << "dtype=" << request->dtype() << ", "
                  << "cacheable=" << (request->cacheable() ? "true" : "false")
                  << std::endl;
        #endif
        try
        {
            if (request->size() <= 0)
                return {grpc::StatusCode::INVALID_ARGUMENT, "Buffer size must be positive"};
            if (!ready() || request->overlay_marker() != read_text("/tmp/pynq_pl_state"))
                return {grpc::StatusCode::FAILED_PRECONDITION, "The overlay has changed; reload its metadata"};
            auto group = request->has_memory_group() ? request->memory_group() : 0;
            if ((active_xclbin_ && !memory_groups_.count(group)) || (!active_xclbin_ && group != 0))
                return {grpc::StatusCode::INVALID_ARGUMENT, "Memory group is not available"};
            auto buffer = std::make_unique<BufferRemote>(static_cast<size_t>(request->size()), request->dtype(), manager, request->cacheable(), group);
            if (request->has_memory_group()) {
                if (!active_xclbin_)
                    return {grpc::StatusCode::FAILED_PRECONDITION, "Load an overlay before selecting a memory"};
                const auto& region = memory_groups_.at(group);
                auto address = buffer->physical_address();
                if (address < region.first || address - region.first > region.second ||
                    static_cast<uint64_t>(request->size()) > region.second - (address - region.first))
                    return {grpc::StatusCode::FAILED_PRECONDITION, "XRT allocated outside the selected memory; check the image memory reservations"};
            }
            if (active_xclbin_) {
                auto iomem = read_text("/proc/iomem");
                if (active_xclbin_->is_system_memory(group, iomem) &&
                    !system_memory_contains(iomem, buffer->physical_address(),
                                            static_cast<uint64_t>(request->size())))
                    return {grpc::StatusCode::FAILED_PRECONDITION, "XRT allocated outside physical PS memory; check the image memory reservations"};
            }
            std::string buffer_id = generate_unique_id(buffer);
            buffers_[buffer_id] = std::move(buffer);
            response->set_buffer_id(buffer_id);
            if (request->has_memory_group())
                response->set_memory_group(group);
        }
        catch (const std::exception &e)
        {
            return {grpc::StatusCode::RESOURCE_EXHAUSTED, e.what()};
        }
        return grpc::Status::OK;
    }
    /**
     * @brief Handles the write operation for the remote server.
     *
     * This function processes a stream of BufferWriteRequest messages from the client,
     * writes the data to the appropriate buffer, and sends a BufferWriteResponse back to the client.
     *
     * @param context The server context for the RPC call.
     * @param reader A ServerReader to read the stream of BufferWriteRequest messages.
     * @param response A BufferWriteResponse to send the status and message back to the client.
     * @return grpc::Status The status of the RPC call.
     *
     * The function performs the following steps:
     * 1. Reads the BufferWriteRequest messages from the client.
     * 2. On the first request, it retrieves the buffer associated with the buffer_id.
     * 3. Writes the data from each request to the buffer.
     * 4. Checks for buffer overflow and handles errors appropriately.
     * 5. Sends a response back to the client indicating success or failure.
     *
     * @note If DEBUG is defined, the function will print debug information to the console.
     */
    Status write(ServerContext *context, ServerReader<BufferWriteRequest> *reader, BufferWriteResponse *response) override
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (!ready())
            return {grpc::StatusCode::FAILED_PRECONDITION, "The overlay has changed; reload its metadata"};
        #ifdef DEBUG
        std::cout << "Write Request Received" << std::endl;
        #endif
        BufferWriteRequest request;
        bool start = true;
        uint8_t* currentPtr = nullptr;
        size_t offset=0;
        size_t bufferSize=0;
        while (reader->Read(&request))
        {
            // Run once for first request.
            if (start)
            {
                // std::cout << "In start" << std::endl;
                start = false;
                // Use the buffer id to get the buffer this stream request associates with once.
                auto it = buffers_.find(request.buffer_id());
                if (it == buffers_.end())
                {
                    std::cerr << "Buffer not found: " << request.buffer_id() << std::endl;
                    response->set_msg("Buffer not found.");
                    return Status::OK;
                }

                auto buffer = it->second.get();
                // Once you have the buffer object, find the start_ptr
                currentPtr = buffer->data_;
                bufferSize = buffer->size_;
#ifdef DEBUG
                std::cout << "StartPtr: " << static_cast<void *>(currentPtr) << std::endl;
                std::cout << "Size: " << bufferSize << std::endl;
                std::cout << "Offset: " << offset << std::endl;
#endif
            }
            // Run every time, including first.

            const uint8_t *data = reinterpret_cast<const uint8_t *>(request.data().data());
            size_t dataSize = request.data().size();
            // Calculate new offset
            offset += dataSize;
#ifdef DEBUG
            std::cout << "Current Ptr: " << static_cast<void *>(currentPtr) << " Size: " << dataSize << " Offset: " << offset << std::endl;
#endif
            if (offset > bufferSize) // If  current offset + dataSize would go over buffer size, error and dont write.
            {
                std::cerr << "Buffer overflow: Attempt to write beyond buffer size." << std::endl;
                response->set_msg("Buffer overflow.");
                return Status::OK; // Could change to truncate data to fit in buffer using dataSize = bufferSize - offset; before memcpy
            };
            std::memcpy(currentPtr, data, dataSize);
            currentPtr += dataSize;
        }
        return grpc::Status::OK;
    }
    /**
     * @brief Handles a read request from the client to read data from a buffer.
     *
     * This function processes a read request by locating the specified buffer and 
     * streaming its contents back to the client in chunks. If the buffer is not found, 
     * it returns a NOT_FOUND status. If the client disconnects during the write process, 
     * it returns an ABORTED status.
     *
     * @param context The server context for the request.
     * @param request The request containing the buffer ID to read from.
     * @param writer The server writer used to stream the buffer data back to the client.
     * @return grpc::Status The status of the read operation.
     */
    Status read(ServerContext *context, const BufferReadRequest *request, ServerWriter<BufferReadResponse> *writer) override
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (!ready())
            return {grpc::StatusCode::FAILED_PRECONDITION, "The overlay has changed; reload its metadata"};
#ifdef DEBUG
        std::cout << "Read Request Received: " << std::endl;
#endif

        auto it = buffers_.find(request->buffer_id());
        if (it == buffers_.end())
        {
            std::cerr << "Buffer not found: " << request->buffer_id() << std::endl;
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "Buffer not found.");
        }

        auto buffer = it->second.get();
        uint8_t *currentPtr = buffer->data_; // Get the buffer start pointer
                                             // Create a BufferReadResponse and send the data in chunks

        // For optimal performance, chunk sizes between 16KiB and 64KiB are often recommended2.
        // This range balances efficiency and reliability, ensuring smooth streaming without overwhelming the system.
        size_t chunkSize = 1024 * 1024; // Define the size of each chunk to send = 4MB
        size_t readSize = buffer->size_;
#ifdef DEBUG
        std::cout << "StartPtr: " << static_cast<void *>(currentPtr) << std::endl;
        std::cout << "Size: " << readSize << std::endl;
#endif
        BufferReadResponse response;
        while (readSize > 0)
        {
            size_t currentChunkSize = std::min(chunkSize, readSize); // Determine the size of the current chunk
#ifdef DEBUG
            std::cout << "CurrentPtr: " << static_cast<void *>(currentPtr) << std::endl;
            std::cout << "Read Size: " << readSize << std::endl;
#endif
            // Read back data from the mapped buffer
            response.set_data(reinterpret_cast<const char *>(currentPtr), currentChunkSize);
            // Send the current chunk back to the client
            if (!writer->Write(response))
            {
                // If writing fails (e.g., client disconnects), return with an error
                std::cerr << "Failed to write data to client." << std::endl;
                return grpc::Status(grpc::StatusCode::ABORTED, "Failed to write data to client.");
            }

            // Move the pointer forward and reduce the remaining read size
            currentPtr += currentChunkSize;
            readSize -= currentChunkSize;
        }
#ifdef DEBUG
        std::cout << "Read Size Final: " << readSize << std::endl;
#endif
        // When readSize = 0 it will exit loop and exit stream
        return grpc::Status::OK;
    }


    /**
     * @brief Handles the request to free a buffer.
     *
     * This function processes a request to free a buffer identified by its buffer ID.
     * It searches for the buffer in the internal map and removes it if found.
     * If the buffer is not found, it returns a NOT_FOUND status.
     * 
     * @param context The server context for the request.
     * @param request The request containing the buffer ID to be freed.
     * @param response The response indicating the status of the operation.
     * @return grpc::Status The status of the operation.
     */
    Status  freebuffer(ServerContext *context, const FreeBufferRequest *request, FreeBufferResponse *response) override
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
#ifdef DEBUG
        std::cout << "Freebuffer Request Received: " << request->buffer_id() << std::endl;
#endif
        // Find the buffer based on the buffer_id in the request
        auto it = buffers_.find(request->buffer_id());
        if (it == buffers_.end())
        {
            std::cerr << "Buffer not found: " << request->buffer_id() << std::endl;
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "Buffer not found.");
        }
        else
        {

            buffers_.erase(it); // Remove from map and auto call destructor for object as it is a unique_ptr type
#ifdef DEBUG
            it = buffers_.find(request->buffer_id()); // Check that buffer is free'd successfully by searching for it.
            if (it == buffers_.end())
            {
                std::cout << "Buffer Successfuly Freed: " << request->buffer_id() << std::endl;
            }
#endif
        }
        return grpc::Status::OK;
    }

    /**
     * @brief Handles a flush request from the client.
     *
     * This function processes a flush request by locating the buffer
     * specified by the buffer_id in the request. If the buffer is found,
     * it performs a flush operation on the buffer and sets the response
     * status to 1. If the buffer is not found, it returns a NOT_FOUND
     * gRPC status.
     *
     * @param context The server context for the request.
     * @param request The flush request containing the buffer_id.
     * @param response The response to be sent back to the client.
     * @return grpc::Status indicating the success or failure of the operation.
     */
    Status flush(ServerContext *context, const FlushRequest *request, FlushResponse *response) override
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (!ready())
            return {grpc::StatusCode::FAILED_PRECONDITION, "The overlay has changed; reload its metadata"};
#ifdef DEBUG
        std::cout << "Flush Request Received: " << request->buffer_id() << std::endl;
#endif
        // Find the buffer based on the buffer_id in the request
        auto it = buffers_.find(request->buffer_id());
        if (it == buffers_.end())
        {
            std::cerr << "Buffer not found: " << request->buffer_id() << std::endl;
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "Buffer not found.");
        }
        auto buffer = it->second.get();
        buffer->flush();
        return grpc::Status::OK;
    }

    /**
     * @brief Handles the invalidate request from the client.
     *
     * This function processes an invalidate request, which includes finding the buffer
     * based on the buffer_id provided in the request. If the buffer is found, it is invalidated,
     * and the response status is set to 1. If the buffer is not found, an error status is returned.
     *
     * @param context The server context for the request.
     * @param request The invalidate request containing the buffer_id.
     * @param response The response to be sent back to the client.
     * @return grpc::Status indicating the success or failure of the operation.
     */
    Status invalidate(ServerContext *context, const InvalidateRequest *request, InvalidateResponse *response) override
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (!ready())
            return {grpc::StatusCode::FAILED_PRECONDITION, "The overlay has changed; reload its metadata"};
#ifdef DEBUG
        std::cout << "Invalidate Request Received: " << request->buffer_id() << std::endl;
#endif
        // Find the buffer based on the buffer_id in the request
        auto it = buffers_.find(request->buffer_id());
        if (it == buffers_.end())
        {
            std::cerr << "Buffer not found: " << request->buffer_id() << std::endl;
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "Buffer not found.");
        }
        auto buffer = it->second.get();
        buffer->invalidate();
        return grpc::Status::OK;
    }

    /**
     * @brief Handles the request to get the physical address of a buffer.
     *
     * This function processes a request to retrieve the physical address of a buffer
     * identified by its buffer ID. It searches for the buffer in the internal map
     * and, if found, retrieves its physical address and sets it in the response.
     * If the buffer is not found, it returns a NOT_FOUND status.
     *
     * @param context The server context for the request.
     * @param request The request containing the buffer ID.
     * @param response The response containing the physical address and status.
     * @return grpc::Status The status of the request processing.
     */
    Status physical_address(ServerContext *context, const AddressRequest *request, AddressResponse *response) override
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (!ready())
            return {grpc::StatusCode::FAILED_PRECONDITION, "The overlay has changed; reload its metadata"};
#ifdef DEBUG
        std::cout << "Physical_address Request Received: " << request->buffer_id() << std::endl;
#endif
        // Find the buffer based on the buffer_id in the request
        auto it = buffers_.find(request->buffer_id());
        if (it == buffers_.end())
        {
            std::cerr << "Buffer not found: " << request->buffer_id() << std::endl;
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "Buffer not found.");
        }
        auto buffer = it->second.get();
        uint64_t paddr = buffer->physical_address();
#ifdef DEBUG
        std::cout << "Physical Address found: " << paddr << std::endl;
#endif
        response->set_address(paddr);
        return grpc::Status::OK;
    }

    /**
     * @brief Handles the virtual address request from the client.
     *
     * This function processes a request to retrieve the virtual address of a buffer
     * identified by its buffer ID. It searches for the buffer in the internal map
     * and, if found, retrieves its virtual address and sends it back in the response.
     * If the buffer is not found, it returns a NOT_FOUND status.
     *
     * @param context The server context for the request.
     * @param request The request containing the buffer ID.
     * @param response The response containing the virtual address and status.
     * @return grpc::Status The status of the request processing.
     */
    Status virtual_address(ServerContext *context, const AddressRequest *request, AddressResponse *response) override
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (!ready())
            return {grpc::StatusCode::FAILED_PRECONDITION, "The overlay has changed; reload its metadata"};
#ifdef DEBUG
        std::cout << "Virtual_address Request Received: " << request->buffer_id() << std::endl;
#endif
        // Find the buffer based on the buffer_id in the request
        auto it = buffers_.find(request->buffer_id());
        if (it == buffers_.end())
        {
            std::cerr << "Buffer not found: " << request->buffer_id() << std::endl;
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "Buffer not found.");
        }
        auto buffer = it->second.get();
        uint64_t vaddr = buffer->virtual_address();
#ifdef DEBUG
        std::cout << "Virtual Address found: " << vaddr << std::endl;
#endif
        response->set_address(vaddr);
        return grpc::Status::OK;
    }

    /**
     * @brief Handles a cacheable request to determine if a buffer is cacheable.
     *
     * This function processes a cacheable request by looking up the buffer
     * specified by the buffer_id in the request. If the buffer is found, it
     * checks whether the buffer is cacheable and sets the response accordingly.
     * If the buffer is not found, it returns a NOT_FOUND status.
     *
     * @param context The server context for the request.
     * @param request The cacheable request containing the buffer_id.
     * @param response The response to be populated with the cacheable status and result status.
     * @return grpc::Status OK if the buffer is found and processed, NOT_FOUND if the buffer is not found.
     */
    Status cacheable(ServerContext *context, const CacheableRequest *request, CacheableResponse *response) override
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (!ready())
            return {grpc::StatusCode::FAILED_PRECONDITION, "The overlay has changed; reload its metadata"};
#ifdef DEBUG
        std::cout << "Cacheable Request Received: " << std::endl;
#endif
        // Find the buffer based on the buffer_id in the request
        auto it = buffers_.find(request->buffer_id());
        if (it == buffers_.end())
        {
            std::cerr << "Buffer not found: " << request->buffer_id() << std::endl;
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "Buffer not found.");
        }
        auto buffer = it->second.get();
        bool cacheable = buffer->cacheable();
        response->set_cacheable(cacheable);
        return grpc::Status::OK;
    }
};

class MMIOImpl final : public Mmio::Service
{
    /**
     * @class MMIOImpl
     * @brief Implements the gRPC service for managing MMIO objects.
     */
private:
    std::unordered_map<std::string, std::unique_ptr<MMIO>> mmios_; ///< Map to store MMIO objects
    std::mutex mmio_mutex_;

public:
    /**
     * @brief Finds an MMIO object by its ID.
     * Searches the internal map for an MMIO object with the given identifier.
     * @param mmio_id Identifier for the MMIO object.
     * @return Pointer to the MMIO object, or nullptr if not found.
     */
    MMIO *findMMIO(const std::string &mmio_id)
    {
        std::lock_guard<std::mutex> lock(mmio_mutex_);
        auto it = mmios_.find(mmio_id);
        if (it != mmios_.end())
        {
            return it->second.get();
        }
        return nullptr;
    }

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
        const auto mmio_id = std::to_string(request->base_addr()) + ":" + std::to_string(request->length());
        std::lock_guard<std::mutex> lock(mmio_mutex_);
        if (mmios_.find(mmio_id) == mmios_.end())
        {
            auto mmio = std::make_unique<MMIO>(request->base_addr(), request->length());
            if (!mmio->contains(0, 0))
                return Status(grpc::StatusCode::INTERNAL, "Cannot map MMIO region.");
            mmios_.emplace(mmio_id, std::move(mmio));
        }
        response->set_mmio_id(mmio_id);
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
        MMIO *mmio = findMMIO(request->mmio_id());
        if (!mmio)
        {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "MMIO Object not found.");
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
    std::unordered_map<std::string, std::unique_ptr<GPIO>> gpios_; ///< Map to store GPIO objects
    uint64_t count = 0;                                            ///< Counter for generating GPIO IDs}

public:
    /**
     * @brief Adds a new GPIO object.
     * Creates and stores a new GPIO object with the given index, direction and identifier.
     * @param index Index of the GPIO.
     * @param direction Direction of the GPIO.
     * @param gpio_id Identifier for the GPIO object.
     */
    void addGPIO(uint32_t index, std::string direction, std::string gpio_id)
    {
        gpios_[gpio_id] = std::make_unique<GPIO>(index, direction);
    }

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
        std::string gpio_id = std::to_string(count);
        addGPIO(request->index(), request->direction(), gpio_id);
        count += 1;
        response->set_gpio_id(gpio_id);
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
        GPIO *gpio = findGPIO(request->gpio_id());
        if (!gpio)
        {
            return grpc::Status(grpc::StatusCode::NOT_FOUND, "GPIO Object not found.");
        }
        gpio->unexport();
        gpios_.erase(request->gpio_id());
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
        auto status = buffers_->load_xclbin(context, reader, response, [&]() {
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
