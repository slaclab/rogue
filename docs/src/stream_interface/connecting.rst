.. _interfaces_stream_connecting:
.. _stream_interface_connecting:

==================
Connecting Streams
==================

A stream topology connects sources, processors, and sinks through stream
master/slave links. In practical systems, a hardware ingress source (for
example ``AxiStreamDma``) is often shaped by stream modules and then routed to
an output sink such as a file writer.

Each stream ``Master`` can connect to one or more ``Slave`` endpoints. The
first attached slave becomes the primary slave, which matters because that
slave usually services frame-allocation requests from the master. The primary
slave is also the last endpoint to receive a transmitted frame, so a diagnostic
tap or monitor branch should usually be attached after the main processing
path, not before it.

Operator Syntax And Helper Functions
====================================

Rogue supports connection operators directly on stream objects:

- ``>>`` for one-way source-to-destination links
- ``<<`` for one-way destination-from-source links
- ``==`` for bi-directional links between dual-role endpoints

Python Usage
------------

In Python, operator syntax is generally preferred because it is concise and
reads like a pipeline.

.. code-block:: python

   src >> stage1 >> stage2 >> dst
   dst << src
   ep_a == ep_b

Equivalent helper functions are also available:

.. code-block:: python

   import pyrogue as pr

   pr.streamConnect(src, dst)
   pr.streamConnectBiDir(ep_a, ep_b)

C++ Usage
---------

In C++, use ``<<`` and ``>>`` to connect one link at a time. Dereference the
left operand to call the stream object's operator. Here the splitter acts as
a slave when it receives frames from the combiner and as a master when it
sends frames to the sink.

.. code-block:: cpp

   #include <rogue/protocols/batcher/CombinerV1.h>
   #include <rogue/protocols/batcher/SplitterV1.h>

   namespace ris = rogue::interfaces::stream;
   namespace rpb = rogue::protocols::batcher;

   int main() {
       auto combiner = rpb::CombinerV1::create(2);
       auto splitter = rpb::SplitterV1::create();
       ris::MasterPtr src = combiner;
       ris::SlavePtr dst = ris::Slave::create();

       *splitter << src;
       *splitter >> dst;
       return 0;
   }

The right operand binds to a non-const reference, ``MasterPtr&`` for ``<<``
and ``SlavePtr&`` for ``>>``. Use a named pointer of the required type.
For example, passing ``combiner`` directly would create a temporary
``MasterPtr`` that cannot bind to ``MasterPtr&``.

Each operator returns a reference to that base pointer. Even when the
destination is a splitter, ``>>`` returns a ``SlavePtr&``, so the next
``>>`` cannot access the splitter's ``Master`` interface. Likewise, ``<<``
returns a ``MasterPtr&`` that exposes no ``Slave`` interface.

The helper macros in ``rogue/Helpers.h`` call ``addSlave()`` and also accept
derived pointers and temporary results such as ``writer->getChannel(0)``.

.. code-block:: cpp

   rogueStreamConnect(src, fifo);
   rogueStreamConnect(fifo, rate);
   rogueStreamConnect(rate, writer->getChannel(0));
   rogueStreamConnectBiDir(epA, epB);

Connection Semantics And Ordering
=================================

- ``master >> slave`` and ``slave << master`` create one-way links.
- ``endpointA == endpointB`` creates links both ways.
- The first slave attached to a master is the primary slave.
- ``reqFrame(size, zeroCopyEn)`` allocation requests go to the primary slave.
- ``sendFrame(frame)`` delivers to secondary slaves first, then the primary.

That final ordering matters if the primary path consumes or empties a
zero-copy frame.

Fan-Out Topology: Primary Processing + Diagnostic Debug
=======================================================

A common pattern is to keep the primary path unmodified while creating a
secondary branch for reduced-rate diagnostics.

Python
------

.. code-block:: python

   import rogue.hardware.axi as rha
   import rogue.interfaces.stream as ris
   import rogue.utilities.fileio as ruf

   # Open a DMA stream
   dma = rha.AxiStreamDma('/dev/datadev_0', 1, True)

   # Primary processing path: fifo + rate limit + file writer
   fifo = ris.Fifo(200, 64, False)
   rate = ris.RateDrop(True, 0.2)  # about 5 Hz
   writer = ruf.StreamWriter()
   writer.open('diagnostic.dat')

   # Dump raw DMA traffic to terminal
   debug = ris.Slave()
   debug.setDebug(64, 'DMA Debug')

   # Connect the streams
   # Attach processing chain first (primary), then add debug branch
   dma >> fifo >> rate >> writer.getChannel(1)
   dma >> debug

