# PYNQ in Yocto and AMD EDF

This layer adds the PYNQ.remote server to a Yocto image so Python applications
on a host can control the board. It also supplies optional PYNQ BSP additions
used by classic and remote sdbuild images. Classic Python installation remains
part of sdbuild.

## Add the remote server to an existing image

Use a Scarthgap build with systemd and the `core`, `openembedded-layer` and
`xilinx` layer collections enabled. The build must provide XRT, ZOCL, gRPC and
Protobuf. RFSoC services also require libmetal and librfdc. EDF 25.11.1 provides
these dependencies. The RFDC packaging append is conditional on the
`xilinx-standalone` provider layer. Other providers must supply the runtime
`librfdc.so` expected by the server. Other release combinations require validation.

Copy this directory into your Yocto workspace, source its build environment,
then run:

```sh
bitbake-layers add-layer /path/to/meta-pynq
```

Add to `conf/local.conf` or your image configuration:

```bitbake
IMAGE_INSTALL:append = " packagegroup-pynq-remote"
```

For RFSoC services, also add:

```bitbake
PACKAGECONFIG:append:pn-pynq-cpp = " rfsoc"
```

Build your existing image normally. The package installs and enables
`pynq-remote.service`, listening on TCP port 7967. Retain your image's normal
network and account configuration. The service requires privileged hardware
access and must be used on a trusted network.

The optional `pynq-remote-selftest` package installs the unchanged target tests
from a pinned PYNQ source revision. Run `sudo pynq-remote-selftest` on the target.

## BSP requirements

An existing BSP may already provide the required FPGA support. Overlay loading
and allocation require FPGA manager, compatible XRT/ZOCL support, a ZOCL
device-tree node and sufficient CMA memory. MMIO requires `/dev/mem` access.
For interrupt-driven IP, enable the required UIO/device-tree support. A modular
`uio_pdrv_genirq` driver must be installed and loaded with `of_id=generic-uio`
to bind a `generic-uio` node. GPIO operations require the Linux GPIO interface.
RFSoC converter operation also
needs the board's clock devices, configuration data and startup sequencing.
The `/chosen/pynq_board` property identifies the board to host packages and the
target self-test.

PYNQ's existing BSP additions are opt-in:

```bitbake
PYNQ_BSP_ENABLE = "1"
PYNQ_BOARDNAME = "MyBoard"
PYNQ_BOARD_DTSI = "/path/to/board.dtsi"
PYNQ_BOARD_KCFG = "/path/to/kernel.cfg"
PYNQ_BOARD_UBOOT_DIR = "/path/to/u-boot"
```

The board files are optional. PYNQ BSP additions include kernel configuration,
device-tree fragments and boot arguments for PYNQ SD images; review them before
enabling them in an existing product. sdbuild enables this option for its classic
and remote builds. A BSP that already supplies these requirements can leave it
disabled.

RFSoC4x2 requires a custom EDF machine. RFSoC-PYNQ supplies a PS-only BSP design,
board device-tree/kernel files and a board remote layer containing `rfclk-init`
and `xrfclk-tics`. Generate the machine with EDF's SDT/gen-machine-conf tools and
add that board layer. These board requirements are separate from generic server
integration.

For `core-image-minimal` with EDF 25.11.1's default two-partition Xilinx WIC
layout, select the matching SD boot script:

```bitbake
UBOOT_BOOT_SCRIPT:zynqmp = "u-boot-xlnx-scr"
BOOTMODE:pn-u-boot-xlnx-scr = "sd"
BOOTFILE_EXT:pn-u-boot-xlnx-scr = ".zynqmp"
```

EDF's default `u-boot-edf-scr` expects a different partition layout. Retain the
boot-script provider appropriate to your image when using another layout.

Uploaded bitstreams remain in `/lib/firmware`. Size the writable root filesystem
for the overlays your application uses. With EDF's split-rootfs WIC layout,
set the root partition's `--extra-space` in your board's WKS file;
`IMAGE_ROOTFS_EXTRA_SPACE` does not enlarge that split partition.

## Host installation

Install PYNQ in a host virtual environment:

```sh
pip install pynq
export PYNQ_REMOTE_DEVICES=<target-ip>
pynq remote-selftest --ip <target-ip>
```

PYNQ detects a host installation automatically. Set `PYNQ_REMOTE_DEVICES` before
importing PYNQ to select the target. Overlay loading parses the hardware metadata
on the host and binds supported IP drivers, including DMA, automatically.

## EDF build container

From this directory:

```sh
docker build -f Dockerfile.edf -t pynq-edf \
    --build-arg USER_UID="$(id -u)" --build-arg USER_GID="$(id -g)" .
```

Mount the Yocto workspace and writable download/sstate caches. For custom machine
generation, also mount the matching 2025.2 tools and license directory and source
the Vivado settings. Build as the non-root container user. Source
`edf-init-build-env`, add this layer and run `bitbake core-image-minimal` after
configuring the board and remote packages. No sdbuild invocation is required.

Use PYNQ's `sdbuild/Dockerfile` for classic and remote sdbuild image builds; the
EDF-only container intentionally omits Ubuntu rootfs assembly tools.
