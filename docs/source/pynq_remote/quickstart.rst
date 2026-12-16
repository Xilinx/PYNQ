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
* Supported AMD adaptive SoC with network access
* Network connection between host and target

Step 1: Install uv
------------------

We suggest the ``uv`` tool to manage Python versions, projects, and packages in an
isolated environment. This stops project-specific dependencies from clashing
with your system. Dependencies for your project are recorded in a
``pyproject.toml`` file.

``uv`` is just one option, and other environment and package managers can be
used instead.

The ``uv`` tool can be installed using the following command:

**Linux/macOS:**

.. code-block:: bash

   curl -LsSf https://astral.sh/uv/install.sh | sh

**Windows (PowerShell):**

.. code-block:: powershell

   powershell -ExecutionPolicy ByPass -c "irm https://astral.sh/uv/install.ps1 | iex"


Step 2: Create a Project
------------------------

Running ``uv init --bare`` sets up a project containing a minimal
``pyproject.toml``. Additionally, passing ``--python "==3.11.*"`` specifies
that the project uses Python 3.11. Run the following command to create the
project:

**Linux/macOS and Windows (PowerShell):**

.. code-block:: bash

   uv init remote-project --bare --python "==3.11.*"
   cd remote-project

Step 3: Install PYNQ and Dependencies
-------------------------------------

Installing the ``pynq`` package on the host automatically installs remote client
dependencies and skips native board binaries.

PYNQ can be installed, **followed by** any other dependencies required
for your project. The first command below installs the most recent version of
PYNQ from GitHub. ``uv add`` installs packages into the project environment and
records each of them in the ``pyproject.toml``.

**Linux/macOS and Windows (PowerShell):**

.. code-block:: bash

   uv add "pynq @ git+https://github.com/Xilinx/PYNQ.git"
   uv add "setuptools<78" "pycparser<3" "numpy<2" scipy ipywidgets plotly anywidget matplotlib pillow ipython jupyterlab voila

Step 4: Install PYNQ-HelloWorld
-------------------------------

Install the overlay and its notebooks:

**Linux/macOS and Windows (PowerShell):**

.. code-block:: bash

   uv run pynq install pynq-helloworld --board ZCU104

The notebooks are installed in ``pynq-notebooks/ZCU104/pynq-helloworld``.

Step 5: Prepare and Boot the Target Device
------------------------------------------

* Create a PYNQ.remote image using the instructions in :doc:`image_build`.
* Flash the image to your SD card (see :doc:`../appendix/sdcard`).
* Insert the SD card and power on the device.

Remote images configure both a static address of ``192.168.2.99`` and DHCP.
If your host is on the ``192.168.2.0/24`` network, continue to Step 6 and use
that address in ``PYNQ_REMOTE_DEVICES``.

If the board is on a different network, use the DHCP address from your router's
client list. See :doc:`troubleshooting` if you need to use a USB serial console.
The first time you connect over serial, log in as ``amd-edf`` and set a password
when prompted.

Step 6: Running JupyterLab
--------------------------

Before running any overlays, the IP address assigned to your board must be stored in an
environment variable called ``PYNQ_REMOTE_DEVICES``. This can be configured directly in a
Linux/macOS or PowerShell terminal, or in Python using the ``os`` module **before**
running ``import pynq``. Running ``uv run jupyter-lab`` starts the Jupyter session, allowing
you to interact with the board using PYNQ.remote.

**Linux/macOS:**

.. code-block:: bash

   export PYNQ_REMOTE_DEVICES=192.168.2.99
   uv run jupyter-lab

**Windows (PowerShell):**

.. code-block:: powershell

   $env:PYNQ_REMOTE_DEVICES = "192.168.2.99"
   uv run jupyter-lab

Navigate to the ``pynq-notebooks/ZCU104/pynq-helloworld`` directory and explore the
``resizer_pl.ipynb`` notebook.

Installing Overlays for Several Boards
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Run ``pynq install`` for each board type. For example:

.. code-block:: bash

   uv run pynq install <overlay-package> --board RFSoC4x2
   uv run pynq install <overlay-package> --board ZCU208

Use a package that supports both boards. Each board gets its own notebooks
folder under ``pynq-notebooks/<BOARD>/``.

See :ref:`pynq-cli` for install options and :ref:`remote_device` for using
several remote boards in one Python session.
