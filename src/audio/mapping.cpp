#include "dcp/audio/mapping.hpp"

#include <algorithm>
#include <map>
#include <set>

#include "dcp/core/error.hpp"

namespace dcp::audio {

namespace {

std::string join(const std::vector<std::string>& v) {
  std::string s;
  for (const auto& x : v) s += (s.empty() ? "" : " ") + x;
  return s;
}

int pos(Channel c) { return static_cast<int>(c); }

}  // namespace

ChannelMap auto_map(const std::vector<std::string>& names, std::vector<Finding>* findings) {
  std::map<std::string, int> idx;
  for (std::size_t i = 0; i < names.size(); ++i) idx[names[i]] = static_cast<int>(i);
  auto has = [&](std::initializer_list<const char*> want) {
    return std::all_of(want.begin(), want.end(), [&](const char* n) { return idx.count(n) != 0; });
  };

  ChannelMap m;
  const bool front = has({"FL", "FR", "FC", "LFE"});
  if (front && names.size() == 8 && has({"SL", "SR", "BL", "BR"})) {
    m.soundfield = Soundfield::SevenOne;
    m.channels = {{idx["FL"], Channel::L},  {idx["FR"], Channel::R},  {idx["FC"], Channel::C},
                  {idx["LFE"], Channel::LFE}, {idx["SL"], Channel::Ls}, {idx["SR"], Channel::Rs},
                  {idx["BL"], Channel::Lrs}, {idx["BR"], Channel::Rrs}};
    return m;
  }
  if (front && names.size() == 6 && (has({"SL", "SR"}) || has({"BL", "BR"}))) {
    const bool side = has({"SL", "SR"});
    m.soundfield = Soundfield::FiveOne;
    m.channels = {{idx["FL"], Channel::L}, {idx["FR"], Channel::R}, {idx["FC"], Channel::C}, {idx["LFE"], Channel::LFE},
                  {idx[side ? "SL" : "BL"], Channel::Ls}, {idx[side ? "SR" : "BR"], Channel::Rs}};
    return m;
  }
  // Unlabelled channels: FFmpeg reports them as "USRn" or "?" / "NONE".
  const bool unlabelled = std::none_of(names.begin(), names.end(), [](const std::string& n) {
    return n == "FL" || n == "FR" || n == "FC" || n == "LFE";
  });
  if (unlabelled && (names.size() == 6 || names.size() == 8)) {
    if (findings) {
      findings->push_back({"AUDIO-ASSUMED-ORDER", Level::Warning,
                           std::to_string(names.size()) + " unlabelled channels assumed to be in SMPTE order (L R C LFE " +
                               (names.size() == 6 ? "Ls Rs" : "Lss Rss Lrs Rrs") + ")"});
    }
    m.soundfield = names.size() == 6 ? Soundfield::FiveOne : Soundfield::SevenOne;
    m.channels = {{0, Channel::L}, {1, Channel::R}, {2, Channel::C}, {3, Channel::LFE}, {4, Channel::Ls}, {5, Channel::Rs}};
    if (names.size() == 8) {
      m.channels.push_back({6, Channel::Lrs});
      m.channels.push_back({7, Channel::Rrs});
    }
    return m;
  }
  throw Error("cannot map audio channels [" + join(names) +
              "] automatically; supported: 5.1 and 7.1 (or give an explicit channel map)");
}

std::vector<Finding> validate(const ChannelMap& map, const std::vector<int>& source_channels) {
  std::vector<Finding> f;
  auto err = [&](const char* rule, std::string msg) { f.push_back({rule, Level::Error, std::move(msg)}); };
  std::set<std::pair<int, int>> sources;
  std::set<int> targets;
  for (const auto& a : map.channels) {
    const std::string where = "stream " + std::to_string(a.stream) + " channel " + std::to_string(a.source_index);
    if (a.stream < 0 || a.stream >= static_cast<int>(source_channels.size()) || a.source_index < 0 ||
        a.source_index >= source_channels[static_cast<std::size_t>(a.stream)]) {
      err("AUDIO-MAP-SOURCE", where + " does not exist");
    }
    if (!sources.insert({a.stream, a.source_index}).second) err("AUDIO-MAP-DUPLICATE", where + " mapped twice");
    const int p = pos(a.target);
    if (p < 1 || p > kContainerChannels || p == 9 || p == 10 || p == 16) {
      err("AUDIO-MAP-POSITION", "container position " + std::to_string(p) + " is unused in Configuration 4");
    }
    if (!targets.insert(p).second) err("AUDIO-MAP-DUPLICATE", "container position " + std::to_string(p) + " used twice");
    if (map.soundfield == Soundfield::FiveOne && (a.target == Channel::Lrs || a.target == Channel::Rrs)) {
      err("AUDIO-MAP-SOUNDFIELD", "Lrs/Rrs (11/12) belong to 7.1, but the map is 5.1");
    }
    if (a.target == Channel::MotionData || a.target == Channel::SyncSignal || a.target == Channel::SignLanguage) {
      err("AUDIO-MAP-UNSUPPORTED", "channels 13-15 (motion, sync, sign language) are not supported yet");
    }
  }
  std::vector<Channel> required{Channel::L, Channel::R, Channel::C, Channel::LFE, Channel::Ls, Channel::Rs};
  if (map.soundfield == Soundfield::SevenOne) {
    required.push_back(Channel::Lrs);
    required.push_back(Channel::Rrs);
  }
  for (Channel c : required) {
    if (!targets.count(pos(c))) err("AUDIO-MAP-MISSING", "container position " + std::to_string(pos(c)) + " is not mapped");
  }
  return f;
}

std::string_view soundfield_symbol(Soundfield s) { return s == Soundfield::FiveOne ? "51" : "71"; }

std::vector<McaLabel> mca_labels(const ChannelMap& map) {
  const bool seven = map.soundfield == Soundfield::SevenOne;
  std::vector<Channel> used;
  for (const auto& a : map.channels) used.push_back(a.target);
  std::sort(used.begin(), used.end(), [](Channel a, Channel b) { return pos(a) < pos(b); });

  std::vector<McaLabel> out;
  for (Channel c : used) {
    switch (c) {
      case Channel::L: out.push_back({c, "L", "Left"}); break;
      case Channel::R: out.push_back({c, "R", "Right"}); break;
      case Channel::C: out.push_back({c, "C", "Center"}); break;
      case Channel::LFE: out.push_back({c, "LFE", "LFE"}); break;
      case Channel::Ls: out.push_back(seven ? McaLabel{c, "Lss", "Left Side Surround"} : McaLabel{c, "Ls", "Left Surround"}); break;
      case Channel::Rs: out.push_back(seven ? McaLabel{c, "Rss", "Right Side Surround"} : McaLabel{c, "Rs", "Right Surround"}); break;
      case Channel::Lrs: out.push_back({c, "Lrs", "Left Rear Surround"}); break;
      case Channel::Rrs: out.push_back({c, "Rrs", "Right Rear Surround"}); break;
      case Channel::HI: out.push_back({c, "HI", "Hearing Impaired"}); break;
      case Channel::VIN: out.push_back({c, "VIN", "Visually Impaired-Narrative"}); break;
      default: throw Error("mca_labels: no MCA label for container position " + std::to_string(pos(c)));
    }
  }
  return out;
}

}  // namespace dcp::audio
