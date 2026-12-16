# Copyright (C) 2026 Advanced Micro Devices, Inc.
# SPDX-License-Identifier: BSD-3-Clause

"""NumPy views of a remote allocation and its local staging memory."""

import ctypes
import threading
import warnings

import grpc
import numpy as np

from pynq.remote import buffer_pb2

_CHUNK_SIZE = 2 * 1024 * 1024
_RPC_TIMEOUT = 30


class _RemoteAllocation:
    def __init__(self, stub, buffer_id, device, address, size):
        self.stub = stub
        self.buffer_id = buffer_id
        self.device = device
        self.address = address
        self.size = size
        self.freed = False
        self.lock = threading.RLock()

    def free(self):
        with self.lock:
            if self.freed:
                return
            try:
                response = self.stub.freebuffer(
                    buffer_pb2.FreeBufferRequest(buffer_id=self.buffer_id), timeout=_RPC_TIMEOUT)
            except grpc.RpcError as error:
                if error.code() != grpc.StatusCode.NOT_FOUND:
                    raise
            else:
                if response.msg:
                    raise RuntimeError(response.msg)
            self.freed = True

    def __del__(self):
        try:
            self.free()
        except Exception:
            pass


class RemoteBuffer(np.ndarray):
    """Local staging array for a remote allocation.

    Slices and views share the allocation, while NumPy copies and computed
    results do not. Use ``flush`` and ``invalidate`` to synchronize the bytes
    represented by a view. Freeing any alias releases the allocation for all
    aliases; a context manager releases it on exit.
    """

    @classmethod
    def _allocate(cls, stub, device, shape, dtype, *, memory_group=None, overlay_marker=""):
        elements = 1
        try:
            for s in shape:
                elements *= s
        except TypeError:
            elements = shape
        dtype = np.dtype(dtype)
        if dtype.hasobject:
            raise TypeError("Remote buffers cannot contain Python objects")
        size = elements * dtype.itemsize
        if size <= 0:
            raise ValueError("Remote buffer size must be positive")
        response = stub.allocate(
            buffer_pb2.AllocateRequest(
                size=size, dtype=dtype.str, cacheable=True,
                memory_group=memory_group, overlay_marker=overlay_marker,
            )
        )
        if response.msg or not response.buffer_id:
            raise RuntimeError(response.msg or "Remote allocation failed")
        buffer_id = response.buffer_id
        try:
            if memory_group is not None and (
                not response.HasField("memory_group") or response.memory_group != memory_group
            ):
                raise RuntimeError("Named allocation requires a matching remote image")
            return cls(shape, dtype, stub=stub, device=device, buffer_id=buffer_id)
        except BaseException as error:
            try:
                cleanup = stub.freebuffer(
                    buffer_pb2.FreeBufferRequest(buffer_id=buffer_id))
                if cleanup.msg:
                    raise RuntimeError(cleanup.msg)
            except Exception as cleanup_error:
                raise error from cleanup_error
            raise

    def __new__(cls, shape, dtype, stub, buffer_id, device=None, coherent=False):
        dtype = np.dtype(dtype)
        if dtype.hasobject:
            raise TypeError("Remote buffers cannot contain Python objects")
        self = super().__new__(cls, shape, dtype)
        self._allocation = _RemoteAllocation(
            stub, buffer_id, device, self.virtual_address, self.nbytes)
        return self

    def __array_finalize__(self, source):
        self._allocation = None
        if not isinstance(source, RemoteBuffer) or source._allocation is None:
            return
        base = self.base
        while base is not None:
            if base is source or getattr(base, "_allocation", None) is source._allocation:
                self._allocation = source._allocation
                return
            base = getattr(base, "base", None)
        if np.shares_memory(self, source):
            self._allocation = source._allocation

    def _check(self):
        allocation = self._allocation
        if allocation is None:
            raise RuntimeError("This array does not refer to a remote allocation")
        if allocation.freed:
            raise RuntimeError("The remote allocation has been freed")
        start = self.virtual_address - allocation.address
        if not self.size:
            if start < 0 or start > allocation.size:
                raise ValueError("The view exceeds the remote allocation")
            return allocation
        end = start + self.itemsize
        for length, stride in zip(self.shape, self.strides):
            extent = (length - 1) * stride
            start += min(0, extent)
            end += max(0, extent)
        if start < 0 or end > allocation.size:
            raise ValueError("The view exceeds the remote allocation")
        return allocation

    def _ranges(self):
        allocation = self._check()
        if not self.size:
            return
        start = self.virtual_address - allocation.address
        axes = []
        for length, stride in zip(self.shape, self.strides):
            start += min(0, (length - 1) * stride)
            if length > 1:
                axes.append((abs(stride), length))
        span = self.itemsize
        remaining = []
        for stride, length in sorted(axes):
            if stride <= span:
                span += (length - 1) * stride
            else:
                remaining.append((stride, length))
        for index in np.ndindex(*(length for _, length in remaining)):
            offset = start + sum(i * stride for i, (stride, _) in zip(index, remaining))
            for position in range(offset, offset + span, _CHUNK_SIZE):
                yield position, min(offset + span - position, _CHUNK_SIZE)

    @property
    def device(self):
        return self._allocation.device if self._allocation is not None else None

    @property
    def buffer_id(self):
        return self._allocation.buffer_id if self._allocation is not None else None

    @property
    def stub(self):
        return self._allocation.stub if self._allocation is not None else None

    @property
    def freed(self):
        return self._allocation is None or self._allocation.freed

    @property
    def coherent(self):
        return False if self._allocation is not None else None

    @property
    def cacheable(self):
        return not self.coherent

    @property
    def virtual_address(self):
        return self.__array_interface__["data"][0]

    @property
    def offset(self):
        return self.virtual_address - self._check().address

    @property
    def physical_address(self):
        allocation = self._check()
        with allocation.lock:
            self._check()
            response = allocation.stub.physical_address(
                buffer_pb2.AddressRequest(buffer_id=allocation.buffer_id), timeout=_RPC_TIMEOUT)
            if response.msg:
                raise RuntimeError(response.msg)
            return response.address + self.offset

    @property
    def device_address(self):
        return self.physical_address

    def freebuffer(self):
        """Release the remote allocation shared by this array and its views."""
        if self._allocation is not None:
            self._allocation.free()

    def close(self):
        """Unused - for backwards compatibility only"""
        warnings.warn(
            ".close no longer functional - use scopes to manage buffers",
            DeprecationWarning,
        )

    def flush(self):
        """Upload only the allocation bytes represented by this view."""
        allocation = self._check()
        with allocation.lock:
            self._check()
            if not self.size:
                return

            def requests():
                for offset, length in self._ranges():
                    yield buffer_pb2.BufferWriteRequest(
                        buffer_id=allocation.buffer_id, start=offset,
                        end=offset + length,
                        data=ctypes.string_at(allocation.address + offset, length))

            try:
                response = allocation.stub.write_ranges(requests(), timeout=_RPC_TIMEOUT)
            except grpc.RpcError as error:
                if error.code() == grpc.StatusCode.UNIMPLEMENTED:
                    raise RuntimeError("Update the remote image for buffer view synchronization") from error
                raise
            if response.msg:
                raise RuntimeError(response.msg)

    def invalidate(self):
        """Download only the allocation bytes represented by this view."""
        allocation = self._check()
        with allocation.lock:
            self._check()
            if not self.flags.writeable:
                raise ValueError("The local buffer is read-only")
            if not self.size:
                return
            for offset, length in self._ranges():
                try:
                    responses = allocation.stub.read_ranges(buffer_pb2.BufferReadRequest(
                        buffer_id=allocation.buffer_id, start=offset, end=offset + length),
                        timeout=_RPC_TIMEOUT)
                    data = b"".join(response.data for response in responses)
                except grpc.RpcError as error:
                    if error.code() == grpc.StatusCode.UNIMPLEMENTED:
                        raise RuntimeError("Update the remote image for buffer view synchronization") from error
                    raise
                if len(data) != length:
                    raise RuntimeError("Remote buffer read returned an incomplete range")
                ctypes.memmove(allocation.address + offset, data, length)

    sync_to_device = flush
    sync_from_device = invalidate

    def __enter__(self):
        self._check()
        return self

    def __exit__(self, *args):
        self.freebuffer()


def check_dma_buffer(device, array, start, nbytes):
    """Validate a buffer before a remote DMA channel programs its registers."""
    if not isinstance(array, RemoteBuffer):
        raise ValueError("Remote DMA requires a remote buffer")
    if not (array.flags.c_contiguous or array.flags.f_contiguous):
        raise ValueError("Remote DMA requires a contiguous buffer")
    if array.device is not device:
        raise ValueError("DMA buffer belongs to another device")
    if start < 0 or start >= array.nbytes or nbytes < 0 or nbytes > array.nbytes - start:
        raise ValueError("DMA transfer is outside the buffer")
