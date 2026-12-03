#include "dcp/audio/layout.hpp"

#include <string>

#include "dcp/core/error.hpp"

namespace dcp::audio {

std::int64_t samples_per_edit_unit(Rational edit_rate) {
  if (edit_rate.num <= 0) throw Error("audio: edit rate must be positive");
  // Divisibility alone is not enough: 24000/1001 gives exactly 2002 samples.
  if (!edit_rate.is_integer()) {
    throw Error("audio: non-integer edit rate " + std::to_string(edit_rate.num) + "/" +
                std::to_string(edit_rate.den) + " is not allowed in Bv2.1; convert to an integer frame rate first");
  }
  const std::int64_t scaled = std::int64_t{kSampleRate} * edit_rate.den;
  if (scaled % edit_rate.num != 0) {
    throw Error("audio: " + std::to_string(kSampleRate) + " Hz is not a whole number of samples per frame at " +
                std::to_string(edit_rate.num) + "/" + std::to_string(edit_rate.den) +
                " fps; convert to an integer frame rate first");
  }
  return scaled / edit_rate.num;
}

}  // namespace dcp::audio
