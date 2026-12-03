#pragma once
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "dcp/image/image.hpp"
#include "dcp/j2k/codestream.hpp"
#include "dcp/j2k/limits.hpp"

// JPEG 2000 encoder interface (OpenJPEG now; Kakadu / Grok / nvJPEG2000
// later). Every implementation's output goes through check_codestream();
// a frame that fails is never returned. HTJ2K is never used for DCP output.

namespace dcp::j2k {

struct EncodeParams {
  Resolution resolution = Resolution::k2K;
  int fps = 24;
  bool stereo = false;           // two codestreams per edit unit (byte budget halves)
  int target_mbps = kDefaultTargetMbps;
  int threads_per_frame = 1;     // encoder-internal threads; frame-level parallelism is the caller's
};

struct EncodedFrame {
  std::vector<std::uint8_t> data;
  CodestreamReport report;  // always ok() for frames returned by encode()
  int attempts = 1;         // > 1 if the rate had to be lowered to meet the limits
};

class Encoder {
 public:
  virtual ~Encoder() = default;
  virtual std::string name() const = 0;

  // Thread-safe: may be called concurrently from several threads.
  // Throws dcp::Error if the frame cannot be made compliant.
  virtual EncodedFrame encode(const ImageXYZ12& image, const EncodeParams& params) const = 0;
};

std::unique_ptr<Encoder> make_openjpeg_encoder();

// Decodes a codestream back to 12-bit planes (verification and preview).
ImageXYZ12 decode(std::span<const std::uint8_t> codestream);

}  // namespace dcp::j2k
