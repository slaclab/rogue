.. _custom_makefile:

==========================
Building The Custom Module
==========================

Build the :ref:`custom_frame_endpoints` with a Python-enabled Rogue
installation, CMake, and a C++14 compiler. Use the same Python environment
you used to build Rogue. For a repository-local install, first run
``source build/setup_rogue.sh`` from the Rogue repository root.

From the repository root, run these commands in the shell you will use for
the rest of the walkthrough.

.. code-block:: bash

   cmake -S docs/src/custom_module/examples -B build/custom_module
   cmake --build build/custom_module
   export PYTHONPATH="$PWD/build/custom_module${PYTHONPATH:+:$PYTHONPATH}"
   python -c 'import rogue, MyModule; print(MyModule.__file__)'

The last command prints the path to the compiled extension. Importing
``rogue`` first registers the stream base classes with Boost.Python.
The example scripts import ``pyrogue``, which also loads ``rogue``.

The project in ``docs/src/custom_module/examples/`` uses this
``CMakeLists.txt`` with ``src/MyModule.cpp``. You can copy that directory
to build the example separately.

.. literalinclude:: examples/CMakeLists.txt
   :language: cmake
   :start-at: cmake_minimum_required

How ``find_package(Rogue)`` Works
=================================

``find_package(Rogue)`` loads ``RogueConfig.cmake``, which Rogue generates and
installs into ``<install>/lib`` at build time. That file rediscovers Rogue's own
dependencies (Boost, Python, NumPy, ZeroMQ, BZip2) and then defines the variables
this ``CMakeLists.txt`` consumes:

- ``ROGUE_INCLUDE_DIRS`` supplies the Rogue and dependency headers.
- ``ROGUE_LIBRARIES_ONLY`` selects the Rogue core library. The example links
  Boost.Python explicitly and uses ``Python3_add_library`` to resolve Python
  symbols through the interpreter. This avoids loading a second Python runtime
  on macOS.

See :ref:`custom_rogueconfig` for the other exported variables.

``Rogue_DIR`` tells CMake which directory contains ``RogueConfig.cmake``. The
example resolves it from the ``ROGUE_DIR`` environment variable (set by
``setup_rogue.sh``) or from ``CMAKE_PREFIX_PATH`` for conda/system installs.

.. note::

   If configuration fails with ``Could not find a package configuration file
   provided by "Rogue"``, point CMake at the install explicitly, e.g.
   ``export ROGUE_DIR=/path/to/rogue`` (the directory whose ``lib`` subdirectory
   holds ``RogueConfig.cmake``), or pass ``-DRogue_DIR=/path/to/rogue/lib`` on
   the ``cmake`` command line.

What To Explore Next
====================

- Variables exported by ``RogueConfig.cmake``: :ref:`custom_rogueconfig`
- Custom module source structure: :ref:`custom_sourcefile`
- Wrapping the resulting module in PyRogue: :ref:`custom_wrapper`
