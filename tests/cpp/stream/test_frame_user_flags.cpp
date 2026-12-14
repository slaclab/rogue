/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description:
 * Native C++ tests for the stream Frame first/last user accessors, pinning
 * that each setter replaces only its own byte of the 16-bit flags field so
 * metadata can be re-stamped on a frame whose flags are already populated.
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
#include "doctest/doctest.h"
#include "rogue/interfaces/stream/Frame.h"
#include "support/test_helpers.h"

TEST_CASE("Frame user field setters replace their byte instead of OR-ing into flags") {
    auto pool  = rogue_test::makePool(4, 0);
    auto frame = pool->acceptReq(4, false);

    frame->setFlags(0xFFFF);
    REQUIRE_EQ(frame->getFlags(), 0xFFFFU);

    frame->setFirstUser(0x02);
    CHECK_EQ(frame->getFirstUser(), 0x02U);
    CHECK_EQ(frame->getLastUser(), 0xFFU);
    CHECK_EQ(frame->getFlags(), 0xFF02U);

    frame->setLastUser(0x03);
    CHECK_EQ(frame->getFirstUser(), 0x02U);
    CHECK_EQ(frame->getLastUser(), 0x03U);
    CHECK_EQ(frame->getFlags(), 0x0302U);
}

TEST_CASE("Frame user field setters can clear a previously set byte") {
    auto pool  = rogue_test::makePool(4, 0);
    auto frame = pool->acceptReq(4, false);

    frame->setFirstUser(0xA5);
    frame->setLastUser(0x5A);
    REQUIRE_EQ(frame->getFlags(), 0x5AA5U);

    frame->setFirstUser(0x00);
    CHECK_EQ(frame->getFirstUser(), 0x00U);
    CHECK_EQ(frame->getFlags(), 0x5A00U);

    frame->setLastUser(0x00);
    CHECK_EQ(frame->getLastUser(), 0x00U);
    CHECK_EQ(frame->getFlags(), 0x0000U);
}

TEST_CASE("Frame user field setters on a fresh frame still compose into flags") {
    auto pool  = rogue_test::makePool(4, 0);
    auto frame = pool->acceptReq(4, false);

    REQUIRE_EQ(frame->getFlags(), 0x0000U);

    frame->setFirstUser(0x02);
    frame->setLastUser(0x80);
    CHECK_EQ(frame->getFirstUser(), 0x02U);
    CHECK_EQ(frame->getLastUser(), 0x80U);
    CHECK_EQ(frame->getFlags(), 0x8002U);
}
