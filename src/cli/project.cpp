#include "project.hpp"

#include <nlohmann/json.hpp>

#include <fstream>
#include <sstream>

#include "dcp/core/error.hpp"

namespace dcpmaker {

using dcp::Error;
using json = nlohmann::ordered_json;

namespace {

constexpr const char* kFormat = "dcpmaker-project";
constexpr int kVersion = 1;

std::string read_text(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in) throw Error("cannot read " + p.string());
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

void write_text(const fs::path& p, const std::string& s) {
  const fs::path tmp = p.string() + ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) throw Error("cannot write " + tmp.string());
    out << s;
    if (!out) throw Error("write failed: " + tmp.string());
  }
  fs::rename(tmp, p);  // never leave a half-written project
}

// Typed getters with messages that name the key.
template <class T>
T get(const json& j, const char* key, const T& fallback, const std::string& where) {
  if (!j.contains(key) || j[key].is_null()) return fallback;
  try {
    return j[key].get<T>();
  } catch (const json::exception&) {
    throw Error(where + ": '" + key + "' has the wrong type");
  }
}

json rational(const dcp::Rational& r) { return json::array({r.num, r.den}); }
dcp::Rational rational(const json& j, const std::string& where) {
  if (j.is_number_integer()) return dcp::Rational(j.get<std::int64_t>(), 1);
  if (j.is_array() && j.size() == 2 && j[0].is_number_integer() && j[1].is_number_integer() && j[1].get<std::int64_t>() > 0) {
    return dcp::Rational(j[0].get<std::int64_t>(), j[1].get<std::int64_t>());
  }
  throw Error(where + ": expected a rate such as 24 or [24000, 1001]");
}

json track_json(const dcp::pkg::TrackFile& t, const fs::path& base) {
  return {{"path", fs::relative(t.path, base).generic_string()},
          {"asset_id", t.asset_id.urn()},
          {"edit_rate", rational(t.edit_rate)},
          {"duration", t.duration}};
}

dcp::pkg::TrackFile track_from(const json& j, const fs::path& base) {
  dcp::pkg::TrackFile t;
  t.path = base / j.at("path").get<std::string>();
  const auto id = dcp::UUID::parse(j.at("asset_id").get<std::string>());
  if (!id) throw Error("tracks file: bad asset_id");
  t.asset_id = *id;
  t.edit_rate = rational(j.at("edit_rate"), "tracks file");
  t.duration = j.at("duration").get<std::int64_t>();
  return t;
}

}  // namespace

fs::path Project::resolve(const std::string& p) const {
  const fs::path q(p);
  return q.is_absolute() ? q : dir() / q;
}

fs::path Project::tracks_file() const { return dir() / (file.stem().string() + ".tracks.json"); }

Project new_project(const fs::path& file) {
  Project p;
  p.file = fs::absolute(file);
  return p;
}

