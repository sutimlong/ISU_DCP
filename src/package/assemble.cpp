#include "dcp/package/assemble.hpp"

#include <fstream>
#include <set>

#include "dcp/core/error.hpp"
#include "dcp/core/hash.hpp"
#include "dcp/security/signature.hpp"
#include "dcp/subtitle/dcst.hpp"

namespace dcp::pkg {

namespace fs = std::filesystem;

namespace {

struct FileEntry {
  UUID id;
  std::string path;  // relative to the DCP folder, '/' separators
  std::string hash;
  std::uint64_t size = 0;
  std::string type;
};

std::string relative_asset_path(const fs::path& dir, const fs::path& file) {
  if (!fs::is_regular_file(file)) throw Error("track file not found: " + file.string());
  const fs::path rel = fs::relative(fs::weakly_canonical(file), fs::weakly_canonical(dir));
  const std::string s = rel.generic_string();
  if (rel.empty() || s.rfind("..", 0) == 0) throw Error("track file " + file.string() + " is not inside " + dir.string());
  if (!is_valid_asset_path(s)) throw Error("track file path '" + s + "' breaks ST 429-9 Annex A.2");
  return s;
}

const char* kind_name(MxfInfo::Kind k) {
  switch (k) {
    case MxfInfo::Kind::Picture: return "picture";
    case MxfInfo::Kind::Sound: return "sound";
    case MxfInfo::Kind::TimedText: return "timed text";
    case MxfInfo::Kind::Other: break;
  }
  return "unknown";
}

// Reads the MXF back and checks it is what the caller says it is.
MxfInfo verify_track(const fs::path& dir, const TrackFile& t, MxfInfo::Kind expected, FileEntry& entry) {
  entry.path = relative_asset_path(dir, t.path);
  MxfInfo info = read_mxf(t.path);
  const std::string name = t.path.filename().string();
  if (info.kind != expected) {
    throw Error(name + ": expected a " + std::string(kind_name(expected)) + " track file, found " + kind_name(info.kind));
  }
  if (!info.smpte_labels) throw Error(name + ": not a SMPTE (ST 429) track file");
  if (info.asset_id != t.asset_id) throw Error(name + ": AssetUUID differs from the TrackFile");
  if (info.edit_rate != t.edit_rate) throw Error(name + ": edit rate differs from the TrackFile");
  if (info.duration != t.duration) throw Error(name + ": duration differs from the TrackFile");
  entry.id = t.asset_id;
  entry.hash = sha1_base64_file(t.path);
  entry.size = fs::file_size(t.path);
  entry.type = "application/mxf";
  return info;
}

TrackRef track_ref(const FileEntry& e, const TrackFile& t) {
  TrackRef r;
  r.id = t.asset_id;
  r.edit_rate = t.edit_rate;
  r.intrinsic_duration = t.duration;
  r.entry_point = 0;
  r.duration = t.duration;
  r.hash = e.hash;
  return r;
}

void write_file(const fs::path& p, const std::string& data) {
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  if (!out) throw Error("cannot write " + p.string());
  out.write(data.data(), static_cast<std::streamsize>(data.size()));
  if (!out) throw Error("write failed: " + p.string());
}

}  // namespace

DcpResult write_dcp(const fs::path& dir, const PackageInfo& info, const std::vector<ReelTracks>& reels,
                    const sec::SigningIdentity* signer) {
  if (reels.empty()) throw Error("write_dcp: no reels");
  if (!fs::is_directory(dir)) throw Error("write_dcp: " + dir.string() + " is not a folder");

  const std::string issue_date = info.issue_date.empty() ? sub::issue_date_now() : info.issue_date;
  std::vector<Finding> signer_findings;
  if (signer) {
    signer_findings = sec::check_chain(signer->chain, sec::parse_xs_datetime(issue_date), "CS");
    for (const auto& f : signer_findings) {
      if (f.level == Level::Error) throw Error("signing certificate chain: " + f.rule + ": " + f.message);
    }
  }
  std::vector<FileEntry> files;
  std::set<UUID> ids;
  auto add = [&](const FileEntry& e) {
    if (!ids.insert(e.id).second) throw Error("asset " + e.id.urn() + " is used twice");
    files.push_back(e);
  };

  Cpl cpl;
  cpl.id = UUID::generate();
  cpl.annotation_text = info.content_title;
  cpl.issue_date = issue_date;
  cpl.issuer = info.issuer;
  cpl.creator = info.creator;
  cpl.content_title = info.content_title;
  cpl.kind = info.kind;
  cpl.ratings = info.ratings;

  std::vector<McaDescriptor> mca;
  std::vector<std::string> subtitle_languages;
  for (std::size_t i = 0; i < reels.size(); ++i) {
    const ReelTracks& rt = reels[i];
    Reel reel;
    reel.id = UUID::generate();
    reel.markers_id = UUID::generate();

    FileEntry pe, se;
    const MxfInfo pic = verify_track(dir, rt.picture, MxfInfo::Kind::Picture, pe);
    const MxfInfo snd = verify_track(dir, rt.sound, MxfInfo::Kind::Sound, se);
    if (pic.width != info.stored_width || pic.height != info.stored_height) {
      throw Error("reel " + std::to_string(i + 1) + ": picture is " + std::to_string(pic.width) + "x" +
                  std::to_string(pic.height) + ", MainPictureStoredArea says " + std::to_string(info.stored_width) +
                  "x" + std::to_string(info.stored_height));
    }
    if (!snd.channel_config_4 || snd.channels != audio::kContainerChannels || snd.mca.empty()) {
      throw Error("reel " + std::to_string(i + 1) + ": sound is not a 16-channel Configuration 4 file with MCA labels");
    }
    if (i == 0) mca = snd.mca;  // RDD 52 8.6.4: the CPL repeats the Main Sound's sub-descriptors
    add(pe);
    add(se);
    reel.picture = track_ref(pe, rt.picture);
    reel.frame_rate = rt.picture.edit_rate;
    reel.aspect_width = info.stored_width;
    reel.aspect_height = info.stored_height;
    reel.sound = track_ref(se, rt.sound);
    reel.sound_language = info.sound_language;

    if (rt.subtitle) {
      FileEntry te;
      const MxfInfo tt = verify_track(dir, *rt.subtitle, MxfInfo::Kind::TimedText, te);
      if (tt.resource_id == tt.asset_id) {
        throw Error("reel " + std::to_string(i + 1) + ": Timed Text ResourceID equals the MXF AssetUUID (RDD 52 10.4)");
      }
      add(te);
      reel.subtitle = track_ref(te, *rt.subtitle);
      reel.subtitle_language = rt.subtitle_language;
      if (rt.subtitle_language) {
        bool seen = false;
        for (const auto& l : subtitle_languages) seen = seen || l == *rt.subtitle_language;
        if (!seen) subtitle_languages.push_back(*rt.subtitle_language);
      }
    }
    cpl.reels.push_back(std::move(reel));
  }

  std::vector<std::int64_t> durations;
  for (const auto& r : cpl.reels) durations.push_back(r.picture.duration);
  const auto placed = place_markers(durations, info.markers);
  for (std::size_t i = 0; i < cpl.reels.size(); ++i) cpl.reels[i].markers = placed[i];
  add_ffoc_lfoc(cpl.reels);

  CompositionMetadata& md = cpl.metadata;
  md.id = UUID::generate();
  md.full_content_title = info.full_title.empty() ? info.content_title : info.full_title;
  md.release_territory = info.release_territory;
  md.version_number = info.version_number;
  md.version_status = info.version_status;
  md.chain = info.chain;
  md.distributor = info.distributor;
  md.facility = info.facility;
  md.luminance_fl = info.luminance_fl;
  md.main_sound_configuration = main_sound_configuration(info.channel_map);
  md.stored_width = info.stored_width;
  md.stored_height = info.stored_height;
  md.active_width = info.active_width;
  md.active_height = info.active_height;
  md.subtitle_languages = subtitle_languages;
  md.mca = mca;

  DcpResult result;
  result.findings = check_cpl(cpl);
  for (auto& f : signer_findings) result.findings.push_back(std::move(f));
  std::string cpl_xml = write_cpl(cpl);  // throws on errors
  if (signer) cpl_xml = sec::sign_document(cpl_xml, *signer);

  const std::string cpl_name = "CPL_" + cpl.id.str() + ".xml";
  FileEntry ce{cpl.id, cpl_name, sha1_base64(cpl_xml), cpl_xml.size(), "text/xml"};
  add(ce);

  Pkl pkl;
  pkl.id = UUID::generate();
  pkl.annotation_text = info.content_title;  // RDD 52 9.1
  pkl.issue_date = issue_date;
  pkl.issuer = info.issuer;
  pkl.creator = info.creator;
  // CPL first, then track files in reel order.
  pkl.assets.push_back({ce.id, info.content_title, ce.hash, ce.size, ce.type, ce.path});
  for (const auto& f : files) {
    if (f.id == ce.id) continue;
    pkl.assets.push_back({f.id, "", f.hash, f.size, f.type, fs::path(f.path).filename().string()});
  }
  std::string pkl_xml = write_pkl(pkl);
  if (signer) pkl_xml = sec::sign_document(pkl_xml, *signer);
  const std::string pkl_name = "PKL_" + pkl.id.str() + ".xml";

  AssetMap am;
  am.id = UUID::generate();
  am.annotation_text = info.content_title;
  am.creator = info.creator;
  am.issue_date = issue_date;
  am.issuer = info.issuer;
  am.assets.push_back({pkl.id, pkl_name, pkl_xml.size(), true});
  am.assets.push_back({ce.id, ce.path, ce.size, false});
  for (const auto& f : files) {
    if (f.id != ce.id) am.assets.push_back({f.id, f.path, f.size, false});
  }
  const std::string am_xml = write_assetmap(am);
  const std::string vol_xml = write_volindex();

  // Everything is built and checked: only now touch the folder.
  result.cpl_path = dir / cpl_name;
  result.pkl_path = dir / pkl_name;
  result.assetmap_path = dir / "ASSETMAP.xml";
  result.volindex_path = dir / "VOLINDEX.xml";
  write_file(result.cpl_path, cpl_xml);
  write_file(result.pkl_path, pkl_xml);
  write_file(result.assetmap_path, am_xml);
  write_file(result.volindex_path, vol_xml);
  result.cpl_id = cpl.id;
  result.pkl_id = pkl.id;
  result.assetmap_id = am.id;
  return result;
}

}  // namespace dcp::pkg
