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
    core = pytest.importorskip('rogue_boostpython_core')
    return core.scan_bindings()


def method(binding, name):
    matches = [m for m in binding.methods if m.name == name]
    assert len(matches) == 1, f'expected one {name} binding, found {len(matches)}'
    return matches[0]


def test_transaction_error_documents_bound_errorstr(bindings):
    """``.def("error", &Transaction::errorStr)`` renders the errorStr comment."""
    error = method(bindings['rogue.interfaces.memory.Transaction'], 'error')
    assert error.cpp_target == 'rogue::interfaces::memory::Transaction::errorStr'
    assert error.brief.startswith('Marks transaction completion with an error string')
    assert list(error.params) == ['error']


def test_variable_ctor_documents_bound_wrap_class(bindings):
    """memory.Variable binds VariableWrap, so its 14-argument ctor is rendered."""
    variable = bindings['rogue.interfaces.memory.Variable']
    assert variable.ctor_args == [
        'name', 'mode', 'minimum', 'maximum', 'offset', 'bitOffset', 'bitSize',
        'overlapEn', 'verify', 'bulkOpEn', 'updateNotify', 'model', 'listData',
        'retryCount',
    ]


def test_stream_slave_ctor_falls_back_to_base_class(bindings):
    """stream.SlaveWrap has no documented ctor, so the Slave ctor is used."""
    slave = bindings['rogue.interfaces.stream.Slave']
    assert slave.ctor_cpp_target == 'rogue::interfaces::stream::Slave'
    assert slave.ctor_doc.startswith('Constructs a stream slave')


def test_wrapped_ctor_keeps_base_ctor_details(bindings):
    """memory.Hub binds HubWrap; its ctor keeps the Hub notes minus the C++-only advice."""
    hub = bindings['rogue.interfaces.memory.Hub']
    assert hub.ctor_args == ['offset', 'min', 'max']
    assert 'virtual-root' in hub.ctor_doc
    assert 'create()' not in hub.ctor_doc
