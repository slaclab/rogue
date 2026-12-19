.. _custom_wrapper:

==========================================
Wrapping Custom Module With PyRogue Device
==========================================

After :ref:`building MyModule <custom_makefile>`, use
``docs/src/custom_module/examples/MyWrapper.py`` to expose each C++ endpoint
as a PyRogue ``Device``. The wrapper maps the counters to read-only Variables,
the frame size to a writable Variable, and ``myFrameGen()`` to a Command.
The stream hooks let the scripts connect the devices with ``>>`` or ``<<``.

.. literalinclude:: examples/MyWrapper.py
   :language: python
   :start-at: import pyrogue

Related Topics
==============

- Testing the wrapped module: :ref:`custom_testing`
- Stream interface composition patterns: :doc:`/stream_interface/index`
