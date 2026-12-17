#-----------------------------------------------------------------------------
# This file is part of the rogue software platform. It is subject to
# the license terms in the LICENSE.txt file found in the top-level directory
# of this distribution and at:
#    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
# No part of the rogue software platform, including this file, may be
# copied, modified, propagated, or distributed except according to the terms
# contained in the LICENSE.txt file.
#-----------------------------------------------------------------------------

import threading
import time

import pyrogue as pr
import pyrogue._Process as process_module


class ArgumentProcess(pr.Process):
    def __init__(self, **kwargs):
        super().__init__(
            argVariable=pr.LocalVariable(name="Arg", value=0),
            returnVariable=pr.LocalVariable(name="Result", value=""),
            function=self._run_with_arg,
            **kwargs,
        )

    def _run_with_arg(self, *, arg):
        return f"arg={arg}"


class ProcessDevice(pr.Process):
    def __init__(self, **kwargs):
        self.events = []
        self.raise_error = False
        super().__init__(
            returnVariable=pr.LocalVariable(name="Result", value=""),
            function=self._run_process,
            **kwargs,
        )

    def _run_process(self, *, dev):
        # Keep the body deterministic and short so the test can assert state
        # transitions without racing a long-lived worker thread.
        self.Message.set("Running")
        self.TotalSteps.set(4)
        for step in range(1, 5):
            if not self._runEn:
                self.Message.set("Stopped")
                return "stopped"
            self.events.append(step)
            self._setSteps(step)
        if self.raise_error:
            raise RuntimeError("process failed")
        self.Message.set("Completed")
        return "done"


class TrackingRunControl(pr.RunControl):
    def __init__(self, **kwargs):
        self.rate_updates = []
        self.command_calls = 0
        super().__init__(
            rates={20: "20 Hz", 50: "50 Hz"},
            cmd=self._tick,
            **kwargs,
        )

    def _tick(self):
        self.command_calls += 1

    def _setRunRate(self, value):
        self.rate_updates.append(value)


class ProcessRoot(pr.Root):
    def __init__(self):
        super().__init__(name="root", pollEn=False)
        self.add(ProcessDevice(name="Proc"))
        self.add(ArgumentProcess(name="ArgProc"))
        self.add(pr.Process(name="DefaultProc"))
        self.add(TrackingRunControl(name="Run"))


class LocalRoot(pr.Root):
    def __init__(self):
        super().__init__(name="LocalRoot", description="Local root", pollEn=False)
        self.add(pr.Process(name="Proc"))


class RestartingRunControl(pr.RunControl):
    def __init__(self, **kwargs):
        self._runEntries = 0
        self._cmdCalls = 0
        self._stateLock = threading.Lock()
        super().__init__(
            rates={1000: "1000 Hz"},
            cmd=self._cmd,
            **kwargs,
        )

    def _cmd(self):
        with self._stateLock:
            self._cmdCalls += 1
            cmd_calls = self._cmdCalls

        if cmd_calls == 1:
            self.runState.set(0)
            self.runState.set(1)
        else:
            self.runState.set(0)

    def _run(self):
        with self._stateLock:
            self._runEntries += 1
        super()._run()


class RestartingRunControlRoot(pr.Root):
    def __init__(self):
        super().__init__(name="RunControlRoot", description="RunControl root", pollEn=False)
        self.add(RestartingRunControl(name="RC"))


class ConcurrentStopRunControl(pr.RunControl):
    def __init__(self, **kwargs):
        self.externalStopEntered = threading.Event()
        super().__init__(
            rates={1000: "1000 Hz"},
            cmd=self._cmd,
            **kwargs,
        )

    def _setRunState(self, value, changed):
        # Signal once an external "Stopped" write is inside localSet, i.e.
        # while the runState block lock is held.
        if changed and value == 0 and threading.current_thread() is not self._thread:
            self.externalStopEntered.set()
        super()._setRunState(value, changed)

    def _cmd(self):
        # Write runState from the worker while the external stop is in flight.
        self.externalStopEntered.wait(timeout=2.0)
        self.runState.set(0)


class ConcurrentStopRunControlRoot(pr.Root):
    def __init__(self):
        super().__init__(name="RunControlRoot", description="RunControl root", pollEn=False)
        self.add(ConcurrentStopRunControl(name="RC"))


class DummyRoot:
    def _queueUpdates(self, _var):
        pass


def attach_dummy_root(proc):
    dummy = DummyRoot()
    proc._root = dummy

    # The default process path only needs a root object that accepts queued
    # updates, so attach the same shim directly to the built variables.
    for variable in (proc.Running, proc.Progress, proc.Message, proc.Step, proc.TotalSteps):
        variable._root = dummy

    return proc


