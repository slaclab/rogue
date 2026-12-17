rogue_add_cpp_test(rogue-cpp-rssi-reqframe-error
   SOURCES
      test_reqframe_error.cpp
   LABELS
      cpp-core
      no-python
)
set_tests_properties(rogue-cpp-rssi-reqframe-error PROPERTIES TIMEOUT 10)

rogue_add_cpp_test(rogue-cpp-rssi-client-server-release
   SOURCES
      test_client_server_release.cpp
   LABELS
      cpp-core
      no-python
)
set_tests_properties(rogue-cpp-rssi-client-server-release PROPERTIES TIMEOUT 10)

rogue_add_cpp_test(rogue-cpp-rssi-ack-window
   SOURCES
      test_ack_window.cpp
   LABELS
      cpp-core
      no-python
)
set_tests_properties(rogue-cpp-rssi-ack-window PROPERTIES TIMEOUT 30)

# Linux only: the GitHub macOS runners are too jittery for the timed handshake.
if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
   rogue_add_cpp_test(rogue-cpp-rssi-server-synack-ack
      SOURCES
         test_server_synack_ack.cpp
      LABELS
         cpp-core
         no-python
   )
   set_tests_properties(rogue-cpp-rssi-server-synack-ack PROPERTIES TIMEOUT 10)
endif()

# Linux only: loopback UDP timing on the GitHub macOS runners is too jittery.
if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
   rogue_add_cpp_test(rogue-cpp-rssi-send-order
      SOURCES
         test_send_order.cpp
      LABELS
         integration
         no-python
   )
   set_tests_properties(rogue-cpp-rssi-send-order PROPERTIES TIMEOUT 60)
endif()

rogue_add_cpp_test(rogue-cpp-rssi-window-credit
   SOURCES
      test_window_credit.cpp
   LABELS
      cpp-core
      no-python
)
set_tests_properties(rogue-cpp-rssi-window-credit PROPERTIES TIMEOUT 30)

rogue_add_cpp_test(rogue-cpp-rssi-recovery
   SOURCES
      test_recovery.cpp
   LABELS
      cpp-core
      no-python
)
set_tests_properties(rogue-cpp-rssi-recovery PROPERTIES TIMEOUT 30)

if (NOT NO_PYTHON)
   rogue_add_cpp_test(rogue-cpp-rssi-recovery-python-frame-release
      SOURCES
         test_recovery_python_frame_release.cpp
      LABELS
         cpp-core
         requires-python
   )
   add_dependencies(rogue-cpp-rssi-recovery-python-frame-release rogue)
   set_tests_properties(rogue-cpp-rssi-recovery-python-frame-release PROPERTIES TIMEOUT 10)
   set_property(TEST rogue-cpp-rssi-recovery-python-frame-release APPEND PROPERTY
      ENVIRONMENT "PYTHONPATH=${PROJECT_SOURCE_DIR}/python")
endif()
