#-----------------------------------------------------------------------------
# This file is part of the rogue software platform. It is subject to
# the license terms in the LICENSE.txt file found in the top-level directory
# of this distribution and at:
#    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
# No part of the rogue software platform, including this file, may be
# copied, modified, propagated, or distributed except according to the terms
# contained in the LICENSE.txt file.
#-----------------------------------------------------------------------------

"""Execute the docs/src/custom_module example scripts.

``testing.rst`` and ``wrapper.rst`` ``literalinclude`` these files, so these
tests are what keep the published custom-module walkthrough runnable. In
particular they pin the ``Root`` lifecycle contract the scripts rely on:
``with TestRoot() as r:`` must start the tree exactly once.

The scripts import ``MyWrapper``, which wraps the compiled ``MyModule`` C++
classes described in ``wrapper.rst``. Building that module is a manual step,
so when it is not importable these tests install a pure-Python stand-in that
exposes the same ``MyCustomMaster`` / ``MyCustomSlave`` API on top of the
Rogue stream ``Master`` / ``Slave`` base classes.
"""

import importlib.util
import inspect
import pathlib
import platform
import sys
import time
import types

import pytest

import pyrogue.interfaces
import rogue.interfaces.stream

pytestmark = pytest.mark.integration

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
EXAMPLE_DIR = REPO_ROOT / 'docs' / 'src' / 'custom_module' / 'examples'

EPICS_BASE = 'myTest'
PV_DISCOVERY_TIMEOUT = 10.0
PROPAGATE_TIMEOUT = 5.0
POLL_INTERVAL = 0.05


# ---------------------------------------------------------------------------
# Stand-in for the compiled MyModule described in wrapper.rst
# ---------------------------------------------------------------------------

class _StandInMaster(rogue.interfaces.stream.Master):
    """Python twin of ``MyModule.MyCustomMaster``: counters plus a frame generator."""

    def __init__(self):
        super().__init__()
        self._frameSize = 0
        self._frameCount = 0
        self._totalBytes = 0

    def getFrameCount(self):
        return self._frameCount

    def getTotalBytes(self):
        return self._totalBytes

    def getFrameSize(self):
        return self._frameSize

    def setFrameSize(self, size):
        self._frameSize = int(size)

    def myFrameGen(self):
        frame = self._reqFrame(self._frameSize, True)
        with frame.lock():
            frame.write(bytes(self._frameSize))
        self._sendFrame(frame)
        self._frameCount += 1
        self._totalBytes += self._frameSize


class _StandInSlave(rogue.interfaces.stream.Slave):
    """Python twin of ``MyModule.MyCustomSlave``: counts received frames and bytes."""

    def __init__(self):
        super().__init__()
        self._frameCount = 0
        self._totalBytes = 0

    def getFrameCount(self):
        return self._frameCount

    def getTotalBytes(self):
        return self._totalBytes

    def _acceptFrame(self, frame):
        with frame.lock():
            self._totalBytes += frame.getPayload()
        self._frameCount += 1


@pytest.fixture(scope='module', autouse=True)
def my_module():
    """Make ``import MyModule`` resolve, preferring a real compiled build."""
    if importlib.util.find_spec('MyModule') is not None:
        yield
        return

    module = types.ModuleType('MyModule')
    module.MyCustomMaster = _StandInMaster
    module.MyCustomSlave = _StandInSlave
    sys.modules['MyModule'] = module
    try:
        yield
    finally:
        sys.modules.pop('MyModule', None)
        sys.modules.pop('MyWrapper', None)


