#!/usr/bin/env python3
#-----------------------------------------------------------------------------
# This file is part of the rogue software platform. It is subject to
# the license terms in the LICENSE.txt file found in the top-level directory
# of this distribution and at:
#    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
# No part of the rogue software platform, including this file, may be
# copied, modified, propagated, or distributed except according to the terms
# contained in the LICENSE.txt file.
#-----------------------------------------------------------------------------

import platform
import sys
import time
import pyrogue as pr
import pyrogue.protocols.epicsV4
import rogue.interfaces.memory
import pytest

from p4p.client.thread import Context, RemoteError
from p4p.nt import NTURI

# TODO: p4p cannot discover the EpicsPvServer on macOS ARM64 because
# macOS does not support UDP broadcast on the loopback interface (lo0).
# Fix the PVA discovery mechanism and remove this skip.
if sys.platform == 'darwin' and platform.machine() == 'arm64':
    pytest.skip('test_epicsV4 skipped on macOS ARM64: PVA discovery does '
                'not work over loopback on this platform',
                allow_module_level=True)

pytestmark = [pytest.mark.integration, pytest.mark.epics]

epics_prefix='test_ioc'
PV_DISCOVERY_TIMEOUT = 10.0
PropagateTimeout = 5.0
POLL_INTERVAL = 0.05
RAISING_CMD_MESSAGE = 'command exploded on purpose'


def raising_cmd(dev):
    raise RuntimeError(RAISING_CMD_MESSAGE)


class SimpleDev(pr.Device):

    def __init__(self,**kwargs):

        super().__init__(**kwargs)

        self.add(pr.LocalVariable(
            name  = 'LocalRwInt',
            value = 0,
            mode  = 'RW'))

        self.add(pr.LocalVariable(
            name  = 'LocalWoInt',
            value = 0,
            mode  = 'WO'))

        self.add(pr.LocalVariable(
            name  = 'LocalRwFloat',
            value = 0.0,
            mode  = 'RW'))

        # Native Python float must be served as a double ('d'), not float32 ('f')
        self.add(pr.LocalVariable(
            name  = 'LocalRwDouble',
            value = 0.1,
            mode  = 'RW'))

        self.add(pr.LocalCommand(
            name        = 'ResetLocalRwInt',
            function    = lambda dev: dev.LocalRwInt.set(0),
            description = 'Reset LocalRwInt to 0',
        ))

        self.add(pr.LocalCommand(
            name        = 'SetLocalRwInt',
            function    = lambda dev, arg: dev.LocalRwInt.set(arg),
            description = 'Set LocalRwInt to arg value',
        ))

        # Command that always raises. EpicsPvHandler.rpc must forward the
        # exception text to the EPICS client as a str.
        self.add(pr.LocalCommand(
            name        = 'RaisingCmd',
            function    = raising_cmd,
            description = 'Command that raises RuntimeError',
        ))

        self.add(pr.RemoteVariable(
            name      = "RemoteRwInt",
            offset    = 0x000,
            value     = 0,
            mode      = "RW",
        ))

        self.add(pr.RemoteVariable(
            name      = "RemoteWoInt",
            offset    = 0x004,
            value     = 0,
            mode      = "WO",
        ))

        # Enum variable whose cached register value (7) is not an enum key.
        # Models a register that reads back an undefined enum code on power-up
        # or with a firmware/software enum mismatch. EpicsPvHolder must publish
        # it at index 0 instead of aborting EpicsPvServer._start().
        self.add(pr.RemoteVariable(
            name      = "RemoteRwEnum",
            offset    = 0x008,
            value     = 7,
            enum      = {0: 'A', 1: 'B'},
            mode      = "RW",
        ))


class LocalRoot(pr.Root):
    def __init__(self):
        pr.Root.__init__(self, name='LocalRoot', description='Local root')

        pr.Root.__init__(self,
                         name='LocalRoot',
                         description='Local root',
                         timeout=2.0,
                         pollEn=False)

        # Use a memory space emulator
        sim = rogue.interfaces.memory.Emulate(4,0x1000)
        self.addInterface(sim)

        # Create a memory gateway
        ms = rogue.interfaces.memory.TcpServer("127.0.0.1",9070)
        self.addInterface(ms)

        # Connect the memory gateways together
        sim << ms

        # Create a memory gateway
        mc = rogue.interfaces.memory.TcpClient("127.0.0.1",9070, True)
        self.memClient = mc
        self.addInterface(mc)

        # Add Device
        self.add(SimpleDev(
            name    = 'SimpleDev',
            offset  = 0x0000,
            memBase = mc,
        ))
