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
it targets. These tests pin the lookup order: the function the ``.def()``
actually binds wins over a same-named C++ overload, a Python alias cannot
shadow the bound C++ member, and a Python-overridable wrapper class documents
its own constructor. They only read the source tree; no compiled module is
needed.

The first group scans the real ``src/`` tree. The second group builds a small
synthetic include/src tree so the ``...Py`` wrapper rule is pinned without
depending on the real headers.
"""

import pathlib
import sys
import textwrap

import pytest

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
EXT_DIR = REPO_ROOT / 'docs' / 'src' / '_ext'

if str(EXT_DIR) not in sys.path:
    sys.path.insert(0, str(EXT_DIR))

import rogue_boostpython_core as core  # noqa: E402


# ---------------------------------------------------------------------------
# Real-tree lookups: bound C++ target over Python alias, wrapper constructors
# ---------------------------------------------------------------------------

@pytest.fixture(scope='module')
def bindings():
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


def test_prbs_settaps_documents_py_wrapper(bindings):
    """``.def("setTaps", &Prbs::setTapsPy)`` renders the setTapsPy comment."""
    set_taps = method(bindings['rogue.utilities.Prbs'], 'setTaps')
    assert set_taps.binding_target == 'rogue::utilities::Prbs::setTapsPy'
    assert 'tapCnt' not in set_taps.params


# ---------------------------------------------------------------------------
# Synthetic-tree lookups: ...Py wrapper bindings
# ---------------------------------------------------------------------------

HEADER = textwrap.dedent('''
    namespace rogue {
    namespace utilities {

    /**
     * @brief Fake class used to exercise the docs parser.
     */
    class Fake {
       public:
        /**
         * @brief Configures LFSR taps.
         * @param tapCnt Number of tap entries in \\p taps.
         * @param taps Pointer to tap index array.
         */
        void setTaps(uint32_t tapCnt, uint8_t* taps);

        /**
         * @brief Configures LFSR taps from a Python sequence.
         * @param p Python object containing tap values.
         */
        void setTapsPy(boost::python::object p);

        /**
         * @brief Marks completion with a formatted C-string error.
         * @param fmt printf-style format string.
         */
        void error(const char* fmt, ...);

        /**
         * @brief Marks completion with an error string (Python interface).
         * @param error Error message.
         */
        void errorStr(std::string error);

        /**
         * @brief Connects a stream slave to this master.
         * @param other Slave to connect.
         */
        void rshiftPy(boost::python::object other);

        /**
         * @brief Stops processing.
         */
        void stop();
    };
    }  // namespace utilities
    }  // namespace rogue
''')

SOURCE = textwrap.dedent('''
    namespace ru = rogue::utilities;
    namespace bp = boost::python;

    void ru::Fake::setup_python() {
        bp::class_<ru::Fake, ru::FakePtr, boost::noncopyable>("Fake", bp::init<>())
            .def("setTaps", &ru::Fake::setTapsPy, (bp::arg("taps")))
            .def("error", &ru::Fake::errorStr)
            .def("__rshift__", &ru::Fake::rshiftPy)
            .def("_stop", &ru::Fake::stop);
    }
''')

MODULE = 'PyImport_AddModule("rogue.utilities")\n'


@pytest.fixture
def fake_binding(tmp_path, monkeypatch):
    """Parse a synthetic ``Fake`` binding and return its methods by name."""
    include_dir = tmp_path / 'include' / 'rogue' / 'utilities'
    src_dir = tmp_path / 'src' / 'rogue' / 'utilities'
    include_dir.mkdir(parents=True)
    src_dir.mkdir(parents=True)
    (include_dir / 'Fake.h').write_text(HEADER)
    (src_dir / 'Fake.cpp').write_text(SOURCE)
    (src_dir / 'module.cpp').write_text(MODULE)

    monkeypatch.setattr(core, 'REPO_ROOT', tmp_path)
    monkeypatch.setattr(core, 'SRC_ROOT', tmp_path / 'src' / 'rogue')

    parsed = core.parse_binding(src_dir / 'Fake.cpp', core.load_module_paths())
    assert parsed is not None
    assert parsed.python_name == 'rogue.utilities.Fake'
    return {method.name: method for method in parsed.methods}


def test_py_wrapper_binding_uses_wrapper_doxygen(fake_binding):
    """``.def("setTaps", &Fake::setTapsPy)`` documents setTapsPy, not setTaps."""
    method = fake_binding['setTaps']
    assert method.brief == 'Configures LFSR taps from a Python sequence.'
    assert method.params == {'p': 'Python object containing tap values.'}
    assert 'tapCnt' not in method.params
    # The Python-facing cross reference still points at the Python name.
    assert method.cpp_target == 'rogue::utilities::Fake::setTaps'
    assert method.binding_target == 'rogue::utilities::Fake::setTapsPy'


def test_renamed_binding_prefers_bound_function_doxygen(fake_binding):
    """``.def("error", &Fake::errorStr)`` documents errorStr, not error()."""
    method = fake_binding['error']
    assert method.brief == 'Marks completion with an error string (Python interface).'
    assert list(method.params) == ['error']
    assert method.cpp_target == 'rogue::utilities::Fake::errorStr'


def test_dunder_and_internal_bindings_keep_bound_target(fake_binding):
    """Dunder and underscore-prefixed names are not rewritten and still resolve."""
    rshift = fake_binding['__rshift__']
    assert rshift.cpp_target == 'rogue::utilities::Fake::rshiftPy'
    assert rshift.brief == 'Connects a stream slave to this master.'

    stop = fake_binding['_stop']
    assert stop.cpp_target == 'rogue::utilities::Fake::stop'
    assert stop.brief == 'Stops processing.'
    assert stop.is_internal
