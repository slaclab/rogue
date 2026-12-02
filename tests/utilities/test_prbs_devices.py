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

import pyrogue as pr
import rogue
import rogue.interfaces.stream
import rogue.utilities
import pytest
import time

from pyrogue.utilities.prbs import PrbsRx, PrbsTx, PrbsPair

from conftest import wait_for


class PrbsDeviceRoot(pr.Root):
    def __init__(self, **kwargs):
        super().__init__(name='root', pollEn=False, **kwargs)


def test_prbs_rx_device_tree():
    root = PrbsDeviceRoot()
    root.add(PrbsRx(name='Rx'))
    with root:
        dev = root.Rx
        expected = ['rxEnable', 'rxErrors', 'rxCount', 'rxBytes',
                    'rxRate', 'rxBw', 'checkPayload']
        for var_name in expected:
            assert dev.node(var_name) is not None, f"Missing variable: {var_name}"


def test_prbs_tx_device_tree():
    root = PrbsDeviceRoot()
    root.add(PrbsTx(name='Tx'))
    with root:
        dev = root.Tx
        expected = ['txSize', 'txPeriod', 'txEnable', 'txErrors',
                    'txCount', 'txBytes', 'genPayload', 'txRate', 'txBw']
        for var_name in expected:
            assert dev.node(var_name) is not None, f"Missing variable: {var_name}"


def test_prbs_pair_device_tree():
    root = PrbsDeviceRoot()
    root.add(PrbsPair(name='Pair'))
    with root:
        assert root.Pair.PrbsTx is not None
        assert root.Pair.PrbsRx is not None


def test_prbs_pair_loopback():
    fifo = rogue.interfaces.stream.Fifo(100, 0, False)
    root = PrbsDeviceRoot()
    root.add(PrbsTx(name='Tx', stream=fifo))
    root.add(PrbsRx(name='Rx', stream=fifo))

    with root:
        root.Tx.genFrame.call(5)
        assert wait_for(lambda: root.Rx.rxCount.get() >= 5, timeout=5.0)
        assert root.Rx.rxErrors.get() == 0


def test_prbs_pair_stream_loopback():
    # Connect through the pair itself so PrbsPair._getStreamMaster() and
    # _getStreamSlave() are exercised: TX -> fifo -> RX.
    fifo = rogue.interfaces.stream.Fifo(100, 0, False)
    root = PrbsDeviceRoot()
    root.add(PrbsPair(name='Pair'))
    root.Pair >> fifo >> root.Pair

    with root:
        root.Pair.PrbsTx.genFrame.call(5)
        assert wait_for(lambda: root.Pair.PrbsRx.rxCount.get() >= 5, timeout=5.0)
        assert root.Pair.PrbsRx.rxErrors.get() == 0


def test_prbs_pair_bidir_loopback():
    # pair == fifo wires TX -> fifo and fifo -> RX via streamConnectBiDir.
    fifo = rogue.interfaces.stream.Fifo(100, 0, False)
    root = PrbsDeviceRoot()
    root.add(PrbsPair(name='Pair'))
    root.Pair == fifo

    with root:
        root.Pair.PrbsTx.genFrame.call(5)
        assert wait_for(lambda: root.Pair.PrbsRx.rxCount.get() >= 5, timeout=5.0)
        assert root.Pair.PrbsRx.rxErrors.get() == 0


def test_prbs_tx_gen_frame_command():
    fifo = rogue.interfaces.stream.Fifo(100, 0, False)
    root = PrbsDeviceRoot()
    root.add(PrbsTx(name='Tx', stream=fifo))

    rx = rogue.utilities.Prbs()
    rx.checkPayload(True)
    fifo >> rx

    with root:
        root.Tx.genFrame.call(3)
        assert wait_for(lambda: rx.getRxCount() == 3, timeout=5.0)
        assert rx.getRxErrors() == 0


def test_prbs_tx_count_reset_rate():
    # Rate samples are published once per one-second window. countReset()
    # must clear the window baselines along with the counters, otherwise the
    # first sample after the reset wraps to roughly 4e9 frames/s.
    fifo = rogue.interfaces.stream.Fifo(100, 0, False)
    root = PrbsDeviceRoot()
    root.add(PrbsTx(name='Tx', stream=fifo))

    with root:
        root.Tx.genFrame.call(1)
        time.sleep(1.1)
        root.Tx.genFrame.call(1)
        assert root.Tx.txRate.get() > 0.0

        root.Tx.countReset()
        assert root.Tx.txCount.get() == 0
        assert root.Tx.txRate.get() == 0.0
        assert root.Tx.txBw.get() == 0.0

        time.sleep(1.1)
        root.Tx.genFrame.call(1)
        assert 0.0 < root.Tx.txRate.get() < 1000.0
        assert root.Tx.txBw.get() < 1000.0 * root.Tx.txSize.get()


def test_prbs_rx_width_set():
    root = PrbsDeviceRoot()
    root.add(PrbsRx(name='Rx', width=64))
    with root:
        pass


def test_prbs_tx_width_set():
    root = PrbsDeviceRoot()
    root.add(PrbsTx(name='Tx', width=64))
    with root:
        pass


if __name__ == "__main__":
    pytest.main([__file__, "-v"])
