#-----------------------------------------------------------------------------
# This file is part of the rogue software platform. It is subject to
# the license terms in the LICENSE.txt file found in the top-level directory
# of this distribution and at:
#    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
# No part of the rogue software platform, including this file, may be
# copied, modified, propagated, or distributed except according to the terms
# contained in the LICENSE.txt file.
#-----------------------------------------------------------------------------

"""Execute the docs/src/memory_interface hub example.

``hub.rst`` literalincludes ``examples/hub_translation.py`` rather than
inlining code, so this test is what keeps the published translation device
from drifting away from the pyrogue API. It runs without hardware against a
small fake of the paged downstream block the page describes.
"""

import importlib.util
import pathlib
import sys

import pyrogue as pr
import rogue
import pytest
import rogue.interfaces.memory as rim

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
EXAMPLE_DIR = REPO_ROOT / 'docs' / 'src' / 'memory_interface' / 'examples'

# Tree layout from the "Using A Python Device Hub" section of hub.rst.
FPGA_OFFSET = 0x1000
TRAN_OFFSET = 0x10
CHILD_OFFSET = 0x200


def load_example(name):
    """Import an example module by file name, without installing it."""
    path = EXAMPLE_DIR / f'{name}.py'
    assert path.is_file(), f'missing documented example: {path}'

    if str(EXAMPLE_DIR) not in sys.path:
        sys.path.insert(0, str(EXAMPLE_DIR))

    spec = importlib.util.spec_from_file_location(f'docs_memory_{name}', path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class PagedSlave(rim.Slave):
    """Fake of the hardware block behind the translation device.

    Decodes the address, write-data, and read-data registers at ``base`` plus
    0x100, 0x104, and 0x108, where ``base`` is the absolute address of the
    translation device, and backs them with a page dictionary. Any other
    access is reported as an error so a wrong downstream address fails loudly.
    """

    def __init__(self, base):
        rim.Slave.__init__(self, 4, 4)
        self._base = base
        self.page = None
        self.memory = {}
        self.failWith = None

    def _doTransaction(self, tran):
        with tran.lock():
            if self.failWith is not None:
                tran.error(self.failWith)
                return

            reg = tran.address() - self._base
            isWrite = tran.type() in (rim.Write, rim.Post)

            if tran.size() != 4 or reg not in (0x100, 0x104, 0x108) or isWrite != (reg != 0x108):
                tran.error(f'unexpected downstream access: address={tran.address():#x} '
                           f'size={tran.size()} type={tran.type()}')
                return

            if reg == 0x108:
                tran.setData(self.memory.get(self.page, 0).to_bytes(4, 'little'), 0)
            else:
                data = bytearray(4)
                tran.getData(data, 0)
                value = int.from_bytes(data, 'little')
                if reg == 0x100:
                    self.page = value
                else:
                    self.memory[self.page] = value

            tran.done()


class ChildDevice(pr.Device):
    """Register that lives in the translated address space."""

    def __init__(self, **kwargs):
        super().__init__(**kwargs)
        self.add(pr.RemoteVariable(name='Reg', offset=0x0, bitSize=32, bitOffset=0,
                                   base=pr.UInt, mode='RW'))


class ExampleRoot(pr.Root):
    def __init__(self, slave, translationDevice):
        super().__init__(name='MyRoot', pollEn=False, timeout=1.0)
        self.addInterface(slave)
        self.add(pr.Device(name='Fpga', offset=FPGA_OFFSET, memBase=slave))
        self.Fpga.add(translationDevice(name='TranBase', offset=TRAN_OFFSET))
        self.Fpga.TranBase.add(ChildDevice(name='DevA', offset=CHILD_OFFSET))


@pytest.fixture
def paged_slave():
    return PagedSlave(FPGA_OFFSET + TRAN_OFFSET)


def test_translation_device_round_trips_a_register(paged_slave):
    """hub.rst claims one upstream access becomes staged address/data operations."""
    module = load_example('hub_translation')

    with ExampleRoot(paged_slave, module.MyTranslationDevice) as root:
        root.Fpga.TranBase.DevA.Reg.set(0xCAFE1234)

        # The child register address is relative to the translation device.
        assert paged_slave.page == CHILD_OFFSET
        assert paged_slave.memory == {CHILD_OFFSET: 0xCAFE1234}

        assert root.Fpga.TranBase.DevA.Reg.get() == 0xCAFE1234


def test_translation_device_forwards_downstream_errors(paged_slave):
    """A failed staged operation must surface on the upstream transaction."""
    module = load_example('hub_translation')

    with ExampleRoot(paged_slave, module.MyTranslationDevice) as root:
        paged_slave.failWith = 'paged block offline'

        with pytest.raises(rogue.GeneralError, match='paged block offline'):
            root.Fpga.TranBase.DevA.Reg.set(1)