def test_process_start_stop_and_return_value(wait_until):
    with ProcessRoot() as root:
        root.Proc.Start()
        assert wait_until(lambda: root.Proc.Running.value() is False)
        assert root.Proc.Result.value() == "done"
        assert root.Proc.Progress.value() == 1.0
        assert root.Proc.Message.value() == "Done"
        assert root.Proc.events == [1, 2, 3, 4]

        # Reset the small amount of process state we intentionally inspect so
        # the stop path can be exercised in the same test without rebuilding
        # the whole tree.
        root.Proc._runEn = True
        root.Proc._thread = None
        root.Proc.Message.set("")
        root.Proc.Progress.set(0.0)
        root.Proc.Step.set(1)
        root.Proc.events.clear()

        root.Proc._startProcess()
        root.Proc.Stop()
        assert wait_until(lambda: root.Proc.Running.value() is False)
        assert root.Proc.Result.value() in {"done", "stopped"}


def test_process_error_path_sets_message(wait_until):
    with ProcessRoot() as root:
        root.Proc.raise_error = True
        root.Proc.Start()
        assert wait_until(lambda: root.Proc.Running.value() is False)
        assert root.Proc.Message.value() == "Error: process failed"


def test_process_call_sets_argument_and_progress_helpers():
    with ProcessRoot() as root:
        root.ArgProc(17)
        assert root.ArgProc._thread is not None
        root.ArgProc._thread.join(timeout=1.0)
        assert root.ArgProc.Result.value() == "arg=17"
        assert root.ArgProc.Arg.value() == 17

        root.ArgProc.TotalSteps.set(8)
        root.ArgProc.Step.set(1)
        root.ArgProc._incrementSteps(3)
        assert root.ArgProc.Step.value() == 4
        assert root.ArgProc.Progress.value() == 0.5

        root.ArgProc._setSteps(6)
        assert root.ArgProc.Step.value() == 6
        assert root.ArgProc.Progress.value() == 0.75

        root.ArgProc._setSteps(12)
        assert root.ArgProc.Step.value() == 12
        assert root.ArgProc.Progress.value() == 1.0

        root.ArgProc.TotalSteps.set(0)
        root.ArgProc._setSteps(3)
        assert root.ArgProc.Progress.value() == 0.0


def test_process_progress_helper_api_clamps_and_tracks_steps():
    with LocalRoot() as root:
        assert root.Proc.Progress.minimum is None
        assert root.Proc.Progress.maximum is None

        root.Proc.setProgress(1.5)
        assert root.Proc.Progress.value() == 1.0

        root.Proc.setProgress(-0.25)
        assert root.Proc.Progress.value() == 0.0

        root.Proc.setTotalSteps(4)
        root.Proc.setStep(2)
        assert root.Proc.Progress.value() == 0.5

        root.Proc.incrementSteps(10)
        assert root.Proc.Step.value() == 12
        assert root.Proc.Progress.value() == 1.0

        root.Proc.Progress.set(2.0)
        assert root.Proc.Progress.value() == 1.0

        root.Proc.Progress.set(-0.5)
        assert root.Proc.Progress.value() == 0.0


def test_process_progress_metadata_describes_fraction():
    with LocalRoot() as root:
        # Progress stores a clamped 0.0 to 1.0 fraction, so the metadata must
        # not advertise percent units or a 0 to 100 range.
        assert root.Proc.Progress.units is None
        assert '1.0' in root.Proc.Progress.description
        assert 'Pct' not in root.Proc.Progress.description
        assert '%' not in root.Proc.Progress.description

        root.Proc.setProgress(1.0)
        assert root.Proc.Progress.valueDisp() == '1.00'


def test_process_progress_recomputes_on_direct_state_writes():
    with LocalRoot() as root:
        root.Proc.Step.set(5)
        assert root.Proc.Progress.value() == 1.0

        root.Proc.TotalSteps.set(10)
        assert root.Proc.Progress.value() == 0.5

        root.Proc.TotalSteps.set(0)
        assert root.Proc.Progress.value() == 0.0

        root.Proc.Step.set(-3)
        root.Proc.TotalSteps.set(4)
        assert root.Proc.Progress.value() == 0.0


def test_process_compatibility_step_wrappers_still_update_progress():
    with LocalRoot() as root:
        root.Proc.setTotalSteps(8)
        root.Proc._setSteps(2)
        assert root.Proc.Step.value() == 2
        assert root.Proc.Progress.value() == 0.25

        root.Proc._incrementSteps(10)
        assert root.Proc.Step.value() == 12
        assert root.Proc.Progress.value() == 1.0


