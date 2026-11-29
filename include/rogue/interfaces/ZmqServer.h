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
#ifndef __ROGUE_ZMQ_SERVER_H__
#define __ROGUE_ZMQ_SERVER_H__
#include "rogue/Directives.h"

#include <atomic>
#include <memory>
#include <string>
#include <thread>

#include "rogue/Logging.h"

#ifndef NO_PYTHON
    #include <boost/python.hpp>
#endif

namespace rogue {
namespace interfaces {

/**
 * @brief ZeroMQ server for Rogue control, request/reply, and publish updates.
 *
 * @details
 * `ZmqServer` exposes three sockets:
 * - Publish socket on `basePort` for asynchronous update messages.
 * - Binary request/reply socket on `basePort + 1`.
 * - String request/reply socket on `basePort + 2`.
 *
 * `start()` binds sockets and launches worker threads for binary and string
 * request handling. If constructed with `port == 0`, the server scans for an
 * available base port starting at `9099` in increments of 4.
 */
class ZmqServer {
    void* zmqCtx_ = nullptr;
    void* zmqPub_ = nullptr;
    void* zmqRep_ = nullptr;
    void* zmqStr_ = nullptr;

    //! \cond INTERNAL
  protected:
    std::thread* rThread_ = nullptr;
    std::thread* sThread_ = nullptr;
    std::atomic<bool> threadEn_{false};
    //! \endcond

  private:
    // Bind address and base port configuration.
    std::string addr_;
    uint16_t basePort_;

    // Logger instance.
    std::shared_ptr<rogue::Logging> log_;

    void runThread();
    void strThread();

    bool tryConnect();

  public:
    /**
     * @brief Creates a ZeroMQ server.
     *
     * @details
     * Parameter semantics are identical to the constructor; see `ZmqServer()`
     * for bind/setup behavior details.
     * This static factory is the preferred construction path when the object
     * is shared across Rogue graph connections or exposed to Python.
     * It returns `std::shared_ptr` ownership compatible with Rogue pointer typedefs.
     *
     * @param addr Bind address/interface.
     * @param port Base port. Use `0` for auto-allocation.
     * @return Shared pointer to the created server.
     */
    static std::shared_ptr<rogue::interfaces::ZmqServer> create(const std::string& addr, uint16_t port);

    /** @brief Registers Python bindings for this class. */
    static void setup_python();

    /**
     * @brief Constructs a ZeroMQ server.
     *
     * @details
     * This constructor is a low-level C++ allocation path.
     * Prefer `create()` when shared ownership or Python exposure is required.
     *
     * @param addr Bind address/interface.
     * @param port Base port. Use `0` for auto-allocation.
     */
    ZmqServer(const std::string& addr, uint16_t port);

    /** @brief Destroys server and stops worker threads/sockets. */
    virtual ~ZmqServer();

#ifndef NO_PYTHON
    /**
     * @brief Publishes an update payload on the publish socket.
     * @param data Python object exposing a readable buffer.
     */
    void publish(boost::python::object data);

    /**
     * @brief Handles one binary request payload.
     * @param data Request payload as Python object.
     * @return Response payload as Python object.
     */
    virtual boost::python::object doRequest(boost::python::object data);
#endif

    /**
     * @brief Handles one string request payload.
     * @param data Request payload string.
     * @return Response payload string.
     */
    virtual std::string doString(const std::string& data);

    /**
     * @brief Returns currently bound base port.
     * @return Base port number.
     */
    uint16_t port();

    /** @brief Stops server threads and closes sockets. */
    void stop();

    /** @brief Starts server, binds sockets, and launches worker threads. */
    void start();
};
typedef std::shared_ptr<rogue::interfaces::ZmqServer> ZmqServerPtr;

#ifndef NO_PYTHON

/**
 * @brief Python-overridable wrapper for `ZmqServer`.
 */
class ZmqServerWrap : public rogue::interfaces::ZmqServer, public boost::python::wrapper<rogue::interfaces::ZmqServer> {
  public:
    /**
     * @brief Constructs a ZeroMQ server.
     *
     * @details
     * This is the constructor behind the Python `rogue.interfaces.ZmqServer`
     * class. It behaves like the `ZmqServer` constructor and additionally lets
     * Python subclasses override `doRequest()` and `doString()`.
     *
     * @param addr Bind address/interface.
     * @param port Base port. Use `0` for auto-allocation.
     */
    ZmqServerWrap(std::string addr, uint16_t port);

    /**
     * @brief Processes a Python-object request message.
     * @details
     * Invokes the overridden `_doRequest()` Python method when present. If no
     * override is provided (or override dispatch falls through), the base-class
     * `ZmqServer::doRequest()` implementation is used.
     * @param data Request payload as a Python object.
     * @return Response payload as a Python object.
     */
    boost::python::object doRequest(boost::python::object data);

    /**
     * @brief Calls base-class `doRequest()` implementation.
     * @details
     * Default Boost.Python fallback for `_doRequest()` when no Python override
     * is provided.
     * @param data Request payload as a Python object.
     * @return Response payload as a Python object.
     */
    boost::python::object defDoRequest(boost::python::object data);

    /**
     * @brief Processes a string request message.
     * @details
     * Invokes the overridden `_doString()` Python method when present. If no
     * override is provided (or override dispatch falls through), the base-class
     * `ZmqServer::doString()` implementation is used.
     * @param data Request string payload.
     * @return Response string payload.
     */
    std::string doString(const std::string& data);

    /**
     * @brief Calls base-class `doString()` implementation.
     * @details
     * Default Boost.Python fallback for `_doString()` when no Python override
     * is provided.
     * @param data Request string payload.
     * @return Response string payload.
     */
    std::string defDoString(const std::string& data);
};

typedef std::shared_ptr<rogue::interfaces::ZmqServerWrap> ZmqServerWrapPtr;
#endif
}  // namespace interfaces
}  // namespace rogue

#endif
