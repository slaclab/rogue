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

import importlib.util
import zipfile

import pytest

import pyrogue as pr
import pyrogue.utilities.hls._RegInterfParser as parser


SAMPLE_HEADER = """\
#ifndef __APPLICATION_HW_H__
#define __APPLICATION_HW_H__

#define CTRL_REG_ADDR 0x100
#define CTRL_REG_BITS 32

#define STATUS_REG_ADDR 0x200
#define STATUS_REG_BITS 16

#define DATA_BUF_ADDR 0x300
#define DATA_BUF_WIDTH 32
#define DATA_BUF_DEPTH 64

#endif
"""


@pytest.fixture
def hls_zip(tmp_path):
    """Create a temporary zip file containing a mock HLS header."""
    hdr_dir = tmp_path / "solution" / "impl" / "ip"
    hdr_dir.mkdir(parents=True)
    hdr_file = hdr_dir / "test_hw.h"
    hdr_file.write_text(SAMPLE_HEADER)

    zip_path = tmp_path / "test_hls.zip"
    with zipfile.ZipFile(zip_path, 'w') as zf:
        zf.write(hdr_file, arcname="solution/impl/ip/test_hw.h")

    return str(zip_path)


def test_parse_remote_variable(hls_zip, monkeypatch, tmp_path):
    monkeypatch.setattr('builtins.input', lambda _: hls_zip)
    monkeypatch.chdir(tmp_path)

    monkeypatch.setattr(parser, 'vartype', 'RemoteVariable')
    result = parser.parse()

    assert len(result) > 0
    names = [r.name for r in result]
    assert any('CTRL' in n or 'STATUS' in n for n in names)

    for r in result:
        assert hasattr(r, 'name')
        assert hasattr(r, 'offset')
        assert hasattr(r, 'bitSize')


def test_parse_remote_command(hls_zip, monkeypatch, tmp_path):
    monkeypatch.setattr('builtins.input', lambda _: hls_zip)
    monkeypatch.chdir(tmp_path)

    monkeypatch.setattr(parser, 'vartype', 'RemoteCommand')
    result = parser.parse()

    assert len(result) > 0
    for r in result:
        assert hasattr(r, 'name')
        assert hasattr(r, 'offset')
        assert hasattr(r, 'bitSize')
        assert hasattr(r, 'function')


def test_parse_width_over_64_exits(monkeypatch, tmp_path):
    wide_header = """\
#define WIDE_REG_ADDR 0x400
#define WIDE_REG_BITS 128
"""
    hdr_dir = tmp_path / "solution"
    hdr_dir.mkdir()
    hdr_file = hdr_dir / "wide_hw.h"
    hdr_file.write_text(wide_header)

    zip_path = tmp_path / "wide_hls.zip"
    with zipfile.ZipFile(zip_path, 'w') as zf:
        zf.write(hdr_file, arcname="solution/wide_hw.h")

    monkeypatch.setattr('builtins.input', lambda _: str(zip_path))
    monkeypatch.chdir(tmp_path)

    monkeypatch.setattr(parser, 'vartype', 'RemoteVariable')
    with pytest.raises(SystemExit):
        parser.parse()


def test_parse_nonexistent_zip(monkeypatch, tmp_path):
    monkeypatch.setattr('builtins.input', lambda _: str(tmp_path / "missing.zip"))
    monkeypatch.chdir(tmp_path)

    monkeypatch.setattr(parser, 'vartype', 'RemoteVariable')
    with pytest.raises(SystemExit):
        parser.parse()


def _load_generated_application(path):
    """Import the generated ``application.py`` and return its Application class."""
    spec = importlib.util.spec_from_file_location('generated_application', path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.Application


def test_write_remote_variable_adds_nodes_to_device(monkeypatch, tmp_path):
    monkeypatch.chdir(tmp_path)
    monkeypatch.setattr(parser, 'vartype', 'RemoteVariable')

    records = [
        parser.RemoteVariable(name='CTRL_REG', description='remote variable', offset=0x100, bitSize=32),
        parser.RemoteVariable(name='STATUS_REG', description='remote variable', offset=0x200, bitSize=16),
    ]
    parser.write(records)

    Application = _load_generated_application(tmp_path / 'application.py')
    app = Application(name='app')

    assert isinstance(app.CTRL_REG, pr.RemoteVariable)
    assert isinstance(app.STATUS_REG, pr.RemoteVariable)
    assert app.CTRL_REG.offset == 0x100
    assert app.STATUS_REG.offset == 0x200
    assert app.CTRL_REG.mode == 'RW'


def test_write_remote_command_adds_nodes_to_device(monkeypatch, tmp_path):
    monkeypatch.chdir(tmp_path)
    monkeypatch.setattr(parser, 'vartype', 'RemoteCommand')

    records = [
        parser.RemoteCommand(name='START_CMD', description='remote command', offset=0x300, bitSize=8),
    ]
    parser.write(records)

    Application = _load_generated_application(tmp_path / 'application.py')
    app = Application(name='app')

    assert isinstance(app.START_CMD, pr.RemoteCommand)
    assert app.START_CMD.offset == 0x300


def test_named_tuple_defaults():
    rv = parser.RemoteVariable()
    assert rv.name == 'VarName'
    assert rv.bitSize == 8
    assert rv.mode == 'RW'

    rc = parser.RemoteCommand()
    assert rc.name == 'CmdName'
    assert rc.bitSize == 8


if __name__ == "__main__":
    pytest.main([__file__, "-v"])
