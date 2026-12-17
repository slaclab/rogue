/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description:
 * Exercise negotiated RSSI transmit credit through a real Controller worker
 * and an in-memory peer. Gate timer frame allocation to reproduce the last-slot
 * DATA/NULL race; observe wire sequences and ACK-only keepalives through
 * credit release, retransmission, and sequence wraparound.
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

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "doctest/doctest.h"
#include "support/test_helpers.h"

#include "rogue/interfaces/stream/Frame.h"
#include "rogue/interfaces/stream/FrameLock.h"
#include "rogue/interfaces/stream/Slave.h"
#include "rogue/protocols/rssi/Application.h"
#include "rogue/protocols/rssi/Client.h"
#include "rogue/protocols/rssi/Header.h"
#include "rogue/protocols/rssi/Transport.h"

namespace ris = rogue::interfaces::stream;
namespace rpr = rogue::protocols::rssi;

namespace {

struct Record {
    bool syn;
    bool ack;
    bool nul;
    bool rst;
    uint8_t seq;
    uint32_t size;

    bool data() const { return !syn && !rst && !nul && size > rpr::Header::HeaderSize; }
    bool pureAck() const { return ack && !syn && !rst && !nul && size == rpr::Header::HeaderSize; }
};

class Peer : public ris::Slave {
  public:
    ris::FramePtr acceptReq(uint32_t size, bool zeroCopyEn) override {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (gate_ && size == rpr::Header::HeaderSize) {
                entered_ = true;
                changed_.notify_all();
                changed_.wait(lock, [&] { return !gate_; });
            }
        }
        return ris::Slave::acceptReq(size, zeroCopyEn);
    }

    void acceptFrame(ris::FramePtr frame) override {
        auto lock = frame->lock();
        auto head = rpr::Header::create(frame);
        if (!head->verify()) {
            badHeaders++;
            return;
        }
        Record rec{head->syn, head->ack, head->nul, head->rst, head->sequence, frame->getPayload()};
        lock->unlock();
        std::lock_guard<std::mutex> guard(mutex_);
        records_.push_back(rec);
    }

    std::vector<Record> records() {
        std::lock_guard<std::mutex> guard(mutex_);
        return records_;
    }

    void gateNextControl() {
        std::lock_guard<std::mutex> guard(mutex_);
        gate_ = true;
        entered_ = false;
    }

    bool waitForGate() {
        std::unique_lock<std::mutex> lock(mutex_);
        return changed_.wait_for(lock, std::chrono::seconds(2), [&] { return entered_; });
    }

    void releaseGate() {
        std::lock_guard<std::mutex> guard(mutex_);
        gate_ = false;
        changed_.notify_all();
    }

    std::atomic<unsigned> badHeaders{0};

  private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<Record> records_;
    bool gate_ = false;
    bool entered_ = false;
};

struct Fixture {
    std::shared_ptr<Peer> peer = std::make_shared<Peer>();
    std::shared_ptr<ris::Pool> pool = rogue_test::makePool();
    rpr::ClientPtr client = rpr::Client::create(1024);
    uint8_t synSeq = 0;
    size_t openIndex = 0;

    explicit Fixture(uint8_t capacity = 4, uint16_t nullTimeout = 60) {
        client->transport()->addSlave(peer);
        client->setLocTryPeriod(20);
        client->start();
        handshake(capacity, nullTimeout);
    }

    void handshake(uint8_t capacity, uint16_t nullTimeout) {
        REQUIRE(rogue_test::waitUntil([&] {
            auto records = peer->records();
            for (size_t i = 0; i < records.size(); ++i) {
                if (records[i].syn && !records[i].ack) {
                    synSeq = records[i].seq;
                    return true;
                }
            }
            return false;
        }, 2000));
        auto head = makeHeader(true);
        head->ack = true;
        head->acknowledge = synSeq;
        head->version = 1;
        head->chk = true;
        head->maxOutstandingSegments = capacity;
        head->maxSegmentSize = 1024;
        head->retransmissionTimeout = 1000;
        head->cumulativeAckTimeout = 5;
        head->nullTimeout = nullTimeout;
        head->maxRetransmissions = 15;
        head->maxCumulativeAck = 2;
        head->timeoutUnit = 3;
        head->connectionId = 0x11223344;
        inject(head);
        REQUIRE(rogue_test::waitUntil([&] { return client->getOpen(); }, 2000));
        ack(synSeq);  // BUSY holds retries while we explicitly release credit.
        openIndex = peer->records().size();
    }

    ~Fixture() {
        peer->releaseGate();
        client->stop();
    }

    rpr::HeaderPtr makeHeader(bool syn = false) {
        auto head = rpr::Header::create(pool->acceptReq(syn ? rpr::Header::SynSize : rpr::Header::HeaderSize, false));
        head->syn = syn;
        head->sequence = 50;
        head->acknowledge = 0;
        return head;
    }

    void inject(const rpr::HeaderPtr& head) {
        head->update();
        client->transport()->acceptFrame(head->getFrame());
    }

    void ack(uint8_t seq, bool busy = true) {
        auto head = makeHeader();
        head->ack = true;
        head->acknowledge = seq;
        head->busy = busy;
        inject(head);
    }

    ris::FramePtr dataFrame() {
        auto frame = client->application()->acceptReq(16, false);
        rogue_test::writeFrame(frame, std::vector<uint8_t>(16, 0xA5));
        return frame;
    }

    void send(unsigned count) {
        for (unsigned i = 0; i < count; ++i) client->application()->acceptFrame(dataFrame());
    }