class LocalRootWithEpics(LocalRoot):
    def __init__(self, use_map=False):
        LocalRoot.__init__(self)

        if use_map:
            # PV map
            pv_map = {
                'LocalRoot.SimpleDev.LocalRwInt'      : epics_prefix+':LocalRoot:SimpleDev:LocalRwInt',
                'LocalRoot.SimpleDev.LocalWoInt'      : epics_prefix+':LocalRoot:SimpleDev:LocalWoInt',
                'LocalRoot.SimpleDev.LocalRwFloat'    : epics_prefix+':LocalRoot:SimpleDev:LocalRwFloat',
                'LocalRoot.SimpleDev.LocalRwDouble'   : epics_prefix+':LocalRoot:SimpleDev:LocalRwDouble',
                'LocalRoot.SimpleDev.RemoteRwInt'     : epics_prefix+':LocalRoot:SimpleDev:RemoteRwInt',
                'LocalRoot.SimpleDev.RemoteWoInt'     : epics_prefix+':LocalRoot:SimpleDev:RemoteWoInt',
                'LocalRoot.SimpleDev.RemoteRwEnum'    : epics_prefix+':LocalRoot:SimpleDev:RemoteRwEnum',
                'LocalRoot.SimpleDev.ResetLocalRwInt' : epics_prefix+':LocalRoot:SimpleDev:ResetLocalRwInt',
                'LocalRoot.SimpleDev.SetLocalRwInt'   : epics_prefix+':LocalRoot:SimpleDev:SetLocalRwInt',
                'LocalRoot.SimpleDev.RaisingCmd'      : epics_prefix+':LocalRoot:SimpleDev:RaisingCmd',
            }
        else:
            pv_map=None

        self.epics = pyrogue.protocols.epicsV4.EpicsPvServer(
            base      = epics_prefix,
            root      = self,
            pvMap     = pv_map,
            incGroups = None,
            excGroups = None,
        )
        self.addProtocol(self.epics)


def make_pva_client(root):
    """Build a p4p client wired directly to the running EpicsPvServer.

    The server and client must rendezvous without UDP broadcast/search: that
    discovery path is unreliable over loopback on CI runners (the same
    limitation that disables this test on macOS ARM64), and the EPICS default
    ports are not always bindable on CI, so the server may fall back to an
    ephemeral port.

    Read the server's actual bound TCP port and point the client at it via
    EPICS_PVA_NAME_SERVERS. In PVXS this performs the channel search over a
    direct TCP connection to the named server, bypassing UDP broadcast and UDP
    search (the client resolves the PV even with every UDP search destination
    removed). useenv=False keeps ambient EPICS_* settings from re-introducing
    UDP discovery.

    Raises RuntimeError if the EPICS server has not started or its config does
    not expose a server port, so an infrastructure or p4p API change surfaces as
    a clear message rather than an opaque AttributeError/KeyError.
    """
    server = getattr(root.epics, '_server', None)
    if server is None:
        raise RuntimeError('EpicsPvServer is not started; cannot determine the '
                           'PVA server port for the test client')

    conf = server.conf()
    port = conf.get('EPICS_PVA_SERVER_PORT')
    if not port:
        raise RuntimeError('EpicsPvServer config has no EPICS_PVA_SERVER_PORT; '
                           'cannot determine the PVA server port for the test '
                           'client (config keys: {})'.format(sorted(conf)))
    return Context('pva', conf={
        'EPICS_PVA_NAME_SERVERS': '127.0.0.1:{}'.format(port),
        'EPICS_PVA_AUTO_ADDR_LIST': 'NO',
        'EPICS_PVA_ADDR_LIST': '',
    }, useenv=False)


def wait_pv_value(ctxt, pv_name, expected, timeout=PropagateTimeout, transform=None):
    start = time.monotonic()

    while True:
        try:
            value = ctxt.get(pv_name)
            if transform is not None:
                value = transform(value)
            if value == expected:
                return
        except Exception:
            pass

        if (time.monotonic() - start) > timeout:
            raise AssertionError('Timed out waiting for pv_name={} expected={} last={}'.format(
                pv_name,
                expected,
                value if 'value' in locals() else 'unavailable'))

        time.sleep(POLL_INTERVAL)

