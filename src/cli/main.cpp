// dcpmaker: command-line front end.
//
//   dcpmaker new <project.json> --title TEXT [options]
//   dcpmaker add <project.json> video|sequence|audio|subtitle|marker ...
//   dcpmaker encode <project.json> [--threads N] [--force] [--progress]
//   dcpmaker package <project.json> [--keystore DIR] [--unsigned]
//   dcpmaker verify <dcp-folder> [--json F] [--html F] [--clairmeta] ...
//   dcpmaker cert init|show|backup|restore
//   dcpmaker probe <file> [--font FILE]
//   dcpmaker frame <file> <index> <out.png> [--width W] [--sequence ...]
//   dcpmaker version
//
// Exit status: 0 success, 1 failure (or verification errors), 2 usage error.

#include <spawn.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

#include "dcp/core/error.hpp"
#include "dcp/input/ffmpeg_info.hpp"
#include "dcp/package/assemble.hpp"
#include "dcp/security/certificate.hpp"
#include "dcp/verify/verifier.hpp"
#include "encode.hpp"
#include "frame.hpp"
#include "probe.hpp"
#include "project.hpp"

extern char** environ;

#ifndef DCP_VERSION
#define DCP_VERSION "0.0.0"
#endif
#ifndef DCP_SOURCE_DIR
#define DCP_SOURCE_DIR ""
#endif

using namespace dcpmaker;
using dcp::Error;
using dcp::Finding;
using dcp::Level;

namespace {

const char* kUsage = R"(usage: dcpmaker <command> [arguments]

  new <project.json> --title TEXT [--kind feature] [--container 2k-flat|2k-scope|4k-flat|4k-scope]
                     [--rate N] [--color rec709|p3-d65|p3-dci|xyz] [--sound-language TAG]
                     [--isdcf-title T] [--studio S] [--facility F] [--territory XX]
                     [--content-title TEXT] [--reel-seconds N] [--force]
  add <project.json> video <file>
  add <project.json> sequence <pattern> --rate N [--start N]
  add <project.json> audio <file> [--map L,R,C,LFE,Ls,Rs] [--stream N]
  add <project.json> subtitle <file.srt> --language TAG --font FILE [--offset N] [--size N]
  add <project.json> marker <LABEL> <frame>
  encode <project.json> [--threads N] [--force] [--progress]
  package <project.json> [--keystore DIR] [--unsigned]
  verify <dcp-folder> [--json FILE] [--html FILE] [--schemas DIR] [--no-hashes] [--no-picture]
                      [--no-sound] [--frame-step N] [--clairmeta] [--python EXE] [--quiet]
  cert init [--keystore DIR] [--organization O] [--unit OU] [--entity NAME]
  cert show [--keystore DIR]
  cert backup <folder> [--keystore DIR]
  cert restore <folder> [--keystore DIR]
  probe <file> [--font FILE]   (JSON: movie/audio, .srt with font coverage, .ttf)
  frame <file> <index> <out.png> [--width W]   (one source frame as a PNG; index 0 = first)
  frame <pattern> <index> <out.png> --sequence [--rate N] [--start-number N] [--width W]
  version

Environment: DCPMAKER_KEYSTORE (signing keystore folder), DCPMAKER_KEY_PASSPHRASE
(keystore passphrase), DCPMAKER_SCHEMAS (XSD folder), DCPMAKER_PYTHON (python for ClairMeta).
)";

struct Usage : std::runtime_error {
  using std::runtime_error::runtime_error;
};

struct Args {
  std::vector<std::string> pos;
  std::map<std::string, std::string> opt;
  std::set<std::string> flags;

  bool flag(const std::string& f) const { return flags.count(f) > 0; }
  std::string get(const std::string& k, const std::string& fallback = "") const {
    auto it = opt.find(k);
    return it == opt.end() ? fallback : it->second;
  }
  bool has(const std::string& k) const { return opt.count(k) > 0; }
  long long integer(const std::string& k, long long fallback) const {
    if (!has(k)) return fallback;
    try {
      std::size_t used = 0;
      const long long v = std::stoll(get(k), &used);
      if (used == get(k).size()) return v;
    } catch (...) {
    }
    throw Usage("--" + k + " needs an integer");
  }
  double number(const std::string& k, double fallback) const {
    if (!has(k)) return fallback;
    try {
      return std::stod(get(k));
    } catch (...) {
      throw Usage("--" + k + " needs a number");
    }
  }
};

