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

from collections import Counter

import pytest

try:
    from pydm import Display  # noqa: F401
    from qtpy.QtWidgets import QWidget  # noqa: F401
    import pyqtgraph  # noqa: F401
except Exception as exc:
    pytest.skip(
        f"PyDM/Qt test dependencies unavailable: {exc}",
        allow_module_level=True,
    )

from pyrogue.pydm.widgets.time_plotter import ColorSelector


def test_give_back_color_returns_color_to_pool():
    cs = ColorSelector()
    original = Counter(cs._colorList)

    color = cs.take_color('x')
    # The palette can contain multiple copies of the selected color.
    assert Counter(cs._colorList) + Counter([color]) == original

    cs.give_back_color('x')
    assert Counter(cs._colorList) == original


def test_give_back_color_allows_color_to_be_taken_again():
    cs = ColorSelector()
    cs._colorList = ['#000001']

    color = cs.take_color('a')
    assert color == '#000001'

    cs.give_back_color('a')
    assert cs.take_color('b') == '#000001'


def test_give_back_color_unknown_channel_raises_key_error():
    cs = ColorSelector()
    with pytest.raises(KeyError):
        cs.give_back_color('never-taken')
