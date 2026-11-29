#-----------------------------------------------------------------------------
# This file is part of the rogue software platform. It is subject to
# the license terms in the LICENSE.txt file found in the top-level directory
# of this distribution and at:
#    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
# No part of the rogue software platform, including this file, may be
# copied, modified, propagated, or distributed except according to the terms
# contained in the LICENSE.txt file.
#-----------------------------------------------------------------------------

"""Execute the ``@self.command`` examples in local_command.rst.

docs/src/pyrogue_tree/core/local_command.rst inlines its snippets as
``.. code-block:: python`` directives rather than ``literalinclude`` files, so
nothing else ever imports them. These tests pull the decorator examples out of
the RST, exec them, and invoke the documented commands against a local ``Root``
so the published snippets cannot drift away from the real ``Device`` method
signatures they call.
"""

import pathlib
import textwrap

import pyrogue as pr
import pytest

pytestmark = pytest.mark.integration

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
PAGE = REPO_ROOT / 'docs' / 'src' / 'pyrogue_tree' / 'core' / 'local_command.rst'


def python_code_blocks(path):
    """Return the dedented body of every ``.. code-block:: python`` in path."""
    lines = path.read_text().splitlines()
    blocks = []
    i = 0
    while i < len(lines):
        if lines[i].strip() != '.. code-block:: python':
            i += 1
            continue
        i += 1
        body = []
        while i < len(lines) and (lines[i].strip() == '' or lines[i].startswith(' ')):
            body.append(lines[i])
            i += 1
        blocks.append(textwrap.dedent('\n'.join(body)).strip('\n'))
    return blocks


def load_device_defining(symbol):
    """Exec the one documented snippet containing ``symbol`` and return its MyDevice."""
    matches = [b for b in python_code_blocks(PAGE) if symbol in b]
    assert len(matches) == 1, f'expected one snippet containing {symbol!r}, found {len(matches)}'

    namespace = {}
    exec(compile(matches[0], str(PAGE), 'exec'), namespace)
    return namespace['MyDevice']


class ExampleRoot(pr.Root):
    def __init__(self, device_cls):
        super().__init__(name='root', pollEn=False)
        self.add(device_cls(name='MyDevice'))


def test_save_snapshot_decorator_example_writes_yaml(tmp_path):
    """The SaveSnapshot example calls Device.saveYaml with a complete signature."""
    target = tmp_path / 'snapshot.yml'

    with ExampleRoot(load_device_defining('def SaveSnapshot')) as root:
        root.MyDevice.SaveSnapshot(str(target))

    assert target.is_file()
    assert 'MyDevice' in target.read_text()


def test_report_path_decorator_example_prints_command_path(capsys):
    """The ReportPath example receives the command node and reports its path."""
    with ExampleRoot(load_device_defining('def ReportPath')) as root:
        root.MyDevice.ReportPath()

    assert 'Command path: root.MyDevice.ReportPath' in capsys.readouterr().out
