# Copyright (C) 2026 Advanced Micro Devices, Inc.
# SPDX-License-Identifier: BSD-3-Clause

import gc
from unittest.mock import Mock
from weakref import WeakValueDictionary

import pytest

from pynq import GPIO, MMIO, Register


@pytest.fixture
def remote():
    pytest.importorskip("grpc")
    from pynq.pl_server import remote_device

    return remote_device


def test_mmio_views_retain_mapping(remote):
    stub = Mock()
    stub.get_mmio.return_value = remote.mmio_pb2.GetMmioResponse(mmio_id="mapping")
    stub.read.return_value = remote.mmio_pb2.ReadResponse(data=5)
    device = Mock()
    device.has_capability.side_effect = lambda capability: capability == "REMOTE"
    device.mmap.side_effect = lambda address, length: remote.RemoteMMIO(stub, address, length)
    mmio = MMIO(0, 8, device=device)
    view, register = mmio.array[1:], Register(0, buffer=mmio.array)
    del mmio
    gc.collect()
    stub.release_mmio.assert_not_called()
    assert view[0] == int(register) == 5
    del view, register
    gc.collect()
    stub.release_mmio.assert_called_once()


@pytest.mark.parametrize("shared_ownership", [False, True])
def test_gpio_release(remote, shared_ownership):
    stub = Mock()
    stub.get_gpio.return_value = remote.gpio_pb2.GetGpioResponse(
        gpio_id="pin", shared_ownership=shared_ownership
    )
    device = Mock(_stub={"gpio": stub}, _gpio_class=remote.RemoteGPIO,
                  _gpio_map=WeakValueDictionary())
    gpio = GPIO(1, "in", device=device)
    del gpio
    gc.collect()
    assert stub.unexport.call_count == int(shared_ownership)

    stub.reset_mock()
    gpio = GPIO(1, "in", device=device)
    gpio.release()
    gpio.release()
    stub.unexport.assert_called_once()
