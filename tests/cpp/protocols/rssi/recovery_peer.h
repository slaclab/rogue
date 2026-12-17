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
#ifndef ROGUE_TEST_RSSI_RECOVERY_PEER_H
#define ROGUE_TEST_RSSI_RECOVERY_PEER_H

#include <stdint.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "doctest/doctest.h"
#include "support/test_helpers.h"

#include "rogue/interfaces/stream/Frame.h"
#include "rogue/interfaces/stream/FrameLock.h"
#include "rogue/interfaces/stream/Slave.h"
#include "rogue/protocols/rssi/Application.h"
#include "rogue/protocols/rssi/Client.h"
#include "rogue/protocols/rssi/Header.h"
#include "rogue/protocols/rssi/Server.h"
#include "rogue/protocols/rssi/Transport.h"

namespace ris = rogue::interfaces::stream;
namespace rpr = rogue::protocols::rssi;

namespace rssi_test {

struct Record {
    bool syn;
    bool ack;
    bool nul;
    bool rst;
    uint8_t seq;
    uint32_t size;
    uint8_t ackn;
    bool busy;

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
        Record rec{head->syn, head->ack, head->nul, head->rst, head->sequence, frame->getPayload(), head->acknowledge, head->busy};
        lock->unlock();
        std::unique_lock<std::mutex> guard(mutex_);
        if (sendGate_) {
            entered_ = true;
            changed_.notify_all();
            changed_.wait(guard, [&] { return !sendGate_; });
        }
        records_.push_back(rec);
        auto hook = dataHook_;
        guard.unlock();
        if (rec.data() && hook) hook(rec.seq);
    }

    void setDataHook(std::function<void(uint8_t)> hook) {
        std::lock_guard<std::mutex> guard(mutex_);
        dataHook_ = std::move(hook);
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

    void gateNextSend() {
        std::lock_guard<std::mutex> guard(mutex_);
        sendGate_ = true;
        entered_ = false;
    }

    bool waitForGate() {
        std::unique_lock<std::mutex> lock(mutex_);
        return changed_.wait_for(lock, std::chrono::seconds(2), [&] { return entered_; });
    }

    void releaseGate() {
        std::lock_guard<std::mutex> guard(mutex_);
        gate_ = false;
        sendGate_ = false;
        changed_.notify_all();
    }

    std::atomic<unsigned> badHeaders{0};

  private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<Record> records_;
    std::function<void(uint8_t)> dataHook_;
    bool gate_ = false;
    bool sendGate_ = false;
    bool entered_ = false;
};

class Sink : public ris::Slave {
  public:
    void acceptFrame(ris::FramePtr frame) override {
        std::unique_lock<std::mutex> lock(mutex);
        {
            auto frameLock = frame->lock();
            payloads.push_back(rogue_test::readFrame(frame, frame->getPayload()));
        }
        ++received;
        changed.notify_all();
        changed.wait(lock, [&] { return !held; });
    }
    void release() {
        std::lock_guard<std::mutex> lock(mutex);
        held = false;
        changed.notify_all();
    }
    std::mutex mutex;
    std::condition_variable changed;
    bool held = false;
    std::atomic<unsigned> received{0};
    std::vector<std::vector<uint8_t>> payloads;
};

template<class Endpoint = rpr::Client>
struct FixtureBase {
    std::shared_ptr<Peer> peer = std::make_shared<Peer>();
    std::shared_ptr<ris::Pool> pool = rogue_test::makePool();
    std::shared_ptr<Endpoint> client = Endpoint::create(1024);
    std::shared_ptr<Sink> sink = std::make_shared<Sink>();
    uint8_t synSeq = 0;
    uint8_t peerSequence = 50;
    size_t openIndex = 0;

    explicit FixtureBase(uint8_t capacity = 4, uint16_t nullTimeout = 3000,
                         uint16_t retryTimeout = 100, uint8_t retryLimit = 2, uint8_t peerStart = 50) {
        peerSequence = peerStart;
        client->transport()->addSlave(peer);
        client->application()->addSlave(sink);
        client->setLocTryPeriod(20);
        client->start();
        handshake(capacity, nullTimeout, retryTimeout, retryLimit);
    }

    void handshake(uint8_t capacity, uint16_t nullTimeout, uint16_t retryTimeout, uint8_t retryLimit) {
        auto head = makeHeader(true);
        head->ack = true;
        head->version = 1;
        head->chk = true;
        head->maxOutstandingSegments = capacity;
        head->maxSegmentSize = 1024;
        head->retransmissionTimeout = retryTimeout;
        head->cumulativeAckTimeout = 5;
        head->nullTimeout = nullTimeout;
        head->maxRetransmissions = retryLimit;
        head->maxCumulativeAck = 2;
        head->timeoutUnit = 3;
        head->connectionId = 0x11223344;
        if (std::is_same<Endpoint, rpr::Server>::value) {
            head->ack = false;
            bool gotSyn = false;
            for (unsigned attempt = 0; attempt < 5 && !gotSyn; ++attempt) {
                inject(head);
                gotSyn = rogue_test::waitUntil([&] {
                    for (const auto& rec : peer->records()) if (rec.syn && rec.ack) {
                        synSeq = rec.seq;
                        return true;
                    }
                    return false;
                }, 500);
            }
            REQUIRE(gotSyn);
        } else {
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
            head->acknowledge = synSeq;
            inject(head);
        }
        REQUIRE(rogue_test::waitUntil([&] { return client->getOpen(); }, 2000));
        ack(synSeq);  // BUSY holds retries while we explicitly release credit.
        openIndex = peer->records().size();
    }

    ~FixtureBase() {
        peer->setDataHook(nullptr);
        sink->release();
        peer->releaseGate();
        client->stop();
    }

    rpr::HeaderPtr makeHeader(bool syn = false) {
        auto head = rpr::Header::create(pool->acceptReq(syn ? rpr::Header::SynSize : rpr::Header::HeaderSize, false));
        head->syn = syn;
        head->sequence = peerSequence;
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

    void receive(uint8_t seq, bool null = false, bool busy = true) {
        auto frame = pool->acceptReq(null ? 8 : 24, false);
        rogue_test::writeFrame(frame, std::vector<uint8_t>(null ? 8 : 24, seq));
        auto head = rpr::Header::create(frame);
        head->sequence = seq;
        head->acknowledge = synSeq;
        head->ack = true;
        head->nul = null;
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
        REQUIRE(rogue_test::waitUntil([&] { return controlCount() >= count; }, 2000));
        CHECK(client->getOpen());
        CHECK_EQ(client->getDownCount(), 0);
        CHECK_EQ(client->getRetranCount(), 0);
        CHECK_EQ(peer->badHeaders.load(), 0);
    }
};

using Fixture = FixtureBase<>;

}  // namespace rssi_test


#endif
