/**
  * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description:
 *      Rogue ZMQ Control Interface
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
#ifndef __ROGUE_ZMQ_CLIENT_H__
#define __ROGUE_ZMQ_CLIENT_H__
#include "rogue/Directives.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "rogue/Logging.h"

#ifndef NO_PYTHON
    #include <boost/python.hpp>
#endif

namespace rogue {
namespace interfaces {

/**
 * @brief ZeroMQ client for Rogue control and update messaging.
 *
 * @details
 * `ZmqClient` connects to a `ZmqServer` endpoint and supports two operating
 * modes selected by `doString`:
 * - Binary mode (`doString == false`): subscribes to update messages and uses
 *   request/reply for binary RPC payloads.
 * - String mode (`doString == true`): uses a string request/reply endpoint for
 *   high-level display/value operations.
 *
 * In binary mode, a background thread receives publish updates and dispatches
 * them to `doUpdate()`.
 */
class ZmqClient {
    void* zmqCtx_ = nullptr;
    void* zmqSub_ = nullptr;
    void* zmqReq_ = nullptr;

    // Logger instance.
    std::shared_ptr<rogue::Logging> log_;

    // Warn/poll period in milliseconds (drives ZMQ_RCVTIMEO).
    // While retrying, the receive loop logs its first warning once the
    // accumulated wait reaches one second. Subsequent warnings occur when
    // the whole-second wait counter advances by at least 30 seconds.
    // Reaching the failure deadline takes precedence over logging a retry warning.
    uint32_t timeout_;

    // Absolute wait deadline in milliseconds. Once the accumulated wait reaches
    // failTime_ the recv loop throws. 0 means no deadline (retry forever),
    // preserving the pre-#1236 contract that pysmurf and other downstream
    // callers rely on.
    uint32_t failTime_;

    // Shutdown sentinel. stop() sets this so an in-flight forever loop
    // (failTime_ == 0) throws out of send()/sendString() instead of blocking
    // teardown.
    std::atomic<bool> stopping_{false};

    //! \cond INTERNAL
  protected:
    std::thread* thread_ = nullptr;
    std::atomic<bool> threadEn_{false};
    //! \endcond

  private:
    bool running_ = false;

    // True when operating in string request mode.
    bool doString_;

    // Mutex serializing the ZMQ_REQ socket's send/recv cycle.
    std::mutex reqLock_;

    void runThread();

  public:
    /**
     * @brief Creates a ZeroMQ client.
     *
     * @details
     * Parameter semantics are identical to the constructor; see `ZmqClient()`
     * for socket setup behavior details.
     * This static factory is the preferred construction path when the object
     * is shared across Rogue graph connections or exposed to Python.
     * It returns `std::shared_ptr` ownership compatible with Rogue pointer typedefs.
     *
     * @param addr Server bind address or host.
     * @param port Base server port.
     * @param doString `true` for string request mode, `false` for binary mode.
     * @return Shared pointer to the created client.
     */
    static std::shared_ptr<rogue::interfaces::ZmqClient> create(const std::string& addr, uint16_t port, bool doString);

    /** @brief Registers Python bindings for this class. */
    static void setup_python();

    /**
     * @brief Constructs a ZeroMQ client and connects sockets.
     *
     * @details
     * This constructor is a low-level C++ allocation path.
     * Prefer `create()` when shared ownership or Python exposure is required.
     *
     * @param addr Server bind address or host.
     * @param port Base server port.
     * @param doString `true` for string request mode, `false` for binary mode.
     */
    ZmqClient(const std::string& addr, uint16_t port, bool doString);

    /** @brief Destroys client and stops background activity. */
    virtual ~ZmqClient();

