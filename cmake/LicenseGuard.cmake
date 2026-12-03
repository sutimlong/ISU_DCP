# LicenseGuard: the product is closed-source, so nothing GPL may be linked.
#
# - libdcp / DCP-o-matic must never be linked (reference behaviour only).
# - FFmpeg must be an LGPL build, linked dynamically. Homebrew's ffmpeg is
#   configured with --enable-gpl, which is fine for local development but
#   must not ship. dcp_check_ffmpeg_license() is called once the FFmpeg input
#   layer is added (milestone 1.2).

option(DCP_ALLOW_GPL_FFMPEG "Allow a GPL-configured FFmpeg (development only, never ship)" OFF)

function(dcp_check_ffmpeg_license ffmpeg_configuration)
  if(ffmpeg_configuration MATCHES "--enable-gpl" OR ffmpeg_configuration MATCHES "--enable-nonfree")
    if(DCP_ALLOW_GPL_FFMPEG)
      message(WARNING "FFmpeg is GPL/nonfree-configured. Development build only: this binary MUST NOT be distributed.")
    else()
      message(FATAL_ERROR "FFmpeg is GPL/nonfree-configured. Build an LGPL FFmpeg, or pass -DDCP_ALLOW_GPL_FFMPEG=ON for local development.")
    endif()
  endif()
endfunction()

if(TARGET dcp OR TARGET libdcp)
  message(FATAL_ERROR "libdcp is GPL and must not be linked in the closed-source build.")
endif()