    std::vector<Record> traffic() {
        auto all = peer->records();
        return std::vector<Record>(all.begin() + openIndex, all.end());
    }

    unsigned dataCount() {
        unsigned count = 0;
        for (const auto& rec : traffic()) if (rec.data()) ++count;
        return count;
    }

    unsigned controlCount() {
        unsigned count = 0;
        for (const auto& rec : traffic()) if (rec.pureAck() || rec.nul) ++count;
        return count;
    }

    void expectControls(unsigned count = 2) {
        REQUIRE(rogue_test::waitUntil([&] {
            // Keep the independent receive-silence watchdog alive without
            // advancing credit. RX ACKs must not postpone outgoing keepalives.
            ack(synSeq);
            return controlCount() >= count;
        }, 2000));
        CHECK(client->getOpen());
        CHECK_EQ(client->getDownCount(), 0);
        CHECK_EQ(client->getRetranCount(), 0);
        CHECK_EQ(peer->badHeaders.load(), 0);
    }
};

}  // namespace

TEST_CASE("RSSI full window uses repeated ACK-only keepalives without consuming sequences") {
    Fixture fx;
    fx.send(4);
    fx.expectControls();
    for (const auto& rec : fx.traffic()) {
        if (rec.data()) continue;
        CHECK(rec.pureAck());
        CHECK_EQ(rec.seq, static_cast<uint8_t>(fx.synSeq + 5));
    }
    CHECK_EQ(fx.dataCount(), 4);
}

TEST_CASE("RSSI nonempty window uses ACK status even with spare credit") {
    Fixture fx;
    fx.send(3);
    fx.expectControls(3);
    for (const auto& rec : fx.traffic()) {
        if (!rec.data()) {
            CHECK(rec.pureAck());
            CHECK_EQ(rec.seq, static_cast<uint8_t>(fx.synSeq + 4));
        }
    }
}

TEST_CASE("RSSI timer rechecks NULL eligibility after DATA claims an empty window") {
    Fixture fx;
    auto last = fx.dataFrame();
    fx.ack(fx.synSeq, false);
    fx.peer->gateNextControl();
    REQUIRE(fx.peer->waitForGate());
    // Master holds its connection mutex across allocation. A preallocated
    // DATA frame can reserve credit, then block in downstream sendFrame.
    std::thread sender([&] { fx.client->application()->acceptFrame(last); });
    bool encoded = rogue_test::waitUntil([&] {
        auto lock = last->lock();
        auto head = rpr::Header::create(last);
        return last->getPayload() == 24 && head->verify() && head->sequence == uint8_t(fx.synSeq + 1);
    }, 2000);
    fx.ack(fx.synSeq, false);
    fx.peer->releaseGate();
    sender.join();
    REQUIRE(encoded);
    REQUIRE(rogue_test::waitUntil([&] {
        // Keep the peer clear so BUSY cannot mask the DATA/NULL race.
        fx.ack(fx.synSeq, false);
        return fx.controlCount() >= 2;
    }, 2000));
    CHECK(fx.client->getOpen());
    CHECK_EQ(fx.client->getRetranCount(), 0);
    for (const auto& rec : fx.traffic()) {
        if (!rec.data()) {
            CHECK(rec.pureAck());
            CHECK_EQ(rec.seq, static_cast<uint8_t>(fx.synSeq + 2));
        }
    }
}

TEST_CASE("RSSI credit and NULL accounting survive sequence rollover") {
    Fixture fx(4, 3000);
    for (unsigned i = 1; i <= 256; ++i) {
        fx.send(1);
        fx.ack(fx.synSeq + i);
    }
    fx.send(4);
    // Two keepalive periods, with a scheduling allowance unrelated to line rate.
    REQUIRE(rogue_test::waitUntil([&] { return fx.controlCount() >= 2; }, 5000));
    uint8_t next = fx.synSeq + 1;
    for (const auto& rec : fx.traffic()) {
        if (rec.data()) {
            CHECK_EQ(rec.seq, next++);
        } else {
            CHECK(rec.pureAck());
            CHECK_EQ(rec.seq, static_cast<uint8_t>(fx.synSeq + 5));
        }
    }
    CHECK_EQ(fx.dataCount(), 260);
    CHECK_EQ(fx.client->getRetranCount(), 0);
}

TEST_CASE("RSSI retries reuse full-window credit and a cumulative ACK restores NULL credit") {
    Fixture fx;
    fx.send(4);
    fx.ack(fx.synSeq, false);
    REQUIRE(rogue_test::waitUntil([&] {
        fx.ack(fx.synSeq, false);
        return fx.client->getRetranCount() >= 4;
    }, 3000));
    for (const auto& rec : fx.traffic()) {
        if (rec.data()) {
            CHECK(static_cast<uint8_t>(rec.seq - fx.synSeq) >= 1);
            CHECK(static_cast<uint8_t>(rec.seq - fx.synSeq) <= 4);
        } else {
            CHECK(rec.pureAck());
            CHECK_EQ(rec.seq, static_cast<uint8_t>(fx.synSeq + 5));
        }
    }
    fx.ack(fx.synSeq + 4, false);
    REQUIRE(rogue_test::waitUntil([&] {
        for (const auto& rec : fx.traffic()) {
            if (rec.nul && rec.seq == static_cast<uint8_t>(fx.synSeq + 5)) return true;
        }
        return false;
    }, 2000));
    CHECK(fx.client->getOpen());
    CHECK_EQ(fx.client->getDownCount(), 0);
}
