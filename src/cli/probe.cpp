#include "probe.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "dcp/core/error.hpp"
#include "dcp/input/audio_source.hpp"
#include "dcp/input/video_source.hpp"
#include "dcp/subtitle/font.hpp"
#include "dcp/subtitle/srt.hpp"

namespace dcpmaker {

using json = nlohmann::ordered_json;
namespace fs = std::filesystem;

namespace {

std::string lower_extension(const fs::path& p) {
  std::string e = p.extension().string();
  std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return e;
}

std::string read_bytes(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in) throw dcp::Error("cannot read " + p.string());
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

std::string utf8(char32_t c) {
  std::string s;
  if (c < 0x80) {
    s += static_cast<char>(c);
  } else if (c < 0x800) {
    s += static_cast<char>(0xC0 | (c >> 6));
    s += static_cast<char>(0x80 | (c & 0x3F));
  } else if (c < 0x10000) {
    s += static_cast<char>(0xE0 | (c >> 12));
    s += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    s += static_cast<char>(0x80 | (c & 0x3F));
  } else {
    s += static_cast<char>(0xF0 | (c >> 18));
    s += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
    s += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    s += static_cast<char>(0x80 | (c & 0x3F));
  }
  return s;
}

json probe_media(const fs::path& file) {
  json j{{"file", file.string()}, {"kind", "media"}, {"video", nullptr}, {"audio", nullptr}};
  std::vector<std::string> problems;
  try {
    const auto v = dcp::input::VideoSource::open(file);
    const auto& i = v->info();
    json video{{"width", i.width},
               {"height", i.height},
               {"frame_rate", {i.frame_rate.num, i.frame_rate.den}},
               {"sample_aspect_ratio", {i.sample_aspect_ratio.num, i.sample_aspect_ratio.den}},
               {"frame_count", i.frame_count ? json(*i.frame_count) : json(nullptr)},
               {"duration_seconds", nullptr},
               {"codec", i.codec},
               {"pixel_format", i.pixel_format},
               {"bits", i.bits_per_component},
               {"color", {{"primaries", i.color.primaries}, {"transfer", i.color.transfer}, {"matrix", i.color.matrix},
                          {"range", i.color.range}}}};
    if (i.frame_count && i.frame_rate.num > 0) {
      video["duration_seconds"] = static_cast<double>(*i.frame_count) / i.frame_rate.to_double();
    }
    j["video"] = video;
  } catch (const dcp::Error& e) {
    problems.emplace_back(e.what());
  }
  try {
    const auto a = dcp::input::AudioSource::open(file);
    const auto& i = a->info();
    json audio{{"sample_rate", i.sample_rate},
               {"channels", i.channels},
               {"layout", i.channel_layout},
               {"channel_names", i.channel_names},
               {"codec", i.codec},
               {"bits", i.bits_per_sample},
               {"duration_seconds", nullptr}};
    if (i.duration_samples && i.sample_rate > 0) {
      audio["duration_seconds"] = static_cast<double>(*i.duration_samples) / i.sample_rate;
    }
    j["audio"] = audio;
  } catch (const dcp::Error& e) {
    problems.emplace_back(e.what());
  }
  if (j["video"].is_null() && j["audio"].is_null()) {
    throw dcp::Error("neither video nor audio could be read: " + (problems.empty() ? std::string("?") : problems.front()));
  }
  return j;
}

json probe_font(const fs::path& file) {
  const auto f = dcp::sub::Font::load_file(file.string());
  return {{"file", file.string()},
          {"kind", "font"},
          {"font", {{"family", f.family_name()}, {"glyphs", f.glyph_count()}, {"bytes", f.file_bytes()},
                    {"collection", f.is_collection()}}}};
}

json probe_srt(const fs::path& file, const std::optional<fs::path>& font) {
  const auto parsed = dcp::sub::parse_srt(read_bytes(file));
  std::vector<std::string> texts;
  std::size_t longest = 0;
  for (const auto& c : parsed.cues) {
    for (const auto& l : c.lines) {
      texts.push_back(l.plain());
      longest = std::max(longest, l.plain().size());
    }
  }
  const auto used = dcp::sub::used_characters(texts);
  json s{{"cues", parsed.cues.size()},
         {"first_ms", parsed.cues.empty() ? json(nullptr) : json(parsed.cues.front().start_ms)},
         {"last_ms", nullptr},
         {"characters", used.size()},
         {"findings", json::array()}};
  std::int64_t last = 0;
  for (const auto& c : parsed.cues) last = std::max(last, c.end_ms);
  if (!parsed.cues.empty()) s["last_ms"] = last;
  for (const auto& f : parsed.findings) {
    s["findings"].push_back({{"rule", f.rule}, {"level", dcp::level_name(f.level)}, {"message", f.message}});
  }
  if (font) {
    const auto f = dcp::sub::Font::load_file(font->string());
    const auto missing = f.missing(used);
    std::string text;
    for (char32_t c : missing) text += utf8(c);
    s["font"] = {{"file", font->string()}, {"family", f.family_name()}, {"missing", text}, {"missing_count", missing.size()}};
  }
  return {{"file", file.string()}, {"kind", "subtitle"}, {"subtitle", s}};
}

}  // namespace

json probe_file(const fs::path& file, const std::optional<fs::path>& font) {
  if (!fs::is_regular_file(file)) throw dcp::Error("no such file: " + file.string());
  const std::string ext = lower_extension(file);
  if (ext == ".srt") return probe_srt(file, font);
  if (ext == ".ttf" || ext == ".otf" || ext == ".ttc") return probe_font(file);
  return probe_media(file);
}

}  // namespace dcpmaker