Args parse_args(int argc, char** argv, int from, const std::set<std::string>& options, const std::set<std::string>& flags) {
  Args a;
  for (int i = from; i < argc; ++i) {
    std::string s = argv[i];
    if (s.rfind("--", 0) != 0 || s == "--") {
      a.pos.push_back(s);
      continue;
    }
    s = s.substr(2);
    std::string value;
    const auto eq = s.find('=');
    const bool inline_value = eq != std::string::npos;
    if (inline_value) {
      value = s.substr(eq + 1);
      s = s.substr(0, eq);
    }
    if (flags.count(s)) {
      if (inline_value) throw Usage("--" + s + " takes no value");
      a.flags.insert(s);
    } else if (options.count(s)) {
      if (!inline_value) {
        if (i + 1 >= argc) throw Usage("--" + s + " needs a value");
        value = argv[++i];
      }
      a.opt[s] = value;
    } else {
      throw Usage("unknown option --" + s);
    }
  }
  return a;
}

void need(const Args& a, std::size_t n, const char* what) {
  if (a.pos.size() != n) throw Usage(std::string("expected: ") + what);
}

void print_findings(const std::vector<Finding>& f) {
  for (const auto& x : f) {
    std::cerr << dcp::level_name(x.level) << " " << x.rule << ": " << x.message;
    if (!x.location.empty()) std::cerr << " [" << x.location << "]";
    std::cerr << "\n";
  }
}

std::string env(const char* name) {
  const char* v = std::getenv(name);
  return v ? v : "";
}

fs::path executable_dir() {
#if defined(__APPLE__)
  char buf[4096];
  std::uint32_t size = sizeof buf;
  if (_NSGetExecutablePath(buf, &size) == 0) return fs::weakly_canonical(buf).parent_path();
#elif defined(__linux__)
  std::error_code ec;
  const fs::path p = fs::read_symlink("/proc/self/exe", ec);
  if (!ec) return p.parent_path();
#endif
  return {};
}

// share/dcpmaker next to the executable, then the source tree (development builds).
fs::path find_share(const std::string& sub) {
  const fs::path exe = executable_dir();
  for (const fs::path& base : {exe.empty() ? fs::path() : exe.parent_path() / "share" / "dcpmaker", fs::path(DCP_SOURCE_DIR)}) {
    if (!base.empty() && fs::exists(base / sub)) return base / sub;
  }
  return {};
}

fs::path keystore_dir(const Args& a) {
  if (a.has("keystore")) return a.get("keystore");
  if (const auto e = env("DCPMAKER_KEYSTORE"); !e.empty()) return e;
  if (const auto x = env("XDG_CONFIG_HOME"); !x.empty()) return fs::path(x) / "dcpmaker" / "keystore";
  if (const auto h = env("HOME"); !h.empty()) return fs::path(h) / ".config" / "dcpmaker" / "keystore";
  throw Error("no keystore folder: set DCPMAKER_KEYSTORE or use --keystore");
}

std::string prompt_secret(const std::string& prompt) {
  std::cerr << prompt << std::flush;
  termios old{};
  const bool tty = tcgetattr(STDIN_FILENO, &old) == 0;
  if (tty) {
    termios quiet = old;
    quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);
    tcsetattr(STDIN_FILENO, TCSANOW, &quiet);
  }
  std::string s;
  std::getline(std::cin, s);
  if (tty) tcsetattr(STDIN_FILENO, TCSANOW, &old);
  std::cerr << "\n";
  return s;
}

// From DCPMAKER_KEY_PASSPHRASE, else asked on a terminal, else none.
std::string passphrase(bool confirm) {
  if (const char* v = std::getenv("DCPMAKER_KEY_PASSPHRASE")) return v;
  if (!isatty(STDIN_FILENO)) return "";
  const std::string p = prompt_secret("keystore passphrase (empty = keys unencrypted): ");
  if (confirm && !p.empty() && prompt_secret("again: ") != p) throw Error("passphrases differ");
  return p;
}

void create_keystore(const fs::path& dir, const dcp::sec::ChainOptions& co) {
  const std::string pass = passphrase(true);
  const auto chain = dcp::sec::generate_chain(co);
  dcp::sec::save_keystore(dir, chain, pass);
  std::cerr << "created signing certificates in " << dir.string() << "\n";
  if (pass.empty()) {
    std::cerr << "warning: private keys are not encrypted (owner-only file permissions); set DCPMAKER_KEY_PASSPHRASE "
                 "or answer the prompt to encrypt them\n";
  }
  std::cerr << "back them up with: dcpmaker cert backup <folder>\n";
}

