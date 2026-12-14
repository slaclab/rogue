/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description:
 * Regression test for utilities::Prbs::resetCount(). The rate computation in
 * genFrame()/acceptFrame() subtracts the previous window's counter baseline
 * from the running counter on unsigned operands. resetCount() zeroed the
 * running counters but left the baselines, so the first rate sample after a
 * reset wrapped to roughly 4e9 frames/s. The baselines and published rates
 * must be reset together with the counters.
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
#include <stdint.h>

#include <chrono>
#include <memory>
#include <thread>

#include "doctest/doctest.h"
#include "rogue/utilities/Prbs.h"
#include "support/test_helpers.h"

namespace ru = rogue::utilities;

namespace {

// updateTime() only publishes a new rate sample once more than one second
// has elapsed since the previous sample.
void waitRateWindow() {
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
}

}  // namespace

TEST_CASE("Prbs resetCount() does not wrap the next TX/RX rate sample") {
    std::shared_ptr<ru::Prbs> tx = ru::Prbs::create();
    std::shared_ptr<ru::Prbs> rx = ru::Prbs::create();
    tx->addSlave(rx);
    rx->checkPayload(true);

    const uint32_t size = 1024;

    // Establish a non-zero rate window so the baselines move away from zero.
    tx->genFrame(size);
    waitRateWindow();
    tx->genFrame(size);
    REQUIRE(rogue_test::waitUntil([&]() { return rx->getRxCount() == 2; }));
    REQUIRE(rx->getRxErrors() == 0);
    REQUIRE(tx->getTxRate() > 0.0);
    REQUIRE(rx->getRxRate() > 0.0);

    tx->resetCount();
    rx->resetCount();
    CHECK_EQ(tx->getTxCount(), 0u);
    CHECK_EQ(rx->getRxCount(), 0u);
    CHECK(tx->getTxRate() == 0.0);
    CHECK(tx->getTxBw() == 0.0);
    CHECK(rx->getRxRate() == 0.0);
    CHECK(rx->getRxBw() == 0.0);

    // One frame in the next window: the rate must reflect one frame, not an
    // unsigned wrap of (1 - previousBaseline).
    waitRateWindow();
    tx->genFrame(size);
    REQUIRE(rogue_test::waitUntil([&]() { return rx->getRxCount() == 1; }));

    CHECK(tx->getTxRate() > 0.0);
    CHECK(tx->getTxRate() < 1000.0);
    CHECK(tx->getTxBw() < 1000.0 * size);
    CHECK(rx->getRxRate() > 0.0);
    CHECK(rx->getRxRate() < 1000.0);
    CHECK(rx->getRxBw() < 1000.0 * size);

    // Idle for a full window before resetting. The first frame must count
    // immediately, but the idle time must not trigger a new rate sample.
    waitRateWindow();
    tx->resetCount();
    rx->resetCount();
    tx->genFrame(size);
    CHECK_EQ(tx->getTxCount(), 1u);
    CHECK_EQ(rx->getRxCount(), 1u);
    CHECK(tx->getTxRate() == 0.0);
    CHECK(tx->getTxBw() == 0.0);
    CHECK(rx->getRxRate() == 0.0);
    CHECK(rx->getRxBw() == 0.0);
}