Project load_project(const fs::path& file) {
  const std::string where = file.filename().string();
  json j;
  try {
    j = json::parse(read_text(file));
  } catch (const json::parse_error& e) {
    throw Error(where + ": not valid JSON (" + e.what() + ")");
  }
  if (!j.is_object() || j.value("format", "") != kFormat) throw Error(where + ": not a dcpmaker project (\"format\": \"" + std::string(kFormat) + "\")");
  if (j.value("version", 0) != kVersion) throw Error(where + ": unsupported project version");

  Project p = new_project(file);
  p.title = get<std::string>(j, "title", "", where);
  p.content_title = get<std::string>(j, "content_title", "", where);
  p.kind = get<std::string>(j, "kind", p.kind, where);
  p.container = get<std::string>(j, "container", p.container, where);
  p.fit = get<std::string>(j, "fit", p.fit, where);
  if (j.contains("frame_rate") && !j["frame_rate"].is_null()) p.frame_rate = get<int>(j, "frame_rate", 24, where);
  p.color = get<std::string>(j, "color", p.color, where);
  p.target_mbps = get<int>(j, "target_mbps", p.target_mbps, where);
  p.issuer = get<std::string>(j, "issuer", p.issuer, where);
  p.sound_language = get<std::string>(j, "sound_language", "", where);
  if (j.contains("release_territory") && !j["release_territory"].is_null()) {
    p.release_territory = get<std::string>(j, "release_territory", "", where);
  }
  p.reel_seconds = get<double>(j, "reel_seconds", 0.0, where);
  if (j.contains("max_frames") && !j["max_frames"].is_null()) p.max_frames = get<std::int64_t>(j, "max_frames", 0, where);
  p.output = get<std::string>(j, "output", "", where);

  if (j.contains("isdcf")) {
    const json& i = j["isdcf"];
    const std::string w = where + " isdcf";
    p.isdcf.title = get<std::string>(i, "title", "", w);
    p.isdcf.content_type = get<std::string>(i, "content_type", "", w);
    p.isdcf.version = get<int>(i, "version", 1, w);
    p.isdcf.audio_language = get<std::string>(i, "audio_language", "", w);
    p.isdcf.subtitle_language = get<std::string>(i, "subtitle_language", "", w);
    p.isdcf.territory = get<std::string>(i, "territory", "INT", w);
    p.isdcf.rating = get<std::string>(i, "rating", "", w);
    p.isdcf.studio = get<std::string>(i, "studio", "", w);
    p.isdcf.facility = get<std::string>(i, "facility", "", w);
  }
  if (j.contains("video") && !j["video"].is_null()) {
    const json& v = j["video"];
    VideoInput vi;
    vi.path = get<std::string>(v, "path", "", where + " video");
    vi.sequence = get<std::string>(v, "sequence", "", where + " video");
    if (v.contains("frame_rate")) vi.sequence_rate = rational(v["frame_rate"], where + " video frame_rate");
    vi.start_number = get<std::int64_t>(v, "start_number", 0, where + " video");
    if (vi.path.empty() == vi.sequence.empty()) throw Error(where + ": video needs exactly one of 'path' and 'sequence'");
    p.video = vi;
  }
  for (const auto& a : j.value("audio", json::array())) {
    AudioInput ai;
    ai.path = get<std::string>(a, "path", "", where + " audio");
    ai.stream = get<int>(a, "stream", -1, where + " audio");
    ai.map = get<std::vector<std::string>>(a, "map", {}, where + " audio");
    if (ai.path.empty()) throw Error(where + ": audio entry without 'path'");
    for (const auto& m : ai.map) {
      if (m != "-" && !parse_channel(m)) throw Error(where + ": unknown channel '" + m + "' in an audio map");
    }
    p.audio.push_back(ai);
  }
  for (const auto& s : j.value("subtitles", json::array())) {
    SubtitleInput si;
    const std::string w = where + " subtitles";
    si.path = get<std::string>(s, "path", "", w);
    si.language = get<std::string>(s, "language", "", w);
    si.font = get<std::string>(s, "font", "", w);
    si.offset_frames = get<std::int64_t>(s, "offset_frames", 0, w);
    si.size = get<int>(s, "size", 42, w);
    si.vposition = get<double>(s, "vposition", 8.0, w);
    if (si.path.empty() || si.language.empty() || si.font.empty()) {
      throw Error(where + ": a subtitle needs 'path', 'language' and 'font'");
    }
    p.subtitles.push_back(si);
  }
  if (p.subtitles.size() > 1) throw Error(where + ": one subtitle track (MainSubtitle) is supported");
  if (j.contains("markers")) p.markers = get<std::map<std::string, std::int64_t>>(j, "markers", {}, where);
  return p;
}

void save_project(const Project& p) {
  json j;
  j["format"] = kFormat;
  j["version"] = kVersion;
  j["title"] = p.title;
  if (!p.content_title.empty()) j["content_title"] = p.content_title;
  j["kind"] = p.kind;
  j["container"] = p.container;
  j["fit"] = p.fit;
  j["frame_rate"] = p.frame_rate ? json(*p.frame_rate) : json(nullptr);
  j["color"] = p.color;
  j["target_mbps"] = p.target_mbps;
  j["issuer"] = p.issuer;
  j["sound_language"] = p.sound_language;
  j["release_territory"] = p.release_territory ? json(*p.release_territory) : json(nullptr);
  j["isdcf"] = {{"title", p.isdcf.title},
                {"content_type", p.isdcf.content_type},
                {"version", p.isdcf.version},
                {"audio_language", p.isdcf.audio_language},
                {"subtitle_language", p.isdcf.subtitle_language},
                {"territory", p.isdcf.territory},
                {"rating", p.isdcf.rating},
                {"studio", p.isdcf.studio},
                {"facility", p.isdcf.facility}};
  if (p.video) {
    json v;
    if (!p.video->path.empty()) {
      v["path"] = p.video->path;
    } else {
      v["sequence"] = p.video->sequence;
      v["frame_rate"] = rational(p.video->sequence_rate);
      v["start_number"] = p.video->start_number;
    }
    j["video"] = v;
  } else {
    j["video"] = nullptr;
  }
  j["audio"] = json::array();
  for (const auto& a : p.audio) {
    json x{{"path", a.path}};
    if (a.stream >= 0) x["stream"] = a.stream;
    if (!a.map.empty()) x["map"] = a.map;
    j["audio"].push_back(x);
  }
  j["subtitles"] = json::array();
  for (const auto& s : p.subtitles) {
    j["subtitles"].push_back({{"path", s.path},
                              {"language", s.language},
                              {"font", s.font},
                              {"offset_frames", s.offset_frames},
                              {"size", s.size},
                              {"vposition", s.vposition}});
  }
  j["reel_seconds"] = p.reel_seconds;
  if (p.max_frames) j["max_frames"] = *p.max_frames;
  j["markers"] = p.markers;
  j["output"] = p.output;
  write_text(p.file, j.dump(2) + "\n");
}

