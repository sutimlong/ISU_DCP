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
include(Asdcplib)                           # BSD-3, pinned source build

# FFmpeg (LGPL, dynamic linking only). Located with pkg-config so system,
# Homebrew and self-built LGPL installs all work.
find_package(PkgConfig REQUIRED)
pkg_check_modules(OPENJPEG REQUIRED IMPORTED_TARGET libopenjp2>=2.5.0)  # BSD-2; GUARD_BITS needs 2.5
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET
  libavformat libavcodec libavutil libswscale libswresample)
dcp_check_ffmpeg_license(PkgConfig::FFMPEG)
pkg_check_modules(HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz harfbuzz-subset)  # MIT
find_package(LibXml2 REQUIRED)                                                  # MIT
find_package(nlohmann_json 3 REQUIRED)                                          # MIT

# --- Library ------------------------------------------------------------------
add_library(dcpcore
  src/core/uuid.cpp
  src/core/hash.cpp
  src/core/rational.cpp
  src/core/timecode.cpp
  src/image/color.cpp
  src/image/container.cpp
  src/image/placement.cpp
  src/image/resample.cpp
  src/image/framer.cpp
  src/image/frame_rate.cpp
  src/j2k/limits.cpp
  src/j2k/codestream.cpp
  src/audio/layout.cpp
  src/audio/mapping.cpp
  src/audio/pcm.cpp
  src/audio/meter.cpp
  src/audio/sound_track.cpp
)
add_library(dcp::core ALIAS dcpcore)
target_include_directories(dcpcore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(dcpcore PUBLIC OpenSSL::Crypto)

# Input/decoding layer: the only target that links FFmpeg.
add_library(dcpinput
  src/input/ffmpeg_util.cpp
  src/input/pixel_convert.cpp
  src/input/video_source.cpp
  src/input/audio_source.cpp
)
add_library(dcp::input ALIAS dcpinput)
target_link_libraries(dcpinput PUBLIC dcp::core PRIVATE PkgConfig::FFMPEG)
# FFmpeg's C headers require this when included from C++.
target_compile_definitions(dcpinput PRIVATE __STDC_CONSTANT_MACROS)

# JPEG 2000 encoding layer.
add_library(dcpj2k src/j2k/openjpeg_encoder.cpp)
add_library(dcp::j2k ALIAS dcpj2k)
target_link_libraries(dcpj2k PUBLIC dcp::core PRIVATE PkgConfig::OPENJPEG)

# Subtitle layer: SRT -> ST 428-7, font checks/subsetting, XML schema validation.
add_library(dcpsub
  src/subtitle/text.cpp
  src/subtitle/srt.cpp
  src/subtitle/validate.cpp
  src/subtitle/font.cpp
  src/subtitle/dcst.cpp
  src/xml/schema.cpp
)
add_library(dcp::sub ALIAS dcpsub)
target_link_libraries(dcpsub PUBLIC dcp::core PRIVATE PkgConfig::HARFBUZZ LibXml2::LibXml2)

# Security layer: ST 430-2 certificates, keystore, ST 429-7 XML-DSig.
add_library(dcpsec
  src/security/certificate.cpp
  src/security/signature.cpp
)
add_library(dcp::sec ALIAS dcpsec)
target_link_libraries(dcpsec PUBLIC dcp::core PRIVATE LibXml2::LibXml2)

# Packaging layer: MXF track files (asdcplib), CPL/PKL/ASSETMAP/VOLINDEX,
# ISDCF naming and DCP assembly.
add_library(dcppkg
  src/xml/writer.cpp
  src/package/mxf.cpp
  src/package/documents.cpp
  src/package/naming.cpp
  src/package/assemble.cpp
)
add_library(dcp::pkg ALIAS dcppkg)
target_link_libraries(dcppkg PUBLIC dcp::core dcp::sub dcp::sec PRIVATE asdcp::asdcp)

# Verifier: SMPTE + RDD 52 (Bv2.1) rules on a DCP folder, JSON/HTML reports.
add_library(dcpverify
  src/verify/verifier.cpp
  src/verify/report.cpp
)
add_library(dcp::verify ALIAS dcpverify)
target_link_libraries(dcpverify PUBLIC dcp::pkg PRIVATE LibXml2::LibXml2 nlohmann_json::nlohmann_json)
target_compile_definitions(dcpverify PRIVATE DCP_VERSION="${PROJECT_VERSION}")

# Command-line tool.
add_executable(dcpmaker
  src/cli/main.cpp
  src/cli/frame.cpp
  src/cli/probe.cpp
  src/cli/project.cpp
  src/cli/encode.cpp
)
target_link_libraries(dcpmaker PRIVATE dcp::verify dcp::input dcp::j2k nlohmann_json::nlohmann_json)
target_compile_definitions(dcpmaker PRIVATE DCP_VERSION="${PROJECT_VERSION}" DCP_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

# macOS front end (gui/macos): `cmake --build --preset dev --target dcpmaker_app`
# makes "build/dev/ISU DCP.app" around this dcpmaker.
if(APPLE)
  add_custom_target(dcpmaker_app
    COMMAND ${PROJECT_SOURCE_DIR}/gui/macos/build_app.sh ${CMAKE_BINARY_DIR}
    DEPENDS dcpmaker
    USES_TERMINAL
    COMMENT "Building ISU DCP.app")
endif()

foreach(t dcpcore dcpinput dcpj2k dcpsub dcpsec dcppkg dcpverify dcpmaker)
  if(MSVC)
    target_compile_options(${t} PRIVATE /W4 $<$<BOOL:${DCP_WARNINGS_AS_ERRORS}>:/WX>)
  else()
    target_compile_options(${t} PRIVATE -Wall -Wextra -Wpedantic -Wconversion
      $<$<BOOL:${DCP_WARNINGS_AS_ERRORS}>:-Werror>)
  endif()
endforeach()

# --- Tests ----------------------------------------------------------------------
if(DCP_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
