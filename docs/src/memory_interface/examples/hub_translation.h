/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description:
 * Memory hub example: a C++ Hub that translates each upstream Transaction into
 * staged address/data register operations on a paged downstream memory block.
 * This file is included into docs/src/memory_interface/hub.rst and is compiled
 * and exercised by tests/cpp/memory/test_docs_hub_example.cpp.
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
#ifndef __ROGUE_DOCS_MEMORY_INTERFACE_HUB_TRANSLATION_H__
#define __ROGUE_DOCS_MEMORY_INTERFACE_HUB_TRANSLATION_H__

#include <stdint.h>

#include <array>
#include <memory>
#include <mutex>
#include <string>

#include "rogue/interfaces/memory/Constants.h"
#include "rogue/interfaces/memory/Hub.h"
#include "rogue/interfaces/memory/Transaction.h"

namespace rim = rogue::interfaces::memory;

class MyHub : public rim::Hub {
  public:
    using Ptr = std::shared_ptr<MyHub>;
    static Ptr create() {
        return std::make_shared<MyHub>();
    }

    // Offset 0 relative to the parent. The non-zero min/max transaction sizes
    // make this Hub the root of its own address space, with upstream
    // transactions fixed at 4 bytes.
    MyHub() : rim::Hub(0, 4, 4) {}

    // The paged protocol below is not safe for overlapping transactions,
    // so serialize access through the Hub.
    std::mutex lock_;

    void doTransaction(rim::TransactionPtr tran) override {
        std::lock_guard<std::mutex> lock(lock_);
        auto tranLock = tran->lock();

        uint32_t tid;
        std::array<uint8_t, 4> addrBytes{};

        // The address seen by the Hub is relative to its upstream window.
        const uint32_t addr = static_cast<uint32_t>(tran->address());
        addrBytes[0]        = static_cast<uint8_t>((addr >> 0) & 0xFF);
        addrBytes[1]        = static_cast<uint8_t>((addr >> 8) & 0xFF);
        addrBytes[2]        = static_cast<uint8_t>((addr >> 16) & 0xFF);
        addrBytes[3]        = static_cast<uint8_t>((addr >> 24) & 0xFF);

        // Clear any previous downstream error state.
        clearError();

        // Program the downstream address register at offset 0x100. Downstream
        // requests are relative to the parent of this Hub, so build them from
        // the local offset rather than the full address.
        tid = reqTransaction(getOffset() + 0x100, 4, addrBytes.data(), rim::Write);
        waitTransaction(tid);
        if (getError() != "") {
            tran->errorStr(getError());
            return;
        }

        if (tran->type() == rim::Write || tran->type() == rim::Post) {
            // Handle write and posted-write requests by staging the write data
            // into the downstream data register at offset 0x104.
            tid = reqTransaction(getOffset() + 0x104, tran->size(), tran->begin(), rim::Write);
            waitTransaction(tid);

            if (getError() != "") {
                tran->errorStr(getError());
            } else {
                tran->done();
            }
        } else {
            // Handle read and verify-read requests by pulling data from the
            // downstream read-data register at offset 0x108.
            tid = reqTransaction(getOffset() + 0x108, tran->size(), tran->begin(), rim::Read);
            waitTransaction(tid);

            if (getError() != "") {
                tran->errorStr(getError());
            } else {
                tran->done();
            }
        }
    }
};

#endif
