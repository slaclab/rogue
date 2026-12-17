/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description:
 * RSSI Controller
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
#include "rogue/protocols/rssi/Controller.h"

#include <inttypes.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <utility>
#include <vector>

#include "rogue/GeneralError.h"
#include "rogue/GilRelease.h"
#include "rogue/Helpers.h"
#include "rogue/Logging.h"
#include "rogue/ScopedGil.h"
#include "rogue/interfaces/stream/Buffer.h"
#include "rogue/interfaces/stream/Frame.h"
#include "rogue/interfaces/stream/FrameLock.h"
#include "rogue/protocols/rssi/Application.h"
#include "rogue/protocols/rssi/Header.h"
#include "rogue/protocols/rssi/Transport.h"

#ifndef NO_PYTHON
    #include <boost/python/converter/shared_ptr_deleter.hpp>
#endif

namespace rpr = rogue::protocols::rssi;
namespace ris = rogue::interfaces::stream;

#ifndef NO_PYTHON
namespace {
// True when the header wraps a frame handed in from Python. Boost.Python gives
// C++ a shared_ptr whose control block holds a shared_ptr_deleter owning the
// PyObject, so releasing the last reference runs Py_DECREF and needs the GIL.
// Frames allocated in C++ (SRP, PRBS, UDP pools) carry no such deleter.
bool pythonOwned(const rpr::HeaderPtr& head) {
    if (!head) return false;
    ris::FramePtr frame = head->getFrame();
    return frame && std::get_deleter<boost::python::converter::shared_ptr_deleter>(frame) != nullptr;
}
}  // namespace
#endif

//! Class creation
rpr::ControllerPtr rpr::Controller::create(uint32_t segSize,
                                           rpr::TransportPtr tran,
                                           rpr::ApplicationPtr app,
                                           bool server) {
    rpr::ControllerPtr r = std::make_shared<rpr::Controller>(segSize, tran, app, server);
    return (r);
}

//! Creator
rpr::Controller::Controller(uint32_t segSize, rpr::TransportPtr tran, rpr::ApplicationPtr app, bool server) {
    app_    = app;
    tran_   = tran;
    server_ = server;

    locTryPeriod_ = 100;

    // Busy after two entries
    appQueue_.setThold(2);

    dropCount_ = 0;
    nextSeqRx_ = 0;
    lastAckRx_ = 0;
    locBusy_   = false;
    remBusy_   = false;

    lastSeqRx_ = 0;
    haveSeqRx_ = false;
    ackSeqRx_  = 0;

    state_ = StClosed;
    gettimeofday(&stTime_, NULL);
    downCount_   = 0;
    retranCount_ = 0;

    txListCount_ = 0;
    lastAckTx_   = 0;
    locSequence_ = 100;
    gettimeofday(&txTime_, NULL);
    rxTime_ = txTime_;
    duplicateAckPending_ = false;
    duplicateAck_ = 0;
    advertisedBusy_ = false;

    locMaxBuffers_ = 32;  // MAX_NUM_OUTS_SEG_G in FW
    locMaxSegment_ = segSize;
    locCumAckTout_ = 5;     // ACK_TOUT_G in FW, 5mS
    locRetranTout_ = 20;    // RETRANS_TOUT_G in FW, 2hmS
    locNullTout_   = 1000;  // NULL_TOUT_G in FW, 1S
    locMaxRetran_  = 15;    // MAX_RETRANS_CNT_G in FW
    locMaxCumAck_  = 2;     // MAX_CUM_ACK_CNT_G in FW

    curMaxBuffers_ = 32;  // MAX_NUM_OUTS_SEG_G in FW
    curMaxSegment_ = segSize;
    curCumAckTout_ = 5;     // ACK_TOUT_G in FW, 5mS
    curRetranTout_ = 20;    // RETRANS_TOUT_G in FW, 2hmS
    curNullTout_   = 1000;  // NULL_TOUT_G in FW, 1S
    curMaxRetran_  = 15;    // MAX_RETRANS_CNT_G in FW
    curMaxCumAck_  = 2;     // MAX_CUM_ACK_CNT_G in FW

    locConnId_ = 0x12345678;
    remConnId_ = 0;

    convTime(tryPeriodD1_, locTryPeriod_);
    convTime(tryPeriodD4_, locTryPeriod_, 4);
    setRecoveryTimeouts();

    memset(&zeroTme_, 0, sizeof(struct timeval));

    rogue::defaultTimeout(timeout_);

    locBusyCnt_ = 0;
    remBusyCnt_ = 0;

    log_ = rogue::Logging::create("rssi.controller");

    thread_ = NULL;
}

//! Destructor
rpr::Controller::~Controller() {
    stop();
}

//! Stop queues
void rpr::Controller::stopQueue() {
    appQueue_.stop();
}

//! Close
void rpr::Controller::stop() {
    if (thread_ != NULL) {
        rogue::GilRelease noGil;
        threadEn_ = false;
        thread_->join();
        delete thread_;
        thread_ = NULL;
        state_  = StClosed;
    }
}

