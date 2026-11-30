/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description:
 * Compiles and exercises the C++ Hub example that
 * docs/src/memory_interface/hub.rst literalincludes, so the published snippet
 * cannot drift away from the Hub, Master, and Transaction APIs. A small fake of
 * the paged downstream block checks that one upstream access becomes the
 * documented address/data register sequence and that downstream errors are
 * forwarded upstream.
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

#include <cstring>
#include <map>
#include <memory>
#include <string>

#include "doctest/doctest.h"
#include "examples/hub_translation.h"
#include "rogue/interfaces/memory/Constants.h"
#include "rogue/interfaces/memory/Master.h"
#include "rogue/interfaces/memory/Slave.h"
#include "rogue/interfaces/memory/Transaction.h"

namespace {

// Models the hardware block the documented hub drives: an address register at
// 0x100, a write-data register at 0x104, and a read-data register at 0x108,
// backed by a page map. Any other access is an error so a wrong downstream
// address fails loudly.
class PagedSlave : public rim::Slave {
  public:
    PagedSlave() : rim::Slave(4, 4), page(0) {}

    void doTransaction(rim::TransactionPtr tran) override {
        auto lock = tran->lock();

        if (!failWith.empty()) {
            tran->errorStr(failWith);
            return;
        }

        const bool isWrite = (tran->type() == rim::Write || tran->type() == rim::Post);
        if (tran->size() != 4) {
            tran->error("unexpected downstream size %u", tran->size());
            return;
        }

        uint32_t value = 0;
        switch (tran->address()) {
            case 0x100:
                if (!isWrite) break;
                std::memcpy(&page, tran->begin(), sizeof(page));
                tran->done();
                return;
            case 0x104:
                if (!isWrite) break;
                std::memcpy(&value, tran->begin(), sizeof(value));
                memory[page] = value;
                tran->done();
                return;
            case 0x108:
                if (isWrite) break;
                value = memory[page];
                std::memcpy(tran->begin(), &value, sizeof(value));
                tran->done();
                return;
            default:
                break;
        }
        tran->error("unexpected downstream access: address 0x%lx type %u", tran->address(), tran->type());
    }

    std::map<uint32_t, uint32_t> memory;
    uint32_t page;
    std::string failWith;
};

struct DocumentedHub {
    DocumentedHub() : slave(std::make_shared<PagedSlave>()), hub(MyHub::create()), master(rim::Master::create()) {
        hub->setSlave(slave);
        master->setSlave(hub);
        master->setTimeout(2000000);  // 2 s
    }

    std::shared_ptr<PagedSlave> slave;
    MyHub::Ptr hub;
    rim::MasterPtr master;
};

}  // namespace

TEST_CASE("Documented C++ hub example stages a write and reads it back") {
    DocumentedHub fixture;
    constexpr uint64_t kAddress = 0x200;
    uint32_t written            = 0xCAFE1234U;

    uint32_t id = fixture.master->reqTransaction(kAddress, sizeof(written), &written, rim::Write);
    fixture.master->waitTransaction(id);
    REQUIRE(fixture.master->getError().empty());

    CHECK_EQ(fixture.slave->page, kAddress);
    REQUIRE_EQ(fixture.slave->memory.count(kAddress), 1U);
    CHECK_EQ(fixture.slave->memory[kAddress], written);

    uint32_t read = 0;
    id            = fixture.master->reqTransaction(kAddress, sizeof(read), &read, rim::Read);
    fixture.master->waitTransaction(id);
    REQUIRE(fixture.master->getError().empty());
    CHECK_EQ(read, written);
}

TEST_CASE("Documented C++ hub example forwards downstream errors upstream") {
    DocumentedHub fixture;
    fixture.slave->failWith = "paged block offline";

    uint32_t value = 1;
    uint32_t id    = fixture.master->reqTransaction(0x200, sizeof(value), &value, rim::Write);
    fixture.master->waitTransaction(id);

    CHECK_NE(fixture.master->getError().find("paged block offline"), std::string::npos);
}
