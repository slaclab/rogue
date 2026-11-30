/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description:
 *   RoCEv2 Server Class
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

#ifndef __ROGUE_PROTOCOLS_ROCEV2_SERVER_H__
#define __ROGUE_PROTOCOLS_ROCEV2_SERVER_H__
#include "rogue/Directives.h"

#include <infiniband/verbs.h>
#include <stdint.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "rogue/interfaces/stream/Frame.h"
#include "rogue/interfaces/stream/Master.h"
#include "rogue/interfaces/stream/Pool.h"
#include "rogue/interfaces/stream/Slave.h"
#include "rogue/protocols/rocev2/Core.h"

namespace rogue {
namespace protocols {
namespace rocev2 {

class Server : public rogue::protocols::rocev2::Core,
               public rogue::interfaces::stream::Master,
               public rogue::interfaces::stream::Slave {
  private:
    // -----------------------------------------------------------------------
    // ibverbs resources
    // -----------------------------------------------------------------------
    struct ibv_cq*           cq_;
    struct ibv_qp*           qp_;
    struct ibv_mr*           mr_;
    struct ibv_comp_channel* comp_channel_;  // event-driven CQ notification channel

    // Contiguous slab — subdivided into numBufs_ fixed-size slots.
    // Registered with the HCA once; never copied from.
    uint8_t*  slab_;
    uint32_t  slabSize_;
    uint32_t  numBufs_;
    uint32_t  bufSize_;       // == maxPayload_ (no GRH on RC)

    // -----------------------------------------------------------------------
    // Host-side RC parameters.  All initialized to 0 in the member-init list
    // so an early throw inside the ctor body cannot leave a reader of the
    // getters (e.g. a getXxx() hooked into a LocalVariable's localGet in the
    // failed-construction propagation path) observing indeterminate values.
    // Real values are written inside the ctor body as each ibverbs stage
    // completes successfully.
    // -----------------------------------------------------------------------
    uint32_t hostQpn_;
    uint8_t  hostGid_[16];
    uint32_t hostRqPsn_;
    uint32_t hostSqPsn_;
    uint64_t mrAddr_;
    uint32_t mrRkey_;

    // FPGA GID — set by setFpgaGid() before completeConnection()
    uint8_t  fpgaGid_[16];

    // -----------------------------------------------------------------------
    // Receive thread
    // -----------------------------------------------------------------------
    std::thread*      thread_;
    std::atomic<bool> threadEn_;

    // Self-pipe used to break the receive thread out of its blocking select()
    // for prompt, sleepless shutdown. stop() writes one byte to wakeFd_[1];
    // runThread() selects on wakeFd_[0]. Both ends are non-blocking.
    int wakeFd_[2];

    // Serializes ibverbs resource teardown against deferred buffer re-posts.
    std::mutex resourcesMtx_;

    // Intentional shadow: both Core and stream::Slave expose a `log_` member,
    // so any unqualified `log_` from inside Server would otherwise be
    // ambiguous.  Declaring our own `log_` here consolidates both names onto
    // Server's "rocev2.Server" logger (assigned in the Server ctor) and
    // silences the multiple-inheritance ambiguity.
    std::shared_ptr<rogue::Logging> log_;

    // RX counters
    std::atomic<uint64_t> frameCount_;
    std::atomic<uint64_t> byteCount_;

    void postRecvWr(uint32_t slot);
    void runThread(std::weak_ptr<int> lockPtr);

    // Process one receive completion (decode immediate, wrap zero-copy buffer,
    // forward downstream). On IBV_WC_WR_FLUSH_ERR it clears threadEn_ so the
    // poll/drain loop in runThread() exits.
    void processCompletion(struct ibv_wc& wc);

    // Releases the external ibverbs resources owned by Server (QP, CQ,
    // comp-channel, MR registration, wake pipe) in reverse allocation order.
    // Idempotent.  Does NOT free the RX slab: that is this Pool's buffer backing
    // and lives with the Server object (freed in ~Server, mirroring
    // ris::Pool::~Pool), so a zero-copy Buffer still held downstream is never
    // stranded.  Resource teardown is serialized with postRecvWr() so deferred
    // buffer returns cannot use a QP or MR while it is being destroyed.  The
    // failed-construction path frees the slab explicitly.
    void cleanupResources();

  protected:
    // -----------------------------------------------------------------------
    // Zero-copy hook — called by Buffer::~Buffer() when the last downstream
    // reference to a frame is released.  Re-posts the slab slot to the QP.
    // The slot index is encoded in the lower 24 bits of meta.  May run
    // concurrently with stop(): postRecvWr() validates the QP and MR and posts
    // the WR under resourcesMtx_, the same lock cleanupResources() holds while
    // destroying them, so the re-post either lands before teardown or is
    // skipped.
    // -----------------------------------------------------------------------
    void retBuffer(uint8_t* data, uint32_t meta, uint32_t rawSize) override;

  public:
    static std::shared_ptr<rogue::protocols::rocev2::Server> create(
        const std::string& deviceName,
        uint8_t            ibPort,
        uint8_t            gidIndex,
        uint32_t           maxPayload   = DefaultMaxPayload,
        uint32_t           rxQueueDepth = DefaultRxQueueDepth);

    Server(const std::string& deviceName,
           uint8_t            ibPort,
           uint8_t            gidIndex,
           uint32_t           maxPayload,
           uint32_t           rxQueueDepth);

    ~Server();

    /**
     * @brief Stops the receive thread and releases external ibverbs resources.
     *
     * @details
     * Before calling `stop()`, callers must ensure that `completeConnection()`
     * and any other public operations using the Server's ibverbs resources have
     * completed and that no new ones can begin.  Deferred returns from
     * previously issued zero-copy buffers may overlap `stop()`; their receive-WR
     * re-posts are serialized against QP/MR teardown internally.
     *
     * The RX slab remains valid until destruction so retained zero-copy buffers
     * do not reference freed memory after `stop()`.
     */
    void stop();

    void setFpgaGid(const std::string& gidBytes);

    // Single-use bring-up: moves the QP INIT -> RTR -> RTS and starts the
    // receive thread.  Throws rogue::GeneralError if called after stop() has
    // released the QP and MR.
    //
    // minRnrTimer: IB spec RNR timer code embedded in RNR NAK packets.
    //   1=0.01ms  14=1.28ms  18=5.12ms  22=20.48ms  31=491.52ms
    void completeConnection(uint32_t fpgaQpn,
                            uint32_t fpgaRqPsn,
                            uint32_t pmtu        = 5,
                            uint32_t minRnrTimer = 1);

    uint32_t    getQpn()        const { return hostQpn_; }
    std::string getGid()        const;
    uint32_t    getRqPsn()      const { return hostRqPsn_; }
    uint32_t    getSqPsn()      const { return hostSqPsn_; }
    uint64_t    getMrAddr()     const { return mrAddr_; }
    uint32_t    getMrRkey()     const { return mrRkey_; }
    uint64_t    getFrameCount() const { return frameCount_.load(); }
    uint64_t    getByteCount()  const { return byteCount_.load(); }

    void acceptFrame(rogue::interfaces::stream::FramePtr frame) override;

    static void setup_python();
};

typedef std::shared_ptr<rogue::protocols::rocev2::Server> ServerPtr;

}  // namespace rocev2
}  // namespace protocols
}  // namespace rogue

#endif