//! Start
void rpr::Controller::start() {
    if (thread_ == NULL) {
        state_    = StClosed;
        threadEn_ = true;
        thread_   = new std::thread(&rpr::Controller::runThread, this);

        // Set a thread name
#ifndef __MACH__
        pthread_setname_np(thread_->native_handle(), "RssiControler");
#endif
    }
}

//! Transport frame allocation request
ris::FramePtr rpr::Controller::reqFrame(uint32_t size) {
    ris::FramePtr frame;
    ris::BufferPtr buffer;
    uint32_t nSize;

    // Request only single buffer frames.
    // Frame size returned is never greater than remote max size
    // or local segment size
    nSize = size + rpr::Header::HeaderSize;
    if (nSize > curMaxSegment_ && curMaxSegment_ > 0) nSize = curMaxSegment_;
    if (nSize > locMaxSegment_) nSize = locMaxSegment_;

    // Forward frame request to transport slave
    frame  = tran_->reqFrame(nSize, false);
    buffer = *(frame->beginBuffer());

    // Make sure there is enough room the buffer for our header
    if (buffer->getAvailable() < rpr::Header::HeaderSize)
        throw(rogue::GeneralError::create("rssi::Controller::reqFrame",
                                          "Buffer size %" PRIu32 " is less than min header size %" PRIu32,
                                          buffer->getAvailable(),
                                          rpr::Header::HeaderSize));

    // Update buffer to include our header space.
    buffer->adjustHeader(rpr::Header::HeaderSize);

    // Recreate frame to ensure outbound only has a single buffer
    frame = ris::Frame::create();
    frame->appendBuffer(buffer);

    // Return frame
    return (frame);
}

//! Frame received at transport interface
void rpr::Controller::transportRx(ris::FramePtr frame) {
    std::map<uint8_t, rpr::HeaderPtr>::iterator it;

    rpr::HeaderPtr head = rpr::Header::create(frame);

    rogue::GilRelease noGil;
    ris::FrameLockPtr flock = frame->lock();

    if (frame->getError() || frame->isEmpty() || !head->verify()) {
        log_->warning("Dumping bad frame state=%" PRIu32 " server=%d", state_, server_);
        dropCount_++;
        return;
    }

    log_->debug("RX frame: state=%" PRIu32 " server=%d size=%" PRIu32 " syn=%d ack=%d"
                " nul=%d, bsy=%d, rst=%d, ack#=%" PRIu8 " seq=%" PRIu8 ", nxt=%" PRIu8,
                state_,
                server_,
                frame->getPayload(),
                head->syn,
                head->ack,
                head->nul,
                head->busy,
                head->rst,
                head->acknowledge,
                head->sequence,
                nextSeqRx_);

    // Complete established admission before reverse ACK, BUSY or liveness
    // side effects. Preserve the existing OOO window; do not broaden admission
    // to arbitrary old sequences. Pure ACK SEQ is not a freshness indicator.
    const bool established = state_ == StOpen && !head->syn && !head->rst;
    const bool sequenced = head->nul || frame->getPayload() > rpr::Header::HeaderSize;
    bool duplicate = false;
    if (established) {
        duplicate = sequenced && haveSeqRx_.load() && head->sequence == lastSeqRx_;
        uint8_t ahead = static_cast<uint8_t>(head->sequence - nextSeqRx_);
        if (!head->ack || frame->getPayload() > curMaxSegment_ ||
            (sequenced && !duplicate && ahead > curMaxBuffers_)) {
            dropCount_++;
            return;
        }
    }

    // Move acknowledged headers out while locked, then release after unlocking.
    std::vector<rpr::HeaderPtr> acked;
    {
        std::unique_lock<std::mutex> lock(txMtx_);
        if (head->ack && head->acknowledge != lastAckRx_) {
            uint8_t pending = static_cast<uint8_t>(locSequence_ - lastAckRx_ - 1);
            uint8_t delta = static_cast<uint8_t>(head->acknowledge - lastAckRx_);
            if (delta > pending) {
                // Reject the entire established segment, not just its ACK.
                if (established) {
                    dropCount_++;
                    return;
                }
            } else {
                do {
                    acked.push_back(std::move(txList_[++lastAckRx_]));
                    if (txListCount_ != 0) txListCount_--;
                } while (lastAckRx_ != head->acknowledge);
            }
        }

        if (established) {
            if (!remBusy_ && head->busy) remBusyCnt_++;
            if (remBusy_ && !head->busy) {
                // Grant survivors a fresh R only on an accepted BUSY release.
                // rstTime does not replenish their additional-retry budgets.
                for (auto& retained : txList_) if (retained) retained->rstTime();
            }
            remBusy_ = head->busy;
            gettimeofday(&rxTime_, NULL);
            if (duplicate && head->sequence == ackSeqRx_.load()) {
                duplicateAckPending_ = true;
                duplicateAck_ = head->sequence;
            }
        }
    }
    releaseHeaders(acked);
    if (established) stCond_.notify_all();
    if (duplicate) return;

    // Reset
    if (head->rst) {
        if (state_ == StOpen || state_ == StWaitSyn) {
            stQueue_.push(head);
        }

        // Syn frame goes to state machine if state = open
        // or we are waiting for ack replay
    } else if (head->syn) {
        if (state_ == StOpen || state_ == StWaitSyn) {
            haveSeqRx_ = false;
            lastSeqRx_ = head->sequence;
            nextSeqRx_ = lastSeqRx_ + 1;
            stQueue_.push(head);
        }

        // Data or NULL in the correct sequence go to application
    } else if (state_ == StOpen && (head->nul || frame->getPayload() > rpr::Header::HeaderSize)) {
        if (head->sequence == nextSeqRx_) {
            // log_->warning("Data or NULL in the correct sequence go to application: nextSeqRx_=0x%" PRIx8,
            // nextSeqRx_);

            haveSeqRx_ = true;
            lastSeqRx_ = nextSeqRx_;
            nextSeqRx_ = nextSeqRx_ + 1;
            appQueue_.push(head);

            // There are elements in ooo (out-of-order) queue
            if (!oooQueue_.empty()) {
                // First remove received sequence number from queue to avoid duplicates
                if ((it = oooQueue_.find(head->sequence)) != oooQueue_.end()) {
                    log_->warning("Removed duplicate frame. server=%d, head->sequence=%" PRIu8
                                  ", next sequence=%" PRIu8,
                                  server_,
                                  head->sequence,
                                  nextSeqRx_);
                    dropCount_++;
                    oooQueue_.erase(it);
                }

                // Get next entries from ooo (out-of-order) queue if they exist
                // This works because max outstanding will never be the full range of ids
                // otherwise this could be stale data from previous ids
                while ((it = oooQueue_.find(nextSeqRx_)) != oooQueue_.end()) {
                    lastSeqRx_ = nextSeqRx_;
                    nextSeqRx_ = nextSeqRx_ + 1;

                    appQueue_.push(it->second);
                    log_->info("Using frame from ooo queue. server=%d, head->sequence=%" PRIu8,
                               server_,
                               (it->second)->sequence);
                    oooQueue_.erase(it);
                }
            }

            // Notify after the last sequence update
            stCond_.notify_all();

            // Check if received frame is already in out of order queue
        } else if ((it = oooQueue_.find(head->sequence)) != oooQueue_.end()) {
            log_->warning("Dropped duplicate frame. server=%d, head->sequence=%" PRIu8
                          ", next sequence=%" PRIu8,
                          server_,
                          head->sequence,
                          nextSeqRx_);
            dropCount_++;

            // Add to out of order queue in case things arrive out of order
            // Make sure received sequence is in window. There may be a better way
            // to do this while handling the 8 bit rollover
        } else {
            uint8_t x         = nextSeqRx_;
            uint8_t windowEnd = (nextSeqRx_ + curMaxBuffers_ + 1);

            while (++x != windowEnd) {
                if (head->sequence == x) {
                    oooQueue_.insert(std::make_pair(head->sequence, head));
                    log_->info("Adding frame to ooo queue. server=%d, head->sequence=%" PRIu8
                               ", nextSeqRx_=%" PRIu8 ", windowsEnd=%" PRIu8,
                               server_,
                               head->sequence,
                               nextSeqRx_,
                               windowEnd);
                    break;
                }
            }

            if (x == windowEnd) {
                log_->warning("Dropping out of window frame. server=%d, head->sequence=%" PRIu8
                              ", nextSeqRx_=%" PRIu8 ", windowsEnd=%" PRIu8,
                              server_,
                              head->sequence,
                              nextSeqRx_,
                              windowEnd);
                dropCount_++;
            }
        }
    }
}

//! Frame transmit at application interface
// Called by application class thread
ris::FramePtr rpr::Controller::applicationTx() {
    ris::FramePtr frame;
    rpr::HeaderPtr head;

    rogue::GilRelease noGil;

    do {
        if ((head = appQueue_.pop()) == NULL) return (frame);
        stCond_.notify_all();

        frame                   = head->getFrame();
        ris::FrameLockPtr flock = frame->lock();

        ackSeqRx_ = head->sequence;

        // Drop NULL frames
        if (head->nul) {
            head.reset();
            frame.reset();
        } else {
            (*(frame->beginBuffer()))->adjustHeader(rpr::Header::HeaderSize);
        }
    } while (!frame);

    return (frame);
}

//! Frame received at application interface
void rpr::Controller::applicationRx(ris::FramePtr frame) {
    ris::FramePtr tranFrame;
    struct timeval startTime;

    gettimeofday(&startTime, NULL);

    rogue::GilRelease noGil;
    ris::FrameLockPtr flock = frame->lock();

    if (frame->isEmpty()) {
        log_->warning("Dropping empty application frame");
        return;
    }

    if (frame->getError()) {
        log_->warning("Dropping errored application frame");
        return;
    }

    // Adjust header in first buffer
    (*(frame->beginBuffer()))->adjustHeader(-rpr::Header::HeaderSize);

    // Map to RSSI
    rpr::HeaderPtr head = rpr::Header::create(frame);
    head->ack           = true;
    flock->unlock();

    // Wait while busy either by flow control or buffer starvation. transportTx()
    // admits the frame under the locks that assign its sequence number and
    // drops them again when it does not, so the wait holds neither.
    while (!transportTx(head, true, false, TxMode::Data)) {
        // Connection is closed
        if (state_ != StOpen) {
            return;
        }

        usleep(10);
        if (timePassed(startTime, timeout_)) {
            gettimeofday(&startTime, NULL);
            log_->critical("Controller::applicationRx: Timeout waiting for outbound queue after %" PRIu32 ".%" PRIu32
                           " seconds! May be caused by outbound backpressure.",
                           timeout_.tv_sec,
                           timeout_.tv_usec);
        }
    }

    stCond_.notify_all();
}

//! Get state
bool rpr::Controller::getOpen() {
    return (state_ == StOpen);
}

//! Get Down Count
uint32_t rpr::Controller::getDownCount() {
    return (downCount_);
}

//! Get Drop Count
uint32_t rpr::Controller::getDropCount() {
    return (dropCount_);
}

//! Get Retransmit Count
uint32_t rpr::Controller::getRetranCount() {
    return (retranCount_);
}

//! Get locBusy
bool rpr::Controller::getLocBusy() {
    bool queueBusy = appQueue_.busy();
    if (!locBusy_ && queueBusy) locBusyCnt_++;
    locBusy_ = queueBusy;
    return (locBusy_);
}

//! Get locBusyCnt
uint32_t rpr::Controller::getLocBusyCnt() {
    return (locBusyCnt_);
}

//! Get remBusy
bool rpr::Controller::getRemBusy() {
    return (remBusy_);
}

//! Get remBusyCnt
uint32_t rpr::Controller::getRemBusyCnt() {
    return (remBusyCnt_);
}

void rpr::Controller::setLocTryPeriod(uint32_t val) {
    if (val == 0)
        throw rogue::GeneralError::create("Rssi::Controller::setLocTryPeriod",
                                          "Invalid LocTryPeriod Value = %" PRIu32,
                                          val);
    locTryPeriod_ = val;
    convTime(tryPeriodD1_, locTryPeriod_);
    convTime(tryPeriodD4_, locTryPeriod_, 4);
}

uint32_t rpr::Controller::getLocTryPeriod() {
    return locTryPeriod_;
}

void rpr::Controller::setLocMaxBuffers(uint8_t val) {
    if (val == 0)
        throw rogue::GeneralError::create("Rssi::Controller::setLocMaxBuffers",
                                          "Invalid LocMaxBuffers Value = %" PRIu8,
                                          val);

    locMaxBuffers_ = val;
}

uint8_t rpr::Controller::getLocMaxBuffers() {
    return locMaxBuffers_;
}

void rpr::Controller::setLocMaxSegment(uint16_t val) {
    if (val == 0)
        throw rogue::GeneralError::create("Rssi::Controller::setLocMaxSegment",
                                          "Invalid LocMaxSegment Value = %" PRIu16,
                                          val);
    locMaxSegment_ = val;
}

uint16_t rpr::Controller::getLocMaxSegment() {
    return locMaxSegment_;
}

void rpr::Controller::setLocCumAckTout(uint16_t val) {
    if (val == 0)
        throw rogue::GeneralError::create("Rssi::Controller::setLocCumAckTout",
                                          "Invalid LocCumAckTout Value = %" PRIu16,
                                          val);
    locCumAckTout_ = val;
}

uint16_t rpr::Controller::getLocCumAckTout() {
    return locCumAckTout_;
}

void rpr::Controller::setLocRetranTout(uint16_t val) {
    if (val == 0)
        throw rogue::GeneralError::create("Rssi::Controller::setLocRetranTout",
                                          "Invalid LocRetranTout Value = %" PRIu16,
                                          val);
    locRetranTout_ = val;
}

uint16_t rpr::Controller::getLocRetranTout() {
    return locRetranTout_;
}

void rpr::Controller::setLocNullTout(uint16_t val) {
    if (val == 0)
        throw rogue::GeneralError::create("Rssi::Controller::setLocNullTout",
                                          "Invalid LocNullTout Value = %" PRIu16,
                                          val);
    locNullTout_ = val;
}

uint16_t rpr::Controller::getLocNullTout() {
    return locNullTout_;
}

void rpr::Controller::setLocMaxRetran(uint8_t val) {
    if (val == 0)
        throw rogue::GeneralError::create("Rssi::Controller::setLocMaxRetran",
                                          "Invalid LocMaxRetran Value = %" PRIu8,
                                          val);
    locMaxRetran_ = val;
}

uint8_t rpr::Controller::getLocMaxRetran() {
    return locMaxRetran_;
}

void rpr::Controller::setLocMaxCumAck(uint8_t val) {
    if (val == 0)
        throw rogue::GeneralError::create("Rssi::Controller::setLocMaxAck", "Invalid LocMaxAck Value = %" PRIu8, val);
    locMaxCumAck_ = val;
}

uint8_t rpr::Controller::getLocMaxCumAck() {
    return locMaxCumAck_;
}

uint8_t rpr::Controller::curMaxBuffers() {
    return curMaxBuffers_;
}

uint16_t rpr::Controller::curMaxSegment() {
    return curMaxSegment_;
}

uint16_t rpr::Controller::curCumAckTout() {
    return curCumAckTout_;
}

uint16_t rpr::Controller::curRetranTout() {
    return curRetranTout_;
}

uint16_t rpr::Controller::curNullTout() {
    return curNullTout_;
}

uint8_t rpr::Controller::curMaxRetran() {
    return curMaxRetran_;
}

uint8_t rpr::Controller::curMaxCumAck() {
    return curMaxCumAck_;
}

void rpr::Controller::resetCounters() {
    dropCount_   = 0;
    downCount_   = 0;
    retranCount_ = 0;
    locBusyCnt_  = 0;
    remBusyCnt_  = 0;
}

// Release retransmit headers, taking the GIL only when one wraps a Python-owned
// frame.
//
// Each Header owns the frame applicationRx() wrapped uncopied, so a Python-owned
// frame carries a Boost.Python deleter that calls Py_DECREF without the GIL,
// which is fatal on a transport thread. Every other release must not wait for
// the GIL: this runs on the transport thread for each received ACK and on every
// transmit, so blocking here while another thread holds the GIL (for example a
// GUI building its window) stalls the link past its NULL timeout and resets it.
// Call with txMtx_ released so the GIL is never acquired while holding it.
void rpr::Controller::releaseHeaders(std::vector<rpr::HeaderPtr>& heads) {
#ifndef NO_PYTHON
    if (Py_IsInitialized() && std::any_of(heads.begin(), heads.end(), pythonOwned)) {
        rogue::ScopedGil gil;
        heads.clear();
        return;
    }
#endif
    heads.clear();
}

// Method to transit a frame with proper updates
bool rpr::Controller::transportTx(rpr::HeaderPtr head, bool seqUpdate, bool txReset, TxMode mode) {
    std::vector<rpr::HeaderPtr> acked;
    std::unique_lock<std::mutex> sendLock(txSendMtx_, std::defer_lock);
    if (mode == TxMode::Timer) {
        if (!sendLock.try_lock()) return false;
    } else {
        sendLock.lock();
    }
    std::unique_lock<std::mutex> lock(txMtx_);

    // Application data only goes out while the link is open and the peer's
    // window has room. Decided here, under the locks that assign the sequence
    // number: a check made before waiting for txSendMtx_ lets every producer
    // queued behind one send use the same free slot.
    if (mode == TxMode::Data && (state_ != StOpen || txListCount_ >= curMaxBuffers_)) return false;

    // A client NULL probes an empty, clear connection. Recheck under both
    // locks: DATA or peer BUSY may have arrived while the timer allocated its
    // frame. ACK-only status preserves sequence credit in every other case.
    if (seqUpdate && head->nul && !txReset &&
        (server_ || remBusy_ || txListCount_ != 0 || txListCount_ >= curMaxBuffers_)) {
        head->nul = false;
        seqUpdate = false;
    }

    head->sequence = locSequence_;

    // Update sequence numbers
    if (seqUpdate) {
        txList_[locSequence_] = head;
        txListCount_++;
        locSequence_++;
    }

    // Reset tx list. Headers are released after txMtx_ drops, via releaseHeaders().
    if (txReset) {
        for (uint32_t x = 0; x < 256; x++) {
            if (txList_[x]) acked.push_back(std::move(txList_[x]));
        }
        txListCount_ = 0;
    }

    stampStatus(head);

    // Track last tx time
    gettimeofday(&txTime_, NULL);

    ris::FrameLockPtr flock = head->getFrame()->lock();
    head->update();

    log_->log(rogue::Logging::Debug,
              "TX frame: state=%" PRIu32 " server=%d size=%" PRIu32 " syn=%d ack=%d nul=%d"
              ", bsy=%d, rst=%d, ack#=%" PRIu8 ", seq=%" PRIu8 ", recount=%" PRIu32 ", ptr=%p",
              state_,
              server_,
              head->getFrame()->getPayload(),
              head->syn,
              head->ack,
              head->nul,
              head->busy,
              head->rst,
              head->acknowledge,
              head->sequence,
              retranCount_.load(),
              static_cast<void*>(head->getFrame().get()));

    flock->unlock();
    lock.unlock();

    // Send under txSendMtx_ so frames reach the transport in the order their
    // sequence and acknowledge numbers were assigned. Without it a frame
    // stamped later can overtake this one, which puts a lower acknowledge on
    // the wire after a higher one. txMtx_ is already dropped because the
    // transport may deliver an ack into transportRx() before returning.
    tran_->sendFrame(head->getFrame());
    sendLock.unlock();

    // Release any headers the txReset above moved out, now that the locks are dropped.
    releaseHeaders(acked);
    return true;
}

// Retransmit decision for one tx slot, caller holds txMtx_
int8_t rpr::Controller::retranDue(const rpr::HeaderPtr& head) {
    if (head == NULL) return 0;

    // peer is busy, which holds both the retransmission and its retry count
    if (remBusy_) return 0;

    // retransmit timer has not expired
    if (!timePassed(head->getTime(), retranToutD1_)) return 0;

    // update() counts the original send; the negotiated limit is additional retries.
    if (head->count() > curMaxRetran_) return -1;

    return 1;
}

// Method to retransmit a frame
int8_t rpr::Controller::retransmit(uint8_t id) {
    int8_t due;

    // The state thread scans every outstanding slot each pass and most slots
    // have nothing due. Decide that under txMtx_ alone so the scan stays off
    // txSendMtx_ until a slot needs it.
    {
        std::lock_guard<std::mutex> peek(txMtx_);
        due = retranDue(txList_[id]);
    }
    if (due != 1) return due;

    // Never wait for txSendMtx_ here. A transport that blocks inside another
    // thread's sendFrame() would park the state thread for as long as it
    // does, and a reset queued in the meantime would be acted on only after
    // the retransmissions that were waiting. The slot is still due on the
    // next pass.
    std::unique_lock<std::mutex> sendLock(txSendMtx_, std::try_to_lock);
    if (!sendLock.owns_lock()) return 2;
    std::unique_lock<std::mutex> lock(txMtx_);

    // Re-evaluate now that both locks are held. The slot may have been acked
    // or reset, or the peer may have gone busy, since the check above.
    // Keep the temporary reference in the same GIL-aware release container
    // used for ACK retirement. A callback may ACK and remove txList_[id].
    std::vector<rpr::HeaderPtr> held{txList_[id]};
    rpr::HeaderPtr& head = held.front();
    due = retranDue(head);
    if (due != 1) return due;

    retranCount_++;

    stampStatus(head);

    // Track last tx time
    gettimeofday(&txTime_, NULL);

    log_->log(rogue::Logging::Warning,
              "Retran frame: state=%" PRIu32 " server=%d size=%" PRIu32 " syn=%d ack=%d"
              " nul=%d, rst=%d, ack#=%" PRIu8 ", seq=%" PRIu8 ", recount=%" PRIu32 ", ptr=%p",
              state_,
              server_,
              head->getFrame()->getPayload(),
              head->syn,
              head->ack,
              head->nul,
              head->rst,
              head->acknowledge,
              head->sequence,
              retranCount_.load(),
              static_cast<void*>(head->getFrame().get()));

    ris::FrameLockPtr flock = head->getFrame()->lock();
    head->update();
    flock->unlock();
    // Drop FrameLock's own frame reference while held still owns the header.
    flock.reset();
    lock.unlock();

    // A synchronous ACK may leave held as the final Python-owned reference.
    // Release outside both TX locks on success and on transport exceptions.
    try {
        tran_->sendFrame(head->getFrame());
    } catch (...) {
        sendLock.unlock();
        releaseHeaders(held);
        throw;
    }
    sendLock.unlock();
    releaseHeaders(held);
    return 1;
}

// Stamp a status snapshot under txMtx_. A later RX request survives while
// sendFrame holds only txSendMtx_; send completion never clears new requests.
void rpr::Controller::stampStatus(const rpr::HeaderPtr& head) {
    head->busy = getLocBusy();
    if (head->busy) {
        head->acknowledge = lastAckTx_;
    } else {
        head->acknowledge = ackSeqRx_.load();
        lastAckTx_ = head->acknowledge;
    }
    advertisedBusy_ = head->busy;
    if (head->ack && duplicateAckPending_ &&
        static_cast<uint8_t>(head->acknowledge - duplicateAck_) <= curMaxBuffers_) {
        duplicateAckPending_ = false;
    }
}

//! Convert the complete wire interval to microseconds before subdivision.
void rpr::Controller::convTime(struct timeval& tme, uint32_t rssiTime, uint32_t divisor) {
    static_assert(TimeoutUnit == 3, "RSSI timer conversion requires the millisecond profile");
    // Clamp enabled sub-tick intervals to 1 us.
    uint64_t usec = rogue::timerMicroseconds(rssiTime, divisor);
    tme.tv_sec = usec / 1000000;
    tme.tv_usec = usec % 1000000;
}

void rpr::Controller::setRecoveryTimeouts() {
    convTime(retranToutD1_, curRetranTout_);
    convTime(cumAckToutD1_, curCumAckTout_);
    convTime(cumAckToutD2_, curCumAckTout_, 2);
    convTime(nullToutD1_, curNullTout_);
    convTime(nullToutD3_, curNullTout_, 3);
    convTime(busyStatusTout_, curRetranTout_, 2);
    if (timercmp(&nullToutD3_, &busyStatusTout_, <)) busyStatusTout_ = nullToutD3_;
    pollTout_ = cumAckToutD2_;
    if (timercmp(&busyStatusTout_, &pollTout_, <)) pollTout_ = busyStatusTout_;
}

//! Helper function to determine if time has elapsed
bool rpr::Controller::timePassed(struct timeval& lastTime, struct timeval& tme) {
    struct timeval endTime;
    struct timeval currTime;

    gettimeofday(&currTime, NULL);
    timeradd(&lastTime, &tme, &endTime);
    return (timercmp(&currTime, &endTime, >=));
}

//! Background thread
void rpr::Controller::runThread() {
    struct timeval wait;

    log_->logThreadId();

    wait = zeroTme_;

    while (threadEn_) {
        // Lock context
        if (wait.tv_sec != 0 || wait.tv_usec != 0) {
            // Wait on condition or timeout
            std::unique_lock<std::mutex> lock(stMtx_);

            // Adjustable wait
            stCond_.wait_for(lock, std::chrono::microseconds(wait.tv_usec) + std::chrono::seconds(wait.tv_sec));
        }

        switch (state_) {
            case StClosed:
            case StWaitSyn:
                wait = stateClosedWait();
                break;

            case StSendSynAck:
                wait = stateSendSynAck();
                break;

            case StSendSeqAck:
                wait = stateSendSeqAck();
                break;

            case StOpen:
                wait = stateOpen();
                break;

            case StError:
                wait = stateError();
                break;
            default:
                break;
        }
    }

    // Send reset on exit
    stateError();
}

//! Closed/Waiting for Syn
struct timeval& rpr::Controller::stateClosedWait() {
    rpr::HeaderPtr head;

    // got syn or reset
    if (!stQueue_.empty()) {
        head = stQueue_.pop();

        // Reset
        if (head->rst) {
            state_ = StClosed;
            log_->warning("Closing link after reset request. Server=%d", server_);

            // Syn ack
        } else if (head->syn && (head->ack || server_)) {
            curMaxBuffers_ = head->maxOutstandingSegments;
            curMaxSegment_ = head->maxSegmentSize;
            curCumAckTout_ = head->cumulativeAckTimeout;
            curRetranTout_ = head->retransmissionTimeout;
            curNullTout_   = head->nullTimeout;
            curMaxRetran_  = head->maxRetransmissions;
            curMaxCumAck_  = head->maxCumulativeAck;
            lastAckRx_     = head->acknowledge;

            // Convert full intervals before subdividing.
            setRecoveryTimeouts();

            if (server_) {
                state_ = StSendSynAck;
                return (zeroTme_);
            } else {
                state_ = StSendSeqAck;
            }
            gettimeofday(&stTime_, NULL);

            // reset counters
        } else {
            curMaxBuffers_ = locMaxBuffers_;
            curMaxSegment_ = locMaxSegment_;
            curCumAckTout_ = locCumAckTout_;
            curRetranTout_ = locRetranTout_;
            curNullTout_   = locNullTout_;
            curMaxRetran_  = locMaxRetran_;
            curMaxCumAck_  = locMaxCumAck_;
        }

        // Generate syn after try period passes
    } else if ((!server_) && timePassed(stTime_, tryPeriodD1_)) {
        // Allocate frame
        head = rpr::Header::create(tran_->reqFrame(rpr::Header::SynSize, false));

        // Set frame
        head->syn                    = true;
        head->version                = Version;
        head->chk                    = true;
        head->maxOutstandingSegments = locMaxBuffers_;
        head->maxSegmentSize         = locMaxSegment_;
        head->retransmissionTimeout  = locRetranTout_;
        head->cumulativeAckTimeout   = locCumAckTout_;
        head->nullTimeout            = locNullTout_;
        head->maxRetransmissions     = locMaxRetran_;
        head->maxCumulativeAck       = locMaxCumAck_;
        head->timeoutUnit            = TimeoutUnit;
        head->connectionId           = locConnId_;

        transportTx(head, true, false);

        // Update state
        gettimeofday(&stTime_, NULL);
        state_ = StWaitSyn;
    } else if (server_) {
        state_ = StWaitSyn;
    }

    return (tryPeriodD4_);
}

//! Send Syn ack
struct timeval& rpr::Controller::stateSendSynAck() {
    // Allocate frame
    rpr::HeaderPtr head = rpr::Header::create(tran_->reqFrame(rpr::Header::SynSize, false));

    // Set frame
    head->syn                    = true;
    head->ack                    = true;
    head->version                = Version;
    head->chk                    = true;
    head->maxOutstandingSegments = curMaxBuffers_;
    head->maxSegmentSize         = curMaxSegment_;
    head->retransmissionTimeout  = curRetranTout_;
    head->cumulativeAckTimeout   = curCumAckTout_;
    head->nullTimeout            = curNullTout_;
    head->maxRetransmissions     = curMaxRetran_;
    head->maxCumulativeAck       = curMaxCumAck_;
    head->timeoutUnit            = TimeoutUnit;
    head->connectionId           = locConnId_;

    // Acknowledge the client's SYN. ackSeqRx_ otherwise stays at 0 until the
    // application thread pops the first frame, so the SYN-ACK and any NULL or
    // ACK sent before that would acknowledge 0 instead of the SYN sequence.
    ackSeqRx_ = lastSeqRx_;

    transportTx(head, true, true);

    // Update state
    log_->info("Link state is open. Server=%d", server_);
    {
        std::lock_guard<std::mutex> lock(txMtx_);
        duplicateAckPending_ = false;
        gettimeofday(&rxTime_, NULL);
        state_ = StOpen;
    }
    return (pollTout_);
}

//! Send sequence ack
struct timeval& rpr::Controller::stateSendSeqAck() {
    // Allocate frame
    rpr::HeaderPtr ack = rpr::Header::create(tran_->reqFrame(rpr::Header::HeaderSize, false));

    // Setup frame
    ack->ack  = true;
    ack->nul  = false;
    ackSeqRx_ = lastSeqRx_;

    transportTx(ack, false, true);

    // Update state
    {
        std::lock_guard<std::mutex> lock(txMtx_);
        duplicateAckPending_ = false;
        gettimeofday(&rxTime_, NULL);
        state_ = StOpen;
    }
    log_->info("Link state is open. Server=%d", server_);
    return (pollTout_);
}

//! Idle with open state
struct timeval& rpr::Controller::stateOpen() {
    rpr::HeaderPtr head;
    uint8_t idx;
    int8_t ret;
    bool doNull;
    uint8_t ackPend;
    struct timeval locTime;

    // Pending frame may be reset
    while (!stQueue_.empty()) {
        head = stQueue_.pop();

        // Reset or syn without ack is an error
        if ((head->rst) || (head->syn && (!head->ack))) {
            state_ = StError;
            gettimeofday(&stTime_, NULL);
            return (zeroTme_);
        }
    }

    bool statusDue;
    bool responseDue;
    {
        std::unique_lock<std::mutex> lock(txMtx_);
        if (timePassed(rxTime_, nullToutD1_)) {
            state_ = StError;
            gettimeofday(&stTime_, NULL);
            return zeroTme_;
        }
        locTime = txTime_;
        ackPend = ackSeqRx_.load() - lastAckTx_;
        bool busy = getLocBusy();
        statusDue = timePassed(locTime, busy ? busyStatusTout_ : nullToutD3_);
        responseDue = duplicateAckPending_ || busy != advertisedBusy_;
        doNull = !server_ && !remBusy_ && txListCount_ == 0 && timePassed(locTime, nullToutD3_);
    }

    if (statusDue || responseDue || ((!getLocBusy()) && ackPend >= curMaxCumAck_) ||
        (ackPend > 0 && timePassed(locTime, cumAckToutD1_))) {
        head = rpr::Header::create(tran_->reqFrame(rpr::Header::HeaderSize, false));
        head->ack = true;
        head->nul = doNull;
        if (!transportTx(head, doNull, false, TxMode::Timer)) return pollTout_;
    }

    // Retransmission processing, don't process when busy
    idx = lastAckRx_;
    while ((!remBusy_) && (idx != locSequence_)) {
        if ((ret = retransmit(idx++)) < 0) {
            state_ = StError;
            gettimeofday(&stTime_, NULL);
            return (zeroTme_);
        }

        // A due slot is waiting on another send. Stop here so the slots
        // behind it are not retransmitted ahead of it.
        if (ret > 1) break;
    }

    return (pollTout_);
}

//! Error
struct timeval& rpr::Controller::stateError() {
    rpr::HeaderPtr rst;

    log_->warning("Entering reset state. Server=%d", server_);

    rst      = rpr::Header::create(tran_->reqFrame(rpr::Header::HeaderSize, false));
    rst->rst = true;

    transportTx(rst, true, true);

    {
        std::lock_guard<std::mutex> lock(txMtx_);
        duplicateAckPending_ = false;
        haveSeqRx_ = false;
        remBusy_ = false;
    }
    downCount_++;
    log_->warning("Entering closed state after reset. Server=%d", server_);
    state_ = StClosed;

    // Reset queues. These hold Headers wrapping uncopied frames, so drain them
    // under the GIL. See releaseHeaders().
#ifndef NO_PYTHON
    if (Py_IsInitialized()) {
        rogue::ScopedGil gil;
        appQueue_.reset();
        oooQueue_.clear();
        stQueue_.reset();
    } else {
        appQueue_.reset();
        oooQueue_.clear();
        stQueue_.reset();
    }
#else
    appQueue_.reset();
    oooQueue_.clear();
    stQueue_.reset();
#endif

    gettimeofday(&stTime_, NULL);
    return (tryPeriodD1_);
}

//! Set timeout for frame transmits in microseconds
void rpr::Controller::setTimeout(uint32_t timeout) {
    div_t divResult  = div(timeout, 1000000);
    timeout_.tv_sec  = divResult.quot;
    timeout_.tv_usec = divResult.rem;
}
