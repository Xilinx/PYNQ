# Copyright (C) 2026 Advanced Micro Devices, Inc.
# SPDX-License-Identifier: BSD-3-Clause

"""AXI IIC transactions on the selected remote board."""

import threading
import uuid
import weakref

import cffi
import grpc

from . import iic_pb2, iic_pb2_grpc


class RemoteIIC:
    def __init__(self, device, base_address, length):
        self._ffi = cffi.FFI()
        self._stub = iic_pb2_grpc.IicStub(device.client.channel)
        self._owner = uuid.uuid4().hex
        self._lock = threading.RLock()
        self._lease = self._stub.open(iic_pb2.OpenRequest(
            owner=self._owner, base_address=base_address, length=length,
            boot_id=device._boot_id(), overlay_marker=device._pl_marker() or ""))
        timer = threading.Timer(5, self._lease.cancel)
        timer.daemon = True
        timer.start()
        try:
            next(self._lease)
        except grpc.RpcError as error:
            self._lease.cancel()
            if error.code() == grpc.StatusCode.UNIMPLEMENTED:
                raise RuntimeError("Update the remote image for AXI I2C support") from error
            raise RuntimeError(error.details()) from error
        except BaseException:
            self._lease.cancel()
            raise
        finally:
            timer.cancel()
        self._finalizer = weakref.finalize(self, self._lease.cancel)

    def _transfer(self, operation, address=0, data=b"", length=0, option=0):
        if option not in (0, 1):
            raise ValueError("I2C option must be 0 or REPEAT_START")
        if not 0 <= address <= 0x7f:
            raise ValueError("I2C requires a 7-bit address")
        if operation != iic_pb2.TransferRequest.WAIT and not 0 < length <= 65536:
            raise ValueError("I2C transfer length must be between 1 and 65536 bytes")
        with self._lock:
            if self._lease.done():
                raise RuntimeError("The remote I2C controller is closed or its overlay changed")
            try:
                return self._stub.transfer(iic_pb2.TransferRequest(
                    owner=self._owner, operation=operation, address=address,
                    data=data, length=length, repeated_start=bool(option)), timeout=6)
            except grpc.RpcError as error:
                if error.code() == grpc.StatusCode.UNIMPLEMENTED:
                    raise RuntimeError("Update the remote image for AXI I2C support") from error
                raise RuntimeError(error.details()) from error

    def _buffer(self, data, length, writable=False):
        if not 0 < length <= 65536:
            raise ValueError("I2C transfer length must be between 1 and 65536 bytes")
        try:
            buffer = memoryview(data)
        except TypeError:
            try:
                if self._ffi.typeof(data).kind == "array" and self._ffi.sizeof(data) < length:
                    raise ValueError("I2C data buffer is too short")
                buffer = memoryview(self._ffi.buffer(data, length))
            except (TypeError, ValueError) as error:
                raise ValueError("I2C data must be a byte buffer or CFFI buffer") from error
        if not buffer.c_contiguous or buffer.nbytes < length:
            raise ValueError("I2C data buffer is too short or not contiguous")
        if writable and buffer.readonly:
            raise ValueError("I2C receive requires a writable buffer")
        return buffer.cast("B")[:length]

    def send(self, address, data, length, option=0):
        payload = self._buffer(data, length).tobytes()
        return self._transfer(iic_pb2.TransferRequest.SEND, address,
                              payload, length, option).transferred

    def receive(self, address, data, length, option=0):
        buffer = self._buffer(data, length, writable=True)
        response = self._transfer(iic_pb2.TransferRequest.RECEIVE, address,
                                  length=length, option=option)
        if response.transferred != len(response.data) or response.transferred > length:
            raise RuntimeError("The remote I2C response has an invalid length")
        buffer[:response.transferred] = response.data
        return response.transferred

    def wait(self):
        self._transfer(iic_pb2.TransferRequest.WAIT)

    def close(self):
        self._finalizer()
