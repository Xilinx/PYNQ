cmake_minimum_required(VERSION 3.18)

project(PYNQ_Remote C CXX)

include(../cmake/common.cmake)
set (CMAKE_CXX_STANDARD 17) #For filesystem checks & unique_ptr

option(RFSOC "Build RFSoC services (xrfdc, xrfclk)" OFF)
message(STATUS "RFSOC = ${RFSOC}")

# Proto file
get_filename_component(remote_device_proto "../protos/remote_device.proto" ABSOLUTE)
get_filename_component(remote_device_proto_path "${remote_device_proto}" PATH)

get_filename_component(mmio_proto "../protos/mmio.proto" ABSOLUTE)
get_filename_component(mmio_proto_path "${mmio_proto}" PATH)

get_filename_component(buffer_proto "../protos/buffer.proto" ABSOLUTE)
get_filename_component(buffer_proto_path "${buffer_proto}" PATH)

get_filename_component(gpio_proto "../protos/gpio.proto" ABSOLUTE)
get_filename_component(gpio_proto_path "${gpio_proto}" PATH)

get_filename_component(iic_proto "../protos/iic.proto" ABSOLUTE)

# Generated sources
set(remote_device_proto_srcs "${CMAKE_CURRENT_BINARY_DIR}/remote_device.pb.cc")
set(remote_device_proto_hdrs "${CMAKE_CURRENT_BINARY_DIR}/remote_device.pb.h")
set(remote_device_grpc_srcs "${CMAKE_CURRENT_BINARY_DIR}/remote_device.grpc.pb.cc")
set(remote_device_grpc_hdrs "${CMAKE_CURRENT_BINARY_DIR}/remote_device.grpc.pb.h")

set(mmio_proto_srcs "${CMAKE_CURRENT_BINARY_DIR}/mmio.pb.cc")
set(mmio_proto_hdrs "${CMAKE_CURRENT_BINARY_DIR}/mmio.pb.h")
set(mmio_grpc_srcs "${CMAKE_CURRENT_BINARY_DIR}/mmio.grpc.pb.cc")
set(mmio_grpc_hdrs "${CMAKE_CURRENT_BINARY_DIR}/mmio.grpc.pb.h")

set(buffer_proto_srcs "${CMAKE_CURRENT_BINARY_DIR}/buffer.pb.cc")
set(buffer_proto_hdrs "${CMAKE_CURRENT_BINARY_DIR}/buffer.pb.h")
set(buffer_grpc_srcs "${CMAKE_CURRENT_BINARY_DIR}/buffer.grpc.pb.cc")
set(buffer_grpc_hdrs "${CMAKE_CURRENT_BINARY_DIR}/buffer.grpc.pb.h")

set(gpio_proto_srcs "${CMAKE_CURRENT_BINARY_DIR}/gpio.pb.cc")
set(gpio_proto_hdrs "${CMAKE_CURRENT_BINARY_DIR}/gpio.pb.h")
set(gpio_grpc_srcs "${CMAKE_CURRENT_BINARY_DIR}/gpio.grpc.pb.cc")
set(gpio_grpc_hdrs "${CMAKE_CURRENT_BINARY_DIR}/gpio.grpc.pb.h")

add_custom_command(
  OUTPUT "${remote_device_proto_srcs}" "${remote_device_proto_hdrs}" "${remote_device_grpc_srcs}" "${remote_device_grpc_hdrs}" 
  "${mmio_proto_srcs}" "${mmio_proto_hdrs}" "${mmio_grpc_srcs}" "${mmio_grpc_hdrs}"
  "${buffer_proto_srcs}" "${buffer_proto_hdrs}" "${buffer_grpc_srcs}" "${buffer_grpc_hdrs}"
  "${gpio_proto_srcs}" "${gpio_proto_hdrs}" "${gpio_grpc_srcs}" "${gpio_grpc_hdrs}"
  "${CMAKE_CURRENT_BINARY_DIR}/iic.pb.cc" "${CMAKE_CURRENT_BINARY_DIR}/iic.pb.h"
  "${CMAKE_CURRENT_BINARY_DIR}/iic.grpc.pb.cc" "${CMAKE_CURRENT_BINARY_DIR}/iic.grpc.pb.h"
  COMMAND ${_PROTOBUF_PROTOC}
  ARGS --grpc_out "${CMAKE_CURRENT_BINARY_DIR}"
  --cpp_out "${CMAKE_CURRENT_BINARY_DIR}"
  -I "${remote_device_proto_path}"
  --plugin=protoc-gen-grpc="${_GRPC_CPP_PLUGIN_EXECUTABLE}"
  "${remote_device_proto}"
  "${mmio_proto}"
  "${buffer_proto}"
  "${gpio_proto}"
  "${iic_proto}"
  DEPENDS "${remote_device_proto}" "${mmio_proto}" "${buffer_proto}" "${gpio_proto}" "${iic_proto}")

