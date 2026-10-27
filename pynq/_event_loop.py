#   Copyright (c) 2026, Trimble Inc.
#   SPDX-License-Identifier: BSD-3-Clause

import asyncio


def get_event_loop():
    """Return the current event loop, creating one if there is none.

    Since Python 3.14, asyncio.get_event_loop() raises RuntimeError instead
    of creating a loop when called outside a running loop.
    """
    try:
        return asyncio.get_event_loop()
    except RuntimeError:
        loop = asyncio.new_event_loop()
        asyncio.set_event_loop(loop)
        return loop
