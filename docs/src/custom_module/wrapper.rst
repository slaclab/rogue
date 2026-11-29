.. _custom_wrapper:

==========================================
Wrapping Custom Module With PyRogue Device
==========================================

The example below builds on :ref:`custom_sourcefile` to show how a PyRogue
``Device`` wraps a custom C++ stream element. The ``BitInverter`` from the
source example is intentionally minimal, so this page uses a slightly fuller
pair of classes (``MyCustomSlave`` / ``MyCustomMaster`` in a module ``MyModule``)
that also expose status counters -- demonstrating how C++ accessor methods
become PyRogue Variables and Commands, alongside the stream connection hooks.

In practice, this file can be created as ``MyWrapper.py`` in the same Python
directory as the shared library produced by :ref:`custom_makefile`. The copy
shown here lives in ``docs/src/custom_module/examples/`` and is imported by the
scripts on the :ref:`custom_testing` page.

.. literalinclude:: examples/MyWrapper.py
   :language: python
   :start-at: import pyrogue

Related Topics
==============

- Testing the wrapped module: :ref:`custom_testing`
- Stream interface composition patterns: :doc:`/stream_interface/index`
