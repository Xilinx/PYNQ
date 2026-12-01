# Copyright (C) 2026 Advanced Micro Devices, Inc.
SUMMARY = "PYNQ.remote server and FPGA runtime"
LICENSE = "MIT"

inherit packagegroup

RDEPENDS:${PN} = "pynq-cpp xrt zocl"
RRECOMMENDS:${PN} = "kernel-module-uio-pdrv-genirq"
