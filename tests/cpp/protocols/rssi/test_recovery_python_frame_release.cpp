/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description:
 * Isolated regression for the last Python-owned frame reference after an
 * immediate acknowledgement of a retransmission. The in-memory peer avoids
 * socket timing and the test uses a real Boost.Python frame deleter.
 * ----------------------------------------------------------------------------
 * This file is part of the rogue software platform. It is subject to
 * the license terms in the LICENSE.txt file found in the top-level directory
 * of this distribution and at:
 *    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
 * No part of the rogue software platform, including this file, may be
 * copied, modified, propagated, or distributed except according to the terms
 * contained in the LICENSE.txt file.
 * ----------------------------------------------------------------------------
 **/
#include "rogue/Directives.h"
#include <memory>

#include <boost/python.hpp>
#include <boost/python/converter/shared_ptr_deleter.hpp>

#define NO_IMPORT_ARRAY
#include "rogue/numpy.h"
#include "rogue/GilRelease.h"
#include "support/test_python.h"
#include "protocols/rssi/recovery_peer.h"

using rssi_test::Fixture;
using rssi_test::FixtureBase;

TEST_CASE("RSSI releases the final Python frame reference after a retry ACK under the GIL") {
    try {
        REQUIRE_EQ(rogue_test_initialize_python_numpy(), 0);
        namespace bp = boost::python;
        bp::import("rogue.protocols.rssi");
        auto main = bp::import("__main__");
        auto globals = main.attr("__dict__");
        Fixture fx(4, 3000, 100, 2);
        auto source = std::make_shared<ris::Master>();
        source->addSlave(fx.client->application());
        globals["source"] = bp::object(source);
        bp::exec("frame = source._reqFrame(16, False)\nframe.write(bytearray(16), 0)", globals, globals);
        ris::FramePtr frame = bp::extract<ris::FramePtr>(globals["frame"]);
        REQUIRE(std::get_deleter<bp::converter::shared_ptr_deleter>(frame) != nullptr);
        fx.client->application()->acceptFrame(frame);
        frame.reset();
        bp::exec("del frame", globals, globals);

        std::atomic<bool> acked{false};
        fx.peer->setDataHook([&](uint8_t seq) {
            fx.ack(seq, false);
            acked = true;
        });
        fx.ack(fx.synSeq, false);
        {
            rogue::GilRelease noGil;
            REQUIRE(rogue_test::waitUntil([&] { return acked.load(); }, 500));
            // The callback runs before the worker drops its temporary HeaderPtr.
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }
        CHECK_EQ(fx.client->getRetranCount(), 1);
        CHECK(fx.client->getOpen());
        fx.peer->setDataHook(nullptr);
        bp::exec("del source", globals, globals);
    } catch (const boost::python::error_already_set&) {
        if (PyErr_Occurred()) {
            PyErr_Print();
            PyErr_Clear();
        }
        FAIL("Python exception while exercising RSSI retry frame release");
    }
}