int run_process(const std::vector<std::string>& argv) {
  std::vector<char*> args;
  for (const auto& s : argv) args.push_back(const_cast<char*>(s.c_str()));
  args.push_back(nullptr);
  pid_t pid = 0;
  if (posix_spawnp(&pid, args[0], nullptr, nullptr, args.data(), environ) != 0) return -1;
  int status = 0;
  if (waitpid(pid, &status, 0) < 0) return -1;
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

void write_file(const fs::path& p, const std::string& s) {
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  if (!out) throw Error("cannot write " + p.string());
  out << s;
}

// --- commands ----------------------------------------------------------------

int cmd_new(int argc, char** argv) {
  const Args a = parse_args(argc, argv, 2,
                            {"title", "kind", "container", "rate", "color", "sound-language", "isdcf-title", "studio",
                             "facility", "territory", "content-title", "reel-seconds"},
                            {"force"});
  need(a, 1, "dcpmaker new <project.json> --title TEXT");
  if (!a.has("title")) throw Usage("--title is required");
  const fs::path file = a.pos[0];
  if (fs::exists(file) && !a.flag("force")) throw Error(file.string() + " exists (use --force to overwrite)");
  Project p = new_project(file);
  p.title = a.get("title");
  p.kind = a.get("kind", p.kind);
  parse_kind(p.kind);
  p.container = a.get("container", p.container);
  if (a.has("rate")) p.frame_rate = static_cast<int>(a.integer("rate", 24));
  p.color = a.get("color", p.color);
  p.sound_language = a.get("sound-language", "");
  p.isdcf.title = a.get("isdcf-title", "");
  p.isdcf.studio = a.get("studio", "");
  p.isdcf.facility = a.get("facility", "");
  p.isdcf.territory = a.get("territory", p.isdcf.territory);
  if (a.has("territory") && p.isdcf.territory != "INT") p.release_territory = p.isdcf.territory;
  p.content_title = a.get("content-title", "");
  p.reel_seconds = a.number("reel-seconds", 0);
  fs::create_directories(p.dir());
  save_project(p);
  std::cout << "created " << file.string() << "\n";
  if (p.sound_language.empty()) std::cout << "next: set \"sound_language\" (RFC 5646, e.g. \"en\" or \"cmn\") in the project\n";
  return 0;
}

int cmd_add(int argc, char** argv) {
  const Args a = parse_args(argc, argv, 2, {"rate", "start", "map", "stream", "language", "font", "offset", "size"}, {});
  if (a.pos.size() < 3) throw Usage("dcpmaker add <project.json> video|sequence|audio|subtitle|marker ...");
  Project p = load_project(a.pos[0]);
  const std::string what = a.pos[1];
  // Paths are stored relative to the project file when they are inside its folder.
  auto stored = [&](const std::string& s) {
    const fs::path abs = fs::absolute(s);
    const fs::path rel = fs::relative(abs, p.dir());
    return (!rel.empty() && rel.native().rfind("..", 0) != 0) ? rel.generic_string() : abs.string();
  };
  if (what == "video") {
    need(a, 3, "dcpmaker add <project.json> video <file>");
    p.video = VideoInput{stored(a.pos[2]), "", {24, 1}, 0};
  } else if (what == "sequence") {
    need(a, 3, "dcpmaker add <project.json> sequence <pattern> --rate N");
    if (!a.has("rate")) throw Usage("--rate is required for an image sequence");
    p.video = VideoInput{"", stored(a.pos[2]), dcp::Rational(a.integer("rate", 24), 1), a.integer("start", 0)};
  } else if (what == "audio") {
    need(a, 3, "dcpmaker add <project.json> audio <file> [--map ...]");
    AudioInput ai;
    ai.path = stored(a.pos[2]);
    ai.stream = static_cast<int>(a.integer("stream", -1));
    if (a.has("map")) {
      std::istringstream in(a.get("map"));
      for (std::string c; std::getline(in, c, ',');) {
        if (c != "-" && !parse_channel(c)) throw Usage("unknown channel '" + c + "' in --map");
        ai.map.push_back(c);
      }
    }
    if (!p.audio.empty() && ai.map.empty()) throw Usage("audio after the first needs --map (e.g. --map HI)");
    p.audio.push_back(ai);
  } else if (what == "subtitle") {
    need(a, 3, "dcpmaker add <project.json> subtitle <file.srt> --language TAG --font FILE");
    if (!a.has("language") || !a.has("font")) throw Usage("--language and --font are required");
    SubtitleInput s;
    s.path = stored(a.pos[2]);
    s.language = a.get("language");
    s.font = stored(a.get("font"));
    s.offset_frames = a.integer("offset", 0);
    s.size = static_cast<int>(a.integer("size", 42));
    p.subtitles = {s};  // one MainSubtitle track
  } else if (what == "marker") {
    need(a, 4, "dcpmaker add <project.json> marker <LABEL> <frame>");
    if (!dcp::pkg::is_standard_marker_label(a.pos[2])) {
      throw Usage("marker label must be one of ST 429-7 Table 4: FFOC LFOC FFTC LFTC FFOI LFOI FFEC LFEC FFOB LFOB FFMC LFMC");
    }
    try {
      p.markers[a.pos[2]] = std::stoll(a.pos[3]);
    } catch (...) {
      throw Usage("marker frame must be an integer");
    }
  } else {
    throw Usage("add: unknown kind '" + what + "'");
  }
  save_project(p);
  std::cout << "updated " << a.pos[0] << "\n";
  return 0;
}

int cmd_encode(int argc, char** argv) {
  const Args a = parse_args(argc, argv, 2, {"threads"}, {"force", "progress"});
  need(a, 1, "dcpmaker encode <project.json>");
  const Project p = load_project(a.pos[0]);
  EncodeOptions o;
  o.threads = static_cast<unsigned>(a.integer("threads", 0));
  o.force = a.flag("force");
  o.log = [](const std::string& s) { std::cerr << s << "\n"; };
  if (a.flag("progress")) {
    // One line per update on stdout, for front ends: "progress <phase> <done> <total>" (total -1 = unknown).
    o.progress = [](const std::string& phase, std::int64_t done, std::int64_t total) {
      std::cout << "progress " << phase << " " << done << " " << total << std::endl;
    };
  }
  std::vector<Finding> findings;
  const EncodedTracks t = encode_project(p, o, findings);
  print_findings(findings);
  std::cout << "encoded " << t.reels.size() << " reel(s) into " << t.output.string() << "\n";
  return 0;
}

int cmd_package(int argc, char** argv) {
  const Args a = parse_args(argc, argv, 2, {"keystore"}, {"unsigned"});
  need(a, 1, "dcpmaker package <project.json>");
  const Project p = load_project(a.pos[0]);
  const EncodedTracks t = load_tracks(p.tracks_file());

  dcp::pkg::PackageInfo info;
  info.content_title = t.content_title;
  info.full_title = p.title;
  info.kind = parse_kind(p.kind);
  info.issuer = p.issuer;
  info.creator = std::string("dcpmaker ") + DCP_VERSION;
  info.stored_width = t.stored_width;
  info.stored_height = t.stored_height;
  info.active_width = t.active_width;
  info.active_height = t.active_height;
  info.channel_map = t.channel_map;
  info.sound_language = p.sound_language;
  info.release_territory = p.release_territory;
  for (const auto& [label, frame] : p.markers) info.markers.push_back({label, frame});
  if (info.kind == dcp::pkg::ContentKind::Feature && (!p.markers.count("FFEC") || !p.markers.count("FFMC"))) {
    throw Error("a feature needs FFEC and FFMC markers (RDD 52 8.5): dcpmaker add <project> marker FFEC <frame>");
  }

  std::vector<dcp::pkg::ReelTracks> reels;
  for (const auto& r : t.reels) reels.push_back({r.picture, r.sound, r.subtitle, r.subtitle_language});

  std::optional<dcp::sec::SigningIdentity> signer;
  if (!a.flag("unsigned")) {
    const fs::path ks = keystore_dir(a);
    if (!dcp::sec::keystore_exists(ks)) create_keystore(ks, {});
    signer = dcp::sec::load_signer(ks, passphrase(false));
  } else {
    std::cerr << "warning: --unsigned: the CPL and PKL carry no signature\n";
  }
  dcpmaker::remove_own_files(t.output, false);  // CPL/PKL/ASSETMAP of an earlier run
  const auto r = dcp::pkg::write_dcp(t.output, info, reels, signer ? &*signer : nullptr);
  print_findings(r.findings);
  std::cout << "packaged " << t.output.string() << "\n  " << r.cpl_path.filename().string() << "\n  "
            << r.pkl_path.filename().string() << "\n";
  return 0;
}

int cmd_verify(int argc, char** argv) {
  const Args a = parse_args(argc, argv, 2, {"json", "html", "schemas", "frame-step", "python"},
                            {"no-hashes", "no-picture", "no-sound", "clairmeta", "quiet"});
  need(a, 1, "dcpmaker verify <dcp-folder>");
  dcp::verify::Options o;
  o.schema_dir = a.has("schemas") ? fs::path(a.get("schemas"))
                 : !env("DCPMAKER_SCHEMAS").empty() ? fs::path(env("DCPMAKER_SCHEMAS"))
                                                     : find_share("schemas");
  o.check_hashes = !a.flag("no-hashes");
  o.check_picture = !a.flag("no-picture");
  o.check_sound = !a.flag("no-sound");
  o.picture_step = a.integer("frame-step", 1);
  if (!a.flag("quiet")) o.progress = [](const std::string& s) { std::cerr << s << "\n"; };
  dcp::verify::Report report = dcp::verify::verify_dcp(a.pos[0], o);

  if (a.flag("clairmeta")) {
    const fs::path script = find_share("tools/clairmeta_check.py");
    const std::string python = a.has("python") ? a.get("python") : !env("DCPMAKER_PYTHON").empty() ? env("DCPMAKER_PYTHON") : "python3";
    if (script.empty()) {
      report.findings.emplace_back("CLAIRMETA", Level::Warning, "clairmeta_check.py not found; ClairMeta was not run");
    } else {
      std::cerr << "running ClairMeta (" << python << ")\n";
      const int rc = run_process({python, "-I", script.string(), a.pos[0]});
      if (rc == 0) {
        report.findings.emplace_back("CLAIRMETA", Level::Info, "ClairMeta reports no error");
      } else if (rc < 0) {
        report.findings.emplace_back("CLAIRMETA", Level::Warning, "could not run " + python + " (is ClairMeta installed?)");
      } else {
        report.findings.emplace_back("CLAIRMETA", Level::Error, "ClairMeta reports errors (exit status " + std::to_string(rc) + "); see its output");
      }
    }
  }
  if (a.has("json")) write_file(a.get("json"), dcp::verify::to_json(report));
  if (a.has("html")) write_file(a.get("html"), dcp::verify::to_html(report));
  std::cout << dcp::verify::to_text(report);
  return report.ok() ? 0 : 1;
}

void print_chain(const std::vector<dcp::sec::Certificate>& chain) {
  for (const auto& c : chain) {
    const auto day = [](dcp::sec::TimePoint t) {
      const std::chrono::year_month_day d(std::chrono::floor<std::chrono::days>(t));
      std::ostringstream s;
      s << static_cast<int>(d.year()) << "-" << (static_cast<unsigned>(d.month()) < 10 ? "0" : "") << static_cast<unsigned>(d.month())
        << "-" << (static_cast<unsigned>(d.day()) < 10 ? "0" : "") << static_cast<unsigned>(d.day());
      return s.str();
    };
    std::cout << c.subject_name() << "\n  serial " << c.serial_decimal() << ", valid " << day(c.not_before()) << " to "
              << day(c.not_after()) << "\n";
  }
}

int cmd_cert(int argc, char** argv) {
  const Args a = parse_args(argc, argv, 2, {"keystore", "organization", "unit", "entity"}, {});
  if (a.pos.empty()) throw Usage("dcpmaker cert init|show|backup|restore");
  const std::string sub = a.pos[0];
  const fs::path ks = keystore_dir(a);
  if (sub == "init") {
    need(a, 1, "dcpmaker cert init");
    if (dcp::sec::keystore_exists(ks)) throw Error("a keystore already exists in " + ks.string());
    dcp::sec::ChainOptions co;
    co.organization = a.get("organization", co.organization);
    co.organizational_unit = a.get("unit", co.organizational_unit);
    co.entity = a.get("entity", co.entity);
    create_keystore(ks, co);
    print_chain(dcp::sec::load_signer(ks, passphrase(false)).chain);
    return 0;
  }
  if (sub == "show") {
    need(a, 1, "dcpmaker cert show");
    std::vector<dcp::sec::Certificate> chain;
    for (const char* n : {"leaf.pem", "intermediate.pem", "root.pem"}) {
      std::ifstream in(ks / n);
      if (!in) throw Error("no keystore in " + ks.string() + " (dcpmaker cert init)");
      std::ostringstream ss;
      ss << in.rdbuf();
      for (auto& c : dcp::sec::Certificate::from_pem(ss.str())) chain.push_back(c);
    }
    chain = dcp::sec::order_leaf_first(chain);
    std::cout << "keystore " << ks.string() << "\n";
    print_chain(chain);
    const auto f = dcp::sec::check_chain(chain, std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
    print_findings(f);
    return dcp::has_errors(f) ? 1 : 0;
  }
  if (sub == "backup" || sub == "restore") {
    need(a, 2, "dcpmaker cert backup|restore <folder>");
    const fs::path other = a.pos[1];
    const fs::path from = sub == "backup" ? ks : other;
    const fs::path to = sub == "backup" ? other : ks;
    if (!dcp::sec::keystore_exists(from)) throw Error("no keystore in " + from.string());
    // The keys must open with the passphrase before anything is copied.
    dcp::sec::load_signer(from, passphrase(false));
    if (fs::exists(to) && !fs::is_empty(to)) throw Error(to.string() + " is not empty; not overwriting");
    fs::create_directories(to);
    fs::permissions(to, fs::perms::owner_all, fs::perm_options::replace);
    for (const char* n : {"leaf.pem", "intermediate.pem", "root.pem", "leaf.key", "intermediate.key", "root.key"}) {
      fs::copy_file(from / n, to / n);
      if (fs::path(n).extension() == ".key") {
        fs::permissions(to / n, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
      }
    }
    std::cout << (sub == "backup" ? "backed up to " : "restored into ") << to.string() << "\n";
    return 0;
  }
  throw Usage("dcpmaker cert init|show|backup|restore");
}

int cmd_probe(int argc, char** argv) {
  const Args a = parse_args(argc, argv, 2, {"font"}, {});
  need(a, 1, "dcpmaker probe <file> [--font FILE]");
  std::optional<fs::path> font;
  if (a.has("font")) font = fs::path(a.get("font"));
  std::cout << probe_file(a.pos[0], font).dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << "\n";
  return 0;
}

int cmd_frame(int argc, char** argv) {
  const Args a = parse_args(argc, argv, 2, {"width", "rate", "start-number"}, {"sequence"});
  need(a, 3, "dcpmaker frame <file> <index> <out.png> [--width W] [--sequence [--rate N] [--start-number N]]");
  long long index = -1;
  try {
    std::size_t used = 0;
    index = std::stoll(a.pos[1], &used);
    if (used != a.pos[1].size()) index = -1;
  } catch (...) {
  }
  if (index < 0) throw Usage("frame: <index> is a frame number, 0 for the first frame");
  FrameOptions o;
  o.width = static_cast<int>(a.integer("width", 0));
  o.sequence = a.flag("sequence");
  o.sequence_rate = static_cast<int>(a.integer("rate", 24));
  o.start_number = a.integer("start-number", 0);
  if (o.width < 0 || o.sequence_rate <= 0 || o.start_number < 0) throw Usage("frame: --width, --rate and --start-number must be positive");
  std::cout << write_frame_png(a.pos[0], index, a.pos[2], o).dump(2, ' ', false, nlohmann::json::error_handler_t::replace)
            << "\n";
  return 0;
}

int cmd_version() {
  const auto ff = dcp::input::ffmpeg_build_info();
  std::cout << "dcpmaker " << DCP_VERSION << "\nFFmpeg " << ff.version << " (" << ff.license << ")\n";
  if (ff.gpl_or_nonfree) std::cout << "warning: this FFmpeg build is GPL or non-free; do not ship it with dcpmaker\n";
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << kUsage;
    return 2;
  }
  const std::string cmd = argv[1];
  try {
    if (cmd == "new") return cmd_new(argc, argv);
    if (cmd == "add") return cmd_add(argc, argv);
    if (cmd == "encode") return cmd_encode(argc, argv);
    if (cmd == "package") return cmd_package(argc, argv);
    if (cmd == "verify") return cmd_verify(argc, argv);
    if (cmd == "cert") return cmd_cert(argc, argv);
    if (cmd == "probe") return cmd_probe(argc, argv);
    if (cmd == "frame") return cmd_frame(argc, argv);
    if (cmd == "version" || cmd == "--version") return cmd_version();
    if (cmd == "help" || cmd == "--help" || cmd == "-h") {
      std::cout << kUsage;
      return 0;
    }
    std::cerr << "unknown command '" << cmd << "'\n" << kUsage;
    return 2;
  } catch (const Usage& e) {
    std::cerr << "dcpmaker " << cmd << ": " << e.what() << "\n";
    return 2;
  } catch (const std::exception& e) {
    std::cerr << "dcpmaker " << cmd << ": " << e.what() << "\n";
    return 1;
  }
}
