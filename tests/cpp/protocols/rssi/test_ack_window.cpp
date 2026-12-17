/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description:
 * Regression: rpr::Controller::transportRx() only accepts acknowledgements
 * that fall inside the outstanding transmit window (lastAckRx_, locSequence_).
 * A stale or out of window ack must leave txList_ intact so the unacknowledged
 * frames are still retransmitted, and a valid cumulative ack must still
 * release them. Also covers a peer that acknowledges from inside the
 * transport callback, before sendFrame() returns, which must not deadlock,
 * and a peer that blocks inside sendFrame(). While that send is held the
 * controller thread must keep running, producers queued behind it must stay
 * inside the negotiated window, and a peer BUSY or reset that arrives in the
 * meantime must stop retransmission.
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
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "doctest/doctest.h"
#include "support/test_helpers.h"

#include "rogue/interfaces/stream/Frame.h"
#include "rogue/interfaces/stream/FrameLock.h"
#include "rogue/interfaces/stream/Pool.h"
#include "rogue/interfaces/stream/Slave.h"
#include "rogue/protocols/rssi/Application.h"
#include "rogue/protocols/rssi/Client.h"
#include "rogue/protocols/rssi/Header.h"
#include "rogue/protocols/rssi/Transport.h"

namespace ris = rogue::interfaces::stream;
namespace rpr = rogue::protocols::rssi;

namespace {

// Decoded view of one frame the client transmitted.
struct TxRecord {
    bool syn;
    bool ack;
    bool nul;
    bool rst;
    uint8_t sequence;
    uint8_t acknowledge;
    uint32_t payload;

    bool isData() const {
        return !syn && !nul && !rst && payload > static_cast<uint32_t>(rpr::Header::HeaderSize);
    }
};

// Fake remote peer. Supplies transmit buffers to the client transport and
// records every header the client sends. Frames are left untouched since the
// client keeps them for retransmission.
class FakePeer : public ris::Slave {
  public:
    // Called with the sequence and transmit count of each data frame, on the
    // client's sending thread, before sendFrame() returns.
    using DataHook = std::function<void(uint8_t sequence, uint32_t count)>;

    void acceptFrame(ris::FramePtr frame) override {
        rpr::HeaderPtr head    = rpr::Header::create(frame);
        ris::FrameLockPtr lock = frame->lock();
        if (!head->verify()) return;
        TxRecord
            rec{head->syn, head->ack, head->nul, head->rst, head->sequence, head->acknowledge, frame->getPayload()};
        lock->unlock();

        DataHook hook;
        uint32_t count = 0;
        {
            std::lock_guard<std::mutex> guard(mutex_);
            records_.push_back(rec);
            if (rec.isData()) {
                hook = dataHook_;
                for (const TxRecord& r : records_) {
                    if (r.isData() && r.sequence == rec.sequence) count++;
                }
            }
        }
        if (hook) hook(rec.sequence, count);
    }

    void setDataHook(DataHook hook) {
        std::lock_guard<std::mutex> guard(mutex_);
        dataHook_ = std::move(hook);
    }

    // Number of data frames transmitted with the given sequence.
    uint32_t dataCount(uint8_t sequence) {
        std::lock_guard<std::mutex> guard(mutex_);
        uint32_t count = 0;
        for (const TxRecord& rec : records_) {
            if (rec.isData() && rec.sequence == sequence) count++;
        }
        return count;
    }

    bool findSyn(TxRecord& out) {
        std::lock_guard<std::mutex> guard(mutex_);
        for (const TxRecord& rec : records_) {
            if (rec.syn && !rec.ack) {
                out = rec;
                return true;
            }
        }
        return false;
    }

