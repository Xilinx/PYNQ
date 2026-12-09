#!/bin/sh
# PYNQ.remote USB network (NCM) for boards without Ethernet, e.g. AUP-ZU3.
# The host sees a USB network adapter; 10-usb0.network gives usb0 192.168.3.1
# and serves DHCP, the same address the classic image uses on USB.
set -e
UDC=$(ls /sys/class/udc 2>/dev/null | head -1)
[ -n "$UDC" ] || exit 0
G=/sys/kernel/config/usb_gadget/pynq
mkdir -p $G; cd $G
echo 0x1d6b > idVendor; echo 0x0104 > idProduct
mkdir -p strings/0x409
echo PYNQ.remote > strings/0x409/product; echo AMD > strings/0x409/manufacturer; echo 0001 > strings/0x409/serialnumber
mkdir -p configs/c.1/strings/0x409; echo NCM > configs/c.1/strings/0x409/configuration
mkdir -p functions/ncm.usb0
[ -e configs/c.1/ncm.usb0 ] || ln -s functions/ncm.usb0 configs/c.1/
echo "$UDC" > UDC
