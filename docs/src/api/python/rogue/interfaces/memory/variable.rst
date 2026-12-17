.. _api_python_interfaces_memory_variable:

========
Variable
========

``rogue.interfaces.memory.Variable`` is the C++ base class that
:doc:`/api/python/pyrogue/remotevariable` uses to map a value into a
memory :doc:`block`. For register and bit-field examples, see
:doc:`/pyrogue_tree/core/remote_variable`.

The constructor below shows the arguments accepted by the Python binding.
The typed accessors described in the class overview belong to the C++ API.
In Python, use ``RemoteVariable.get()`` and ``RemoteVariable.set()`` to read
and write values.

.. rogue_boostpython_api:: rogue.interfaces.memory.Variable
