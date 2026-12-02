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

# Regression coverage for the ColorSelector palette in the time plotter. A
# missing comma between two adjacent string literals once concatenated them
# into a single '#838a06#188a06' entry, which is not a valid colour and made
# the affected curve render black with an invalid legend stylesheet.

import re

import pytest

try:
    from pydm import Display  # noqa: F401
    from qtpy.QtWidgets import QWidget  # noqa: F401
except Exception as exc:
    pytest.skip(
        f"PyDM/Qt test dependencies unavailable: {exc}",
        allow_module_level=True,
    )

from pyrogue.pydm.widgets.time_plotter import ColorSelector

HEX_COLOR = re.compile(r'^#[0-9a-fA-F]{6}$')


def test_color_list_entries_are_valid_hex_colors():
    selector = ColorSelector()
    for color in selector._colorList:
        assert HEX_COLOR.match(color), f"invalid palette entry {color!r}"


def test_take_color_returns_valid_hex_color_for_every_palette_entry():
    selector = ColorSelector()
    count = len(selector._colorList)
    for idx in range(count):
        color = selector.take_color(f"chan{idx}")
        assert HEX_COLOR.match(color), f"invalid colour {color!r} for chan{idx}"
