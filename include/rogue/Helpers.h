/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description:
 * Helper functions for Rogue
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
#ifndef __ROGUE_HELPERS_H__
#define __ROGUE_HELPERS_H__
#include "rogue/Directives.h"

#include <stdint.h>
#include <sys/time.h>

#include <cstdlib>

// Connect stream
/** @brief Connect a stream master to a downstream stream slave. */
#define rogueStreamConnect(src, dst) src->addSlave(dst);

// Add stream tap, DEPRECATED
/** @brief Deprecated alias for `rogueStreamConnect`. */
#define rogueStreamTap(src, dst) src->addSlave(dst);

// Connect stream bi-directionally
/** @brief Connect two stream endpoints in both directions. */
#define rogueStreamConnectBiDir(devA, devB) \
    devA->addSlave(devB);                   \
    devB->addSlave(devA);

// Connect memory bus
/** @brief Connect a memory master to a memory slave. */
#define rogueBusConnect(src, dst) src->setSlave(dst);

// Global default timeout value
/** @brief Default timeout in microseconds used by Rogue helper APIs. */
#define ROGUE_DEFAULT_TIMEOUT 1000000

namespace rogue {

/**
 * @brief Converts a millisecond interval to microseconds before subdivision.
 * @param milliseconds Full interval in milliseconds.
 * @param divisor Nonzero divisor applied after conversion.
 * @return Rounded-down microseconds, clamped to one for a positive interval.
 */
constexpr uint64_t timerMicroseconds(uint32_t milliseconds, uint32_t divisor) {
    const uint64_t value = static_cast<uint64_t>(milliseconds) * 1000 / divisor;
    return milliseconds != 0 && value == 0 ? 1 : value;
}

/**
 * @brief Returns Rogue default timeout as a `timeval`.
 * @param tout Output `timeval` populated from `ROGUE_DEFAULT_TIMEOUT`.
 */
inline void defaultTimeout(struct timeval& tout) {
    div_t divResult = div(ROGUE_DEFAULT_TIMEOUT, 1000000);
    tout.tv_sec     = divResult.quot;
    tout.tv_usec    = divResult.rem;
}
}  // namespace rogue

#endif
