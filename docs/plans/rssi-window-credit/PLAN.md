# RSSI NULL window credit

## Goal and implementation

Prevent timer NULL segments from exceeding the negotiated outstanding window
while keeping full-window connections alive. Work in `~/rogue` on
`rssi-window-credit`.

The branch retains its original `origin/pre-release` base `6f80b8f20` and merges
`fix-rssi-send-order` / [PR 1559](https://github.com/slaclab/rogue/pull/1559)
head `d53d84ae7` in merge commit `318bf605d`. This preserves newer pre-release
changes and uses the PR's DATA admission, send ordering and retry locking.
The focused NULL follow-up is recorded separately from the merge.

`Controller::transportTx()` checks NULL credit while holding `txSendMtx_` and
`txMtx_`, immediately before assigning SEQ and inserting into the transmit list.
At full credit it clears NULL and disables sequence advancement, leaving an
ACK-only keepalive with the normal ACK/BUSY snapshot and next-send SEQ. With
credit available, sequenced NULL behavior is unchanged. No public API or
negotiated default changes are introduced by this follow-up.

The earlier condition-variable, connection-generation and broader accounting
prototype is not combined with the PR. Those refinements need separate scope
and validation; simply waiting on a condition variable while holding the send
mutex would obstruct keepalive/reset traffic. See [PR1559.md](PR1559.md).

## Files and verification

- `src/rogue/protocols/rssi/Controller.cpp`: final NULL admission check.
- `tests/cpp/protocols/rssi/test_window_credit.cpp` and `CMakeLists.txt`: five
  in-memory wire regressions using the real Controller worker. They cover full
  credit, one free slot, a gated timer/DATA race, rollover, and retransmission
  followed by cumulative ACK release. PR 1559's existing tests cover DATA
  producer contention, immediate ACK callbacks, held sends, BUSY and reset.
- `docs/src/built_in_modules/protocols/rssi/index.rst`: keepalive behavior and
  FPGA receiver compatibility.

Use the existing `rogue_build` conda environment. Build the five focused native
RSSI/SRP targets in `build/` and `/tmp/rogue-rssi-no-python`, then run:

```sh
ctest --test-dir build --output-on-failure -R 'rogue-cpp-(rssi-|srp-rssi)'
ctest --test-dir /tmp/rogue-rssi-no-python --output-on-failure -R 'rogue-cpp-(rssi-|srp-rssi)'
```

Validate the rebuilt Python binding with SURF's real UDP peer (full window,
one-free slot, both corrupt-BUSY directions) and Rogue's focused lifecycle
integration tests. Run cpplint, diff checks and `make clean html` for the RST
change. Results and limits belong in [COMPLETED.md](COMPLETED.md).

## Remaining dependencies

SURF's occupied-slot NULL guard is committed as `26e475ff6`; its ACK snapshot
and pure-ACK admission changes remain in `~/surf` on `rssi-drop-investigation`.
ACK-only admission must tolerate next-send SEQ ahead of the receive frontier
after DATA loss. Losing the final ACK/BUSY release still needs replacement-ACK
repair; this change alone does not establish full-window recovery in that case.
Linux send-order timing coverage and hardware qualification remain required.