# RFSoC-only proto generation
if(RFSOC)
    get_filename_component(xrfclk_proto "../protos/xrfclk.proto" ABSOLUTE)
    get_filename_component(xrfclk_proto_path "${xrfclk_proto}" PATH)

    get_filename_component(xrfdc_proto "../protos/xrfdc.proto" ABSOLUTE)
    get_filename_component(xrfdc_proto_path "${xrfdc_proto}" PATH)

    set(xrfclk_proto_srcs "${CMAKE_CURRENT_BINARY_DIR}/xrfclk.pb.cc")
    set(xrfclk_proto_hdrs "${CMAKE_CURRENT_BINARY_DIR}/xrfclk.pb.h")
    set(xrfclk_grpc_srcs "${CMAKE_CURRENT_BINARY_DIR}/xrfclk.grpc.pb.cc")
    set(xrfclk_grpc_hdrs "${CMAKE_CURRENT_BINARY_DIR}/xrfclk.grpc.pb.h")

    set(xrfdc_proto_srcs "${CMAKE_CURRENT_BINARY_DIR}/xrfdc.pb.cc")
    set(xrfdc_proto_hdrs "${CMAKE_CURRENT_BINARY_DIR}/xrfdc.pb.h")
    set(xrfdc_grpc_srcs "${CMAKE_CURRENT_BINARY_DIR}/xrfdc.grpc.pb.cc")
    set(xrfdc_grpc_hdrs "${CMAKE_CURRENT_BINARY_DIR}/xrfdc.grpc.pb.h")

    add_custom_command(
      OUTPUT "${xrfclk_proto_srcs}" "${xrfclk_proto_hdrs}" "${xrfclk_grpc_srcs}" "${xrfclk_grpc_hdrs}"
      "${xrfdc_proto_srcs}" "${xrfdc_proto_hdrs}" "${xrfdc_grpc_srcs}" "${xrfdc_grpc_hdrs}"
      COMMAND ${_PROTOBUF_PROTOC}
      ARGS --grpc_out "${CMAKE_CURRENT_BINARY_DIR}"
      --cpp_out "${CMAKE_CURRENT_BINARY_DIR}"
      -I "${xrfclk_proto_path}"
      --plugin=protoc-gen-grpc="${_GRPC_CPP_PLUGIN_EXECUTABLE}"
      "${xrfclk_proto}"
      "${xrfdc_proto}"
      DEPENDS "${xrfclk_proto}" "${xrfdc_proto}")
endif()

if(RFSOC)
    find_path(RFDC_INCLUDE_DIR NAMES xrfdc.h REQUIRED)
    find_path(METAL_INCLUDE_DIR NAMES metal/io.h REQUIRED)
    find_library(METAL_LIBRARY NAMES metal REQUIRED)
endif()

find_path(XRT_INCLUDE_DIRS NAMES xrt/xrt_bo.h REQUIRED)
find_library(XRT_LIBRARIES NAMES xrt_core REQUIRED)
find_library(XRT_ADDITIONAL_LIBRARIES NAMES xrt_coreutil REQUIRED)

# Include directories, explicitly excluding deprecated
include_directories(${XRT_INCLUDE_DIRS})
include_directories("${XRT_INCLUDE_DIRS}/xrt")  # Add xrt directly to prevent using deprecated

# Include generated *.pb.h files and remote_server.h
include_directories("${CMAKE_CURRENT_BINARY_DIR}")

set(BUILD_SHARED_LIBS OFF)
# buffer_grpc_proto
add_library(buffer_grpc_proto
  ${buffer_grpc_srcs}
  ${buffer_grpc_hdrs}
  ${buffer_proto_srcs}
  ${buffer_proto_hdrs})

