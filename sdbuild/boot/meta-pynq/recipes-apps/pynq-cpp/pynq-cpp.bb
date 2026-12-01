SUMMARY = "PYNQ.remote build"
LICENSE = "MIT"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/MIT;md5=0835ade698e0bcf8506ecda2f7b4f302"

DEPENDS = "protobuf grpc protobuf-native grpc-native xrt"

PACKAGECONFIG ??= ""
PACKAGECONFIG[rfsoc] = "-DRFSOC=ON,-DRFSOC=OFF,librfdc libmetal,librfdc libmetal"

SRC_URI = "file://cpp/CMakeLists.txt \
           file://cpp/interrupt.cc \
           file://cpp/interrupt.h \
           file://cpp/pynq-remote.cc \
           file://cpp/device.cc \
           file://cpp/device.h \
           file://cpp/xclbin.cc \
           file://cpp/xclbin.h \
           file://cpp/mmio.cc \
           file://cpp/mmio.h \
           file://cpp/buffer.cc \
           file://cpp/buffer.h \
           file://cpp/gpio.cc \
           file://cpp/gpio.h \
           file://cpp/iic.cc \
           file://cpp/iic.h \
           file://cpp/iic_controller.h \
           file://protos/iic.proto \
           file://protos/buffer.proto \
           file://protos/gpio.proto \
           file://protos/mmio.proto \
           file://protos/remote_device.proto \
           file://cmake/common.cmake \
           file://pynq-remote.service"

SRC_URI:append = " ${@bb.utils.contains('PACKAGECONFIG', 'rfsoc', \
    'file://cpp/xrfclk.cc file://cpp/xrfclk.h \
     file://cpp/xrfdc.cc file://cpp/xrfdc.h \
     file://protos/xrfclk.proto file://protos/xrfdc.proto', '', d)}"

S = "${WORKDIR}/cpp"

inherit cmake deploy systemd pkgconfig features_check

REQUIRED_DISTRO_FEATURES = "systemd"


SYSTEMD_AUTO_ENABLE = "enable"
SYSTEMD_SERVICE:${PN} = "pynq-remote.service"

EXTRA_OECMAKE += "-DProtobuf_PROTOC_EXECUTABLE=${STAGING_BINDIR_NATIVE}/protoc \
                  -DGRPC_CPP_PLUGIN=${STAGING_BINDIR_NATIVE}/grpc_cpp_plugin"

do_deploy() {
    install -m 0755 ${B}/pynq-remote ${DEPLOYDIR}/
}

do_install() {
    install -d ${D}/${bindir}
    install -m 0755 ${B}/pynq-remote ${D}/${bindir}/

    install -d ${D}${systemd_system_unitdir}
    install -m 0644 ${WORKDIR}/pynq-remote.service ${D}${systemd_system_unitdir}/
}
