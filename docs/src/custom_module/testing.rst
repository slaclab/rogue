.. _custom_testing:

=========================
Testing The Custom Module
=========================

The following script tests the ``MyModule`` and ``MyWrapper``
implementations from the :ref:`custom_makefile` and :ref:`custom_wrapper`
steps (the fuller status-exposing classes introduced in :ref:`custom_wrapper`,
built the same way as the :ref:`custom_sourcefile` example).

The three scripts on this page live in ``docs/src/custom_module/examples/``
next to ``MyWrapper.py``. Run them from a directory where both ``MyWrapper``
and the compiled ``MyModule`` are importable, for example by adding both to
``PYTHONPATH``.

Note that ``TestRoot.__init__`` only builds the tree. Entering the ``with``
block is what starts it: ``Root.__enter__`` calls ``start()`` and
``Root.__exit__`` calls ``stop()``. Calling ``start()`` from ``__init__`` as
well would make the ``with`` statement fail with
``NodeError: Root is already started!`` and leave the Root threads running.

.. literalinclude:: examples/myTest.py
   :language: python
   :start-at: import pyrogue

The output of this Python script should look similar to the following, with a
different Rogue version string:

.. code::

   $ python myTest.py
   Rogue/pyrogue version v6.17.0. https://github.com/slaclab/rogue
   Sent 400 bytes in 2 frames
   Got  400 bytes in 2 frames

Testing With EPICS
==================

The following script is similar to the one above but exposes the Variables
through EPICS so external clients can drive them. The
:py:class:`~pyrogue.protocols.epicsV4.EpicsPvServer` is registered with
``addProtocol`` inside ``__init__`` and is started and stopped together with
the tree.

.. literalinclude:: examples/myEpicsTest.py
   :language: python
   :start-at: import time

Start the script above and generate frames using EPICS commands. You can also
monitor the counters. A simple example is shown below.

In the first terminal, ``dump()`` prints every served PV followed by the tree
path it maps to. The ``Root`` itself contributes a number of built-in PVs
(``SaveConfig``, ``LoadConfig``, ``PollEn``, the ``LoadConfigProcess`` and
``SaveConfigProcess`` devices, and so on); only the start of that list is
shown here.

.. code::

   $ python myEpicsTest.py
   Rogue/pyrogue version v6.17.0. https://github.com/slaclab/rogue
   myTest:MyRoot:enable -> MyRoot.enable
   myTest:MyRoot:ReadDevice -> MyRoot.ReadDevice
   myTest:MyRoot:WriteDevice -> MyRoot.WriteDevice
   myTest:MyRoot:RogueVersion -> MyRoot.RogueVersion
   myTest:MyRoot:RogueDirectory -> MyRoot.RogueDirectory
   myTest:MyRoot:SystemLog -> MyRoot.SystemLog
   myTest:MyRoot:SystemLogLast -> MyRoot.SystemLogLast
   myTest:MyRoot:ForceWrite -> MyRoot.ForceWrite
   myTest:MyRoot:InitAfterConfig -> MyRoot.InitAfterConfig
   myTest:MyRoot:Time -> MyRoot.Time
   myTest:MyRoot:LocalTime -> MyRoot.LocalTime
   myTest:MyRoot:PollEn -> MyRoot.PollEn
   myTest:MyRoot:WriteAll -> MyRoot.WriteAll
   myTest:MyRoot:ReadAll -> MyRoot.ReadAll
   myTest:MyRoot:SaveState -> MyRoot.SaveState
   myTest:MyRoot:SaveConfig -> MyRoot.SaveConfig
   myTest:MyRoot:LoadConfig -> MyRoot.LoadConfig
   ...
   myTest:MyRoot:testMaster:enable -> MyRoot.testMaster.enable
   myTest:MyRoot:testMaster:ReadDevice -> MyRoot.testMaster.ReadDevice
   myTest:MyRoot:testMaster:WriteDevice -> MyRoot.testMaster.WriteDevice
   myTest:MyRoot:testMaster:FrameCount -> MyRoot.testMaster.FrameCount
   myTest:MyRoot:testMaster:ByteCount -> MyRoot.testMaster.ByteCount
   myTest:MyRoot:testMaster:FrameSize -> MyRoot.testMaster.FrameSize
   myTest:MyRoot:testMaster:MyFrameGen -> MyRoot.testMaster.MyFrameGen
   myTest:MyRoot:testSlave:enable -> MyRoot.testSlave.enable
   myTest:MyRoot:testSlave:ReadDevice -> MyRoot.testSlave.ReadDevice
   myTest:MyRoot:testSlave:WriteDevice -> MyRoot.testSlave.WriteDevice
   myTest:MyRoot:testSlave:FrameCount -> MyRoot.testSlave.FrameCount
   myTest:MyRoot:testSlave:ByteCount -> MyRoot.testSlave.ByteCount
   Running

In the second terminal, generate two frames from EPICS. Variables are read and
written with ``pvget`` and ``pvput``. Commands are served as PVA RPC endpoints,
so ``MyFrameGen`` is executed with ``pvcall`` rather than ``pvput`` (see
:doc:`/built_in_modules/protocols/epicsV4/index`). ``MyFrameGen`` takes no
argument, so ``pvcall`` is given the PV name alone.

.. code::

   $ pvget myTest:MyRoot:testMaster:FrameCount
   myTest:MyRoot:testMaster:FrameCount 0

   $ pvget myTest:MyRoot:testSlave:FrameCount
   myTest:MyRoot:testSlave:FrameCount 0

   $ pvput myTest:MyRoot:testMaster:FrameSize 210
   Old : myTest:MyRoot:testMaster:FrameSize 0
   New : myTest:MyRoot:testMaster:FrameSize 210

   $ pvcall myTest:MyRoot:testMaster:MyFrameGen

   $ pvcall myTest:MyRoot:testMaster:MyFrameGen

   $ pvget myTest:MyRoot:testMaster:FrameCount
   myTest:MyRoot:testMaster:FrameCount 2

   $ pvget myTest:MyRoot:testMaster:ByteCount
   myTest:MyRoot:testMaster:ByteCount 420

   $ pvget myTest:MyRoot:testSlave:FrameCount
   myTest:MyRoot:testSlave:FrameCount 2

   $ pvget myTest:MyRoot:testSlave:ByteCount
   myTest:MyRoot:testSlave:ByteCount 420

Testing With A GUI
==================

The last test adds a locally attached GUI along with EPICS. This allows you to
experiment with how both the GUI and EPICS can manipulate Variables in
parallel.

In this test, the GUI is started in the main script alongside the core Rogue
application. It is also possible to start one or more remote GUIs, but that
workflow is described elsewhere.

:py:func:`pyrogue.pydm.runPyDM` connects to the tree through a
:py:class:`~pyrogue.interfaces.ZmqServer` rather than attaching to the
``Root`` object directly, so the script adds one to the tree and passes its
``address`` as ``serverList``. See :doc:`/pydm/starting_gui` for the other
``runPyDM`` options.

.. literalinclude:: examples/myEpicsGuiTest.py
   :language: python
   :start-at: import pyrogue

You can then start the server:

.. code::

   $ python myEpicsGuiTest.py

Related Topics
==============

- Stream interface narrative and examples: :doc:`/stream_interface/index`
- EPICS integration details: :doc:`/built_in_modules/protocols/epicsV4/index`
- PyDM GUI workflows: :doc:`/pydm/index`
