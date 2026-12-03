# LicenseGuard: the product is closed-source, so nothing GPL may be linked.
#
# - libdcp / DCP-o-matic must never be linked (reference behaviour only).
# - FFmpeg must be an LGPL build, linked dynamically. Homebrew's ffmpeg is
#   configured with --enable-gpl, which is fine for local development but
#   must not ship.

option(DCP_ALLOW_GPL_FFMPEG "Allow a GPL-configured FFmpeg (development only, never ship)" OFF)

# Builds and runs a tiny program against the FFmpeg that will actually be
# linked, and reads its configure line and license string.
function(dcp_check_ffmpeg_license ffmpeg_target)
  try_run(_run_result _compile_result
    SOURCE_FROM_CONTENT ffmpeg_license_probe.cpp
      "#define __STDC_CONSTANT_MACROS
       #include <cstdio>
       extern \"C\" {
       #include <libavutil/avutil.h>
       #include <libavcodec/avcodec.h>
       #include <libavformat/avformat.h>
       }
       int main(void) {
         printf(\"license=%s\\nconfiguration=%s %s %s\\n\", avutil_license(),
                avutil_configuration(), avcodec_configuration(), avformat_configuration());
         return 0;
       }"
    LINK_LIBRARIES ${ffmpeg_target}
    COMPILE_OUTPUT_VARIABLE _compile_out
    RUN_OUTPUT_VARIABLE _run_out)
  if(NOT _compile_result)
    message(FATAL_ERROR "LicenseGuard: could not build the FFmpeg license probe:\n${_compile_out}")
  endif()
  if(NOT _run_result EQUAL 0)
    message(FATAL_ERROR "LicenseGuard: FFmpeg license probe failed to run:\n${_run_out}")
  endif()

  string(REGEX MATCH "license=([^\n]*)" _ "${_run_out}")
  set(_license "${CMAKE_MATCH_1}")
  if(_run_out MATCHES "--enable-gpl" OR _run_out MATCHES "--enable-nonfree" OR _license MATCHES "GPL" AND NOT _license MATCHES "LGPL")
    if(DCP_ALLOW_GPL_FFMPEG)
      message(WARNING "LicenseGuard: FFmpeg license is '${_license}' (GPL/nonfree). "
                      "Development build only: this binary MUST NOT be distributed.")
      set(DCP_FFMPEG_IS_GPL ON CACHE INTERNAL "")
    else()
      message(FATAL_ERROR "LicenseGuard: FFmpeg license is '${_license}' (GPL/nonfree). "
                          "Build an LGPL FFmpeg, or configure with -DDCP_ALLOW_GPL_FFMPEG=ON for local development.")
    endif()
  else()
    message(STATUS "LicenseGuard: FFmpeg license '${_license}' OK")
    set(DCP_FFMPEG_IS_GPL OFF CACHE INTERNAL "")
  endif()
endfunction()

if(TARGET dcp OR TARGET libdcp)
  message(FATAL_ERROR "libdcp is GPL and must not be linked in the closed-source build.")
endif()