std::optional<dcp::audio::Channel> parse_channel(const std::string& n) {
  using C = dcp::audio::Channel;
  static const std::map<std::string, C> names{
      {"L", C::L},     {"R", C::R},     {"C", C::C},     {"LFE", C::LFE}, {"Ls", C::Ls},   {"Rs", C::Rs},
      {"Lss", C::Ls},  {"Rss", C::Rs},  {"Lrs", C::Lrs}, {"Rrs", C::Rrs}, {"HI", C::HI},   {"VIN", C::VIN},
  };
  const auto it = names.find(n);
  if (it == names.end()) return std::nullopt;
  return it->second;
}

void save_tracks(const fs::path& file, const EncodedTracks& t) {
  json j;
  j["format"] = "dcpmaker-tracks";
  j["version"] = 1;
  j["content_title"] = t.content_title;
  j["output"] = t.output.string();
  j["edit_rate"] = rational(t.edit_rate);
  j["stored"] = {t.stored_width, t.stored_height};
  j["active"] = {t.active_width, t.active_height};
  j["soundfield"] = t.channel_map.soundfield == dcp::audio::Soundfield::SevenOne ? "71" : "51";
  j["channels"] = json::array();
  for (const auto& a : t.channel_map.channels) {
    j["channels"].push_back({{"stream", a.stream}, {"source", a.source_index}, {"target", static_cast<int>(a.target)}});
  }
  j["reels"] = json::array();
  for (const auto& r : t.reels) {
    json x{{"picture", track_json(r.picture, t.output)}, {"sound", track_json(r.sound, t.output)}};
    if (r.subtitle) {
      x["subtitle"] = track_json(*r.subtitle, t.output);
      x["subtitle_language"] = r.subtitle_language.value_or("");
    }
    j["reels"].push_back(x);
  }
  write_text(file, j.dump(2) + "\n");
}

EncodedTracks load_tracks(const fs::path& file) {
  if (!fs::exists(file)) throw Error("no encoded tracks (" + file.filename().string() + "); run 'dcpmaker encode' first");
  try {
    const json j = json::parse(read_text(file));
    if (j.value("format", "") != "dcpmaker-tracks") throw Error(file.string() + ": not a tracks file");
    EncodedTracks t;
    t.content_title = j.at("content_title").get<std::string>();
    t.output = j.at("output").get<std::string>();
    t.edit_rate = rational(j.at("edit_rate"), "tracks file");
    t.stored_width = j.at("stored").at(0).get<int>();
    t.stored_height = j.at("stored").at(1).get<int>();
    t.active_width = j.at("active").at(0).get<int>();
    t.active_height = j.at("active").at(1).get<int>();
    t.channel_map.soundfield = j.at("soundfield").get<std::string>() == "71" ? dcp::audio::Soundfield::SevenOne
                                                                             : dcp::audio::Soundfield::FiveOne;
    for (const auto& c : j.at("channels")) {
      t.channel_map.channels.push_back({c.at("source").get<int>(), static_cast<dcp::audio::Channel>(c.at("target").get<int>()),
                                        c.at("stream").get<int>()});
    }
    for (const auto& r : j.at("reels")) {
      ReelFiles f;
      f.picture = track_from(r.at("picture"), t.output);
      f.sound = track_from(r.at("sound"), t.output);
      if (r.contains("subtitle")) {
        f.subtitle = track_from(r.at("subtitle"), t.output);
        f.subtitle_language = r.at("subtitle_language").get<std::string>();
      }
      t.reels.push_back(f);
    }
    return t;
  } catch (const nlohmann::json::exception& e) {
    throw Error(file.string() + ": " + e.what());
  }
}

}  // namespace dcpmaker