def test_local_root():
    """
    Test Epics Server
    """
    # Test both autogeneration and mapping of PV names
    pv_map_states = [False, True]

    # setup the P4P client
    # https://mdavidsaver.github.io/p4p/client.html#usage
    print( Context.providers() )

    for s in pv_map_states:
        with LocalRootWithEpics(use_map=s) as root:
            # Device EPICS PV name prefix
            device_epics_prefix=epics_prefix+':LocalRoot:SimpleDev'

            # Test dump method
            root.epics.dump()

            # Test list method
            root.epics.list()

            # Build a client bound directly to this server instance. Each
            # iteration starts a fresh server, so build a fresh client.
            try:
                client = make_pva_client(root)
            except RuntimeError as exc:
                pytest.skip(f'EPICS PVA socket setup unavailable: {exc}')

            # The context manager guarantees the client is closed before the
            # server is torn down, even if an assertion below fails.
            with client as ctxt:
                # Wait for PVs to become visible through the EPICS server.
                wait_pv_value(ctxt, device_epics_prefix+':LocalRwInt', 0, timeout=PV_DISCOVERY_TIMEOUT)

                # Test RW a variable holding an scalar value
                pv_name=device_epics_prefix+':LocalRwInt'
                test_value=314
                ctxt.put(pv_name, test_value)
                wait_pv_value(ctxt, pv_name, test_value)
                test_result=ctxt.get(pv_name)
                if test_result != test_value:
                    raise AssertionError('pv_name={}: test_value={}; test_result={}'.format(pv_name, test_value, test_result))

                # Test WO a variable holding an scalar value
                pv_name=device_epics_prefix+':LocalWoInt'
                test_value=314
                ctxt.put(pv_name, test_value)

                # Test RW a variable holding a float value
                pv_name=device_epics_prefix+':LocalRwFloat'
                test_value=5.67
                ctxt.put(pv_name, test_value)
                wait_pv_value(ctxt, pv_name, test_value, transform=lambda value: round(value,2))
                test_result=round(ctxt.get(pv_name),2)
                if test_result != test_value:
                    raise AssertionError('pvStates={} pv_name={}: test_value={}; test_result={}'.format(s, pv_name, test_value, test_result))

                # Test a native Python float is served as a double with no float32 precision loss.
                # The initial value 0.1 and the put value must read back with exact equality.
                pv_name=device_epics_prefix+':LocalRwDouble'
                test_value=0.1
                wait_pv_value(ctxt, pv_name, test_value)
                test_result=ctxt.get(pv_name)
                if test_result != test_value:
                    raise AssertionError('pvStates={} pv_name={}: test_value={}; test_result={}'.format(s, pv_name, test_value, test_result))
                test_value=5.67
                ctxt.put(pv_name, test_value)
                wait_pv_value(ctxt, pv_name, test_value)
                test_result=ctxt.get(pv_name)
                if test_result != test_value:
                    raise AssertionError('pvStates={} pv_name={}: test_value={}; test_result={}'.format(s, pv_name, test_value, test_result))

                # Test RW a variable holding an scalar value
                pv_name=device_epics_prefix+':RemoteRwInt'
                test_value=314
                ctxt.put(pv_name, test_value)
                wait_pv_value(ctxt, pv_name, test_value)
                test_result=ctxt.get(pv_name)
                if test_result != test_value:
                    raise AssertionError('pv_name={}: test_value={}; test_result={}'.format(pv_name, test_value, test_result))

                # Test WO a variable holding an scalar value
                pv_name=device_epics_prefix+':RemoteWoInt'
                test_value=314
                ctxt.put(pv_name, test_value)

                # Test RPC: set LocalRwInt to non-zero, call rpc to reset, verify it's zero
                pv_name=device_epics_prefix+':LocalRwInt'
                rpc_pv=device_epics_prefix+':ResetLocalRwInt'
                test_value=42
                ctxt.put(pv_name, test_value)
                wait_pv_value(ctxt, pv_name, test_value)

                # Use a separate context for rpc() to avoid tainting the main
                # context's NTScalar unwrapping for subsequent get() calls. The
                # context manager guarantees the client is closed even if rpc()
                # raises.
                uri = NTURI([])
                with make_pva_client(root) as rpc_ctxt:
                    rpc_ctxt.rpc(rpc_pv, uri.wrap(rpc_pv))

                wait_pv_value(ctxt, pv_name, 0)
                test_result=ctxt.get(pv_name)
                if test_result != 0:
                    raise AssertionError('RPC reset failed: pv_name={}: expected=0; test_result={}'.format(pv_name, test_result))

                # Test RPC with argument: call rpc with arg to set LocalRwInt to a specific value
                pv_name=device_epics_prefix+':LocalRwInt'
                rpc_pv=device_epics_prefix+':SetLocalRwInt'
                test_value=99
                uri = NTURI([('arg', 'i')])
                with make_pva_client(root) as rpc_ctxt:
                    rpc_ctxt.rpc(rpc_pv, uri.wrap(rpc_pv, kws={'arg': test_value}))

                wait_pv_value(ctxt, pv_name, test_value)
                test_result=ctxt.get(pv_name)
                if test_result != test_value:
                    raise AssertionError('RPC set failed: pv_name={}: expected={}; test_result={}'.format(pv_name, test_value, test_result))

