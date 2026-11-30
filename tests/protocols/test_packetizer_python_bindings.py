#!/usr/bin/env python3
#-----------------------------------------------------------------------------
# Title      : Packetizer Core / CoreV2 Python binding surface
#-----------------------------------------------------------------------------
# This file is part of the rogue software platform. It is subject to
# the license terms in the LICENSE.txt file found in the top-level directory
# of this distribution and at:
#    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
# No part of the rogue software platform, including this file, may be
# copied, modified, propagated, or distributed except according to the terms
# contained in the LICENSE.txt file.
#-----------------------------------------------------------------------------
#
# Pins the Python-visible control surface documented for the packetizer
# Core and CoreV2 classes. setTimeout() existed in C++ but was missing from
# the Boost.Python bindings, so pkt.setTimeout(...) raised AttributeError
# while the docs listed it as a common control.
#-----------------------------------------------------------------------------

import pytest

import rogue.protocols.packetizer


def _make_core(version):
    if version == 1:
        return rogue.protocols.packetizer.Core(False)
    return rogue.protocols.packetizer.CoreV2(False, False, False)


@pytest.mark.parametrize("version", [1, 2])
def test_packetizer_core_exposes_documented_controls(version):
    core = _make_core(version)
    for name in ("transport", "application", "getDropCount", "setTimeout"):
        assert callable(getattr(core, name)), f"{type(core).__name__}.{name} missing"


@pytest.mark.parametrize("version", [1, 2])
def test_packetizer_core_set_timeout_accepts_microseconds(version):
    core = _make_core(version)
    # Unit is microseconds per Core.h / CoreV2.h; the call must not raise.
    core.setTimeout(1000000)
    core.setTimeout(0)
