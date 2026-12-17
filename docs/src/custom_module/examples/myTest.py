#!/usr/bin/env python3
#-----------------------------------------------------------------------------
# Company    : SLAC National Accelerator Laboratory
#-----------------------------------------------------------------------------
#  Description:
#       Minimal local test of the custom MyModule stream classes through their
#       MyWrapper PyRogue Devices.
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

import pyrogue
import MyWrapper


class TestRoot(pyrogue.Root):

    def __init__(self):
        super().__init__(name="MyRoot")

        # Add master and slave devices
        self.add(MyWrapper.MyCustomMaster(name="testMaster"))
        self.add(MyWrapper.MyCustomSlave(name="testSlave"))

        # Connect master to slave
        self.testMaster >> self.testSlave


if __name__ == '__main__':

    # Entering the context manager starts the tree, leaving it stops the tree
    with TestRoot() as r:

        # Set frame size to 200
        r.testMaster.FrameSize.set(200)

        # Generate 2 Frames
        r.testMaster.MyFrameGen()
        r.testMaster.MyFrameGen()

        # Display status
        print("Sent {} bytes in {} frames".format(r.testMaster.ByteCount.get(), r.testMaster.FrameCount.get()))
        print("Got  {} bytes in {} frames".format(r.testSlave.ByteCount.get(), r.testSlave.FrameCount.get()))
