/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description:
 * Exercise established RSSI admission and recovery through real Controller
 * workers and an in-memory peer. Observe status, duplicate responses, retry
 * timing and disconnects at the public transport interface.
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
#include <vector>

#include "rogue/Helpers.h"
#include "protocols/rssi/recovery_peer.h"

using rssi_test::Fixture;
using rssi_test::FixtureBase;

namespace {
using rogue::timerMicroseconds;

// Exercise the production conversion at compile time without host scheduling
// assumptions: subdivision retains fractional wire units and clamps one tick.
static_assert(timerMicroseconds(1, 3) == 333, "N/3 must retain fractional milliseconds");
static_assert(timerMicroseconds(1, 2) == 500, "R/2 must retain fractional milliseconds");
static_assert(timerMicroseconds(1, 2000) == 1, "Positive sub-tick timers must remain enabled");
static_assert(timerMicroseconds(0xFFFFFFFFu, 1) == 4294967295000ULL, "Conversion must multiply at full width");
}  // namespace

TEST_CASE("RSSI rejected DATA cannot commit reverse ACK or BUSY") {
    Fixture fx;
    fx.send(4);
    auto head = rpr::Header::create(fx.pool->acceptReq(24, false));
    rogue_test::writeFrame(head->getFrame(), std::vector<uint8_t>(24, 0xA5));
    head->ack = true;
    head->acknowledge = fx.synSeq + 4;
    head->sequence = 90;
    head->busy = false;
    auto dropped = fx.client->getDropCount();
    fx.inject(head);
    CHECK_EQ(fx.client->getDropCount(), dropped + 1);
    CHECK(fx.client->getRemBusy());
    fx.ack(fx.synSeq, false);
    REQUIRE(rogue_test::waitUntil([&] { return fx.client->getRetranCount() >= 4; }, 500));
    CHECK_EQ(fx.dataCount(), 8);
}

TEST_CASE("RSSI invalid reverse ACK cannot release BUSY") {
    Fixture fx;
    auto dropped = fx.client->getDropCount();
    fx.ack(fx.synSeq + 10, false);
    CHECK(fx.client->getRemBusy());
    CHECK_EQ(fx.client->getDropCount(), dropped + 1);
}

TEST_CASE("RSSI delivered NULL duplicate requests a replacement ACK") {
    Fixture fx;
    auto head = fx.makeHeader();
    head->ack = true;
    head->nul = true;
    head->sequence = 51;
    head->acknowledge = fx.synSeq;
    head->busy = true;
    fx.inject(head);
    REQUIRE(rogue_test::waitUntil([&] {
        for (const auto& rec : fx.traffic()) if (rec.ackn == 51) return true;
        return false;
    }, 100));
    auto count = fx.peer->records().size();
    fx.inject(head);
    REQUIRE(rogue_test::waitUntil([&] { return fx.peer->records().size() > count; }, 100));
    CHECK_EQ(fx.peer->records().back().ackn, 51);
}

TEST_CASE("RSSI real BUSY release grants one fresh retry interval") {
    Fixture fx(4, 3000, 120, 2);
    fx.send(1);
    std::this_thread::sleep_for(std::chrono::milliseconds(160));
    CHECK_EQ(fx.client->getRetranCount(), 0);
    fx.ack(fx.synSeq, false);
    std::this_thread::sleep_for(std::chrono::milliseconds(35));
    CHECK_EQ(fx.client->getRetranCount(), 0);
    REQUIRE(rogue_test::waitUntil([&] {
        fx.ack(fx.synSeq, false);
        return fx.client->getRetranCount() >= 1;
    }, 200));
}

TEST_CASE("RSSI retry limit counts additional transmissions") {
    for (uint8_t limit : {uint8_t(0), uint8_t(1), uint8_t(2)}) {
        Fixture fx(4, 3000, 60, limit);
        fx.send(1);
        fx.ack(fx.synSeq, false);
        REQUIRE(rogue_test::waitUntil([&] { return fx.client->getDownCount() != 0; }, 500));
        CHECK_EQ(fx.client->getRetranCount(), limit);
        CHECK_EQ(fx.dataCount(), unsigned(limit + 1));
    }
}

TEST_CASE("RSSI receive silence expires despite local full-window status") {
    Fixture fx(4, 150, 100, 2);
    fx.send(4);
    REQUIRE(rogue_test::waitUntil([&] { return fx.client->getDownCount() != 0; }, 500));
    CHECK_GE(fx.controlCount(), 2);
}

TEST_CASE("RSSI duplicate request survives an older header held in transport") {
    Fixture fx;
    fx.receive(51, true);
    REQUIRE(rogue_test::waitUntil([&] {
        for (const auto& rec : fx.traffic()) if (rec.ackn == 51) return true;
        return false;
    }, 100));
    auto data = fx.dataFrame();
    fx.peer->gateNextSend();
    std::thread sender([&] { fx.client->application()->acceptFrame(data); });
    bool held = fx.peer->waitForGate();
    auto count = fx.peer->records().size();
    fx.receive(51, true);
    fx.peer->releaseGate();
    sender.join();
    REQUIRE(held);
    REQUIRE(rogue_test::waitUntil([&] { return fx.peer->records().size() >= count + 2; }, 100));
    CHECK(fx.peer->records().back().pureAck());
    CHECK_EQ(fx.peer->records().back().ackn, 51);
}

