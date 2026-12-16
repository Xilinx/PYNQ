// Copyright (C) 2026 Advanced Micro Devices, Inc.
// SPDX-License-Identifier: BSD-3-Clause
#pragma once

#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>

class IicController {
public:
    struct BusError : std::runtime_error {
        using std::runtime_error::runtime_error;
        size_t transferred = 0;
        std::string data;
    };

    using Read = std::function<uint32_t(uint32_t)>;
    using Write = std::function<void(uint32_t, uint32_t)>;
    using Check = std::function<void()>;

    IicController(Read read, Write write) : read_(read), write_(write) {}

    void reset() {
        write_(Reset, 0x0a);
        repeated_ = false;
        initialized_ = true;
    }

    void wait(const Check& check) {
        if (repeated_)
            throw std::runtime_error("Finish the repeated-start transaction before waiting for a free bus");
        poll([&] { return !(read_(Status) & BusBusy); }, check);
    }

    void send(uint8_t address, const std::string& data, bool repeat, const Check& check) {
        size_t transferred = 0;
        try {
            start(address, false, data.size(), check);
            for (size_t i = 0; i < data.size(); ++i) {
                ready(TxEmpty, ArbitrationLost | TxError | BusNotBusy, check);
                if (i + 1 == data.size() && !repeat)
                    write_(Control, Enable | Transmit);
                write_(Tx, static_cast<uint8_t>(data[i]));
                clear(TxEmpty);
                // Match XIic_Send's FIFO-queued count, not an acknowledgement count.
                ++transferred;
            }
            if (repeat) {
                ready(TxEmpty, ArbitrationLost | TxError | BusNotBusy, check);
                write_(Control, Enable | Master | Transmit | RepeatedStart);
            } else {
                finish(false, check);
            }
            repeated_ = repeat;
        } catch (BusError& error) {
            error.transferred = transferred;
            throw;
        }
    }

    std::string receive(uint8_t address, size_t length, bool repeat, const Check& check) {
        std::string data;
        data.reserve(length);
        try {
            start(address, true, length, check);
            for (size_t i = 0; i < length; ++i) {
                auto remaining = length - i;
                // The final receive byte deliberately generates a NACK.
                ready(RxFull, ArbitrationLost | BusNotBusy | (remaining == 1 ? 0 : TxError), check);
                if (remaining == 2)
                    write_(Control, read_(Control) | NoAck);
                if (remaining == 1 && !repeat)
                    write_(Control, Enable);
                data.push_back(static_cast<char>(read_(Rx)));
                if (remaining == 1 && repeat)
                    write_(Control, Enable | Master | RepeatedStart);
                clear(RxFull | TxError | ArbitrationLost);
            }
            if (!repeat)
                finish(true, check);
            repeated_ = repeat;
            return data;
        } catch (BusError& error) {
            error.transferred = data.size();
            error.data = std::move(data);
            throw;
        }
    }

private:
    static constexpr uint32_t Interrupt = 0x20, Reset = 0x40, Control = 0x100;
    static constexpr uint32_t Status = 0x104, Tx = 0x108, Rx = 0x10c, RxDepth = 0x120;
    static constexpr uint32_t Enable = 1, Master = 4, Transmit = 8, NoAck = 16, RepeatedStart = 32;
    static constexpr uint32_t ArbitrationLost = 1, TxError = 2, TxEmpty = 4, RxFull = 8, BusNotBusy = 16;
    static constexpr uint32_t BusBusy = 4;
    Read read_;
    Write write_;
    bool repeated_ = false;
    bool initialized_ = false;

    template<typename Condition>
    static void poll(Condition condition, const Check& check) {
        for (;;) {
            check();
            if (condition())
                return;
        }
    }

    void clear(uint32_t mask) {
        write_(Interrupt, read_(Interrupt) & mask);
    }

    void ready(uint32_t mask, uint32_t errors, const Check& check) {
        poll([&] {
            auto status = read_(Interrupt);
            if (mask == RxFull && (status & RxFull))
                return true;
            if (status & errors)
                throw BusError("I2C device did not acknowledge, arbitration was lost or the bus stopped");
            return bool(status & mask);
        }, check);
    }

    void start(uint8_t address, bool receive, size_t length, const Check& check) {
        if (!repeated_)
            wait(check);
        if (!initialized_)
            reset();
        clear(TxEmpty | TxError | ArbitrationLost | RxFull);
        if (receive)
            write_(RxDepth, 0);
        auto control = Enable | Master | (receive ? 0 : Transmit);
        if (receive && length == 1)
            control |= NoAck;
        if (repeated_)
            write_(Control, control | RepeatedStart);
        write_(Tx, (uint32_t(address) << 1) | (receive ? 1 : 0));
        if (!repeated_) {
            write_(Control, control);
            poll([&] {
                if (read_(Status) & BusBusy)
                    return true;
                if (read_(Interrupt) & (ArbitrationLost | TxError))
                    throw BusError("I2C device did not acknowledge or arbitration was lost");
                return false;
            }, check);
            clear(BusNotBusy);
        }
    }

    void finish(bool receive, const Check& check) {
        poll([&] {
            auto status = read_(Interrupt);
            if (status & (ArbitrationLost | (receive ? 0 : TxError)))
                throw BusError("I2C device did not acknowledge or arbitration was lost");
            return bool(status & BusNotBusy);
        }, check);
        poll([&] { return !(read_(Status) & BusBusy); }, check);
        write_(Control, 0);
    }
};