def test_process_start_and_call_warn_when_already_running(monkeypatch):
    with ProcessRoot() as root:
        warnings = []
        blocker = threading.Event()

        def hold_process(*, dev):
            blocker.wait(timeout=1.0)
            return "held"

        root.Proc._function = hold_process
        root.Proc._functionWrap = pr.functionWrapper(function=hold_process, callArgs=["root", "dev", "arg"])
        monkeypatch.setattr(root.Proc._log, "warning", lambda msg: warnings.append(msg))

        root.Proc.Start()
        assert root.Proc.Running.value() is True or root.Proc._thread is not None

        root.Proc.Start()
        root.Proc()

        blocker.set()
        root.Proc._thread.join(timeout=1.0)

        assert warnings == ["Process already running!", "Process already running!"]


def test_process_back_to_back_start_spawns_single_worker(monkeypatch):
    with ProcessRoot() as root:
        warnings = []
        process_calls = []
        workers = []
        gate = threading.Event()
        orig_run = root.Proc._run
        orig_process = root.Proc._process

        # Hold each worker before it sets Running so the second Start lands
        # in the window where Running is still False.
        def gated_run():
            workers.append(threading.current_thread())
            gate.wait(timeout=1.0)
            orig_run()

        def counting_process():
            process_calls.append(threading.current_thread())
            orig_process()

        monkeypatch.setattr(root.Proc, "_run", gated_run)
        monkeypatch.setattr(root.Proc, "_process", counting_process)
        monkeypatch.setattr(root.Proc._log, "warning", lambda msg: warnings.append(msg))

        root.Proc.Start()
        root.Proc()
        root.Proc.Start()

        gate.set()
        for thr in workers:
            thr.join(timeout=1.0)

        assert len(workers) == 1
        assert len(process_calls) == 1
        assert warnings == ["Process already running!", "Process already running!"]


def test_process_without_callback_runs_default_loop(monkeypatch):
    sleep_calls = []
    monkeypatch.setattr(process_module.time, "sleep", lambda delay: sleep_calls.append(delay))

    proc = attach_dummy_root(pr.Process(name="Proc"))
    proc._runEn = True
    proc._process()

    assert proc.Message.value() == "Done"
    assert proc.TotalSteps.value() == 100
    assert proc.Step.value() == 100
    assert proc.Progress.value() == 1.0
    assert len(sleep_calls) == 100


def test_process_stop_stops_default_loop(monkeypatch):
    call_count = {"count": 0}
    proc = attach_dummy_root(pr.Process(name="Proc"))

    def stop_after_first(_delay):
        call_count["count"] += 1
        proc._runEn = False

    monkeypatch.setattr(process_module.time, "sleep", stop_after_first)

    proc._runEn = True
    proc._process()

    assert proc.Message.value() == "Done"
    assert proc.Step.value() == 1
    assert proc.Progress.value() == 0.01
    assert call_count["count"] == 1


def test_process_stop_calls_stop_process(monkeypatch):
    with ProcessRoot() as root:
        calls = []

        monkeypatch.setattr(root.DefaultProc, "_stopProcess", lambda: calls.append("stop"))

        root.DefaultProc._stop()
        assert calls == ["stop"]


def test_run_control_transitions_and_counts(wait_until):
    with ProcessRoot() as root:
        root.Run.runRate.setDisp("50 Hz")
        assert root.Run.rate_updates[-1] == 50

        root.Run.runState.setDisp("Running")
        assert wait_until(lambda: root.Run.command_calls >= 3)
        root.Run.runState.setDisp("Stopped")
        assert wait_until(lambda: root.Run._thread is None)
        assert root.Run.command_calls >= 3
        assert root.Run.runCount.value() >= 2


def test_runcontrol_does_not_spawn_second_thread_when_restarted_from_worker():
    with RestartingRunControlRoot() as root:
        root.RC.runState.set(1)

        deadline = time.time() + 2.0
        while time.time() < deadline:
            with root.RC._stateLock:
                cmd_calls = root.RC._cmdCalls
            with root.RC._threadLock:
                thread = root.RC._thread
            if cmd_calls >= 2 and thread is None:
                break
            time.sleep(0.01)

        assert root.RC._cmdCalls >= 2
        assert root.RC._runEntries == 1
        with root.RC._threadLock:
            assert root.RC._thread is None


def test_runcontrol_concurrent_stop_from_worker_and_external_does_not_deadlock():
    with ConcurrentStopRunControlRoot() as root:
        root.RC.runState.set(1)
        with root.RC._threadLock:
            worker = root.RC._thread
        assert worker is not None

        stopper = threading.Thread(target=root.RC.runState.set, args=(0,), daemon=True)
        stopper.start()

        stopper.join(timeout=2.0)
        worker.join(timeout=2.0)
        assert not stopper.is_alive()
        assert not worker.is_alive()
        with root.RC._threadLock:
            assert root.RC._thread is None
