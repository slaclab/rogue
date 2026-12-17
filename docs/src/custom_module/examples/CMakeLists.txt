#-----------------------------------------------------------------------------
# This file is part of the rogue software platform. It is subject to
# the license terms in the LICENSE.txt file found in the top-level directory
# of this distribution and at:
#    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
# No part of the rogue software platform, including this file, may be
# copied, modified, propagated, or distributed except according to the terms
# contained in the LICENSE.txt file.
#-----------------------------------------------------------------------------
cmake_minimum_required(VERSION 3.15)
project(MyModule LANGUAGES CXX)

if(DEFINED ENV{CONDA_PREFIX})
    list(APPEND CMAKE_PREFIX_PATH "$ENV{CONDA_PREFIX}")
endif()
if(DEFINED ENV{ROGUE_DIR} AND NOT Rogue_DIR)
    set(Rogue_DIR "$ENV{ROGUE_DIR}/lib")
endif()
find_package(Rogue CONFIG REQUIRED HINTS "$ENV{CONDA_PREFIX}/lib")
if(NO_PYTHON)
    message(FATAL_ERROR "MyModule requires a Python-enabled Rogue installation")
endif()

# Resolve Python symbols through the running interpreter, including on macOS.
Python3_add_library(MyModule MODULE src/MyModule.cpp)
set_target_properties(MyModule PROPERTIES CXX_STANDARD 14 CXX_STANDARD_REQUIRED ON)
target_include_directories(MyModule PRIVATE ${ROGUE_INCLUDE_DIRS})
target_link_libraries(MyModule PRIVATE ${ROGUE_LIBRARIES_ONLY} ${Boost_LIBRARIES})