# mmio_grpc_proto
add_library(mmio_grpc_proto
  ${mmio_grpc_srcs}
  ${mmio_grpc_hdrs}
  ${mmio_proto_srcs}
  ${mmio_proto_hdrs})

# remote_device_grpc_proto
add_library(remote_device_grpc_proto
  ${remote_device_grpc_srcs}
  ${remote_device_grpc_hdrs}
  ${remote_device_proto_srcs}
  ${remote_device_proto_hdrs})

# gpio_grpc_proto
add_library(gpio_grpc_proto
  ${gpio_grpc_srcs}
  ${gpio_grpc_hdrs}
  ${gpio_proto_srcs}
  ${gpio_proto_hdrs})

add_library(iic_grpc_proto
  "${CMAKE_CURRENT_BINARY_DIR}/iic.pb.cc"
  "${CMAKE_CURRENT_BINARY_DIR}/iic.grpc.pb.cc")
target_link_libraries(iic_grpc_proto ${_GRPC_GRPCPP} ${_PROTOBUF_LIBPROTOBUF})

# RFSoC-only proto libraries, source list, and link/deps lists.
# These variables are empty on non-RFSoC boards so the splat below produces
# vanilla MMIO/GPIO/Buffer-only build.
set(RFSOC_SOURCES "")
set(RFSOC_DEPS "")
set(RFSOC_LINKS "")
set(RFSOC_INCLUDE_DIRS "")
set(RFSOC_SYSTEM_LINKS "")
if(RFSOC)
    add_compile_definitions(RFSOC)

    add_library(xrfclk_grpc_proto
      ${xrfclk_grpc_srcs}
      ${xrfclk_grpc_hdrs}
      ${xrfclk_proto_srcs}
      ${xrfclk_proto_hdrs})

    add_library(xrfdc_grpc_proto
      ${xrfdc_grpc_srcs}
      ${xrfdc_grpc_hdrs}
      ${xrfdc_proto_srcs}
      ${xrfdc_proto_hdrs})

    list(APPEND RFSOC_SOURCES xrfclk.cc xrfdc.cc)
    list(APPEND RFSOC_DEPS    xrfclk_grpc_proto xrfdc_grpc_proto)
    list(APPEND RFSOC_LINKS   xrfclk_grpc_proto xrfdc_grpc_proto)
    list(APPEND RFSOC_INCLUDE_DIRS ${RFDC_INCLUDE_DIR} ${METAL_INCLUDE_DIR})
    list(APPEND RFSOC_SYSTEM_LINKS ${METAL_LIBRARY} ${CMAKE_DL_LIBS})
endif()

# Main pynq library
add_library(pynq
  interrupt.cc
  buffer.cc
  mmio.cc
  device.cc
  xclbin.cc
  gpio.cc
  iic.cc
  ${RFSOC_SOURCES}
)

# Ensure proto headers are generated before compiling pynq sources
add_dependencies(pynq
  buffer_grpc_proto
  mmio_grpc_proto
  remote_device_grpc_proto
  gpio_grpc_proto
  iic_grpc_proto
  ${RFSOC_DEPS}
)

target_link_libraries(pynq
  Threads::Threads
  ${XRT_LIBRARIES}
  ${XRT_ADDITIONAL_LIBRARIES}
  iic_grpc_proto
  ${RFSOC_SYSTEM_LINKS})

target_include_directories(pynq PRIVATE
  ${RFSOC_INCLUDE_DIRS})

target_link_libraries(remote_device_grpc_proto
  mmio_grpc_proto
  buffer_grpc_proto
  gpio_grpc_proto
  ${RFSOC_LINKS}
  ${_REFLECTION}
  ${_GRPC_GRPCPP}
  ${_PROTOBUF_LIBPROTOBUF})

# Targets remote_(client|server)
foreach(_target
  pynq-remote)
  add_executable(${_target} "${_target}.cc")
  target_link_libraries(${_target}
    pynq
    remote_device_grpc_proto
    mmio_grpc_proto
    buffer_grpc_proto
    gpio_grpc_proto
    ${RFSOC_LINKS}
    ${_REFLECTION}
    ${_GRPC_GRPCPP}
    ${_PROTOBUF_LIBPROTOBUF}
    ${XRT_LIBRARIES}
    ${XRT_ADDITIONAL_LIBRARIES})  # Link against additional XRT libraries if necessary
endforeach()
