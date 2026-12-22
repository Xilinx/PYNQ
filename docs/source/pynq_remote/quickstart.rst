.. _quickstart:

Quick Start
===========

This page shows how to get started with PYNQ.remote. We use the ZCU104 and the
`PYNQ-HelloWorld <https://github.com/Xilinx/PYNQ-HelloWorld>`_ overlay as an
example, but the steps are similar for other supported AMD adaptive SoCs and
overlays. The steps are provided for Windows, Linux, and macOS operating systems.
Use the commands that match your machine to set up and use PYNQ.remote.

Prerequisites
-------------

* Host machine running Linux, Windows, or macOS
* Python 3.11
* Supported AMD adaptive SoC with network access
* Network connection between host and target

Step 1: Create a Virtual Environment
------------------------------------

We suggest installing PYNQ into a
`Python virtual environment <https://docs.python.org/3/library/venv.html>`_.
This stops project-specific dependencies from clashing with your system. Run
the following commands to create and activate one:

**Linux/macOS:**

.. code-block:: bash

   mkdir remote-project
   cd remote-project
   python3 -m venv .venv
   source .venv/bin/activate

**Windows (PowerShell):**

.. code-block:: powershell

   mkdir remote-project
   cd remote-project
   python -m venv .venv
   .venv\Scripts\Activate.ps1

Step 2: Install PYNQ and Dependencies
-------------------------------------

Installing the ``pynq`` package on the host automatically installs remote client
dependencies and skips native board binaries.

PYNQ can be installed, **followed by** any other dependencies required
for your project.

**Linux/macOS and Windows (PowerShell):**

.. code-block:: bash

   pip install pynq
   pip install "setuptools<78" "pycparser<3" "numpy<2" scipy ipywidgets plotly anywidget matplotlib pillow ipython jupyterlab voila

To install the most recent version of PYNQ from GitHub instead, replace the
first command with:

.. code-block:: bash

   pip install "pynq @ git+https://github.com/Xilinx/PYNQ.git"

Step 3: Install PYNQ-HelloWorld
-------------------------------

Install the overlay and its notebooks:

**Linux/macOS and Windows (PowerShell):**

.. code-block:: bash

   pynq install pynq-helloworld --board ZCU104

The notebooks are installed in ``pynq-notebooks/ZCU104/pynq-helloworld``.

Step 4: Running JupyterLab
--------------------------

With a PYNQ.remote image (see :doc:`image_build`) flashed to the SD card (see
:doc:`../appendix/sdcard`) and the board powered on, you are ready to launch
JupyterLab.

Remote images configure both a static address of ``192.168.2.99`` and DHCP.
If your host is not on the ``192.168.2.0/24`` network, use the DHCP address from
your router's client list instead. See :doc:`troubleshooting` if you need to use
a USB serial console. The first time you connect over serial, log in as
``amd-edf`` and set a password when prompted.

Before running any overlays, the IP address assigned to your board must be stored in an
environment variable called ``PYNQ_REMOTE_DEVICES``. This can be configured directly in a
Linux/macOS or PowerShell terminal, or in Python using the ``os`` module **before**
running ``import pynq``. Running ``jupyter-lab`` starts the Jupyter session, allowing
you to interact with the board using PYNQ.remote.

**Linux/macOS:**

.. code-block:: bash

   export PYNQ_REMOTE_DEVICES=192.168.2.99
   jupyter-lab

**Windows (PowerShell):**

.. code-block:: powershell

   $env:PYNQ_REMOTE_DEVICES = "192.168.2.99"
   jupyter-lab

Navigate to the ``pynq-notebooks/ZCU104/pynq-helloworld`` directory and explore the
``resizer_pl.ipynb`` notebook.

Installing Overlays for Several Boards
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Run ``pynq install`` for each board type. For example:

.. code-block:: bash

   pynq install <overlay-package> --board RFSoC4x2
   pynq install <overlay-package> --board ZCU208

Use a package that supports both boards. Each board gets its own notebooks
folder under ``pynq-notebooks/<BOARD>/``.

See :ref:`pynq-cli` for install options and :ref:`remote_device` for using
several remote boards in one Python session.
