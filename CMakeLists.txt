cmake_minimum_required(VERSION 3.24)
project(dcpmaker VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(DCP_BUILD_TESTS "Build unit tests" ON)
option(DCP_WARNINGS_AS_ERRORS "Treat warnings as errors" OFF)

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
include(LicenseGuard)

# --- Dependencies -----------------------------------------------------------
# Closed-source/commercial route: only BSD/MIT/Apache-class libraries are linked.
if(APPLE AND NOT OPENSSL_ROOT_DIR AND EXISTS /opt/homebrew/opt/openssl@3)
  set(OPENSSL_ROOT_DIR /opt/homebrew/opt/openssl@3)
endif()
find_package(OpenSSL 3 REQUIRED)            # Apache-2.0

# --- Library ------------------------------------------------------------------
add_library(dcpcore
  src/core/uuid.cpp
  src/core/hash.cpp
  src/core/rational.cpp
  src/core/timecode.cpp
  src/image/color.cpp
  src/j2k/limits.cpp
  src/audio/layout.cpp
)
add_library(dcp::core ALIAS dcpcore)
target_include_directories(dcpcore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(dcpcore PUBLIC OpenSSL::Crypto)

if(MSVC)
  target_compile_options(dcpcore PRIVATE /W4 $<$<BOOL:${DCP_WARNINGS_AS_ERRORS}>:/WX>)
else()
  target_compile_options(dcpcore PRIVATE -Wall -Wextra -Wpedantic -Wconversion
    $<$<BOOL:${DCP_WARNINGS_AS_ERRORS}>:-Werror>)
endif()

# --- Tests ----------------------------------------------------------------------
if(DCP_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
