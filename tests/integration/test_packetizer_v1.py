#!/usr/bin/env python3
#-----------------------------------------------------------------------------
# This file is part of the rogue software platform. It is subject to
# the license terms in the LICENSE.txt file found in the top-level directory
# of this distribution and at:
#    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
# No part of the rogue software platform, including this file, may be
# copied, modified, propagated, or distributed except according to the terms
# contained in the LICENSE.txt file.
#-----------------------------------------------------------------------------

import subprocess
import sys
import textwrap

import rogue
import rogue.protocols.packetizer
import rogue.utilities
import pytest

from conftest import wait_for

pytestmark = pytest.mark.integration

DRAIN_TIMEOUT = 5.0


def _make_packetizer_pair():
    """Create two V1 Packetizer cores wired transport-to-transport."""
    core_a = rogue.protocols.packetizer.Core(True)
    core_b = rogue.protocols.packetizer.Core(True)

    core_a.transport() == core_b.transport()

    return core_a, core_b


def test_packetizer_v1_single_dest_frame_delivery():
    core_a, core_b = _make_packetizer_pair()

    tx = rogue.utilities.Prbs()
    rx = rogue.utilities.Prbs()
    rx.checkPayload(True)

    core_a.application(0) << tx
    rx << core_b.application(0)

    for _ in range(20):
        tx.genFrame(256)

    assert wait_for(lambda: rx.getRxCount() == 20, timeout=DRAIN_TIMEOUT)
    assert rx.getRxErrors() == 0


def test_packetizer_v1_multi_dest_routing():
    core_a, core_b = _make_packetizer_pair()

    tx0 = rogue.utilities.Prbs()
    rx0 = rogue.utilities.Prbs()
    tx1 = rogue.utilities.Prbs()
    rx1 = rogue.utilities.Prbs()

    rx0.checkPayload(True)
    rx1.checkPayload(True)

    core_a.application(0) << tx0
    rx0 << core_b.application(0)

    core_a.application(1) << tx1
    rx1 << core_b.application(1)

    for _ in range(10):
        tx0.genFrame(128)
    for _ in range(15):
        tx1.genFrame(128)

    assert wait_for(lambda: rx0.getRxCount() == 10, timeout=DRAIN_TIMEOUT)
    assert wait_for(lambda: rx1.getRxCount() == 15, timeout=DRAIN_TIMEOUT)

    assert rx0.getRxErrors() == 0
    assert rx1.getRxErrors() == 0


def test_packetizer_v1_large_frame_fragmentation():
    core_a, core_b = _make_packetizer_pair()

    tx = rogue.utilities.Prbs()
    rx = rogue.utilities.Prbs()
    rx.checkPayload(True)

    core_a.application(0) << tx
    rx << core_b.application(0)

    tx.genFrame(8192)

    assert wait_for(lambda: rx.getRxCount() == 1, timeout=DRAIN_TIMEOUT)
    assert rx.getRxErrors() == 0


def test_packetizer_v1_drop_count_initially_zero():
    core = rogue.protocols.packetizer.Core(True)
    assert core.getDropCount() == 0


# Runs in a subprocess because the unpatched failure is a segfault in
# ControllerV1::transportRx(), which would take down the xdist worker rather
# than failing this test.
EMPTY_FRAME_CHILD = textwrap.dedent(
    """
    import sys
    import time

    import rogue.interfaces.stream as ris
    import rogue.protocols.packetizer

    def wait_for(predicate, timeout=5.0):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if predicate():
                return True
            time.sleep(0.01)
        return predicate()

    core = rogue.protocols.packetizer.Core(False)

    tran_src = ris.Master()
    app_sink = ris.Slave()
    tran_src >> core.transport()
    core.application(0) >> app_sink

    app_src = ris.Master()
    tran_sink = ris.Slave()
    app_src >> core.application(0)
    core.transport() >> tran_sink

    # Zero-buffer frames into both sides; neither may crash or emit anything.
    tran_src._sendFrame(tran_src._reqFrame(0, False))
    app_src._sendFrame(app_src._reqFrame(0, False))
    time.sleep(0.05)
    if app_sink.getFrameCount() != 0 or tran_sink.getFrameCount() != 0:
        print("EMPTY_FRAME_FORWARDED")
        sys.exit(3)

    # Single-segment V1 packet to dest 0: 64-bit header, 8 payload bytes, EOF tail.
    pkt = bytearray(17)
    pkt[8:16] = bytes(range(0xA0, 0xA8))
    pkt[16] = 0x80
    frame = tran_src._reqFrame(len(pkt), False)
    frame.write(pkt, 0)
    tran_src._sendFrame(frame)

    frame = app_src._reqFrame(8, False)
    frame.write(bytearray(range(0x10, 0x18)), 0)
    app_src._sendFrame(frame)

    if not wait_for(lambda: app_sink.getFrameCount() == 1 and tran_sink.getFrameCount() == 1):
        print("VALID_FRAME_NOT_DELIVERED app=%d tran=%d" % (app_sink.getFrameCount(), tran_sink.getFrameCount()))
        sys.exit(4)

    print("OK")
    """
)


def test_packetizer_v1_empty_frame_is_dropped_and_core_keeps_running():
    result = subprocess.run(
        [sys.executable, "-c", EMPTY_FRAME_CHILD],
        capture_output=True,
        text=True,
        timeout=120,
    )

    # An unpatched build dies with SIGSEGV (exit 139 / -11) on the empty frame,
    # so a clean exit is the assertion. Report the child's own diagnostics on failure.
    assert result.returncode == 0, (
        f"child exited {result.returncode}\n"
        f"stdout:\n{result.stdout}\nstderr:\n{result.stderr}"
    )
    assert "OK" in result.stdout


if __name__ == "__main__":
    pytest.main([__file__, "-v"])
