#!/usr/bin/env python3
#-----------------------------------------------------------------------------
# Company    : SLAC National Accelerator Laboratory
#-----------------------------------------------------------------------------
#  Description:
#       Exposes the custom MyModule test tree through an EPICS V4 (PVA) server
#       so external clients can drive it.
#
#       Included into docs/src/custom_module/testing.rst and exercised by
#       tests/docs/test_docs_custom_module_examples.py.
#-----------------------------------------------------------------------------
# This file is part of the rogue software platform. It is subject to
# the license terms in the LICENSE.txt file found in the top-level directory
# of this distribution and at:
#    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
# No part of the rogue software platform, including this file, may be
# copied, modified, propagated, or distributed except according to the terms
# contained in the LICENSE.txt file.
#-----------------------------------------------------------------------------

import time

import pyrogue
import pyrogue.protocols.epicsV4
import MyWrapper


class TestRoot(pyrogue.Root):

    def __init__(self):
        super().__init__(name="MyRoot")

        # Add master and slave devices
        self.add(MyWrapper.MyCustomMaster(name="testMaster"))
        self.add(MyWrapper.MyCustomSlave(name="testSlave"))

        # Connect master to slave
        self.testMaster >> self.testSlave

        # Add Epics. The server is started by Root.start() along with the tree.
        self.epics = pyrogue.protocols.epicsV4.EpicsPvServer(base='myTest', root=self)
        self.addProtocol(self.epics)


if __name__ == '__main__':

    with TestRoot() as r:
        r.epics.dump()

        print("Running")
        try:
            while True:
                time.sleep(1)
        except KeyboardInterrupt:
            print("Exiting")
