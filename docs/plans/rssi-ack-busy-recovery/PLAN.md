# Rogue RSSI recovery

## Scope and branch

`rssi-ack-busy-recovery` builds on R1 `rssi-null-window-credit` at `fa36e8f17`,
including PR 1559 send ordering. The user authorized committing and pushing
this recovery checkpoint before continuing qualification. This is R2 in the
coordinated SURF/Rogue PR split; retain R1 as its foundation.

The implementation follows SURF
`docs/plans/rssi-ack-busy-recovery/q06-contract.md`. Maintained behavior is
documented in [the RSSI guide](../../src/built_in_modules/protocols/rssi/index.rst)
and [native test notes](../../../tests/cpp/protocols/rssi/README.md).

## Implemented behavior

- Established DATA/NULL/ACK framing, reverse ACK and forward sequence admission
  precede ACK retirement, BUSY and receive-liveness side effects. Header checking
  rejects unsupported flags, combined control types and control payload.
- Existing future/retained OOO buffering is preserved. Only the latest
  contiguous DATA/NULL duplicate receives new recognition; a SYN sequence is
  not treated as a DATA duplicate. Unknown-old policy is not broadened.
- Covered duplicate requests persist until a covering outgoing header is
  stamped. Header completion cannot clear requests received during that send.
  The delivered application frontier is atomic; undelivered DATA is not ACKed.
- Both roles send independent current status at N/3 while clear and
  min(R/2,N/3) while locally BUSY, and close after N of accepted-RX silence.
  ACK-only reception creates no reply obligation and does not postpone TX
  status. Rejected segments cannot maintain liveness.
- Only a clear client with an empty TX window can send NULL. Every other
  periodic status is ACK-only, including a server, BUSY or spare credit with
  retained DATA. Eligibility is rechecked under both send/admission locks.
- Real accepted remote BUSY-to-clear gives survivors a fresh R without changing
  their budgets. Unchanged clear status and partial ACK preserve survivor
  budgets. Limits count additional sends; zero means no retry, and the final
  allowed retry receives a full R response interval.
- Full millisecond intervals convert to microseconds before subdivision. The
  production constexpr helper is checked at 1ms/3=333us, 1ms/2=500us, positive
  sub-tick clamp and 32-bit-wide input multiplication. The fixed TimeoutUnit=3
  profile is asserted. No sub-millisecond host scheduling claim is made.
- A local frame-lifetime correction releases the retransmit function's final
  HeaderPtr through the existing GIL-aware helper after dropping TX locks, on
  normal and exceptional sendFrame returns. Broader ownership redesign is
  not part of R2.

## Ownership and lock review

Existing lock order remains txSendMtx_ then txMtx_ then frame lock. RX takes
its incoming frame lock and txMtx_, but never txSendMtx_; TX drops txMtx_ and
the frame lock before transport callbacks. Recovery timestamp, pending request
and advertised BUSY snapshots belong to txMtx_. Application ACK frontier and
latest-sequenced-receive validity use atomics. Snapshot capture retires requests;
old send completion does not.

In retransmit, txList owns the frame during before-send exceptions. After
unlocking for sendFrame, the temporary header container owns it through any
immediate ACK. Both success and catch paths unlock txSendMtx_ before GIL-aware
release. The unlocked FrameLock is explicitly destroyed while the retained
header still owns the frame, so cleanup does not rely on which control block
shared_from_this returns.

## Validation evidence (2026-12-17)

- Before production edits, six new native recovery cases all failed against
  the unchanged R1 sources: rejected DATA changing BUSY/retiring TX slots,
  invalid ACK changing BUSY, missing duplicate NULL response, immediate retry
  after clear, original-inclusive limits, and absent receive-silence expiry.
- The recovery target now contains 19 cases: both roles, full/spare/empty
  credit, pressure/repeated clear after loss, pure-ACK feedback exclusion,
  held-header requests, malformed traffic, retry limits 0/1/2, final retry ACK,
  partial ACK, DATA/NULL duplicates across 255/0, exactly-once OOO payload
  drain, SYN-sequence rejection and rejected-traffic silence.
- The isolated embedded-Python target verifies a real Boost.Python deleter,
  drops Python/caller references and ACKs a retry synchronously from a native
  in-memory peer. On the local branch before the cleanup fix it SIGSEGVs; with
  the cleanup it passes. Its CMake target builds/imports the local extension
  to avoid an unrelated conda-installed version.
- Final native matrix passes: seven targets with Python enabled and six with
  NO_PYTHON=1 in existing `rogue_build`, including the explicit FrameLock
  ownership ordering cleanup. Build trees are `build/` and
  `/tmp/rogue-rssi-no-python`. The SRP/RSSI test pairs C++ software endpoints,
  not an RTL peer.
- Existing Python RSSI integration selection: one supported UDP/RSSI lifecycle
  case passed; seven UDP/GIL cases skipped under their existing macOS guards.
  Native Linux-only send-order/server-handshake guards remain in place.
- Focused cpplint and whitespace checks pass. `make clean html` passes using
  `SPHINXBUILD='env DYLD_LIBRARY_PATH=/Users/bareese/rogue/build sphinx-build'`.
  Existing unrelated Doxygen parameter warnings remain.

## Remaining qualification and boundaries

No hardware or paired Rogue/RTL run was performed. Host scheduling, controller
polling and bounded downstream transport service contribute to J; these native
tests establish functional behavior, not a hard real-time bound. Timers retain
the existing gettimeofday clock source, so clock adjustments also remain
outside timing qualification. BUSY has no freshness tag.

The transport-exception cleanup path is reviewed but not dynamically injected: a
throw out of a Controller worker currently terminates under existing behavior.
Changing that exception policy or adding connection-generation cancellation is
a separate task. Existing general state/RX queue ownership, handshake parameter
validation, stale SYN handling and OOO-window policy remain separate review
items; this slice does not claim to redesign those mechanisms.

Next: review the combined R2 diff, run Linux-only ownership/send-order coverage
and paired SURF/Rogue loss/backpressure qualification, then hardware service
bounds and the coordinated R1/R2 release gate.

## Conversion-check placement follow-up

The four numerical conversion checks live as compile-time assertions in
`test_recovery.cpp`, using `rogue::timerMicroseconds` from the existing
`Helpers.h` alongside `defaultTimeout`. The one-function private header and
its test-only include-path configuration have been removed. The generic
helper documents its millisecond input, nonzero divisor and one-tick clamp.
`TimeoutUnit == 3` remains a production assertion guarding RSSI's fixed wire
profile. Arithmetic and runtime behavior are unchanged.

Validation: Helpers.h compiles by itself in C++14; both existing build modes
rebuilt and passed the 19-case recovery target (5.60 s with Python, 5.57 s
without). Focused cpplint, whitespace checks and `make clean html` passed.
No SURF changes or full regression rerun were needed for this relocation.

Commit preparation also rebuilt and passed the current window-credit target
(3.75 s), including the clear-peer DATA/NULL admission race.
