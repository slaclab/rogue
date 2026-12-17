#!/usr/bin/env python3
#-----------------------------------------------------------------------------
# Company    : SLAC National Accelerator Laboratory
#-----------------------------------------------------------------------------
#  Description:
#       Memory hub example: a Device that translates each upstream register
#       access into staged address/data register operations on a paged
#       downstream memory block.
#
#       Runs with no hardware. This file is included into
#       docs/src/memory_interface/hub.rst and is exercised by
#       tests/docs/test_docs_memory_hub_example.py.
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
import rogue.interfaces.memory as rim


class MyTranslationDevice(pr.Device):
    """Translate upstream accesses into a paged address/data register protocol.

    The downstream hardware block exposes three registers relative to this
    device's offset: an address register at 0x100, a write-data register at
    0x104, and a read-data register at 0x108.
    """

    def __init__(self, **kwargs):
        # Non-zero hubMin/hubMax make this device the root of its own address
        # space. Upstream transactions are fixed at 4 bytes for this example.
        super().__init__(hubMin=4, hubMax=4, **kwargs)

    def _doTransaction(self, tran):
        # Serialize access because the staged protocol below is not safe for
        # overlapping transactions.
        with self._memLock:
            with tran.lock():
                addr = tran.address().to_bytes(4, 'little', signed=False)

                self._clearError()

                # Program the address register. Downstream requests are
                # relative to the parent of this device, so build them from
                # the local offset rather than the full address.
                tid = self._reqTransaction(self._getOffset() + 0x100,
                                           addr, 4, 0, rim.Write)
                self._waitTransaction(tid)
                if self._getError() != "":
                    tran.error(self._getError())
                    return

                if tran.type() in (rim.Write, rim.Post):
                    data = bytearray(tran.size())
                    tran.getData(data, 0)

                    # Program the write-data register
                    tid = self._reqTransaction(self._getOffset() + 0x104,
                                               data, 4, 0, rim.Write)
                    self._waitTransaction(tid)
                    if self._getError() != "":
                        tran.error(self._getError())
                    else:
                        tran.done()
                else:
                    data = bytearray(tran.size())

                    # Read back from the read-data register
                    tid = self._reqTransaction(self._getOffset() + 0x108,
                                               data, 4, 0, rim.Read)
                    self._waitTransaction(tid)
                    if self._getError() != "":
                        tran.error(self._getError())
                    else:
                        tran.setData(data, 0)
                        tran.done()
