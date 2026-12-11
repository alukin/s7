#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""Drop periodic bursts of UDP datagrams while preserving end-to-end QUIC."""
import asyncio
from pathlib import Path
import signal
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "s7l2" / "tools"))
from fault_proxy import Proxy


async def main():
    listen, target, period = int(sys.argv[1]), int(sys.argv[2]), float(sys.argv[3])
    output = open(sys.argv[4], "a") if len(sys.argv) > 4 else sys.stdout
    loop = asyncio.get_running_loop()
    proxy = Proxy(("127.0.0.1", target))
    await loop.create_datagram_endpoint(lambda: proxy, local_addr=("127.0.0.1", listen))
    calm = asyncio.Event()
    loop.add_signal_handler(signal.SIGUSR1, calm.set)
    print(f"{time.time():.3f} ready", file=output, flush=True)
    try:
        while not calm.is_set():
            try:
                await asyncio.wait_for(calm.wait(), period)
            except TimeoutError:
                proxy.refuse_until = time.monotonic() + min(0.25, period / 2)
                print(f"{time.time():.3f} drop {len(proxy.pairs)} paths", file=output, flush=True)
        proxy.refuse_until = 0
        await asyncio.Future()
    finally:
        proxy.close()
        if output is not sys.stdout:
            output.close()


if __name__ == "__main__":
    asyncio.run(main())
