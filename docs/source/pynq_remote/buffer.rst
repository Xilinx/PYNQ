.. _remote-buffer-views:

Remote Buffers and Views
========================

When you pass a remote device to :ref:`pynq.allocate <pynq-libraries-allocate>`,
PYNQ allocates memory on the board for the programmable logic and returns a
NumPy array you can use on the host. Changes to that array need to be sent to
the board before the programmable logic can read them. Likewise, results
written by the programmable logic need to be read back before Python can use
them.

A slice or view lets you synchronize just the part of the buffer you are
working with. With a device configured as described in :ref:`remote_device`,
the following example updates four elements on the board while leaving the
rest of the allocation unchanged. The same synchronization methods work on
strided views.

.. code-block:: python

   from pynq import allocate

   with allocate(16, dtype="u4", target=dev) as buffer:
       view = buffer[4:8]
       view[:] = 1
       view.sync_to_device()
       # Run the programmable logic and wait for it to finish.
       view.sync_from_device()

Cache maintenance on the board operates on complete cache lines. While the
host synchronizes a view, keep the programmable logic from writing other
bytes in the same cache lines.

For a DMA transfer, pass a contiguous view of a buffer allocated on the same
board as the DMA controller. Its ``physical_address`` includes the offset of the
view within the board allocation. Copy a strided view into a contiguous
remote buffer before passing it to DMA. Use ``virtual_address`` when you need
the address of the array in the host process.

Views share the lifetime of the board allocation. Keep them inside the
allocation's ``with`` block, or keep a reference for as long as you need
the allocation. Calling ``freebuffer()`` on any view releases that allocation
for every view. NumPy copies and computed results hold their own host data and
can still be used as arrays after the board allocation is released.

API Reference
-------------

.. autoclass:: pynq.remote.buffer.RemoteBuffer
    :members:
    :show-inheritance:
