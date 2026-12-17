/**
  * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description:
 *      RSSI Controller Class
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
#ifndef __ROGUE_PROTOCOLS_RSSI_CONTROLLER_H__
#define __ROGUE_PROTOCOLS_RSSI_CONTROLLER_H__
#include "rogue/Directives.h"

#include <stdint.h>

#include <atomic>
#include <map>
#include <memory>
#include <vector>

#include "rogue/EnableSharedFromThis.h"
#include "rogue/Logging.h"
#include "rogue/Queue.h"
#include "rogue/interfaces/stream/Master.h"
#include "rogue/interfaces/stream/Slave.h"

namespace rogue {
namespace protocols {
namespace rssi {

class Application;
class Transport;
class Header;

/**
 * @brief RSSI protocol controller.
 *
 * @details
 * Implements connection state, flow control, retransmission, and parameter
 * negotiation between RSSI application and transport endpoints.
 *
 * Protocol reference: https://confluence.slac.stanford.edu/x/1IyfD
 *
 * Class relationship within `rogue::protocols::rssi`:
 * - `Client` / `Server`: convenience wrappers that construct and wire the
 *   RSSI stack for endpoint role.
 * - `Transport`: stream-facing link side for RSSI frames to/from the lower
 *   transport (for example UDP-based links).
 * - `Application`: stream-facing payload side used by upper protocol layers.
 * - `Header`: codec/container for RSSI header fields on stream frames.
 * - `Controller` (this class): central state machine and policy engine
 *   connecting `Transport` and `Application`.
 *
 * Operationally, frames received from `Transport` are decoded and processed for
 * ACK/SYN/state transitions and delivery, while `Application` frames are
 * segmented/tracked for reliable delivery according to negotiated parameters.
 */
class Controller : public rogue::EnableSharedFromThis<rogue::protocols::rssi::Controller> {
    // Hard coded values
    static const uint8_t Version     = 1;
    static const uint8_t TimeoutUnit = 3;  // rssiTime * std::pow(10,-TimeoutUnit) = 3 = ms

    // Local parameters
    uint32_t locTryPeriod_;

    // Configurable parameters, requested by software
    uint8_t locMaxBuffers_;
    uint16_t locMaxSegment_;
    uint16_t locCumAckTout_;
    uint16_t locRetranTout_;
    uint16_t locNullTout_;
    uint8_t locMaxRetran_;
    uint8_t locMaxCumAck_;

    // Negotiated parameters
    uint8_t curMaxBuffers_;
    uint16_t curMaxSegment_;
    uint16_t curCumAckTout_;
    uint16_t curRetranTout_;
    uint16_t curNullTout_;
    uint8_t curMaxRetran_;
    uint8_t curMaxCumAck_;

    // Connection states
    enum States : uint32_t { StClosed = 0, StWaitSyn = 1, StSendSynAck = 2, StSendSeqAck = 3, StOpen = 4, StError = 5 };

    // Interfaces
    std::shared_ptr<rogue::protocols::rssi::Transport> tran_;
    std::shared_ptr<rogue::protocols::rssi::Application> app_;

    std::shared_ptr<rogue::Logging> log_;

    // Is server
    bool server_;

    // Receive tracking
    std::atomic<uint32_t> dropCount_;
    uint8_t nextSeqRx_;
    uint8_t lastAckRx_;
    std::atomic<bool> remBusy_;
    std::atomic<bool> locBusy_;

    // Application queue
    rogue::Queue<std::shared_ptr<rogue::protocols::rssi::Header>> appQueue_;

    // Sequence Out of Order ("OOO") queue
    std::map<uint8_t, std::shared_ptr<rogue::protocols::rssi::Header>> oooQueue_;

    // State queue
    rogue::Queue<std::shared_ptr<rogue::protocols::rssi::Header>> stQueue_;

    // Application tracking
    uint8_t lastSeqRx_;
    std::atomic<bool> haveSeqRx_;  // Latest contiguous sequence came from DATA/NULL, not SYN.
    std::atomic<uint8_t> ackSeqRx_;

    // State Tracking
    std::condition_variable stCond_;
    std::mutex stMtx_;
    uint32_t state_;
    struct timeval stTime_;
    std::atomic<uint32_t> downCount_;
    std::atomic<uint32_t> retranCount_;
    std::atomic<uint32_t> locBusyCnt_;
    std::atomic<uint32_t> remBusyCnt_;
    uint32_t locConnId_;
    uint32_t remConnId_;

    // Transmit tracking
    std::shared_ptr<rogue::protocols::rssi::Header> txList_[256];
    std::mutex txMtx_;
    uint8_t txListCount_;
    uint8_t lastAckTx_;
    uint8_t locSequence_;
    struct timeval txTime_;

    // Established recovery state, protected by txMtx_. Requests are retired
    // when a covering header is stamped, never when an older send completes.
    struct timeval rxTime_;
    bool duplicateAckPending_;
    uint8_t duplicateAck_;
    bool advertisedBusy_;

    // Held from header stamping through sendFrame() so frames reach the
    // transport in sequence and acknowledge order. Taken before txMtx_, which
    // is dropped before sendFrame() so an ack delivered by the transport
    // inside that call can still be processed. While open, the state thread
    // defers ACKs, NULLs and retransmissions behind an in-flight send so it
    // can still process a peer reset.
    std::mutex txSendMtx_;

    // Time values
    struct timeval retranToutD1_;    // retranTout_ / 1
    struct timeval tryPeriodD1_;     // TryPeriod   / 1
    struct timeval tryPeriodD4_;     // TryPeriod   / 4
    struct timeval cumAckToutD1_;    // cumAckTout_ / 1
    struct timeval cumAckToutD2_;    // cumAckTout_ / 2
    struct timeval nullToutD3_;      // nullTout_   / 3
    struct timeval nullToutD1_;      // receive silence
    struct timeval busyStatusTout_;  // min(retranTout_ / 2, nullTout_ / 3)
    struct timeval pollTout_;        // earliest recovery polling interval
    struct timeval zeroTme_;         // 0

    //! \cond INTERNAL
  protected:
    std::thread* thread_ = nullptr;
    std::atomic<bool> threadEn_{false};
    //! \endcond

  private:
    // Application frame transmit timeout
    struct timeval timeout_;

  public:
    /**
     * @brief Factory method to create an RSSI controller.
     *
     * @details
     * Parameter semantics are identical to the constructor; see `Controller()`
     * for endpoint wiring details.
     * This static factory is the preferred construction path when the object
     * is shared across Rogue graph connections or exposed to Python.
     * It returns `std::shared_ptr` ownership compatible with Rogue pointer typedefs.
     *
     * @param segSize Initial local maximum segment size.
     * @param tran Transport endpoint used for link traffic.
     * @param app Application endpoint used for payload traffic.
     * @param server True to run server-side handshake behavior.
     * @return Shared pointer to the created controller.
     */
    static std::shared_ptr<rogue::protocols::rssi::Controller> create(
        uint32_t segSize,
        std::shared_ptr<rogue::protocols::rssi::Transport> tran,
        std::shared_ptr<rogue::protocols::rssi::Application> app,
        bool server);

    /**
     * @brief Constructs an RSSI controller.
     *
     * @details
     * This constructor is a low-level C++ allocation path.
     * Prefer `create()` when shared ownership or Python exposure is required.
     *
     * @param segSize Initial local max segment size.
     * @param tran Transport endpoint used for link traffic.
     * @param app Application endpoint used for payload traffic.
     * @param server True to run the server-side handshake behavior.
     */
    Controller(uint32_t segSize,
               std::shared_ptr<rogue::protocols::rssi::Transport> tran,
               std::shared_ptr<rogue::protocols::rssi::Application> app,
               bool server);

    /** @brief Destroys the controller and stops background processing. */
    ~Controller();

    /** @brief Stops internal queues used by controller worker paths. */
    void stopQueue();

    /**
     * @brief Allocates a frame for transport-path transmission.
     * @param size Minimum payload size in bytes.
     * @return Allocated frame.
     */
    std::shared_ptr<rogue::interfaces::stream::Frame> reqFrame(uint32_t size);

    /**
     * @brief Processes a frame received from transport.
     * @param frame Input frame from transport endpoint.
     */
    void transportRx(std::shared_ptr<rogue::interfaces::stream::Frame> frame);

    /**
     * @brief Gets next frame to transmit from the application side.
     * @return Frame ready for transmit, or null when none is available.
     */
    std::shared_ptr<rogue::interfaces::stream::Frame> applicationTx();

    /**
     * @brief Processes a frame received from the application side.
     * @param frame Input frame from application endpoint.
     */
    void applicationRx(std::shared_ptr<rogue::interfaces::stream::Frame> frame);

    /**
     * @brief Returns whether the RSSI link is in open state.
     * @return True when connection state is open.
     */
    bool getOpen();

    /**
     * @brief Returns link down transition counter.
     * @return Number of times link entered down/closed state.
     */
    uint32_t getDownCount();

    /**
     * @brief Returns dropped-frame counter.
     * @return Number of dropped received frames.
     */
    uint32_t getDropCount();

    /**
     * @brief Returns retransmit counter.
     * @return Number of retransmitted frames.
     */
    uint32_t getRetranCount();

    /**
     * @brief Returns local busy state.
     * @return True when local endpoint is currently busy.
     */
    bool getLocBusy();

    /**
     * @brief Returns local busy event counter.
     * @return Number of local busy assertions.
     */
    uint32_t getLocBusyCnt();

    /**
     * @brief Returns remote busy state.
     * @return True when remote endpoint reports busy.
     */
    bool getRemBusy();

    /**
     * @brief Returns remote busy event counter.
     * @return Number of remote busy indications seen.
     */
    uint32_t getRemBusyCnt();

    /**
     * @brief Sets local connection retry period.
     * @param val Retry period in milliseconds (RSSI timeout units, see TimeoutUnit).
     */
    void setLocTryPeriod(uint32_t val);
    /**
     * @brief Gets local connection retry period.
     * @return Retry period in milliseconds (RSSI timeout units, see TimeoutUnit).
     */
    uint32_t getLocTryPeriod();

    /**
     * @brief Sets local max outstanding buffers parameter.
     * @param val Maximum outstanding buffers.
     */
    void setLocMaxBuffers(uint8_t val);
    /**
     * @brief Gets local max outstanding buffers parameter.
     * @return Maximum outstanding buffers.
     */
    uint8_t getLocMaxBuffers();

    /**
     * @brief Sets local max segment size.
     * @param val Segment size in bytes.
     */
    void setLocMaxSegment(uint16_t val);
    /**
     * @brief Gets local max segment size.
     * @return Segment size in bytes.
     */
    uint16_t getLocMaxSegment();

    /**
     * @brief Sets local cumulative ACK timeout.
     * @param val Timeout in protocol time units.
     */
    void setLocCumAckTout(uint16_t val);
    /**
     * @brief Gets local cumulative ACK timeout.
     * @return Timeout in protocol time units.
     */
    uint16_t getLocCumAckTout();

    /**
     * @brief Sets local retransmit timeout.
     * @param val Timeout in protocol time units.
     */
    void setLocRetranTout(uint16_t val);
    /**
     * @brief Gets local retransmit timeout.
     * @return Timeout in protocol time units.
     */
    uint16_t getLocRetranTout();

    /**
     * @brief Sets local null-segment timeout.
     * @param val Timeout in protocol time units.
     */
    void setLocNullTout(uint16_t val);
    /**
     * @brief Gets local null-segment timeout.
     * @return Timeout in protocol time units.
     */
    uint16_t getLocNullTout();

    /**
     * @brief Sets local max retransmit count.
     * @param val Maximum additional transmissions after the original send.
     */
    void setLocMaxRetran(uint8_t val);
    /**
     * @brief Gets local max retransmit count.
     * @return Maximum additional transmissions after the original send.
     */
    uint8_t getLocMaxRetran();

    /**
     * @brief Sets local max cumulative ACK interval.
     * @param val Maximum number of packets before cumulative ACK.
     */
    void setLocMaxCumAck(uint8_t val);
    /**
     * @brief Gets local max cumulative ACK interval.
     * @return Maximum number of packets before cumulative ACK.
     */
    uint8_t getLocMaxCumAck();

    /**
     * @brief Gets negotiated max outstanding buffers.
     * @return Negotiated max outstanding buffers.
     */
    uint8_t curMaxBuffers();
    /**
     * @brief Gets negotiated max segment size.
     * @return Negotiated segment size in bytes.
     */
    uint16_t curMaxSegment();
    /**
     * @brief Gets negotiated cumulative ACK timeout.
     * @return Negotiated timeout in protocol time units.
     */
    uint16_t curCumAckTout();
    /**
     * @brief Gets negotiated retransmit timeout.
     * @return Negotiated timeout in protocol time units.
     */
    uint16_t curRetranTout();
    /**
     * @brief Gets negotiated null-segment timeout.
     * @return Negotiated timeout in protocol time units.
     */
    uint16_t curNullTout();
    /**
     * @brief Gets negotiated max retransmit count.
     * @return Negotiated maximum additional transmissions after the original send.
     */
    uint8_t curMaxRetran();
    /**
     * @brief Gets negotiated max cumulative ACK interval.
     * @return Negotiated packets between cumulative ACKs.
     */
    uint8_t curMaxCumAck();

    /** @brief Resets runtime counters. */
    void resetCounters();

    /**
     * @brief Sets timeout in microseconds for frame transmits.
     * @param timeout Timeout in microseconds.
     */
    void setTimeout(uint32_t timeout);

    /** @brief Stops the RSSI connection and worker thread. */
    void stop();

    /** @brief Starts or restarts RSSI connection establishment. */
    void start();

  private:
    // Release retransmit headers, taking the GIL only when one wraps a
    // Python-owned frame. Must be called with txMtx_ released.
    void releaseHeaders(std::vector<std::shared_ptr<rogue::protocols::rssi::Header> >& heads);

    enum class TxMode { HandshakeOrReset, Data, Timer };

    // Returns false if DATA lacks an open link or window credit, or if a
    // timer ACK/NULL must wait for the next state thread pass.
    bool transportTx(std::shared_ptr<rogue::protocols::rssi::Header> head,
                     bool seqUpdate,
                     bool txReset,
                     TxMode mode = TxMode::HandshakeOrReset);

    // Method to retransmit a frame: 1 sent, 0 not due, -1 limit reached,
    // 2 due but left for the next pass because another send is in flight.
    int8_t retransmit(uint8_t id);

    // Retransmit decision for one tx slot: 1 due, 0 not due or peer busy,
    // -1 limit reached. Caller holds txMtx_.
    int8_t retranDue(const std::shared_ptr<rogue::protocols::rssi::Header>& head);

    /** Convert rssi time to time structure */
    static void convTime(struct timeval& tme, uint32_t rssiTime, uint32_t divisor = 1);

    void setRecoveryTimeouts();
    void stampStatus(const std::shared_ptr<rogue::protocols::rssi::Header>& head);

    /** Helper function to determine if time has elapsed in current state */
    static bool timePassed(struct timeval& lastTime, struct timeval& tme);

    /** Thread background */
    void runThread();

    /** Closed/Waiting for Syn */
    struct timeval& stateClosedWait();

    /** Send syn ack */
    struct timeval& stateSendSynAck();

    /** Send sequence ack */
    struct timeval& stateSendSeqAck();

    /** Open state */
    struct timeval& stateOpen();

    /** Error state */
    struct timeval& stateError();
};

// Convenience
typedef std::shared_ptr<rogue::protocols::rssi::Controller> ControllerPtr;

}  // namespace rssi
}  // namespace protocols
};  // namespace rogue

#endif