template<class Endpoint>
void checkPressureRecovery() {
    FixtureBase<Endpoint> fx(4, 600, 120, 2);
    {
        std::lock_guard<std::mutex> lock(fx.sink->mutex);
        fx.sink->held = true;
    }
    fx.receive(51);
    REQUIRE(rogue_test::waitUntil([&] { return fx.sink->received.load() == 1; }, 100));
    fx.receive(52);
    fx.receive(53);
    fx.receive(54);
    REQUIRE(rogue_test::waitUntil([&] {
        for (const auto& rec : fx.traffic()) if (rec.busy) return true;
        return false;
    }, 100));
    // A retained duplicate cannot acknowledge application-undelivered DATA.
    fx.receive(54);
    auto heldCount = fx.peer->records().size();
    REQUIRE(rogue_test::waitUntil([&] { return fx.peer->records().size() > heldCount; }, 150));
    CHECK(fx.peer->records().back().busy);
    CHECK_NE(fx.peer->records().back().ackn, 54);
    auto releaseStart = fx.peer->records().size();
    fx.sink->release();
    // Model loss of the first clear. Incoming unchanged ACK keepalives must
    // neither solicit replies nor postpone the independent periodic clear.
    REQUIRE(rogue_test::waitUntil([&] {
        fx.ack(fx.synSeq);
        unsigned clear = 0;
        auto records = fx.peer->records();
        for (size_t i = releaseStart; i < records.size(); ++i)
            if (!records[i].busy && records[i].ackn == 54) ++clear;
        return clear >= 2;
    }, 400));
    CHECK_EQ(fx.sink->received.load(), 4);
    CHECK(fx.client->getOpen());
}

TEST_CASE("RSSI client repeats lost BUSY release without ACK feedback") {
    checkPressureRecovery<rpr::Client>();
}

TEST_CASE("RSSI server repeats lost BUSY release without ACK feedback") {
    checkPressureRecovery<rpr::Server>();
}

TEST_CASE("RSSI server receive silence expires despite local status") {
    FixtureBase<rpr::Server> fx(4, 150, 100, 2);
    fx.send(4);
    REQUIRE(rogue_test::waitUntil([&] { return fx.client->getDownCount() != 0; }, 500));
    CHECK_GE(fx.controlCount(), 2);
}

TEST_CASE("RSSI pure ACK traffic does not solicit responses") {
    Fixture fx;
    for (unsigned i = 0; i < 20; ++i) fx.ack(fx.synSeq);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    CHECK_EQ(fx.controlCount(), 0);
}

TEST_CASE("RSSI final allowed retry receives a full response interval") {
    Fixture fx(4, 3000, 100, 1);
    fx.send(1);
    fx.ack(fx.synSeq, false);
    REQUIRE(rogue_test::waitUntil([&] { return fx.client->getRetranCount() == 1; }, 300));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(fx.client->getOpen());
    fx.ack(fx.synSeq + 1, false);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(fx.client->getOpen());
    CHECK_EQ(fx.client->getRetranCount(), 1);
    CHECK_EQ(fx.client->getDownCount(), 0);
}

TEST_CASE("RSSI partial ACK preserves surviving additional-retry budget") {
    Fixture fx(4, 3000, 100, 2);
    fx.send(2);
    fx.ack(fx.synSeq, false);
    REQUIRE(rogue_test::waitUntil([&] { return fx.client->getRetranCount() == 2; }, 300));
    fx.ack(fx.synSeq + 1, false);
    REQUIRE(rogue_test::waitUntil([&] {
        fx.ack(fx.synSeq + 1, false);
        return fx.client->getDownCount() != 0;
    }, 400));
    CHECK_EQ(fx.client->getRetranCount(), 3);
    CHECK_EQ(fx.dataCount(), 5);
}

TEST_CASE("RSSI NULL eligibility distinguishes role pressure and outstanding DATA") {
    Fixture fx(4, 300, 1000, 2);
    REQUIRE(rogue_test::waitUntil([&] { return fx.controlCount() >= 1; }, 150));
    CHECK(fx.peer->records().back().pureAck());  // Empty but remotely BUSY.
    fx.ack(fx.synSeq, false);
    REQUIRE(rogue_test::waitUntil([&] {
        for (const auto& rec : fx.traffic()) if (rec.nul) return true;
        return false;
    }, 150));
    auto next = static_cast<uint8_t>(fx.synSeq + 1);
    fx.ack(next, false);
    fx.send(1);
    auto count = fx.controlCount();
    REQUIRE(rogue_test::waitUntil([&] {
        fx.ack(next, false);
        return fx.controlCount() > count;
    }, 150));
    CHECK(fx.peer->records().back().pureAck());  // Spare credit but retained DATA.

    FixtureBase<rpr::Server> server(4, 300, 1000, 2);
    server.ack(server.synSeq, false);
    REQUIRE(rogue_test::waitUntil([&] { return server.controlCount() >= 1; }, 150));
    CHECK(server.peer->records().back().pureAck());  // Servers never originate NULL.
}

