rogue_add_cpp_test(rogue-cpp-protocols-crc
   SOURCES
      test_crc.cpp
   LABELS
      cpp-core
      no-python
)

rogue_add_cpp_test(rogue-cpp-protocols-partial-construction
   SOURCES
      test_partial_construction.cpp
   LABELS
      cpp-core
      no-python
)

rogue_add_cpp_test(rogue-cpp-protocols-packetizer-v2-last-validation
   SOURCES
      test_v2_last_validation.cpp
   LABELS
      cpp-core
      no-python
)

rogue_add_cpp_test(rogue-cpp-protocols-packetizer-core-lifetime
   SOURCES
      test_core_lifetime.cpp
   LABELS
      cpp-core
      no-python
)

rogue_add_cpp_test(rogue-cpp-protocols-packetizer-empty-frame
   SOURCES
      test_empty_frame.cpp
   LABELS
      cpp-core
      no-python
)
