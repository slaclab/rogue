.. _custom_module:

=======================
Creating Custom Modules
=======================

Rogue can be extended with custom C++ modules when the built-in stream,
protocol, or hardware helpers are not enough for an application. The usual
workflow is:

- Implement the C++ class that provides the needed Rogue interface behavior.
- Build it as a Python-loadable shared library against an existing Rogue
  installation.
- Wrap the exported class in a PyRogue ``Device`` so it fits naturally into a
  larger tree.
- Test the module first in a minimal local setup, then in a larger control
  application.

This section uses two examples. ``BitInverter`` introduces stream processing
and Boost.Python bindings. The complete ``MyModule`` project in
``docs/src/custom_module/examples/`` pairs a frame generator with a receiver.
Build that project to follow the PyRogue, EPICS, and GUI walkthroughs.

Recommended Reading Order
=========================

1. Start with :doc:`sourcefile` to see the underlying C++ classes.
2. Continue with :doc:`makefile` to build the shared library.
3. Refer to :doc:`rogueconfig` for the CMake variables ``find_package(Rogue)``
   exports.
4. Then read :doc:`wrapper` to expose the module through PyRogue ``Device``
   wrappers.
5. Finish with :doc:`testing` to validate the module in a small working setup.

.. toctree::
   :maxdepth: 1
   :caption: Example:

   sourcefile
   makefile
   rogueconfig
   wrapper
   testing

Related Topics
==============

- Stream interface patterns and connection semantics: :doc:`/stream_interface/index`
- PyRogue tree integration and Device structure: :doc:`/pyrogue_tree/index`
- Built-in module survey and extension context: :doc:`/built_in_modules/index`