TEST_CASE("RSSI malformed segments cannot commit BUSY or ACK") {
    Fixture fx;
    fx.send(1);
    for (unsigned kind = 0; kind < 8; ++kind) {
        unsigned size = kind == 5 ? 1040 : (kind == 6 ? 24 : 8);
        auto frame = fx.pool->acceptReq(size, false);
        rogue_test::writeFrame(frame, std::vector<uint8_t>(size, 0xA5));
        auto head = rpr::Header::create(frame);
        head->sequence = 51;
        head->acknowledge = fx.synSeq + 1;
        head->ack = true;
        head->busy = false;
        head->nul = kind == 6 || kind == 7;
        head->rst = kind == 7;
        head->update();
        if (kind == 0) frame->setError(1);
        if (kind == 1) frame->setPayload(7);
        if (kind >= 2 && kind <= 4) {
            auto bytes = rogue_test::readFrame(frame, size);
            if (kind == 2) {
                bytes[6] ^= 1;
            } else {
                bytes[0] |= kind == 3 ? 0x20 : 0x02;
                uint32_t sum = 0;
                for (unsigned i = 0; i < 6; i += 2) sum += (bytes[i] << 8) | bytes[i + 1];
                sum = ~((sum & 0xFFFF) + (sum >> 16));
                bytes[6] = sum >> 8;
                bytes[7] = sum;
            }
            rogue_test::writeFrame(frame, bytes);
        }
        auto dropped = fx.client->getDropCount();
        fx.client->transport()->acceptFrame(frame);
        CHECK_EQ(fx.client->getDropCount(), dropped + 1);
        CHECK(fx.client->getRemBusy());
    }
    fx.ack(fx.synSeq, false);
    REQUIRE(rogue_test::waitUntil([&] { return fx.client->getRetranCount() == 1; }, 200));
}

TEST_CASE("RSSI rejected traffic cannot postpone receive silence") {
    Fixture fx(4, 150, 100, 2);
    REQUIRE(rogue_test::waitUntil([&] {
        fx.ack(fx.synSeq + 20, false);
        return fx.client->getDownCount() != 0;
    }, 500));
    CHECK_GT(fx.client->getDropCount(), 0);
}

TEST_CASE("RSSI latest DATA and NULL duplicates survive sequence wrap") {
    for (bool null : {false, true}) {
        Fixture fx(4, 3000, 100, 2, 254);
        for (uint8_t seq : {uint8_t(255), uint8_t(0)}) {
            fx.receive(seq, null);
            REQUIRE(rogue_test::waitUntil([&] {
                for (const auto& rec : fx.traffic()) if (rec.ackn == seq) return true;
                return false;
            }, 100));
            auto count = fx.peer->records().size();
            fx.receive(seq, null);
            REQUIRE(rogue_test::waitUntil([&] { return fx.peer->records().size() > count; }, 100));
            CHECK_EQ(fx.peer->records().back().ackn, seq);
        }
        CHECK_EQ(fx.sink->received.load(), null ? 0 : 2);
        if (!null) {
            std::lock_guard<std::mutex> lock(fx.sink->mutex);
            REQUIRE_EQ(fx.sink->payloads.size(), 2);
            CHECK(fx.sink->payloads[0] == std::vector<uint8_t>(16, 255));
            CHECK(fx.sink->payloads[1] == std::vector<uint8_t>(16, 0));
        }
    }
}

TEST_CASE("RSSI out-of-order admission drains exactly once with validated status") {
    Fixture fx;
    fx.receive(52);
    fx.receive(52);  // Duplicate retained out of order, not application-ACKable.
    CHECK_EQ(fx.sink->received.load(), 0);
    fx.receive(51);
    REQUIRE(rogue_test::waitUntil([&] { return fx.sink->received.load() == 2; }, 100));
    REQUIRE(rogue_test::waitUntil([&] {
        for (const auto& rec : fx.traffic()) if (rec.ackn == 52) return true;
        return false;
    }, 100));
    auto count = fx.peer->records().size();
    fx.receive(52);
    REQUIRE(rogue_test::waitUntil([&] { return fx.peer->records().size() > count; }, 100));
    CHECK_EQ(fx.sink->received.load(), 2);
    std::lock_guard<std::mutex> lock(fx.sink->mutex);
    REQUIRE_EQ(fx.sink->payloads.size(), 2);
    CHECK(fx.sink->payloads[0] == std::vector<uint8_t>(16, 51));
    CHECK(fx.sink->payloads[1] == std::vector<uint8_t>(16, 52));
}

TEST_CASE("RSSI handshake sequence is not a DATA or NULL duplicate") {
    Fixture fx;
    for (bool null : {false, true}) {
        auto dropped = fx.client->getDropCount();
        fx.receive(50, null, false);
        CHECK_EQ(fx.client->getDropCount(), dropped + 1);
        CHECK(fx.client->getRemBusy());
        CHECK_EQ(fx.sink->received.load(), 0);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK_EQ(fx.controlCount(), 0);
}
