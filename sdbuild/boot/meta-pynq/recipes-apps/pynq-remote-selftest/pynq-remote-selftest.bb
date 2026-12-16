SUMMARY = "PYNQ.remote on-target self-test"
LICENSE = "MIT"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/MIT;md5=0835ade698e0bcf8506ecda2f7b4f302"

SRC_URI = "git://github.com/Xilinx/PYNQ.git;protocol=https;branch=pynq-next"
SRCREV = "2b25baa43e063b9ef6ed9a430cb92cf3eac6ec35"
S = "${WORKDIR}/git/sdbuild/packages/selftest"

REMOTE_ROOT = "${D}/usr/local/share/pynq-remote-selftest"

do_install() {
    install -d ${D}${bindir}
    install -m 0755 ${S}/pynq-remote-selftest ${D}${bindir}/pynq-remote-selftest

    install -d ${REMOTE_ROOT}/lib
    install -d ${REMOTE_ROOT}/tests/remote
    install -m 0644 ${S}/lib/results.sh ${REMOTE_ROOT}/lib/results.sh
    install -m 0644 ${S}/tests/bash/remote/pynq_remote_service.sh ${REMOTE_ROOT}/tests/remote/pynq_remote_service.sh
    install -m 0644 ${S}/tests/bash/remote/grpc_listen.sh ${REMOTE_ROOT}/tests/remote/grpc_listen.sh
    install -m 0644 ${S}/tests/bash/remote/xrt_zocl.sh ${REMOTE_ROOT}/tests/remote/xrt_zocl.sh
    install -m 0644 ${S}/tests/bash/remote/fpga_manager.sh ${REMOTE_ROOT}/tests/remote/fpga_manager.sh
    install -m 0644 ${S}/tests/bash/mac.sh ${REMOTE_ROOT}/tests/remote/mac.sh
    install -m 0644 ${S}/tests/bash/remote/board_identity.sh ${REMOTE_ROOT}/tests/remote/board_identity.sh
}

RDEPENDS:${PN} += "bash"

FILES:${PN} += " \
    ${bindir}/pynq-remote-selftest \
    /usr/local/share/pynq-remote-selftest/lib/results.sh \
    /usr/local/share/pynq-remote-selftest/tests/remote/pynq_remote_service.sh \
    /usr/local/share/pynq-remote-selftest/tests/remote/grpc_listen.sh \
    /usr/local/share/pynq-remote-selftest/tests/remote/xrt_zocl.sh \
    /usr/local/share/pynq-remote-selftest/tests/remote/fpga_manager.sh \
    /usr/local/share/pynq-remote-selftest/tests/remote/mac.sh \
    /usr/local/share/pynq-remote-selftest/tests/remote/board_identity.sh \
"
