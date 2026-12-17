#-----------------------------------------------------------------------------
# This file is part of the rogue software platform. It is subject to
# the license terms in the LICENSE.txt file found in the top-level directory
# of this distribution and at:
#    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
# No part of the rogue software platform, including this file, may be
# copied, modified, propagated, or distributed except according to the terms
# contained in the LICENSE.txt file.
#-----------------------------------------------------------------------------

"""Regression tests for the Boost.Python binding parser behind the Python API docs.

``docs/src/_ext/rogue_boostpython_core.py`` scans ``src/rogue/**/*.cpp`` for
``bp::class_<...>`` expressions and renders the ``.def(...)`` docstrings on the
Python API pages. These tests pin the parser contract without building Sphinx.
"""

import importlib
import pathlib
import sys
import textwrap

import pytest

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
EXT_ROOT = REPO_ROOT / 'docs' / 'src' / '_ext'


@pytest.fixture(scope='module')
def core():
    # Import the Sphinx extension the same way scripts/generate_boostpython_api_docs.py does.
    if str(EXT_ROOT) not in sys.path:
        sys.path.insert(0, str(EXT_ROOT))
    return importlib.import_module('rogue_boostpython_core')


def parse_def(core, def_text):
    method = core.parse_method(def_text, 'rogue::interfaces::stream::Frame', {'ris': 'rogue::interfaces::stream'})
    assert method is not None
    return method


def test_keyword_arg_without_docstring_gives_empty_brief(core):
    method = parse_def(core, '"read", &ris::Frame::readPy, (bp::arg("offset") = 0)')
    assert method.args == ['offset']
    assert method.brief == ''


def test_multiple_keyword_args_without_docstring_give_empty_brief(core):
    method = parse_def(core, '"getBa", &ris::Frame::getBytearrayPy, (bp::arg("offset") = 0, bp::arg("count") = 0)')
    assert method.args == ['offset', 'count']
    assert method.brief == ''


def test_bp_args_without_docstring_gives_empty_brief(core):
    method = parse_def(core, '"getBa", &ris::Frame::getBytearrayPy, bp::args("offset", "count")')
    assert method.args == ['offset', 'count']
    assert method.brief == ''


def test_docstring_after_keyword_args_is_kept(core):
    method = parse_def(core, '"read", &ris::Frame::readPy, (bp::arg("offset") = 0), "Read frame payload."')
    assert method.args == ['offset']
    assert method.brief == 'Read frame payload.'


def test_docstring_without_args_is_kept(core):
    method = parse_def(core, '"getSize", &ris::Frame::getSize, "Return the frame size."')
    assert method.args == []
    assert method.brief == 'Return the frame size.'


def test_ctor_keyword_args_without_docstring_give_empty_ctor_doc(core, tmp_path, monkeypatch):
    # Mirror the rocev2 Server binding: bp::init with keyword args and no docstring.
    src_root = tmp_path / 'src' / 'rogue'
    pkg = src_root / 'widgets'
    pkg.mkdir(parents=True)
    (pkg / 'module.cpp').write_text('PyObject* module = PyImport_AddModule("rogue.widgets");\n')
    (pkg / 'Widget.cpp').write_text(textwrap.dedent('''
        namespace rw = rogue::widgets;
        void rw::Widget::setup_python() {
            bp::class_<rw::Widget, rw::WidgetPtr, boost::noncopyable>(
                "Widget",
                bp::init<std::string, uint32_t>(
                    (bp::arg("deviceName"),
                     bp::arg("rxQueueDepth") = 16)))
                .def("create", &rw::Widget::create)
                .staticmethod("create");
        }
    '''))
    monkeypatch.setattr(core, 'REPO_ROOT', tmp_path)
    monkeypatch.setattr(core, 'SRC_ROOT', src_root)

    parsed = core.parse_binding(pkg / 'Widget.cpp', core.load_module_paths())

    assert parsed is not None
    assert parsed.python_name == 'rogue.widgets.Widget'
    assert parsed.ctor_doc == ''
    rendered = core.render_class_section(parsed, include_init=False, include_internal=False, bindings_by_cpp={})
    assert '.. py:method:: __init__(deviceName, rxQueueDepth)' in '\n'.join(rendered)


def test_ctor_docstring_after_keyword_args_is_kept(core, tmp_path, monkeypatch):
    src_root = tmp_path / 'src' / 'rogue'
    pkg = src_root / 'widgets'
    pkg.mkdir(parents=True)
    (pkg / 'module.cpp').write_text('PyObject* module = PyImport_AddModule("rogue.widgets");\n')
    (pkg / 'Widget.cpp').write_text(textwrap.dedent('''
        namespace rw = rogue::widgets;
        void rw::Widget::setup_python() {
            bp::class_<rw::Widget, rw::WidgetPtr, boost::noncopyable>(
                "Widget",
                bp::init<uint32_t>((bp::arg("depth") = 16), "Create a widget."));
        }
    '''))
    monkeypatch.setattr(core, 'REPO_ROOT', tmp_path)
    monkeypatch.setattr(core, 'SRC_ROOT', src_root)

    parsed = core.parse_binding(pkg / 'Widget.cpp', core.load_module_paths())

    assert parsed is not None
    assert parsed.ctor_doc == 'Create a widget.'


def test_frame_binding_does_not_render_arg_names_as_briefs(core):
    # The rendered rogue.interfaces.stream.Frame page showed "offset" and
    # "count" as the read/getBa/write docstrings.
    source = core.SRC_ROOT / 'interfaces' / 'stream' / 'Frame.cpp'
    parsed = core.parse_binding(source, core.load_module_paths())
    assert parsed is not None

    methods = {method.name: method for method in parsed.methods}
    for name in ('read', 'getBa', 'write'):
        assert name in methods, f'Frame binding no longer defines {name}'
        assert methods[name].brief not in methods[name].args
