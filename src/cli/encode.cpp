#include "encode.hpp"

#include <chrono>
#include <cmath>
#include <ctime>
#include <deque>
#include <fstream>
#include <future>
#include <limits>
#include <regex>
#include <sstream>

#include "dcp/audio/sound_track.hpp"
#include "dcp/core/error.hpp"
#include "dcp/core/thread_pool.hpp"
#include "dcp/image/color.hpp"
#include "dcp/image/container.hpp"
#include "dcp/image/frame_rate.hpp"
#include "dcp/image/framer.hpp"
#include "dcp/input/audio_source.hpp"
#include "dcp/input/video_source.hpp"
#include "dcp/j2k/encoder.hpp"
#include "dcp/package/mxf.hpp"
#include "dcp/package/naming.hpp"
#include "dcp/subtitle/dcst.hpp"
#include "dcp/subtitle/font.hpp"
#include "dcp/subtitle/srt.hpp"
#include "dcp/subtitle/validate.hpp"

namespace dcpmaker {

using namespace dcp;

namespace {

void log(const EncodeOptions& o, const std::string& s) {
  if (o.log) o.log(s);
}

void progress(const EncodeOptions& o, const char* phase, std::int64_t done, std::int64_t total) {
  if (o.progress) o.progress(phase, done, total);
}

void throw_errors(const std::vector<Finding>& f, const std::string& what) {
  std::string msg;
  for (const auto& x : f) {
    if (x.level == Level::Error) msg += "\n  " + x.rule + ": " + x.message;
  }
  if (!msg.empty()) throw Error(what + ":" + msg);
}

void keep_warnings(std::vector<Finding>& into, const std::vector<Finding>& from, const std::string& location) {
  for (auto f : from) {
    if (f.level == Level::Error) continue;
    if (f.location.empty()) f.location = location;
    into.push_back(std::move(f));
  }
}

std::string read_bytes(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in) throw Error("cannot read " + p.string());
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

color::Preset parse_color(const std::string& s) {
  if (s == "rec709") return color::Preset::Rec709;
  if (s == "p3-d65") return color::Preset::P3_D65;
  if (s == "p3-dci") return color::Preset::P3_DCI;
  if (s == "xyz") return color::Preset::XYZ;
  throw Error("color must be rec709, p3-d65, p3-dci or xyz (not '" + s + "')");
}

// Renames a finished track file to <prefix>_<asset uuid>.mxf.
pkg::TrackFile place(pkg::TrackFile t, const fs::path& dir, const char* prefix) {
  const fs::path dest = dir / (std::string(prefix) + "_" + t.asset_id.str() + ".mxf");
  fs::rename(t.path, dest);
  t.path = dest;
  return t;
}

std::string today_yyyymmdd() {
  const std::time_t t = std::time(nullptr);
  std::tm tm{};
#if defined(_WIN32)
  gmtime_s(&tm, &t);
#else
  gmtime_r(&t, &tm);
#endif
  char buf[16];
  std::strftime(buf, sizeof buf, "%Y%m%d", &tm);
  return buf;
}

audio::ChannelMap build_map(const Project& p, const std::vector<std::unique_ptr<input::AudioSource>>& sources,
                            std::vector<Finding>& findings) {
  audio::ChannelMap map;
  bool seven = false;
  for (std::size_t s = 0; s < p.audio.size(); ++s) {
    const auto& in = p.audio[s];
    if (in.map.empty()) {
      if (s != 0) throw Error("audio " + in.path + ": give a 'map' (e.g. [\"HI\"]) for every file after the first");
      std::vector<Finding> f;
      map = audio::auto_map(sources[0]->info().channel_names, &f);
      keep_warnings(findings, f, in.path);
      seven = map.soundfield == audio::Soundfield::SevenOne;
      continue;
    }
    if (in.map.size() > static_cast<std::size_t>(sources[s]->info().channels)) {
      throw Error("audio " + in.path + ": map has " + std::to_string(in.map.size()) + " entries for " +
                  std::to_string(sources[s]->info().channels) + " channels");
    }
    for (std::size_t c = 0; c < in.map.size(); ++c) {
      const auto ch = parse_channel(in.map[c]);
      if (!ch) continue;
      if (in.map[c] == "Lss" || in.map[c] == "Rss" || *ch == audio::Channel::Lrs || *ch == audio::Channel::Rrs) seven = true;
      map.channels.push_back({static_cast<int>(c), *ch, static_cast<int>(s)});
    }
  }
  if (seven) map.soundfield = audio::Soundfield::SevenOne;
  std::vector<int> counts;
  for (const auto& src : sources) counts.push_back(src->info().channels);
  const auto f = audio::validate(map, counts);
  throw_errors(f, "audio channel map");
  keep_warnings(findings, f, "audio");
  return map;
}

std::string content_title(const Project& p, image::Container c, int fps, const audio::ChannelMap& map) {
  if (!p.content_title.empty()) return p.content_title;
  pkg::IsdcfName n;
  n.title = p.isdcf.title.empty() ? pkg::isdcf_title(p.title) : p.isdcf.title;
  if (n.title.empty()) throw Error("the title has no ASCII letters for the ISDCF FilmTitle; set isdcf.title or content_title");
  n.content_type = p.isdcf.content_type.empty() ? pkg::isdcf_content_type(parse_kind(p.kind)) : p.isdcf.content_type;
  n.version = p.isdcf.version;
  n.aspect = (c == image::Container::Flat2K || c == image::Container::Flat4K) ? "F" : "S";
  n.audio_language = p.isdcf.audio_language.empty() ? pkg::isdcf_language(p.sound_language) : p.isdcf.audio_language;
  if (!p.isdcf.subtitle_language.empty()) {
    n.subtitle_language = p.isdcf.subtitle_language;
  } else if (!p.subtitles.empty()) {
    n.subtitle_language = pkg::isdcf_language(p.subtitles.front().language);
  }
  n.territory = p.isdcf.territory;
  n.rating = p.isdcf.rating;
  pkg::isdcf_audio_from_map(n, map);
  n.resolution = image::is_4k(c) ? "4K" : "2K";
  if (fps != 24) n.frame_rate = fps;
  n.studio = p.isdcf.studio;
  n.facility = p.isdcf.facility;
  n.date = today_yyyymmdd();
  return pkg::isdcf_name(n);
}

bool is_own_name(const std::string& name, bool track_files) {
  static const std::regex docs(R"((CPL|PKL)_[0-9a-f-]{36}\.xml|ASSETMAP\.xml|VOLINDEX\.xml)");
  static const std::regex tracks(R"((j2c|pcm|sub)_[0-9a-f-]{36}\.mxf|tmp_(j2c|pcm|sub)_\d+\.mxf)");
  return std::regex_match(name, docs) || (track_files && std::regex_match(name, tracks));
}

}  // namespace

pkg::ContentKind parse_kind(const std::string& v) {
  using K = pkg::ContentKind;
  for (K k : {K::Feature, K::Trailer, K::Test, K::Teaser, K::Rating, K::Advertisement, K::Short, K::Transitional,
              K::PSA, K::Policy, K::Clip, K::Promo, K::Stereocard}) {
    if (pkg::content_kind_value(k) == v) return k;
  }
  throw Error("unknown kind '" + v + "' (feature, trailer, test, teaser, rating, advertisement, short, transitional, psa, policy, clip, promo, stereocard)");
}

void remove_own_files(const fs::path& dir, bool track_files) {
  if (!fs::is_directory(dir)) return;
  for (const auto& e : fs::directory_iterator(dir)) {
    if (e.is_regular_file() && is_own_name(e.path().filename().string(), track_files)) fs::remove(e.path());
  }
}

EncodedTracks encode_project(const Project& p, const EncodeOptions& o, std::vector<Finding>& findings) {
  if (!p.video) throw Error("the project has no video: dcpmaker add <project> video <file>");
  if (p.audio.empty()) throw Error("the project has no audio: dcpmaker add <project> audio <file>");
  if (!sub::is_wellformed_language_tag(p.sound_language)) {
    throw Error("sound_language must be an RFC 5646 tag such as \"en\" or \"cmn\" (it is '" + p.sound_language + "')");
  }
  const image::Container container = image::parse_container(p.container);
  const auto csize = image::size_of(container);
  if (p.fit != "fit" && p.fit != "fill") throw Error("fit must be 'fit' or 'fill'");
  const image::FitMode fit = p.fit == "fill" ? image::FitMode::Fill : image::FitMode::Fit;
  const color::Pipeline pipeline(color::PipelineOptions::from_preset(parse_color(p.color)));
  parse_kind(p.kind);

  // --- sources ---------------------------------------------------------------
  std::unique_ptr<input::VideoSource> video =
      p.video->path.empty()
          ? input::VideoSource::open_sequence(p.resolve(p.video->sequence).string(), p.video->sequence_rate, p.video->start_number)
          : input::VideoSource::open(p.resolve(p.video->path));
  const input::VideoInfo& vi = video->info();
  const image::FrameRatePlan plan = image::plan_frame_rate(vi.frame_rate, p.frame_rate);
  if (plan.compliance.severity == image::Severity::Error) throw Error("frame rate: " + plan.compliance.message);
  if (plan.compliance.severity == image::Severity::Warning) findings.emplace_back("RATE", Level::Warning, plan.compliance.message);
  const Rational rate(plan.target, 1);
  const auto rc = image::check_frame_rate(container, rate, false);
  if (rc.severity == image::Severity::Error) throw Error("frame rate: " + rc.message);
  if (rc.severity == image::Severity::Warning) findings.emplace_back("RATE", Level::Warning, rc.message);

  std::vector<std::unique_ptr<input::AudioSource>> sources;
  for (const auto& a : p.audio) {
    input::AudioOptions ao;
    ao.stream_index = a.stream;
    ao.speed = plan.speed;
    sources.push_back(input::AudioSource::open(p.resolve(a.path), ao));
  }
  const audio::ChannelMap map = build_map(p, sources, findings);

  EncodedTracks t;
  t.content_title = content_title(p, container, plan.target, map);
  t.output = fs::absolute(p.output.empty() ? p.dir() / "dcp" / t.content_title : p.resolve(p.output));
  t.edit_rate = rate;
  t.channel_map = map;
  fs::create_directories(t.output);
  if (o.force) remove_own_files(t.output, true);
  for (const auto& e : fs::directory_iterator(t.output)) {
    throw Error("output folder " + t.output.string() + " is not empty (" + e.path().filename().string() +
                "); use --force to replace dcpmaker's own files there");
  }

  const image::Framer framer(vi.width, vi.height, vi.sample_aspect_ratio, container, fit);
  t.stored_width = csize.width;
  t.stored_height = csize.height;
  t.active_width = framer.placement().destination.width;
  t.active_height = framer.placement().destination.height;
  log(o, "video " + std::to_string(vi.width) + "x" + std::to_string(vi.height) + " -> " + std::string(image::to_string(container)) +
             " (active " + std::to_string(t.active_width) + "x" + std::to_string(t.active_height) + "), " +
             std::to_string(plan.target) + " fps" + (plan.relabel ? " (relabelled)" : ""));

  // --- picture ----------------------------------------------------------------
  const std::int64_t reel_frames = p.reel_seconds > 0 ? std::max<std::int64_t>(1, std::llround(p.reel_seconds * plan.target))
                                                      : std::numeric_limits<std::int64_t>::max();
  const std::int64_t limit = p.max_frames.value_or(std::numeric_limits<std::int64_t>::max());
  const auto encoder = j2k::make_openjpeg_encoder();
  j2k::EncodeParams ep;
  ep.resolution = image::is_4k(container) ? j2k::Resolution::k4K : j2k::Resolution::k2K;
  ep.fps = plan.target;
  ep.target_mbps = p.target_mbps;

  ThreadPool pool(o.threads);
  const std::size_t max_inflight = pool.size() + 2;
  std::deque<std::future<std::vector<std::uint8_t>>> inflight;
  std::unique_ptr<pkg::PictureMxfWriter> writer;
  std::vector<pkg::TrackFile> pictures;
  std::int64_t in_reel = 0, written = 0, decoded = 0;
  auto start = std::chrono::steady_clock::now();
  auto last_log = start;
  auto last_progress = start;
  // Expected picture frames: the container's count (may be approximate) or the limit.
  std::int64_t expected = vi.frame_count ? *vi.frame_count : -1;
  if (p.max_frames) expected = expected < 0 ? *p.max_frames : std::min(expected, *p.max_frames);
  progress(o, "picture", 0, expected);
  auto write_one = [&] {
    const std::vector<std::uint8_t> cs = inflight.front().get();
    inflight.pop_front();
    if (!writer) {
      writer = std::make_unique<pkg::PictureMxfWriter>(t.output / ("tmp_j2c_" + std::to_string(pictures.size()) + ".mxf"), rate);
    }
    writer->write(cs);
    ++written;
    if (++in_reel == reel_frames) {
      pictures.push_back(place(writer->finalize(), t.output, "j2c"));
      writer.reset();
      in_reel = 0;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - last_progress > std::chrono::milliseconds(250)) {
      progress(o, "picture", written, std::max(expected, written));
      last_progress = now;
    }
    if (now - last_log > std::chrono::seconds(2)) {
      const double secs = std::chrono::duration<double>(now - start).count();
      std::ostringstream m;
      m.precision(1);
      m << std::fixed << "picture: " << written << " frames (" << static_cast<double>(written) / std::max(secs, 0.001) << " fps)";
      log(o, m.str());
      last_log = now;
    }
  };
  ImageF32 frame;
  while (decoded < limit && video->read(frame)) {
    ++decoded;
    inflight.push_back(pool.submit([&framer, &pipeline, &encoder, ep, src = std::move(frame)]() {
      ImageF32 framed;
      framer.process(src, framed);
      ImageXYZ12 xyz;
      pipeline.process(framed, xyz);
      return encoder->encode(xyz, ep).data;
    }));
    frame = ImageF32();
    while (inflight.size() >= max_inflight) write_one();
  }
  while (!inflight.empty()) write_one();
  if (writer) pictures.push_back(place(writer->finalize(), t.output, "j2c"));
  if (pictures.empty()) throw Error("the video has no frames");
  std::vector<std::int64_t> durations;
  std::int64_t total = 0;
  for (const auto& pic : pictures) {
    durations.push_back(pic.duration);
    total += pic.duration;
  }
  progress(o, "picture", total, total);
  log(o, "picture: " + std::to_string(total) + " frames in " + std::to_string(pictures.size()) + " reel(s)");
  progress(o, "sound", 0, 1);

  // --- sound --------------------------------------------------------------------
  // One render over the whole programme, cut into reels in the sink: the
  // renderer reads ahead at the end, so it cannot be restarted per reel.
  std::vector<audio::Stream> streams;
  for (auto& s : sources) {
    input::AudioSource* src = s.get();
    streams.push_back({src->info().channels, [src](std::int64_t n, std::vector<std::vector<float>>& planes) {
                         return src->read(n, planes);
                       }});
  }
  std::vector<pkg::TrackFile> sounds;
  std::unique_ptr<pkg::SoundMxfWriter> sw;
  std::int64_t reel_end = 0;
  const audio::SoundReport rep = audio::render_sound_track(
      streams, map, rate, total, [&](std::int64_t index, std::span<const std::uint8_t> packed) {
        if (!sw) {
          sw = std::make_unique<pkg::SoundMxfWriter>(t.output / ("tmp_pcm_" + std::to_string(sounds.size()) + ".mxf"), rate, map,
                                                     p.sound_language);
          reel_end += durations[sounds.size()];
        }
        sw->write(packed);
        if (index + 1 == reel_end) {
          sounds.push_back(place(sw->finalize(), t.output, "pcm"));
          sw.reset();
        }
      });
  keep_warnings(findings, rep.findings, "audio");
  if (sounds.size() != pictures.size()) throw Error("internal: sound reels do not match picture reels");
  for (std::size_t c = 0; c < rep.channels.size(); ++c) {
    if (rep.channels[c].clipped > 0) {
      findings.emplace_back("AUDIO-CLIP", Level::Warning,
                            "container channel " + std::to_string(c + 1) + ": " + std::to_string(rep.channels[c].clipped) +
                                " samples clipped at 24-bit quantization", "audio");
    }
  }
  log(o, "sound: " + std::to_string(rep.edit_units) + " edit units");
  progress(o, "sound", 1, 1);

  // --- subtitles -------------------------------------------------------------------
  std::vector<std::optional<pkg::TrackFile>> subtitles(pictures.size());
  std::string sub_language;
  if (!p.subtitles.empty()) {
    progress(o, "subtitles", 0, 1);
    const SubtitleInput& s = p.subtitles.front();
    sub_language = s.language;
    if (!sub::is_wellformed_language_tag(s.language)) throw Error("subtitle language '" + s.language + "' is not an RFC 5646 tag");
    auto parsed = sub::parse_srt(read_bytes(p.resolve(s.path)));
    throw_errors(parsed.findings, s.path);
    keep_warnings(findings, parsed.findings, s.path);
    if (plan.relabel) {  // SRT times are source times; frames keep their index
      const double speed = plan.speed.to_double();
      for (auto& c : parsed.cues) {
        c.start_ms = std::llround(static_cast<double>(c.start_ms) / speed);
        c.end_ms = std::llround(static_cast<double>(c.end_ms) / speed);
      }
    }
    const sub::Track track = sub::srt_to_track(parsed.cues, rate, s.offset_frames);
    const auto vf = sub::validate_track(track, total);
    throw_errors(vf, s.path);
    keep_warnings(findings, vf, s.path);
    std::vector<Finding> split_findings;
    const auto per_reel = sub::split_into_reels(track, durations, split_findings);
    throw_errors(split_findings, s.path);
    keep_warnings(findings, split_findings, s.path);
    const auto kinds = sub::plan_reel_subtitles(per_reel);

    std::vector<std::string> texts;
    for (const auto& c : track.cues)
      for (const auto& l : c.lines) texts.push_back(l.plain());
    const sub::Font font = sub::Font::load_file(p.resolve(s.font).string());
    const auto used = sub::used_characters(texts);
    const std::vector<std::uint8_t> subset = font.subset(used);
    const auto ff = sub::check_font(font, used, subset.size());
    throw_errors(ff, s.font);
    keep_warnings(findings, ff, s.font);
    if (std::find(kinds.begin(), kinds.end(), sub::ReelSubtitle::Empty) != kinds.end()) {
      throw_errors(sub::check_empty_document_font(sub::Font::load(subset)), s.font + " (subset)");
    }

    const UUID font_uuid = UUID::generate();
    const std::string issue = sub::issue_date_now();
    for (std::size_t i = 0; i < kinds.size(); ++i) {
      if (kinds[i] == sub::ReelSubtitle::None) continue;
      const UUID doc_id = UUID::generate();
      std::string xml;
      if (kinds[i] == sub::ReelSubtitle::Content) {
        sub::ReelDocument d;
        d.id = doc_id;
        d.content_title = t.content_title;
        d.issue_date = issue;
        d.reel_number = static_cast<int>(i + 1);
        d.language = s.language;
        d.edit_rate = rate;
        d.font_uuid = font_uuid;
        d.style.size = s.size;
        d.style.vposition = s.vposition;
        d.cues = per_reel[i];
        xml = sub::write_dcst(d);
      } else {
        sub::EmptyReelDocument d;
        d.id = doc_id;
        d.content_title = t.content_title;
        d.issue_date = issue;
        d.reel_number = static_cast<int>(i + 1);
        d.language = s.language;
        d.edit_rate = rate;
        d.font_uuid = font_uuid;
        d.first_reel = i == 0;
        d.reel_duration = durations[i];
        if (d.first_reel && sub::empty_document_timing(true, plan.target, durations[i]).first < 4 * static_cast<std::int64_t>(plan.target)) {
          findings.emplace_back("SUB-FIRST-TIME-IN", dcp::Level::Warning,
                                "reel 1 is shorter than 4 s + 15 frames, so its empty subtitle document (RP 428-22) "
                                "starts before 4 s; ClairMeta and DCP-o-matic warn about it. Make reel 1 longer.");
        }
        xml = sub::write_empty_dcst(d);
      }
      subtitles[i] = place(pkg::write_timed_text_mxf(t.output / ("tmp_sub_" + std::to_string(i) + ".mxf"), xml, doc_id,
                                                     {{font_uuid, subset, true}}, rate, durations[i]),
                           t.output, "sub");
    }
    log(o, "subtitles: " + std::to_string(track.cues.size()) + " cues, font subset " + std::to_string(subset.size()) + " bytes");
    progress(o, "subtitles", 1, 1);
  }

  for (std::size_t i = 0; i < pictures.size(); ++i) {
    ReelFiles r;
    r.picture = pictures[i];
    r.sound = sounds[i];
    r.subtitle = subtitles[i];
    if (r.subtitle) r.subtitle_language = sub_language;
    t.reels.push_back(r);
  }
  save_tracks(p.tracks_file(), t);
  return t;
}

}  // namespace dcpmaker
