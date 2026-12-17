#-----------------------------------------------------------------------------
# This file is part of the rogue software platform. It is subject to
# the license terms in the LICENSE.txt file found in the top-level directory
# of this distribution and at:
#    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
# No part of the rogue software platform, including this file, may be
# copied, modified, propagated, or distributed except according to the terms
# contained in the LICENSE.txt file.
#-----------------------------------------------------------------------------

"""Regression tests for the Boost.Python API docs extension.

``docs/src/_ext/rogue_boostpython_core.py`` renders the Python API pages by
pairing each ``.def(...)`` binding with the Doxygen comment of the C++ member
it targets. These tests pin the lookup order so a Python alias cannot shadow
the bound C++ member, and so a Python-overridable wrapper class documents its
own constructor. They only read the source tree; no compiled module is needed.
"""

import pathlib
import sys

import pytest

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
EXT_DIR = REPO_ROOT / 'docs' / 'src' / '_ext'


@pytest.fixture(scope='module')
def bindings():
    if str(EXT_DIR) not in sys.path:
        sys.path.insert(0, str(EXT_DIR))
    import rogue_boostpython_core as core
    return core.scan_bindings()


def method(binding, name):
    matches = [m for m in binding.methods if m.name == name]
    assert len(matches) == 1, f'expected one {name} binding, found {len(matches)}'
    return matches[0]


def test_transaction_error_documents_bound_errorstr(bindings):
    """``.def("error", &Transaction::errorStr)`` renders the errorStr comment."""
    error = method(bindings['rogue.interfaces.memory.Transaction'], 'error')
    assert error.cpp_target == 'rogue::interfaces::memory::Transaction::errorStr'
    assert list(error.params) == ['error']


def test_variable_ctor_documents_bound_wrap_class(bindings):
    """memory.Variable binds VariableWrap, so its 14-argument ctor is rendered."""
    variable = bindings['rogue.interfaces.memory.Variable']
    assert len(variable.ctor_args) == 14
    assert {'model', 'listData'} <= set(variable.ctor_args)


def test_stream_slave_ctor_falls_back_to_base_class(bindings):
    """stream.SlaveWrap has no documented ctor, so the Slave ctor is used."""
    slave = bindings['rogue.interfaces.stream.Slave']
    assert slave.ctor_cpp_target == 'rogue::interfaces::stream::Slave'
    assert slave.ctor_doc


def test_prbs_set_taps_uses_wrapper_doxygen(bindings):
    """The Python wrapper takes one buffer. The C++ overload takes a count and a pointer."""
    taps = method(bindings['rogue.utilities.Prbs'], 'setTaps')
    assert taps.args == list(taps.params) == ['taps']
    assert taps.binding_target == 'rogue::utilities::Prbs::setTapsPy'
    assert taps.cpp_target == 'rogue::utilities::Prbs::setTaps'


@pytest.mark.parametrize('name', ['read', 'write'])
def test_frame_buffer_precedes_optional_offset(bindings, name):
    frame_io = method(bindings['rogue.interfaces.stream.Frame'], name)
    assert frame_io.signature == f'{name}(buffer, offset=0)'
    assert list(frame_io.params) == ['buffer', 'offset']


def test_frame_get_ba_finds_renamed_wrapper(bindings):
    """getBa binds getBytearrayPy, so appending Py to the Python name would miss it."""
    get_ba = method(bindings['rogue.interfaces.stream.Frame'], 'getBa')
    assert list(get_ba.params) == ['offset', 'count']
    assert get_ba.returns


def test_stream_master_keeps_operator_and_internal_targets(bindings):
    master = bindings['rogue.interfaces.stream.Master']
    rshift = method(master, '__rshift__')
    assert rshift.cpp_target == 'rogue::interfaces::stream::Master::rshiftPy'
    assert rshift.brief

    stop = method(master, '_stop')
    assert stop.cpp_target == 'rogue::interfaces::stream::Master::stop'
    assert stop.is_internal
    assert stop.brief