C++
---

.. code-block:: cpp

   #include "rogue/Helpers.h"
   #include "rogue/hardware/axi/AxiStreamDma.h"
   #include "rogue/interfaces/stream/Fifo.h"
   #include "rogue/interfaces/stream/RateDrop.h"
   #include "rogue/utilities/fileio/StreamWriter.h"
   #include "rogue/utilities/fileio/StreamWriterChannel.h"

   namespace rha = rogue::hardware::axi;
   namespace ris = rogue::interfaces::stream;
   namespace ruf = rogue::utilities::fileio;

   int main() {
      auto dma  = rha::AxiStreamDma::create("/dev/datadev_0", 1, true);
      auto fifo = ris::Fifo::create(200, 64, false);
      auto rate = ris::RateDrop::create(true, 0.2);
      auto debug   = ris::Slave::create();
      debug->setDebug(64, "DMA Debug");

      auto writer = ruf::StreamWriter::create();
      writer->open("diagnostic.dat");

      // Attach processing chain first (primary), then add debug branch
      rogueStreamConnect(dma, fifo);
      rogueStreamConnect(fifo, rate);
      rogueStreamConnect(rate, writer->getChannel(1));
      rogueStreamConnect(dma, debug);

      return 0;
   }

Bi-directional links (DMA <-> TCP bridge)
==========================================

Both endpoints of a DMA-to-TCP bridge act as a master and a slave. Use
``==`` in Python or ``rogueStreamConnectBiDir`` in C++ to connect both
directions in one step.

Python
------

.. code-block:: python

   import pyrogue as pr
   import rogue.hardware.axi as rha
   import rogue.interfaces.stream as ris

   dma = rha.AxiStreamDma('/dev/datadev_0', 1, True)
   net = ris.TcpClient('192.168.1.10', 8000)

   # Preferred operator form
   dma == net


C++
---

The C++ stream ``operator==`` requires a dereferenced master on the left and
a named ``SlavePtr`` on the right. Applying ``==`` directly to two shared
pointers attempts a pointer comparison.

.. code-block:: cpp

   #include "rogue/Helpers.h"
   #include "rogue/hardware/axi/AxiStreamDma.h"
   #include "rogue/interfaces/stream/TcpClient.h"

   namespace rha = rogue::hardware::axi;
   namespace ris = rogue::interfaces::stream;

   int main() {
      auto dma = rha::AxiStreamDma::create("/dev/datadev_0", 1, true);
      auto net = ris::TcpClient::create("192.168.1.10", 8000);

      rogueStreamConnectBiDir(dma, net);
      return 0;
   }

What To Explore Next
====================

- Frame production patterns: :doc:`/stream_interface/sending`
- Frame consumption patterns: :doc:`/stream_interface/receiving`
- Built-in module behavior and tuning: :doc:`/stream_interface/built_in_modules`
- Stream section overview: :doc:`/stream_interface/index`

API Reference
=============

- Python:

  - :doc:`/api/python/rogue/interfaces/stream/fifo`
  - :doc:`/api/python/rogue/interfaces/stream/ratedrop`
  - :doc:`/api/python/rogue/interfaces/stream/slave`
  - :doc:`/api/python/rogue/interfaces/stream/tcpclient`
  - :doc:`/api/python/rogue/hardware/axi/axistreamdma`
  - :doc:`/api/python/pyrogue/utilities/fileio/streamwriter`

- C++:

  - :doc:`/api/cpp/interfaces/stream/fifo`
  - :doc:`/api/cpp/interfaces/stream/rateDrop`
  - :doc:`/api/cpp/interfaces/stream/slave`
  - :doc:`/api/cpp/interfaces/stream/tcpClient`
  - :doc:`/api/cpp/hardware/axi/axiStreamDma`
  - :doc:`/api/cpp/utilities/fileio/writer`