def test_enum_invalid_value_served_at_index_zero():
    """
    An enum variable holding a value outside its enum map must not abort
    EpicsPvServer._start(). The PV is served with index 0 and the remaining
    PVs still resolve.
    """
    with LocalRootWithEpics(use_map=False) as root:
        device_epics_prefix=epics_prefix+':LocalRoot:SimpleDev'

        # The holder for RemoteRwEnum used to raise ValueError here, leaving
        # the server unset while _started was already True.
        assert root.SimpleDev.RemoteRwEnum.valueDisp() == 'INVALID: 7'
        assert root.epics._started is True
        assert root.epics._server is not None

        try:
            client = make_pva_client(root)
        except RuntimeError as exc:
            pytest.skip(f'EPICS PVA socket setup unavailable: {exc}')

        with client as ctxt:
            # p4p unwraps NTEnum to an int subclass holding the index
            wait_pv_value(ctxt, device_epics_prefix+':RemoteRwEnum', 0, timeout=PV_DISCOVERY_TIMEOUT, transform=int)
            wait_pv_value(ctxt, device_epics_prefix+':LocalRwInt', 0)


class _FakeRpcOp:
    """Minimal stand-in for a p4p ServerOperation carrying an RPC request."""

    def __init__(self, query=None):
        self._query = {} if query is None else query
        self.done_calls = []

    def value(self):
        class _Req:
            pass
        req = _Req()
        req.query = self._query
        return req

    def done(self, value=None, error=None):
        self.done_calls.append({'value': value, 'error': error})


def test_rpc_handler_reports_command_exception_as_str():
    """
    When the command raises, EpicsPvHandler.rpc must complete the operation
    with error=str(exc). p4p's ServerOperation.done() type-checks error as a
    str, so handing it the exception instance raises TypeError inside p4p and
    the client sees p4p's "incorrect type" text instead of the PyRogue error.
    """
    with LocalRoot() as root:
        handler = pyrogue.protocols.epicsV4.EpicsPvHandler(
            valType = 'i',
            var     = root.SimpleDev.RaisingCmd,
            log     = pr.logInit(cls=root.SimpleDev.RaisingCmd, name='test'))

        op = _FakeRpcOp()
        handler.rpc(None, op)

        assert len(op.done_calls) == 1
        error = op.done_calls[0]['error']
        assert isinstance(error, str)
        assert error == RAISING_CMD_MESSAGE
        assert op.done_calls[0]['value'] is None


def test_rpc_command_exception_reaches_client():
    """
    An RPC on a command that raises must surface the PyRogue exception text
    to the EPICS client as a RemoteError, not p4p's own TypeError about the
    error argument type.
    """
    with LocalRootWithEpics(use_map=False) as root:
        rpc_pv = epics_prefix+':LocalRoot:SimpleDev:RaisingCmd'

        try:
            client = make_pva_client(root)
        except RuntimeError as exc:
            pytest.skip(f'EPICS PVA socket setup unavailable: {exc}')

        uri = NTURI([])
        with client as ctxt:
            with pytest.raises(RemoteError) as excinfo:
                ctxt.rpc(rpc_pv, uri.wrap(rpc_pv), timeout=PV_DISCOVERY_TIMEOUT)

        assert RAISING_CMD_MESSAGE in str(excinfo.value)
        assert 'incorrect type' not in str(excinfo.value)


def test_start_not_marked_started_when_holder_raises(monkeypatch):
    """
    If creating a PV holder raises, _start() must leave _started False so a
    later _start() call can retry instead of returning at the started guard.
    """
    def boom(*args, **kwargs):
        raise RuntimeError('holder construction failed')

    with LocalRoot() as root:
        server = pyrogue.protocols.epicsV4.EpicsPvServer(
            base      = epics_prefix,
            root      = root,
            pvMap     = None,
            incGroups = None,
            excGroups = None,
        )

        monkeypatch.setattr(pyrogue.protocols.epicsV4, 'EpicsPvHolder', boom)
        with pytest.raises(RuntimeError, match='holder construction failed'):
            server._start()
        assert server._started is False
        assert server._server is None

        # With holder construction working again, _start() is not short-circuited
        monkeypatch.undo()
        try:
            server._start()
            assert server._started is True
            assert server._server is not None
        finally:
            server._stop()


if __name__ == "__main__":
    test_local_root()
