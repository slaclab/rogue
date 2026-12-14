#-----------------------------------------------------------------------------
# This file is part of the rogue software platform. It is subject to
# the license terms in the LICENSE.txt file found in the top-level directory
# of this distribution and at:
#    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
# No part of the rogue software platform, including this file, may be
# copied, modified, propagated, or distributed except according to the terms
# contained in the LICENSE.txt file.
#-----------------------------------------------------------------------------
#
# Regression coverage for rim::Block error messages that report the block
# address. Block::address() is 64 bits wide; the messages must format the full
# value so a block above 4 GiB is not reported with a truncated address.

import pytest

import pyrogue as pr
import rogue
import rogue.interfaces.memory as rim

HIGH_OFFSET = 0x1_0000_0000


class _ErrorSlave(rim.Slave):
    """Memory slave that fails every transaction with a fixed error string."""

    def __init__(self):
        rim.Slave.__init__(self, 4, 0x1000)

    def _doMinAccess(self):
        return 4

    def _doMaxAccess(self):
        return 0x1000

    def _doTransaction(self, transaction):
        with transaction.lock():
            transaction.error("bus error")


class _SingleRegDevice(pr.Device):
    def __init__(self, **kwargs):
        super().__init__(**kwargs)
        self.add(pr.RemoteVariable(name='Reg', offset=0x0, bitSize=32, bitOffset=0, mode='RW'))


class _OverlapDevice(pr.Device):
    def __init__(self, **kwargs):
        super().__init__(**kwargs)
        self.add(pr.RemoteVariable(name='RegA', offset=0x0, bitSize=32, bitOffset=0, mode='RW'))
        self.add(pr.RemoteVariable(name='RegB', offset=0x0, bitSize=8, bitOffset=0, mode='RW'))


class _HighAddressRoot(pr.Root):
    def __init__(self, device_cls):
        super().__init__(name='root', pollEn=False, initRead=False, initWrite=False, timeout=2.0)
        self._slave = _ErrorSlave()
        self.addInterface(self._slave)
        self.add(device_cls(name='Dev', offset=HIGH_OFFSET, memBase=self._slave))


def test_transaction_error_reports_full_64bit_address():
    with _HighAddressRoot(_SingleRegDevice) as root:
        with pytest.raises(rogue.GeneralError) as excinfo:
            root.Dev.Reg.get()

    message = str(excinfo.value)
    assert 'Transaction error' in message
    assert f'0x{HIGH_OFFSET:x}' in message
    assert 'bus error' in message


def test_variable_overlap_error_reports_full_64bit_address():
    # Block::addVariables runs during Root.start() before any worker threads
    # exist, so a failed start leaves nothing to stop.
    root = _HighAddressRoot(_OverlapDevice)
    with pytest.raises(rogue.GeneralError) as excinfo:
        root.start()

    message = str(excinfo.value)
    assert 'Variable bit overlap' in message
    assert f'0x{HIGH_OFFSET:x}' in message
