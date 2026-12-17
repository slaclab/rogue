# Selected reads during polling

Use a method decorator to opt into Device.readBlocks with a batch of local
Blocks. Preserve direct polling for existing overrides. PollQueue owns the
waits for selected Blocks. Drivers finish extra transactions they initiate.

Implemented in _Device.py and _PollQueue.py. All 314 tests/core cases
passed, as did the Sphinx HTML build with warnings treated as errors.
The companion SURF and Warm TDM tests passed with emulated register memory.
A legacy AD9249 status poll issued one read and no writes. The decorator
runs on the existing scheduler thread, so slow overrides still delay polls.
