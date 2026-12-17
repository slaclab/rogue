/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description:
 * Stream source and sink for the custom PyRogue Device walkthrough.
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
#include "rogue/Directives.h"

#include <stdint.h>

#include <atomic>
#include <memory>

#include "rogue/GeneralError.h"
#include "rogue/interfaces/stream/Frame.h"
#include "rogue/interfaces/stream/FrameIterator.h"
#include "rogue/interfaces/stream/FrameLock.h"
#include "rogue/interfaces/stream/Master.h"
#include "rogue/interfaces/stream/Slave.h"

namespace ris = rogue::interfaces::stream;

// PyRogue can poll the counters while another thread sends a frame.
class MyCustomMaster : public ris::Master {
    std::atomic<uint32_t> frameSize_{0};
    std::atomic<uint64_t> frames_{0};
    std::atomic<uint64_t> bytes_{0};

  public:
    uint32_t getFrameSize() const { return frameSize_; }
    void setFrameSize(uint32_t size) { frameSize_ = size; }
    uint64_t getFrameCount() const { return frames_; }
    uint64_t getTotalBytes() const { return bytes_; }

    void myFrameGen() {
        const uint32_t size = frameSize_;
        if (size == 0) throw rogue::GeneralError::create("myFrameGen", "Set FrameSize before generating a frame");

        auto frame = reqFrame(size, true);
        {
            auto lock = frame->lock();
            frame->setPayload(size);
            uint8_t value = 0;
            for (auto it = frame->begin(); it != frame->end(); ++it) *it = value++;
        }

        // The receiver locks the same frame, so release our lock before sending.
        sendFrame(frame);
        bytes_ += size;
        ++frames_;
    }
};

class MyCustomSlave : public ris::Slave {
    std::atomic<uint64_t> frames_{0};
    std::atomic<uint64_t> bytes_{0};

  public:
    void acceptFrame(ris::FramePtr frame) override {
        auto lock = frame->lock();
        bytes_ += frame->getPayload();
        ++frames_;
    }

    uint64_t getFrameCount() const { return frames_; }
    uint64_t getTotalBytes() const { return bytes_; }
};

#ifndef NO_PYTHON
#include <boost/python.hpp>
namespace bp = boost::python;

BOOST_PYTHON_MODULE(MyModule) {
    bp::class_<MyCustomMaster, std::shared_ptr<MyCustomMaster>, bp::bases<ris::Master>, boost::noncopyable>(
        "MyCustomMaster", bp::init<>())
        .def("getFrameSize", &MyCustomMaster::getFrameSize)
        .def("setFrameSize", &MyCustomMaster::setFrameSize)
        .def("getFrameCount", &MyCustomMaster::getFrameCount)
        .def("getTotalBytes", &MyCustomMaster::getTotalBytes)
        .def("myFrameGen", &MyCustomMaster::myFrameGen);
    bp::implicitly_convertible<std::shared_ptr<MyCustomMaster>, ris::MasterPtr>();

    bp::class_<MyCustomSlave, std::shared_ptr<MyCustomSlave>, bp::bases<ris::Slave>, boost::noncopyable>(
        "MyCustomSlave", bp::init<>())
        .def("getFrameCount", &MyCustomSlave::getFrameCount)
        .def("getTotalBytes", &MyCustomSlave::getTotalBytes);
    bp::implicitly_convertible<std::shared_ptr<MyCustomSlave>, ris::SlavePtr>();
}
#endif
