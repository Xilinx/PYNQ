// Copyright (C) 2026 Advanced Micro Devices, Inc.
// SPDX-License-Identifier: BSD-3-Clause
#pragma once

#include <memory>
#include <mutex>
#include <iic.grpc.pb.h>

class IicService final : public iic::Iic::Service {
public:
    IicService();
    ~IicService();
    grpc::Status open(grpc::ServerContext*, const iic::OpenRequest*,
                      grpc::ServerWriter<iic::OpenResponse>*) override;
    grpc::Status transfer(grpc::ServerContext*, const iic::TransferRequest*,
                          iic::TransferResponse*) override;
    std::unique_lock<std::mutex> reconfigure();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