    /**
     * @brief Sets request timeout behavior.
     *
     * @details
     * The receive loop in `send()` / `sendString()` wakes every `warnTime`
     * milliseconds. While retrying, the receive loop logs its first warning
     * once the accumulated wait reaches one second. Subsequent warnings occur
     * when the whole-second wait counter advances by at least 30 seconds.
     * Reaching the failure deadline takes precedence over logging a retry warning.
     *
     * When the accumulated wait reaches a nonzero `failTime`, the loop
     * throws `rogue::GeneralError`. `failTime == 0` (default) installs no
     * deadline and retries forever, preserving the historic contract that
     * downstream callers (notably `pysmurf`) rely on. Use `failTime == warnTime`
     * to fail on the first timeout.
     *
     * @param warnTime Warn/poll period in milliseconds (ZMQ_RCVTIMEO). Must be
     *                 greater than 0; a value of 0 throws `rogue::GeneralError`.
     * @param failTime Absolute wait deadline in milliseconds. `0` (default)
     *                 means no deadline (retry forever).
     */
    void setTimeout(uint32_t warnTime, uint32_t failTime = 0);

    // Reject legacy (msecs, waitRetry[, maxRetries]) calls at compile time: a
    // bool argument would otherwise implicitly convert to uint32_t and silently
    // set failTime = 1 ms. Stale C++ callers get a compile error instead. The
    // Python binding rejects bools at runtime via the setTimeoutPy wrapper.
    void setTimeout(uint32_t warnTime, bool failTime) = delete;
    void setTimeout(uint32_t warnTime, bool waitRetry, uint32_t maxRetries) = delete;

    /**
     * @brief Sends a string-mode request.
     * @param path Rogue node path.
     * @param attr Attribute or operation name.
     * @param arg Optional argument string.
     * @return Server response string.
     */
    std::string sendString(const std::string& path, const std::string& attr, const std::string& arg);

    /**
     * @brief Reads display-formatted value at a path (string mode).
     * @param path Rogue node path.
     * @return Display-formatted value.
     */
    std::string getDisp(const std::string& path);

    /**
     * @brief Writes display-formatted value at a path (string mode).
     * @param path Rogue node path.
     * @param value Value string to apply.
     */
    void setDisp(const std::string& path, const std::string& value);

    /**
     * @brief Executes callable node at path (string mode).
     * @param path Rogue node path.
     * @param arg Optional argument string.
     * @return Callable result as string.
     */
    std::string exec(const std::string& path, const std::string& arg = "");

    /**
     * @brief Reads compact value display at a path (string mode).
     * @param path Rogue node path.
     * @return Value display string.
     */
    std::string valueDisp(const std::string& path);

#ifndef NO_PYTHON
    /**
     * @brief Sends binary request payload and receives binary response.
     * @param data Python object exposing a readable buffer.
     * @return Response bytes as a Python bytes-like object.
     */
    boost::python::object send(boost::python::object data);

    /**
     * @brief Handles async update payloads received on subscriber socket.
     * @param data Update payload as Python object.
     */
    virtual void doUpdate(boost::python::object data);
#endif

    /** @brief Stops client sockets and background thread. */
    void stop();
};
typedef std::shared_ptr<rogue::interfaces::ZmqClient> ZmqClientPtr;

#ifndef NO_PYTHON

/**
 * @brief Python-overridable wrapper for `ZmqClient`.
 */
class ZmqClientWrap : public rogue::interfaces::ZmqClient, public boost::python::wrapper<rogue::interfaces::ZmqClient> {
  public:
    /**
     * @brief Constructs a ZeroMQ client and connects sockets.
     *
     * @details
     * Python subclasses of `rogue.interfaces.ZmqClient` can override
     * `_doUpdate()` to handle subscription updates.
     *
     * @param addr Server bind address or host.
     * @param port Base server port.
     * @param doString `true` for string request mode, `false` for binary mode.
     */
    ZmqClientWrap(const std::string& addr, uint16_t port, bool doString);

    /**
     * @brief Handles an update message from the subscription path.
     * @details
     * Invokes the overridden `_doUpdate()` Python method when present, then
     * calls the base-class `ZmqClient::doUpdate()` implementation.
     * @param data Update payload as a Python object.
     */
    void doUpdate(boost::python::object data);

    /**
     * @brief Calls base-class `doUpdate()` implementation.
     * @details
     * Default Boost.Python fallback for `_doUpdate()` when no Python override
     * is provided.
     * @param data Update payload as a Python object.
     */
    void defDoUpdate(boost::python::object data);
};

typedef std::shared_ptr<rogue::interfaces::ZmqClientWrap> ZmqClientWrapPtr;
#endif
}  // namespace interfaces
}  // namespace rogue

#endif
