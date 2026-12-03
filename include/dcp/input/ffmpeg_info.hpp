#pragma once
#include <string>

namespace dcp::input {

// What FFmpeg build is linked at run time. Reported by the CLI and written
// into verification reports so a GPL build can never ship unnoticed.
struct FFmpegBuildInfo {
  std::string version;        // e.g. "9.0.2"
  std::string license;        // avutil_license()
  std::string configuration;  // avutil_configuration()
  bool gpl_or_nonfree = false;
};

FFmpegBuildInfo ffmpeg_build_info();

}  // namespace dcp::input
