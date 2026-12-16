.. _status:

Current Status
==============

This document outlines the current status of PYNQ.remote.

* **Supported PYNQ Version**: 4.1.0
* **Required Tool Version**: 2025.2
* **Validated Platforms**:
   * `ZCU104 <https://www.amd.com/en/products/adaptive-socs-and-fpgas/evaluation-boards/zcu104.html>`_
   * `VCK190 <https://www.amd.com/en/products/adaptive-socs-and-fpgas/evaluation-boards/vck190.html>`_
   * `AUP-ZU3 <https://www.realdigital.org/hardware/aup-zu3>`_  (coming soon!)
   * `ZCU111 <https://www.amd.com/en/products/adaptive-socs-and-fpgas/evaluation-boards/zcu111.html>`_
   * `ZCU208 <https://www.amd.com/en/products/adaptive-socs-and-fpgas/evaluation-boards/zcu208.html>`_
   * `ZCU216 <https://www.amd.com/en/products/adaptive-socs-and-fpgas/evaluation-boards/zcu216.html>`_
   * `RFSoC 4x2 <https://www.realdigital.org/hardware/rfsoc-4x2>`_
* **Image build**: EDF/Yocto remote rootfs (see :doc:`image_build`)
* **Supported Features**:
   * :doc:`../pynq_overlays/loading_an_overlay`
   * :doc:`../pynq_libraries/mmio`
   * :doc:`../pynq_libraries/dma`
   * :doc:`../pynq_libraries/allocate`
   * :doc:`../pynq_libraries/psgpio` (``RemoteGPIO``)
   * PL :doc:`../pynq_libraries/interrupt` and interrupt-driven DMA
   * RFSoC clock and data converter control (RFSoC remote images)
   * Multi-board support
