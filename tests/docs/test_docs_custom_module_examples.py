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

Build the same Boost.Python extension readers use so the scripts exercise
the C++ stream connections and the Python bindings together.
"""

import pathlib
import platform
import runpy
import subprocess
import sys
import time

import pytest

from pyrogue.interfaces import VirtualClient

pytestmark = pytest.mark.integration

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
EXAMPLE_DIR = REPO_ROOT / 'docs' / 'src' / 'custom_module' / 'examples'

EPICS_BASE = 'myTest'
PV_DISCOVERY_TIMEOUT = 10.0
PROPAGATE_TIMEOUT = 5.0
POLL_INTERVAL = 0.05


@pytest.fixture(scope='module', autouse=True)
def my_module(tmp_path_factory):
    """Build MyModule outside the source tree with the test interpreter."""
    build = tmp_path_factory.mktemp('custom_module')
    subprocess.run(['cmake', '-S', EXAMPLE_DIR, '-B', build,
                    f'-DPython3_EXECUTABLE={sys.executable}'], check=True)
    subprocess.run(['cmake', '--build', build], check=True)

    with pytest.MonkeyPatch.context() as patch:
        patch.delitem(sys.modules, 'MyModule', raising=False)
        patch.delitem(sys.modules, 'MyWrapper', raising=False)
        patch.syspath_prepend(str(EXAMPLE_DIR))
        patch.syspath_prepend(str(build))
        import MyModule
        assert pathlib.Path(MyModule.__file__).parent == build
        try:
            yield
        finally:
            sys.modules.pop('MyWrapper', None)
            sys.modules.pop('MyModule', None)


def test_my_test_starts_once_and_counts_frames(capsys):
    """Run the documented entry point, including Root startup and shutdown."""
    script = runpy.run_path(str(EXAMPLE_DIR / 'myTest.py'), run_name='__main__')
    output = capsys.readouterr().out
    assert 'Sent 400 bytes in 2 frames' in output
    assert 'Got  400 bytes in 2 frames' in output
    assert script['r'].running is False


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

    script = runpy.run_path(str(EXAMPLE_DIR / 'myEpicsTest.py'))
    prefix = f'{EPICS_BASE}:MyRoot:testMaster'

    with script['TestRoot']() as root:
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
            _wait_pv_value(ctxt, f'{prefix}:ByteCount', 420)
            _wait_pv_value(ctxt, f'{EPICS_BASE}:MyRoot:testSlave:FrameCount', 2)
            _wait_pv_value(ctxt, f'{EPICS_BASE}:MyRoot:testSlave:ByteCount', 420)


# ---------------------------------------------------------------------------
# testing.rst: myEpicsGuiTest.py
# ---------------------------------------------------------------------------

def test_my_epics_gui_test_exposes_zmq_server_for_pydm(wait_until, monkeypatch):
    """testing.rst hands ``zmqServer.address`` to ``runPyDM(serverList=...)``.

    Stand in for the GUI with a VirtualClient on that address, which is the
    same client path PyDM uses, and make sure the tree is reachable.
    """
    pytest.importorskip('p4p')
    import pyrogue.pydm

    connected = []

    def run_gui(*, serverList, title):
        host, port = serverList.split(':')
        assert host == '127.0.0.1'
        assert int(port) > 0

        client = VirtualClient(addr=host, port=int(port))
        try:
            assert client.root.name == 'MyRoot'
            client.root.testMaster.FrameSize.set(100)
            client.root.testMaster.MyFrameGen()
            assert wait_until(lambda: client.root.testSlave.ByteCount.get() == 100)
            connected.append(title)
        finally:
            client.stop()

    monkeypatch.setattr(VirtualClient, 'ClientCache', {})
    monkeypatch.setattr(pyrogue.pydm, 'runPyDM', run_gui)
    runpy.run_path(str(EXAMPLE_DIR / 'myEpicsGuiTest.py'), run_name='__main__')
    assert connected == ['MyGui']
