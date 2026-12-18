# RSSI NULL credit follow-up status

The requested merge is complete at `318bf605d`. PR 1559 supplies DATA admission,
send ordering and retry locking. The focused follow-up adds only the locked
NULL-to-ACK guard, five focused native regressions and the RSSI behavior note.
See [PLAN.md](PLAN.md) for scope and [PR1559.md](PR1559.md) for the isolated
known-bad comparison and preserved earlier prototype.

## Validation

Validated the combined branch on macOS using the existing `rogue_build`
conda environment, without installing into or changing that environment:

- All five focused native CTest targets pass in both Python-enabled and
  `NO_PYTHON=1, STATIC_LIB=1` builds: window credit, the PR's ACK window,
  client/server release, request-frame error and SRP-over-RSSI. The new target
  runs five cases; the PR's ACK-window target runs ten cases. The static
  library also builds successfully.
- Four SURF localhost UDP peer cases pass with the rebuilt binding at
  `/Users/bareese/rogue/python/rogue.so`, reporting
  `v6.17.0-159-g318bf605d-dirty`: full window, one free slot and both corrupt-BUSY
  directions. Full-window output is ACK-only (`0x40`), SEQ 105 at 333.5 ms;
  one-free output is NULL+ACK (`0x48`), SEQ 104 at 335.4 ms.
- UDP/RSSI/packetizer stop pytest passes. Existing Python frame-release and
  GIL-hold tests skip under their macOS markers (one pass, two skips).
- Focused cpplint and whitespace checks pass. Task-document links resolve.
- `make clean html` succeeds with the rebuilt binding. Existing Doxygen
  warnings are outside the changed source; Sphinx reports no warnings.
  On macOS, use
  `SPHINXBUILD='env DYLD_LIBRARY_PATH=/Users/bareese/rogue/build python -m sphinx'`
  so Make's shell retains the library path without affecting Homebrew Doxygen.

Build trees are `build/` and `/tmp/rogue-rssi-no-python`. Disposable logs are
`/tmp/rssi-merged-nopy-tests.log`, `/tmp/rssi-merged-py-tests.log`,
`/tmp/rssi-merged-peer.log`, `/tmp/rssi-merged-pytests.log` and
`/tmp/rssi-merged-docs.log`. The isolated known-bad comparison is recorded in
[PR1559.md](PR1559.md). Results for the discarded prototype's broader eight
cases are not used to qualify this final implementation.

## Limits and follow-up

The Linux-only send-order UDP test and Python frame-release/GIL-hold tests
retain their platform restrictions. No hardware or live Rogue-to-RTL run has
been performed. Receiver pure-ACK admission must accompany qualification when
lost DATA leaves the receive frontier behind Rogue's next-send SEQ.

Losing the final cumulative ACK/BUSY release can still leave a full, remotely
BUSY sender while ACK-only keepalives maintain the server connection. A pure
ACK does not request a replacement ACK in the current firmware. Duplicate-ACK
scheduling and acceptance of BUSY from rejected firmware segments remain
separate defects tracked in the SURF investigation.

The deferred prototype's CV/generation behavior is not part of this branch.
PR 1559's original admission/reset behavior is retained; this follow-up does
not claim additional cancellation guarantees for old waiting application DATA.

A separate inherited lifetime risk remains under review in `retransmit()`:
its local header can outlive ACK removal of the transmit-list entry, then
release a Python-owned frame on the controller thread without the GIL. The
precise interleaving was not reproduced here. This NULL fix does not alter it
or establish controller-wide GIL safety.
