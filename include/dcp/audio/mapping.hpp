#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dcp/audio/layout.hpp"
#include "dcp/core/finding.hpp"

// Source channels -> ST 429-2 Configuration 4 container positions, and the
// MCA labels (ST 377-4 / ST 428-12) that describe them.
//
// MCA tag symbols below are the ST 428-12 channel and soundfield-group
// symbols. The MXF sub-descriptors themselves (with their dictionary ULs)
// are written by asdcplib in the packaging layer; no UL is defined here.

namespace dcp::audio {

enum class Soundfield { FiveOne, SevenOne };

struct Assignment {
  int source_index = 0;  // 0-based channel in its source stream
  Channel target = Channel::L;
  int stream = 0;        // which source (0 = main programme; e.g. 1 = an HI/VI-N file)
  friend bool operator==(const Assignment&, const Assignment&) = default;
};

struct ChannelMap {
  Soundfield soundfield = Soundfield::FiveOne;
  std::vector<Assignment> channels;
};

// Builds a map from FFmpeg channel names (AudioInfo::channel_names):
//   5.1: FL FR FC LFE + (SL SR | BL BR)             -> 1 2 3 4 5 6
//   7.1: FL FR FC LFE SL SR BL BR                   -> 1 2 3 4 5 6 11 12
// Unlabelled 6/8-channel sources (WAV without a channel mask) are assumed
// to be in SMPTE/ITU order (L R C LFE Ls Rs [Lrs Rrs]); `findings` gets a
// warning saying so. Anything else throws dcp::Error: give an explicit map.
ChannelMap auto_map(const std::vector<std::string>& source_names, std::vector<Finding>* findings = nullptr);

// HI (7) and VI-N (8) usually come from separate files: add an Assignment
// with stream = 1, 2, ... pointing at that source's channel.
// Mono and stereo programmes are not offered until their ST 428-12
// soundfield groups are verified; use a 5.1 map with silent channels.

// Errors: duplicate source index, duplicate target, position 9/10/16 used,
// 7.1-only positions (11/12) in a 5.1 map, missing L/R/C/LFE/Ls/Rs.
// source_channels[i] = channel count of stream i.
std::vector<Finding> validate(const ChannelMap& map, const std::vector<int>& source_channels);

struct McaLabel {
  Channel channel;
  std::string symbol;  // ST 428-12 MCA tag symbol, e.g. "L", "Lss", "VIN"
  std::string name;    // MCA tag name, e.g. "Left Side Surround"
};

// Soundfield group symbol: "51" or "71".
std::string_view soundfield_symbol(Soundfield s);

// One label per used container channel, in container order. For 7.1,
// positions 5/6 are Lss/Rss; for 5.1 they are Ls/Rs.
std::vector<McaLabel> mca_labels(const ChannelMap& map);

}  // namespace dcp::audio
