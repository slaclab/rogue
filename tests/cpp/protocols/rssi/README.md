# Native RSSI tests

Follow [the test methodology](../../../METHODOLOGY.md). These tests drive real
Controller workers through public application/transport interfaces with native
in-memory peers. `test_recovery.cpp` covers admission, duplicate retention and
wrap, OOO delivery, pressure/status, both-role silence and per-entry retries.
`recovery_peer.h` supplies its shared peer and application gates.

`test_recovery_python_frame_release.cpp` is a separate Python-enabled process: an
immediate retry ACK can otherwise crash the interpreter when the last frame
reference is released without the GIL. Its target builds and imports the local
Python extension; the ordinary recovery target also runs without Python.

Run `ctest --test-dir build -R 'rogue-cpp-(rssi-|srp-rssi)' --output-on-failure`
after building the selected targets. The SRP/RSSI target pairs software
endpoints. These tests do not qualify an RTL peer or transport service bounds.
Socket/send-order tests retain their existing Linux guards.