  private:
    std::mutex mutex_;
    std::vector<TxRecord> records_;
    DataHook dataHook_;
};

const uint8_t PeerSequence = 50;

// Outstanding segment limit the fake peer advertises in its SYN-ACK.
const uint8_t PeerWindow = 8;

// Protocol version and timeout unit (milliseconds) advertised by rpr::Controller.
const uint8_t RssiVersion     = 1;
const uint8_t RssiTimeoutUnit = 3;

void sleepMs(uint32_t ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

// Build a header frame as the fake peer and deliver it to the client transport.
void inject(const rpr::TransportPtr& transport, const rpr::HeaderPtr& head) {
    head->update();
    transport->acceptFrame(head->getFrame());
}

rpr::HeaderPtr makeHeader(const std::shared_ptr<ris::Pool>& pool, bool syn) {
    uint32_t size       = syn ? rpr::Header::SynSize : static_cast<uint32_t>(rpr::Header::HeaderSize);
    rpr::HeaderPtr head = rpr::Header::create(pool->acceptReq(size, false));
    head->syn           = syn;
    head->ack           = false;
    head->rst           = false;
    head->nul           = false;
    head->busy          = false;
    head->sequence      = PeerSequence;
    head->acknowledge   = 0;
    return head;
}

// Timeouts the fake peer negotiates in its SYN-ACK, in milliseconds. The
// client adopts these as its current values once the link is open.
struct PeerTimeouts {
    uint16_t retransmission = 20;
    uint16_t cumulativeAck  = 5;
    uint16_t nullTimeout    = 10000;  // Keep NULLs out of the sequence space unless requested.
};

void injectSynAck(const rpr::TransportPtr& transport,
                  const std::shared_ptr<ris::Pool>& pool,
                  uint8_t clientSynSeq,
                  const PeerTimeouts& timeouts = PeerTimeouts()) {
    rpr::HeaderPtr head          = makeHeader(pool, true);
    head->ack                    = true;
    head->acknowledge            = clientSynSeq;
    head->version                = RssiVersion;
    head->chk                    = true;
    head->maxOutstandingSegments = PeerWindow;
    head->maxSegmentSize         = 1024;
    head->retransmissionTimeout  = timeouts.retransmission;
    head->cumulativeAckTimeout   = timeouts.cumulativeAck;
    head->nullTimeout            = timeouts.nullTimeout;
    head->maxRetransmissions     = 15;
    head->maxCumulativeAck       = 2;
    head->timeoutUnit            = RssiTimeoutUnit;
    head->connectionId           = 0x11223344;
    inject(transport, head);
}

void injectAck(const rpr::TransportPtr& transport,
               const std::shared_ptr<ris::Pool>& pool,
               uint8_t acknowledge,
               bool busy = false) {
    rpr::HeaderPtr head = makeHeader(pool, false);
    head->ack           = true;
    head->busy          = busy;
    head->acknowledge   = acknowledge;
    inject(transport, head);
}

void injectRst(const rpr::TransportPtr& transport, const std::shared_ptr<ris::Pool>& pool) {
    rpr::HeaderPtr head = makeHeader(pool, false);
    head->rst           = true;
    inject(transport, head);
}

void sendData(const rpr::ApplicationPtr& app, uint8_t fill) {
    ris::FramePtr frame = app->acceptReq(16, false);
    rogue_test::writeFrame(frame, std::vector<uint8_t>(16, fill));
    app->acceptFrame(frame);
}

struct Fixture {
    std::shared_ptr<FakePeer> peer  = std::make_shared<FakePeer>();
    std::shared_ptr<ris::Pool> pool = rogue_test::makePool();
    rpr::ClientPtr client           = rpr::Client::create(1024);
    uint8_t synSeq                  = 0;

    explicit Fixture(const PeerTimeouts& timeouts = PeerTimeouts()) {
        client->transport()->addSlave(peer);
        client->setLocTryPeriod(20);
        client->setLocRetranTout(20);
        client->start();

        // Complete the SYN handshake as the peer.
        TxRecord syn{};
        REQUIRE(rogue_test::waitUntil([&] { return peer->findSyn(syn); }, 2000));
        synSeq = syn.sequence;
        injectSynAck(client->transport(), pool, synSeq, timeouts);
        REQUIRE(rogue_test::waitUntil([&] { return client->getOpen(); }, 2000));
    }

    ~Fixture() {
        peer->setDataHook(nullptr);
        client.reset();
    }

    // Acknowledge each data frame from inside the transport callback, once it
    // has been transmitted ackOnCount times.
    void ackFromCallback(uint32_t ackOnCount) {
        std::weak_ptr<rpr::Transport> weakTran = client->transport();
        std::shared_ptr<ris::Pool> hookPool    = pool;
        peer->setDataHook([weakTran, hookPool, ackOnCount](uint8_t sequence, uint32_t count) {
            rpr::TransportPtr tran = weakTran.lock();
            if (tran && count == ackOnCount) injectAck(tran, hookPool, sequence);
        });
    }

    // Send two data frames and wait until both are on the wire once.
    void sendTwo() {
        sendData(client->application(), 0xA5);
        sendData(client->application(), 0x5A);
        REQUIRE(
            rogue_test::waitUntil([&] { return peer->dataCount(synSeq + 1) >= 1 && peer->dataCount(synSeq + 2) >= 1; },
                                  2000));
    }

    // Both outstanding frames must be retransmitted at least once.
    void expectRetransmitted() {
        CHECK(
            rogue_test::waitUntil([&] { return peer->dataCount(synSeq + 1) >= 2 && peer->dataCount(synSeq + 2) >= 2; },
                                  2000));
        CHECK(client->getOpen());
        // Invalid reverse ACK now rejects the segment before BUSY/liveness.
        CHECK_EQ(client->getDropCount(), 1);
        CHECK_GE(client->getRetranCount(), 2);
    }

    // A valid cumulative ack releases both frames: retransmission stops.
    void expectReleasedByValidAck() {
        injectAck(client->transport(), pool, synSeq + 2);
        // Let any retransmission already in flight land, then require silence.
        sleepMs(100);
        uint32_t first  = peer->dataCount(synSeq + 1);
        uint32_t second = peer->dataCount(synSeq + 2);
        sleepMs(200);
        CHECK_EQ(peer->dataCount(synSeq + 1), first);
        CHECK_EQ(peer->dataCount(synSeq + 2), second);
        CHECK(client->getOpen());
    }
};

// Upper bound on a HeldSend, in case a failing test ends up waiting on the
// held send itself.
const uint32_t HoldLimitMs = 5000;

// Sends one data frame from its own thread and holds its first transmission
// inside the transport callback, where that thread owns the send ordering
// lock. The hold lasts until release().
class HeldSend {
  public:
    HeldSend(Fixture& fx, uint8_t sequence, uint8_t fill) {
        std::shared_ptr<std::atomic<bool>> released = released_;
        fx.peer->setDataHook([released, sequence](uint8_t seq, uint32_t count) {
            if (seq != sequence || count != 1) return;
            rogue_test::waitUntil([&] { return released->load(); }, HoldLimitMs);
        });
        rpr::ApplicationPtr app = fx.client->application();
        sender_                 = std::thread([app, fill] { sendData(app, fill); });
    }

    ~HeldSend() {
        release();
    }

    void release() {
        released_->store(true);
        if (sender_.joinable()) sender_.join();
    }

  private:
    std::shared_ptr<std::atomic<bool>> released_ = std::make_shared<std::atomic<bool>>(false);
    std::thread sender_;
};

// Run body on its own thread and require it to finish within timeoutMs. A
// stuck controller cannot be torn down, so exit instead of hanging until the
// ctest timeout.
void requireCompletes(const char* what, uint32_t timeoutMs, std::function<void()> body) {
    auto done = std::make_shared<std::atomic<bool>>(false);
    std::thread([body, done] {
        body();
        done->store(true);
    }).detach();
    if (!rogue_test::waitUntil([&] { return done->load(); }, timeoutMs)) {
        std::cerr << "FATAL: " << what << " did not complete within " << timeoutMs << " ms" << std::endl;
        std::fflush(nullptr);
        std::_Exit(EXIT_FAILURE);
    }
}

// A peer reset arrives while a send is held inside the transport. The
// controller thread must act on it before the hold ends, and must not put
// another data frame on the wire once it has arrived.
void expectResetDuringHeldSend(const PeerTimeouts& timeouts) {
    Fixture fx(timeouts);

    // Frame 1 stays outstanding for the whole test.
    sendData(fx.client->application(), 0xA5);
    REQUIRE(rogue_test::waitUntil([&] { return fx.peer->dataCount(fx.synSeq + 1) >= 1; }, 2000));

    // Frame 2 is held inside the transport callback, on the sending thread,
    // while it owns the send ordering lock.
    const uint8_t heldSeq = static_cast<uint8_t>(fx.synSeq + 2);
    HeldSend hold(fx, heldSeq, 0x5A);
    REQUIRE(rogue_test::waitUntil([&] { return fx.peer->dataCount(heldSeq) >= 1; }, 2000));

    // Stay in the hold for several default retransmission timeouts, so that
    // frame 1 is due unless the timeouts rule it out. Nothing can be sent
    // behind the held frame, so the count is stable.
    sleepMs(100);
    uint32_t first = fx.peer->dataCount(fx.synSeq + 1);

    // Nothing wakes the controller thread for the reset; its next pass must
    // pick it up. A thread waiting for the held send cannot do that.
    injectRst(fx.client->transport(), fx.pool);
    CHECK(rogue_test::waitUntil([&] { return !fx.client->getOpen(); }, 2000));

    hold.release();
    CHECK(rogue_test::waitUntil([&] { return fx.client->getDownCount() == 1; }, 2000));
    sleepMs(100);
    CHECK_EQ(fx.peer->dataCount(fx.synSeq + 1), first);
    CHECK_EQ(fx.peer->dataCount(heldSeq), 1);
}

}  // namespace

TEST_CASE("rpr::Controller ignores a stale ack behind the transmit window") {
    Fixture fx;
    fx.sendTwo();

    // lastAckRx_ is synSeq; an ack one behind it used to walk all 255 slots.
    injectAck(fx.client->transport(), fx.pool, fx.synSeq - 1);

    fx.expectRetransmitted();
    fx.expectReleasedByValidAck();
}

TEST_CASE("rpr::Controller ignores an ack for a sequence not yet sent") {
    Fixture fx;
    fx.sendTwo();

    // locSequence_ is synSeq + 3: the next sequence to be assigned, not outstanding.
    injectAck(fx.client->transport(), fx.pool, fx.synSeq + 3);

    fx.expectRetransmitted();
    fx.expectReleasedByValidAck();
}

TEST_CASE("rpr::Controller accepts a partial ack inside the transmit window") {
    Fixture fx;
    fx.sendTwo();

    injectAck(fx.client->transport(), fx.pool, fx.synSeq + 1);
    sleepMs(50);
    uint32_t first = fx.peer->dataCount(fx.synSeq + 1);

    // Only the second frame is still outstanding.
    CHECK(rogue_test::waitUntil([&] { return fx.peer->dataCount(fx.synSeq + 2) >= 2; }, 2000));
    CHECK_EQ(fx.peer->dataCount(fx.synSeq + 1), first);
    CHECK_EQ(fx.client->getDropCount(), 0);

    fx.expectReleasedByValidAck();
}

TEST_CASE("rpr::Controller accepts an ack delivered inside sendFrame()") {
    Fixture fx;
    fx.ackFromCallback(1);

    // More frames than maxOutstandingSegments: applicationRx() only gets past
    // the window if each ack is processed while its frame is still being sent.
    const uint32_t frames = 32;
    requireCompletes("applicationRx() with an ack delivered inside sendFrame()", 2000, [&] {
        for (uint32_t i = 0; i < frames; i++) sendData(fx.client->application(), static_cast<uint8_t>(i));
    });

    for (uint32_t i = 1; i <= frames; i++) CHECK_EQ(fx.peer->dataCount(static_cast<uint8_t>(fx.synSeq + i)), 1);
    CHECK(fx.client->getOpen());
    CHECK_EQ(fx.client->getRetranCount(), 0);
}

TEST_CASE("rpr::Controller accepts an ack delivered inside a retransmit sendFrame()") {
    Fixture fx;
    fx.ackFromCallback(2);

    // The first transmission is not acknowledged, so the ack arrives inside
    // the retransmit() send on the controller thread. Sending the second
    // frame takes txMtx_ in transportTx(), so it only gets out if that thread
    // is not stuck holding it.
    sendData(fx.client->application(), 0xA5);
    requireCompletes("retransmit() with an ack delivered inside sendFrame()", 2000, [&] {
        while (fx.peer->dataCount(fx.synSeq + 1) < 2) sleepMs(1);
        sendData(fx.client->application(), 0x5A);
        while (fx.peer->dataCount(fx.synSeq + 2) < 2) sleepMs(1);
    });

    fx.expectReleasedByValidAck();
    CHECK_EQ(fx.peer->dataCount(fx.synSeq + 1), 2);
    CHECK_EQ(fx.peer->dataCount(fx.synSeq + 2), 2);
    CHECK_GE(fx.client->getRetranCount(), 2);
}

TEST_CASE("rpr::Controller processes a peer reset while a send is held and nothing is due") {
    // Retransmission never falls due, so the controller thread's scan over the
    // outstanding slots has nothing to send. A 10 ms cumulative ack timeout
    // makes it run a pass every 5 ms, so it is inside that scan whenever the
    // sending thread is blocked in the transport.
    PeerTimeouts timeouts;
    timeouts.retransmission = 60000;
    timeouts.cumulativeAck  = 10;
    expectResetDuringHeldSend(timeouts);
}

TEST_CASE("rpr::Controller processes a peer reset while a send is held and a retransmission is due") {
    // Default 20 ms retransmission timeout: frame 1 falls due during the hold
    // and the controller thread has a frame it cannot send yet.
    expectResetDuringHeldSend(PeerTimeouts());
}

TEST_CASE("rpr::Controller processes a peer reset while a send is held and a keepalive is due") {
    PeerTimeouts timeouts;
    timeouts.nullTimeout = 150;  // NULL is due after 50 ms, halfway through the hold before reset.
    expectResetDuringHeldSend(timeouts);
}

TEST_CASE("rpr::Controller keeps producers queued behind a held send inside the negotiated window") {
    // Retransmission never falls due, so every sequence is on the wire once
    // and the frames outstanding are the sequences sent.
    PeerTimeouts timeouts;
    timeouts.retransmission = 60000;
    Fixture fx(timeouts);

    // All but two slots of the window are outstanding and the next frame is
    // held inside the transport: one slot is left.
    const uint8_t heldSeq = static_cast<uint8_t>(fx.synSeq + PeerWindow - 1);
    const uint8_t lastSeq = static_cast<uint8_t>(fx.synSeq + PeerWindow);
    const uint8_t overSeq = static_cast<uint8_t>(fx.synSeq + PeerWindow + 1);
    for (uint8_t i = 1; i < PeerWindow - 1; i++) sendData(fx.client->application(), i);
    HeldSend hold(fx, heldSeq, 0x5A);
    REQUIRE(rogue_test::waitUntil([&] { return fx.peer->dataCount(heldSeq) >= 1; }, 2000));

    // Two producers both find that slot free and queue behind the held send.
    // Only CHECK from here until they are joined: the second one waits for
    // the ack below.
    std::vector<std::thread> producers;
    for (uint8_t fill : {0xA5, 0xC3}) {
        producers.emplace_back([&fx, fill] { sendData(fx.client->application(), fill); });
    }
    sleepMs(100);
    hold.release();

    // Only one of them fits.
    CHECK(rogue_test::waitUntil([&] { return fx.peer->dataCount(lastSeq) >= 1; }, 2000));
    sleepMs(100);
    CHECK_EQ(fx.peer->dataCount(overSeq), 0);

    // The other goes out once an ack frees a slot.
    injectAck(fx.client->transport(), fx.pool, fx.synSeq + 1);
    CHECK(rogue_test::waitUntil([&] { return fx.peer->dataCount(overSeq) >= 1; }, 2000));
    for (std::thread& producer : producers) producer.join();

    CHECK(fx.client->getOpen());
    CHECK_EQ(fx.client->getRetranCount(), 0);
}

TEST_CASE("rpr::Controller does not retransmit after the peer goes busy during a held send") {
    Fixture fx;

    // Frame 1 stays outstanding and unacknowledged.
    sendData(fx.client->application(), 0xA5);
    REQUIRE(rogue_test::waitUntil([&] { return fx.peer->dataCount(fx.synSeq + 1) >= 1; }, 2000));

    // Frame 2 is held for several retransmission timeouts, so frame 1 falls
    // due behind it. Nothing can be sent behind the held frame, so the
    // counts are stable.
    const uint8_t heldSeq = static_cast<uint8_t>(fx.synSeq + 2);
    HeldSend hold(fx, heldSeq, 0x5A);
    REQUIRE(rogue_test::waitUntil([&] { return fx.peer->dataCount(heldSeq) >= 1; }, 2000));
    sleepMs(100);
    uint32_t first  = fx.peer->dataCount(fx.synSeq + 1);
    uint32_t retran = fx.client->getRetranCount();

    // The peer goes busy without acknowledging anything, then the send returns.
    injectAck(fx.client->transport(), fx.pool, fx.synSeq, true);
    REQUIRE(fx.client->getRemBusy());
    hold.release();

    // Several retransmission timeouts with the peer busy: nothing is resent
    // and no retry is counted.
    sleepMs(100);
    CHECK_EQ(fx.peer->dataCount(fx.synSeq + 1), first);
    CHECK_EQ(fx.peer->dataCount(heldSeq), 1);
    CHECK_EQ(fx.client->getRetranCount(), retran);

    // Retransmission resumes once the peer clears busy.
    injectAck(fx.client->transport(), fx.pool, fx.synSeq, false);
    CHECK(rogue_test::waitUntil(
        [&] { return fx.peer->dataCount(fx.synSeq + 1) > first && fx.peer->dataCount(heldSeq) >= 2; },
        2000));
    CHECK(fx.client->getOpen());
}

TEST_CASE("rpr::Controller recovers a lost frame while producers keep the transport busy") {
    Fixture fx;

    const uint32_t producers   = 4;
    const uint32_t perProducer = 16;
    const uint32_t total       = producers * perProducer;

    // Slow go-back-N peer. Every new frame spends sendMs inside the
    // transport, so the producers own the send ordering lock for most of the
    // test and a retransmission that falls due finds it taken. In-order data
    // is acknowledged from inside the callback, the first transmission of one
    // frame is lost, and whatever arrives ahead of the gap is discarded.
    const uint32_t sendMs = 5;
    struct GoBackN {
        std::mutex mutex;
        uint8_t expected        = 0;
        uint8_t lost            = 0;
        uint32_t delivered      = 0;
        uint32_t maxOutstanding = 0;
    };
    auto gbn      = std::make_shared<GoBackN>();
    gbn->expected = static_cast<uint8_t>(fx.synSeq + 1);
    gbn->lost     = static_cast<uint8_t>(fx.synSeq + PeerWindow);

    std::weak_ptr<rpr::Transport> weakTran = fx.client->transport();
    std::shared_ptr<ris::Pool> hookPool    = fx.pool;
    fx.peer->setDataHook([gbn, weakTran, hookPool, sendMs](uint8_t sequence, uint32_t count) {
        rpr::TransportPtr tran = weakTran.lock();
        if (!tran) return;
        if (count == 1) sleepMs(sendMs);
        {
            std::lock_guard<std::mutex> guard(gbn->mutex);

            // Sequences sent and not yet acknowledged, this one included.
            if (count == 1) {
                uint32_t outstanding = static_cast<uint8_t>(sequence - gbn->expected + 1);
                if (outstanding > gbn->maxOutstanding) gbn->maxOutstanding = outstanding;
            }

            if (sequence != gbn->expected || (sequence == gbn->lost && count == 1)) return;
            gbn->expected++;
            gbn->delivered++;
        }
        injectAck(tran, hookPool, sequence);
    });

    // The producers only finish if the lost frame, and the frames discarded
    // behind it, are retransmitted while they keep sending.
    requireCompletes("data traffic through a busy transport", 10000, [&] {
        std::vector<std::thread> threads;
        for (uint32_t t = 0; t < producers; t++) {
            threads.emplace_back([&fx, perProducer, t] {
                for (uint32_t i = 0; i < perProducer; i++) sendData(fx.client->application(), static_cast<uint8_t>(t));
            });
        }
        for (std::thread& thread : threads) thread.join();
    });

    auto delivered = [&] {
        std::lock_guard<std::mutex> guard(gbn->mutex);
        return gbn->delivered;
    };
    CHECK(rogue_test::waitUntil([&] { return delivered() == total; }, 5000));
    CHECK(fx.client->getOpen());
    CHECK_GE(fx.client->getRetranCount(), 1);

    std::lock_guard<std::mutex> guard(gbn->mutex);
    CHECK_LE(gbn->maxOutstanding, PeerWindow);
}
