#pragma once
#include <cstdint>

#include "dcp/core/rational.hpp"

namespace dcp::audio {

inline constexpr int kSampleRate = 48000;     // Bv2.1: 48 kHz only
inline constexpr int kBitsPerSample = 24;
inline constexpr int kContainerChannels = 16;  // ST 429-2 Configuration 4

// ST 429-2 Static Container Channel Configuration 4 (1-based positions).
// Positions 9, 10 and 16 are unused and carry digital silence.
enum class Channel : int {
  L = 1, R = 2, C = 3, LFE = 4,
  Ls = 5,   // Ls (5.1) / Lss (7.1)
  Rs = 6,   // Rs (5.1) / Rss (7.1)
  HI = 7, VIN = 8,
  Lrs = 11, Rrs = 12,
  MotionData = 13,
  SyncSignal = 14,  // immersive only
  SignLanguage = 15,
};

// Audio samples per edit unit: 48000 / fps. Throws dcp::Error for a
// non-integer edit rate (23.976 = 24000/1001 divides 48 kHz exactly into 2002
// samples, but Bv2.1 has no drop-frame) or one that does not divide 48000.
std::int64_t samples_per_edit_unit(Rational edit_rate);

}  // namespace dcp::audio
