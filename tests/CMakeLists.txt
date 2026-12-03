find_package(Catch2 3 QUIET)
if(NOT Catch2_FOUND)
  include(FetchContent)
  FetchContent_Declare(Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG v3.7.1)
  FetchContent_MakeAvailable(Catch2)
endif()
include(Catch)

add_executable(dcp_unit_tests
  unit/test_uuid.cpp
  unit/test_hash.cpp
  unit/test_rational_timecode.cpp
  unit/test_color.cpp
  unit/test_limits.cpp
  unit/test_audio.cpp
)
target_link_libraries(dcp_unit_tests PRIVATE dcp::core Catch2::Catch2WithMain)
catch_discover_tests(dcp_unit_tests)
