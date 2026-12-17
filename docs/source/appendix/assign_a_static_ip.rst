.. _assign-a-static-ip-address:

**************************
Assign a static IP address
**************************


Assign your computer a static IP address
========================================

Instructions may vary slightly depending on the version of operating system you
have. You can also search on google for instructions on how to change your
network settings.

You need to set the IP address of your laptop/pc to be in the same range as the
board. e.g. if the board is 192.168.2.99, the laptop/PC can be 192.168.2.x where
x is 0-255 (excluding 99, as this is already taken by the board).

You should record your original settings, in case you need to revert to them
when finished using PYNQ.

Windows
-------

* Go to Control Panel -> Network and Internet -> Network Connections
* Find your Ethernet network interface, usually `Local Area Connection`
* Double click on the network interface to open it, and click on *Properties*
* Select Internet Protocol Version 4 (TCP/IPv4) and click *Properties*
* Select *Use the following IP address*
* Set the IP address to 192.168.2.1 (or any other address in the same range as
  the board)
* Set the subnet mask to 255.255.255.0 and click **OK**

Mac OS
------

* Open *System Preferences* then open *Network*
* Click on the connection you want to set manually, usually `Ethernet`
* From the Configure IPv4 drop down choose Manually
* Set the IP address to 192.168.2.1 (or any other address in the same range as
  the board)
* Set the subnet mask to 255.255.255.0 and click **OK**

The other settings can be left blank.

Linux
-----

If your system uses NetworkManager, run ``nmcli connection show`` to find
the wired connection name. Replace ``Wired connection 1`` below with that name.

.. code-block:: console

   sudo nmcli connection modify "Wired connection 1" ipv4.method manual ipv4.addresses 192.168.2.1/24
   sudo nmcli connection up "Wired connection 1"

If your system uses Netplan with systemd-networkd, run ``ip link`` to find
the wired interface name. Create ``/etc/netplan/99-pynq.yaml`` and replace
``enp3s0`` with your interface name:

.. code-block:: yaml

   network:
     version: 2
     ethernets:
       enp3s0:
         dhcp4: false
         addresses: [192.168.2.1/24]

and apply it with ``sudo netplan apply``.