def load_example(name):
    """Import an example script by file name, without installing it."""
    path = EXAMPLE_DIR / f'{name}.py'
    assert path.is_file(), f'missing documented example: {path}'

    if str(EXAMPLE_DIR) not in sys.path:
        sys.path.insert(0, str(EXAMPLE_DIR))

    spec = importlib.util.spec_from_file_location(f'docs_custom_module_{name}', path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def _run_two_frames(root, wait_until, frameSize=200):
    """Drive the tree the way testing.rst does and check both counters."""
    root.testMaster.FrameSize.set(frameSize)
    root.testMaster.MyFrameGen()
    root.testMaster.MyFrameGen()

    assert root.testMaster.FrameCount.get() == 2
    assert root.testMaster.ByteCount.get() == 2 * frameSize
    assert wait_until(lambda: root.testSlave.FrameCount.get() == 2)
    assert root.testSlave.ByteCount.get() == 2 * frameSize


# ---------------------------------------------------------------------------
# testing.rst: myTest.py
# ---------------------------------------------------------------------------

def test_my_test_starts_once_and_counts_frames(wait_until):
    """testing.rst promises 2 frames / 400 bytes at both ends of the stream.

    ``TestRoot.__init__`` must leave starting to the context manager; a second
    ``start()`` raises ``NodeError`` and leaks the root threads.
    """
    module = load_example('myTest')

    with module.TestRoot() as root:
        _run_two_frames(root, wait_until)

    assert root.running is False


# ---------------------------------------------------------------------------
# testing.rst: myEpicsTest.py
# ---------------------------------------------------------------------------

def _make_pva_client(root):
    """p4p client bound directly to this EpicsPvServer, bypassing UDP search.

    Mirrors tests/protocols/test_epicsV4.py: read the bound TCP port and name
    it explicitly so the test does not depend on loopback broadcast or on the
    default EPICS ports being free.
    """
    from p4p.client.thread import Context

    server = getattr(root.epics, '_server', None)
    if server is None:
        raise RuntimeError('EpicsPvServer is not started')

    port = server.conf().get('EPICS_PVA_SERVER_PORT')
    if not port:
        raise RuntimeError('EpicsPvServer config has no EPICS_PVA_SERVER_PORT')

    return Context('pva', conf={
        'EPICS_PVA_NAME_SERVERS': f'127.0.0.1:{port}',
        'EPICS_PVA_AUTO_ADDR_LIST': 'NO',
        'EPICS_PVA_ADDR_LIST': '',
    }, useenv=False)


def _wait_pv_value(ctxt, pv, expected, timeout=PROPAGATE_TIMEOUT):
    deadline = time.monotonic() + timeout
    last = 'unavailable'
    while time.monotonic() < deadline:
        try:
            last = ctxt.get(pv)
            if last == expected:
                return
        except Exception:
            pass
        time.sleep(POLL_INTERVAL)
    raise AssertionError(f'Timed out waiting for {pv} == {expected}, last={last}')


@pytest.mark.epics
def test_my_epics_test_serves_tree_over_pva(capsys):
    """testing.rst promises the EPICS walkthrough: pvget counters, pvput
    FrameSize, pvcall MyFrameGen twice, then 2 frames / 420 bytes."""
    if sys.platform == 'darwin' and platform.machine() == 'arm64':
        pytest.skip('PVA discovery does not work over loopback on macOS ARM64')
    pytest.importorskip('p4p')
    from p4p.nt import NTURI

    module = load_example('myEpicsTest')
    prefix = f'{EPICS_BASE}:MyRoot:testMaster'

    with module.TestRoot() as root:
        root.epics.dump()
        dumped = capsys.readouterr().out
        assert f'{prefix}:MyFrameGen -> MyRoot.testMaster.MyFrameGen' in dumped
        assert f'{EPICS_BASE}:MyRoot:testSlave:ByteCount -> MyRoot.testSlave.ByteCount' in dumped

        try:
            client = _make_pva_client(root)
        except RuntimeError as exc:
            pytest.skip(f'EPICS PVA socket setup unavailable: {exc}')

        with client as ctxt:
            _wait_pv_value(ctxt, f'{prefix}:FrameCount', 0, timeout=PV_DISCOVERY_TIMEOUT)

            ctxt.put(f'{prefix}:FrameSize', 210)
            _wait_pv_value(ctxt, f'{prefix}:FrameSize', 210)

            # Commands are PVA RPC endpoints (pvcall), not put targets. Use a
            # separate context for rpc() as the epicsV4 docs recommend.
            uri = NTURI([])
            cmd = f'{prefix}:MyFrameGen'
            with _make_pva_client(root) as rpc_ctxt:
                rpc_ctxt.rpc(cmd, uri.wrap(cmd))
                rpc_ctxt.rpc(cmd, uri.wrap(cmd))

            _wait_pv_value(ctxt, f'{prefix}:FrameCount', 2)
            assert ctxt.get(f'{prefix}:ByteCount') == 420
            _wait_pv_value(ctxt, f'{EPICS_BASE}:MyRoot:testSlave:FrameCount', 2)
            assert ctxt.get(f'{EPICS_BASE}:MyRoot:testSlave:ByteCount') == 420


# ---------------------------------------------------------------------------
# testing.rst: myEpicsGuiTest.py
# ---------------------------------------------------------------------------

def test_my_epics_gui_test_exposes_zmq_server_for_pydm(wait_until):
    """testing.rst hands ``zmqServer.address`` to ``runPyDM(serverList=...)``.

    Stand in for the GUI with a VirtualClient on that address, which is the
    same client path PyDM uses, and make sure the tree is reachable.
    """
    pytest.importorskip('p4p')
    module = load_example('myEpicsGuiTest')

    params = inspect.signature(module.pyrogue.pydm.runPyDM).parameters
    assert 'serverList' in params and 'root' not in params

    with module.TestRoot() as root:
        host, port = root.zmqServer.address.split(':')
        assert host == '127.0.0.1'
        assert int(port) > 0

        pyrogue.interfaces.VirtualClient.ClientCache.clear()
        client = pyrogue.interfaces.VirtualClient(addr=host, port=int(port))
        try:
            assert client.root.name == 'MyRoot'
            client.root.testMaster.FrameSize.set(100)
            client.root.testMaster.MyFrameGen()
            assert wait_until(lambda: client.root.testSlave.ByteCount.get() == 100)
        finally:
            client.stop()
            client._stop()
            pyrogue.interfaces.VirtualClient.ClientCache.clear()
