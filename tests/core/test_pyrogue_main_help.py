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

# Regression coverage for the `python -m pyrogue` client entry point. The
# ArgumentParser used to be built as ArgumentParser('Pyrogue Client'), which
# sets `prog` rather than `description`, so --help advertised a bogus program
# name and carried no description at all.

import subprocess
import sys


def _runHelp():
    return subprocess.run(
        [sys.executable, '-m', 'pyrogue', '--help'],
        capture_output=True,
        text=True,
        timeout=60,
    )


def test_pyrogue_main_help_usage_names_module_invocation():
    result = _runHelp()
    assert result.returncode == 0, result.stderr

    # Importing pyrogue prints a version banner before argparse runs, so look
    # for the usage line anywhere in stdout rather than on the first line.
    usageLines = [line for line in result.stdout.splitlines() if line.startswith('usage:')]
    assert usageLines, result.stdout
    assert usageLines[0].startswith('usage: python -m pyrogue'), usageLines[0]
    assert not any(line.startswith('usage: Pyrogue Client') for line in result.stdout.splitlines())


def test_pyrogue_main_help_shows_description():
    result = _runHelp()
    assert result.returncode == 0, result.stderr
    assert 'Pyrogue Client' in result.stdout.splitlines(), result.stdout


if __name__ == "__main__":
    sys.exit(subprocess.call([sys.executable, '-m', 'pytest', __file__, '-v']))
