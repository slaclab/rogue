.. _interfaces_memory_hub_ex:
.. _memory_interface_hub:

===================
Memory Hub Patterns
===================

A ``Hub`` sits between upstream memory initiators and downstream memory
responders. It can apply address offsets, group bus segments, translate one
addressing model into another, or split one incoming ``Transaction`` into
multiple downstream operations.

Most users do not need to subclass a raw ``Hub`` directly. In PyRogue,
``Device`` already builds on hub behavior and is the usual way to organize a
memory map. Custom ``Hub`` code becomes useful when the bus behavior itself must
be translated or manipulated.

Typical cases include paged register windows, composite address maps that need
special routing, or adaptation layers where one upstream transaction becomes
several downstream register operations.

What A ``Hub`` Does
===================

Compared with a plain ``Slave``, a ``Hub`` usually has two extra jobs:

- It exposes an upstream address window that may differ from the downstream one
- It may need to generate multiple downstream transactions to service one
  upstream request

That makes ``Hub`` the right abstraction whenever address translation is part of
the design.

Python Translation Hub Example
==============================

The example below sketches a paged translation device. Imagine a downstream
hardware block that exposes:

- An address register at ``0x100``
- A write-data register at ``0x104``
- A read-data register at ``0x108``

The ``Hub`` translates one upstream read or write request into those staged
register operations.

Downstream requests are built from the device's local offset rather than its
full address: every ``Hub`` between this device and the memory slave adds its
own offset as the transaction passes through.

.. literalinclude:: examples/hub_translation.py
   :language: python
   :start-at: import pyrogue as pr

This pattern is often easier to integrate as a ``Device`` than as a raw
``Hub``, because the ``Device`` participates naturally in the normal PyRogue
tree and already carries locking and address-map structure with it.

Using A Python Device Hub
=========================

Once the translation logic is packaged as a ``Device``, it can be inserted into
an ordinary PyRogue tree like any other node. That is usually the most useful
way to deploy a hub-style translation layer in practice.

.. code-block:: python

   import pyrogue as pr

   class ExampleRoot(pr.Root):
       def __init__(self):
           super().__init__(name="MyRoot")

           # Add an FPGA-facing device at 0x1000 that contains the staged
           # paged-memory interface used by the translation device.
           self.add(SomeFpgaDevice(name="Fpga", offset=0x1000))

           # Add the translation device at relative offset 0x10 within Fpga.
           # Its downstream base address becomes 0x1010, while it exposes its
           # own translated upstream address space to child devices.
           self.Fpga.add(MyTranslationDevice(name="TranBase", offset=0x10))

           # Add a child device that exists in the translated address space
           # managed by TranBase.
           self.Fpga.TranBase.add(SomeDevice(name="DevA", offset=0x200))

In this arrangement, ``TranBase`` acts as an address-space boundary inside the
tree. Upstream code interacts with child devices beneath ``TranBase`` using the
translated address map, while the ``MyTranslationDevice`` implementation
converts those accesses into the staged downstream register operations required
by the hardware block.

C++ Hub Example
===============

The old documentation had a much better raw ``Hub`` example here, because it
showed the mechanics of translating one upstream ``Transaction`` into staged
downstream accesses. That level of detail is useful, so the example below
brings that style back in a cleaned-up form.

.. literalinclude:: examples/hub_translation.h
   :language: cpp
   :start-at: #include <stdint.h>
   :end-before: #endif

Design Notes
============

The most important design question for a custom ``Hub`` is whether the incoming
thread should block while downstream work completes. The example above does
block, which keeps the flow easy to follow but also means only one staged
transaction can be in progress at a time. In simple register-window protocols
that is often acceptable. In more complex or slower bus paths, it may be better
to queue the work and complete it asynchronously.

If the design forwards data pointers from the original ``Transaction`` into
downstream work, lock scope and object lifetime need especially careful
attention. In many cases it is safer to copy the data into a new local buffer,
even if that costs some performance.

Logging
=======

The base Rogue memory ``Hub`` uses Rogue C++ logging with the logger name
``pyrogue.memory.Hub``.

- Logger name: ``pyrogue.memory.Hub``
- Unified Logging API:
  ``pyrogue.setLogLevel('pyrogue.memory.Hub', 'DEBUG')``
- Legacy Logging API:
  ``rogue.Logging.setFilter('pyrogue.memory.Hub', rogue.Logging.Debug)``

You can enable that logger before or after constructing the object. Enable it
before construction only if you want constructor or early startup visibility
into the base hub behavior:


For custom ``Hub`` subclasses, it is often worth adding a second
subclass-specific logger if the translation or split logic is non-trivial.

What To Explore Next
====================

- Connection and addressing patterns: :doc:`/memory_interface/connecting`
- Asynchronous completion patterns in ``Slave`` implementations:
  :doc:`/memory_interface/slave`
- Transaction lifecycle details: :doc:`/memory_interface/transactions`

API Reference
=============

- Python:

  - :doc:`/api/python/rogue/interfaces/memory/hub`

- C++:

  - :doc:`/api/cpp/interfaces/memory/hub`
