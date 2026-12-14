/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description:
 * Regression: rpp::ControllerV1::transportRx() and applicationRx() must drop
 * an empty frame (zero buffers) without touching it. The V1 controller
 * previously logged a warning and then dereferenced *frame->beginBuffer() on
 * the empty buffer vector, crashing the process. Any upstream master can
 * produce such a frame via Pool::acceptReq(0). V2 already had the guarded
 * form; both versions are covered here so they stay in step.
 * ----------------------------------------------------------------------------
 * This file is part of the rogue software platform. It is subject to
 * the license terms in the LICENSE.txt file found in the top-level directory
 * of this distribution and at:
 *    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
 * No part of the rogue software platform, including this file, may be
 * copied, modified, propagated, or distributed except according to the terms
 * contained in the LICENSE.txt file.
 * ----------------------------------------------------------------------------
 */

#include <chrono>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

#include "doctest/doctest.h"
#include "support/test_helpers.h"

#include "rogue/interfaces/stream/Master.h"
#include "rogue/interfaces/stream/Slave.h"
#include "rogue/protocols/packetizer/Application.h"
#include "rogue/protocols/packetizer/Core.h"
#include "rogue/protocols/packetizer/CoreV2.h"
#include "rogue/protocols/packetizer/Transport.h"

namespace ris = rogue::interfaces::stream;
namespace rpp = rogue::protocols::packetizer;

namespace {

// Single-segment V1 frame to dest 0: 64-bit header, 8 payload bytes, EOF tail.
std::vector<uint8_t> makeV1Frame() {
    std::vector<uint8_t> f(17, 0);
    for (uint8_t i = 0; i < 8; i++) f[8 + i] = static_cast<uint8_t>(0xA0 + i);
    f[16] = 0x80;  // EOF
    return f;
}

// Single-segment V2 frame to dest 0 (no CRC): header, one payload word, tail.
std::vector<uint8_t> makeV2Frame() {
    std::vector<uint8_t> f(24, 0);
    f[0] = 0x02;  // Version 2
    f[7] = 0x80;  // SOF
    for (uint8_t i = 0; i < 8; i++) f[8 + i] = static_cast<uint8_t>(0xA0 + i);
    f[17] = 0x01;  // EOF
    f[18] = 8;     // last
    return f;
}

std::vector<uint8_t> makeAppPayload() {
    std::vector<uint8_t> p(8);
    for (uint8_t i = 0; i < 8; i++) p[i] = static_cast<uint8_t>(0x10 + i);
    return p;
}

struct V1 {
    static std::shared_ptr<rpp::Core> create() {
        return rpp::Core::create(false);
    }
    static std::vector<uint8_t> frame() {
        return makeV1Frame();
    }
};

struct V2 {
    static std::shared_ptr<rpp::CoreV2> create() {
        return rpp::CoreV2::create(false, false, false);
    }
    static std::vector<uint8_t> frame() {
        return makeV2Frame();
    }
};

}  // namespace

TEST_CASE_TEMPLATE("packetizer transportRx drops an empty frame and keeps running", T, V1, V2) {
    auto core   = T::create();
    auto slave  = ris::Slave::create();
    auto master = ris::Master::create();
    auto pool   = rogue_test::makePool();

    core->application(0)->addSlave(slave);
    master->addSlave(core->transport());

    // Zero-buffer frame: previously dereferenced *frame->beginBuffer() in V1.
    CHECK_NOTHROW(master->sendFrame(master->reqFrame(0, false)));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK_EQ(slave->getFrameCount(), 0u);

    // The controller must still forward a valid packet afterwards.
    master->sendFrame(rogue_test::makeFrame(pool, T::frame()));
    CHECK(rogue_test::waitUntil([&]() { return slave->getFrameCount() == 1; }));
}

TEST_CASE_TEMPLATE("packetizer applicationRx drops an empty frame and keeps running", T, V1, V2) {
    auto core   = T::create();
    auto slave  = ris::Slave::create();
    auto master = ris::Master::create();

    core->transport()->addSlave(slave);
    master->addSlave(core->application(0));

    // Controller::reqFrame(0) hands back a frame with no buffers.
    CHECK_NOTHROW(master->sendFrame(master->reqFrame(0, false)));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK_EQ(slave->getFrameCount(), 0u);

    // Application frames must come from the controller so header/tail space is reserved.
    auto frame = master->reqFrame(8, false);
    rogue_test::writeFrame(frame, makeAppPayload());
    master->sendFrame(frame);
    CHECK(rogue_test::waitUntil([&]() { return slave->getFrameCount() == 1; }));
}
