#include "dcp/package/documents.hpp"

#include <algorithm>
#include <charconv>
#include <set>

#include "dcp/core/error.hpp"
#include "dcp/subtitle/validate.hpp"
#include "dcp/xml/writer.hpp"

namespace dcp::pkg {

namespace {

std::string num(std::int64_t v) { return std::to_string(v); }

std::string decimal(double v) {
  char buf[32];
  const auto r = std::to_chars(buf, buf + sizeof buf, v, std::chars_format::fixed, 3);
  std::string s(buf, r.ptr);
  while (s.back() == '0') s.pop_back();
  if (s.back() == '.') s.pop_back();
  return s;
}

bool is_429_16_kind(ContentKind k) {
  return k == ContentKind::Clip || k == ContentKind::Promo || k == ContentKind::Stereocard;
}

void generic_asset(xml::Writer& w, const TrackRef& t, bool with_duration = true) {
  w.leaf("Id", t.id.urn());
  w.leaf("EditRate", t.edit_rate.to_xml());
  w.leaf("IntrinsicDuration", num(t.intrinsic_duration));
  if (with_duration) {
    w.leaf("EntryPoint", num(t.entry_point));
    w.leaf("Duration", num(t.duration));
  }
}

void track_file(xml::Writer& w, const TrackRef& t) {
  generic_asset(w, t);
  w.leaf("Hash", t.hash);
}

void mca_element(xml::Writer& w, const McaDescriptor& m) {
  // Element order and names follow ST 2001-1 as used in RDD 52 8.6.4.
  const bool group = m.kind == McaDescriptor::Kind::SoundfieldGroup;
  w.open(group ? "r0:SoundfieldGroupLabelSubDescriptor" : "r0:AudioChannelLabelSubDescriptor");
  w.leaf("r1:InstanceID", m.instance_id.urn());
  w.leaf("r1:MCALabelDictionaryID", ul_urn(m.label_dictionary_id));
  w.leaf("r1:MCALinkID", m.link_id.urn());
  w.leaf("r1:MCATagSymbol", m.tag_symbol);
  if (!m.tag_name.empty()) w.leaf("r1:MCATagName", m.tag_name);
  if (m.channel_id) w.leaf("r1:MCAChannelID", std::to_string(*m.channel_id));
  if (!m.spoken_language.empty()) w.leaf("r1:RFC5646SpokenLanguage", m.spoken_language);
  if (m.soundfield_group_link_id) w.leaf("r1:SoundfieldGroupLinkID", m.soundfield_group_link_id->urn());
  w.close();
}

void metadata_asset(xml::Writer& w, const CompositionMetadata& md, const TrackRef& first_picture) {
  w.open("meta:CompositionMetadataAsset", {{"xmlns:meta", kCplMetaNamespace}});
  // ST 429-16 4.4.1: EditRate and IntrinsicDuration from the reel's picture; no EntryPoint/Duration.
  TrackRef g;
  g.id = md.id;
  g.edit_rate = first_picture.edit_rate;
  g.intrinsic_duration = first_picture.duration;
  generic_asset(w, g, false);
  w.leaf("meta:FullContentTitleText", md.full_content_title);
  if (md.release_territory) w.leaf("meta:ReleaseTerritory", *md.release_territory);
  w.leaf("meta:VersionNumber", std::to_string(md.version_number), {{"status", md.version_status}});
  if (md.chain) w.leaf("meta:Chain", *md.chain);
  if (md.distributor) w.leaf("meta:Distributor", *md.distributor);
  if (md.facility) w.leaf("meta:Facility", *md.facility);
  if (md.luminance_fl) w.leaf("meta:Luminance", decimal(*md.luminance_fl), {{"units", "foot-lambert"}});
  w.leaf("meta:MainSoundConfiguration", md.main_sound_configuration);
  w.leaf("meta:MainSoundSampleRate", "48000 1");
  w.open("meta:MainPictureStoredArea");
  w.leaf("meta:Width", std::to_string(md.stored_width));
  w.leaf("meta:Height", std::to_string(md.stored_height));
  w.close();
  w.open("meta:MainPictureActiveArea");
  w.leaf("meta:Width", std::to_string(md.active_width));
  w.leaf("meta:Height", std::to_string(md.active_height));
  w.close();
  if (!md.subtitle_languages.empty()) {
    std::string list;
    for (const auto& l : md.subtitle_languages) list += (list.empty() ? "" : " ") + l;
    w.leaf("meta:MainSubtitleLanguageList", list);
  }
  // RDD 52 8.6.3, verbatim.
  w.open("meta:ExtensionMetadataList");
  w.open("meta:ExtensionMetadata", {{"scope", "http://isdcf.com/ns/cplmd/app"}});
  w.leaf("meta:Name", "Application");
  w.open("meta:PropertyList");
  w.open("meta:Property");
  w.leaf("meta:Name", "DCP Constraints Profile");
  w.leaf("meta:Value", "SMPTE-RDD-52:2020-Bv2.1");
  w.close();
  w.close();
  w.close();
  w.close();
  // RDD 52 8.6.4
  w.open("mca:MCASubDescriptors",
         {{"xmlns:mca", kMcaNamespace}, {"xmlns:r0", kRegGroupsNamespace}, {"xmlns:r1", kRegElementsNamespace}});
  for (const auto& m : md.mca)
    if (m.kind == McaDescriptor::Kind::SoundfieldGroup) mca_element(w, m);
  for (const auto& m : md.mca)
    if (m.kind == McaDescriptor::Kind::AudioChannel) mca_element(w, m);
  w.close();
  w.close();
}

}  // namespace

std::string content_kind_value(ContentKind k) {
  switch (k) {
    case ContentKind::Feature: return "feature";
    case ContentKind::Trailer: return "trailer";
    case ContentKind::Test: return "test";
    case ContentKind::Teaser: return "teaser";
    case ContentKind::Rating: return "rating";
    case ContentKind::Advertisement: return "advertisement";
    case ContentKind::Short: return "short";
    case ContentKind::Transitional: return "transitional";
    case ContentKind::PSA: return "psa";
    case ContentKind::Policy: return "policy";
    case ContentKind::Clip: return "clip";
    case ContentKind::Promo: return "promo";
    case ContentKind::Stereocard: return "stereocard";
  }
  return "feature";
}

std::vector<Finding> check_cpl(const Cpl& c) {
  std::vector<Finding> f;
  auto err = [&](const char* rule, std::string msg) { f.push_back({rule, Level::Error, std::move(msg)}); };
  auto warn = [&](const char* rule, std::string msg) { f.push_back({rule, Level::Warning, std::move(msg)}); };

  if (c.reels.empty()) {
    err("CPL-REELS", "a composition needs at least one reel");
    return f;
  }
  if (c.content_title.empty()) err("CPL-METADATA", "ContentTitleText is empty");
  if (!c.annotation_text.empty() && c.annotation_text != c.content_title) {
    warn("CPL-ANNOTATION", "AnnotationText differs from ContentTitleText (RDD 52 8.1)");
  }
  if (c.issue_date.empty()) err("CPL-METADATA", "IssueDate is empty");

  const Rational rate = c.reels.front().picture.edit_rate;
  bool any_sub = false, all_sub = true;
  std::set<std::string> labels;
  for (std::size_t i = 0; i < c.reels.size(); ++i) {
    const Reel& r = c.reels[i];
    const std::string where = "reel " + std::to_string(i + 1);
    std::vector<const TrackRef*> tracks{&r.picture, &r.sound};
    if (r.subtitle) tracks.push_back(&*r.subtitle);
    for (const TrackRef* t : tracks) {
      if (t->edit_rate != rate) err("CPL-EDIT-RATE", where + ": track edit rates differ");
      if (t->duration != r.picture.duration) {
        err("CPL-REEL-DURATION", where + ": track Durations differ (RDD 52 8.2)");
      }
      if (t->hash.empty()) err("CPL-HASH", where + ": track file without Hash (RDD 52 8.4)");
      if (t->entry_point < 0 || t->entry_point + t->duration > t->intrinsic_duration || t->duration <= 0) {
        err("CPL-REEL-DURATION", where + ": EntryPoint/Duration outside the track file");
      }
    }
    if (r.aspect_width <= 0 || r.aspect_height <= 0) err("CPL-METADATA", where + ": ScreenAspectRatio must be positive");
    if (r.picture.duration < rate.num / std::max<std::int64_t>(rate.den, 1)) {
      warn("CPL-REEL-SHORT", where + " is shorter than one second");
    }
    if (r.subtitle) {
      any_sub = true;
      if (r.subtitle->entry_point != 0) err("CPL-SUBTITLE-ENTRY-POINT", where + ": MainSubtitle EntryPoint must be 0 (RDD 52 8.3.2)");
      if (!r.subtitle_language || !sub::is_wellformed_language_tag(*r.subtitle_language)) {
        err("CPL-LANGUAGE", where + ": MainSubtitle needs an RFC 5646 Language");
      }
    } else {
      all_sub = false;
    }
    if (r.sound_language && !sub::is_wellformed_language_tag(*r.sound_language)) {
      err("CPL-LANGUAGE", where + ": MainSound Language is not an RFC 5646 tag");
    }
    for (const auto& m : r.markers) {
      labels.insert(m.label);
      if ((m.scope.empty() || m.scope == kStandardMarkerScope) && !is_standard_marker_label(m.label)) {
        err("CPL-MARKERS", where + ": marker label '" + m.label + "' is not in ST 429-7 Table 4");
      }
      if (m.offset < 0 || m.offset >= r.picture.duration) err("CPL-MARKERS", where + ": marker " + m.label + " outside the reel");
    }
  }
  if (any_sub && !all_sub) err("CPL-SUBTITLE-REELS", "MainSubtitle is on some reels only; every reel needs one (RDD 52 8.3.1)");
  if (c.kind == ContentKind::Feature && (!labels.count("FFEC") || !labels.count("FFMC"))) {
    err("CPL-MARKERS", "a feature needs FFEC and FFMC markers (RDD 52 8.5)");
  }
  if (!labels.count("FFOC") || !labels.count("LFOC")) warn("CPL-MARKERS", "FFOC/LFOC markers should be present (RDD 52 8.5)");

  const auto& md = c.metadata;
  if (md.full_content_title.empty()) err("CPL-METADATA", "FullContentTitleText is empty");
  if (md.main_sound_configuration.empty()) err("CPL-METADATA", "MainSoundConfiguration is empty");
  if (md.version_status != "final" && md.version_status != "temp" && md.version_status != "pre") {
    err("CPL-METADATA", "VersionNumber status must be final, temp or pre");
  }
  if (md.version_number < 0) err("CPL-METADATA", "VersionNumber must be >= 0");
  if (md.stored_width <= 0 || md.stored_height <= 0 || md.active_width <= 0 || md.active_height <= 0 ||
      md.active_width > md.stored_width || md.active_height > md.stored_height || md.active_width % 2 ||
      md.active_height % 2) {
    err("CPL-METADATA", "MainPictureActiveArea must be even and within MainPictureStoredArea (ST 429-16 4.4.2.13)");
  }
  if (md.mca.empty()) err("CPL-METADATA", "MCASubDescriptors are required (RDD 52 8.6.4)");
  for (const auto& l : md.subtitle_languages) {
    if (!sub::is_wellformed_language_tag(l)) err("CPL-LANGUAGE", "'" + l + "' in MainSubtitleLanguageList is not RFC 5646");
  }
  if (any_sub) {
    if (md.subtitle_languages.empty()) {
      err("CPL-METADATA", "MainSubtitleLanguageList is missing");
    } else if (c.reels.front().subtitle_language && md.subtitle_languages.front() != *c.reels.front().subtitle_language) {
      err("CPL-LANGUAGE", "MainSubtitle Language must equal the first MainSubtitleLanguageList item (ST 429-16 4.4.2.14)");
    }
  }
  if (md.release_territory) {
    const auto& t = *md.release_territory;
    const bool alpha2 = t.size() == 2 && std::all_of(t.begin(), t.end(), [](char x) { return x >= 'A' && x <= 'Z'; });
    const bool digit3 = t.size() == 3 && std::all_of(t.begin(), t.end(), [](char x) { return x >= '0' && x <= '9'; });
    if (!alpha2 && !digit3) err("CPL-METADATA", "ReleaseTerritory must be a region subtag such as US, TW or 001");
  }
  return f;
}

std::string write_cpl(const Cpl& c) {
  const auto findings = check_cpl(c);
  if (has_errors(findings)) {
    std::string msg = "CPL is not valid:";
    for (const auto& x : findings)
      if (x.level == Level::Error) msg += "\n  " + x.rule + ": " + x.message;
    throw Error(msg);
  }
  xml::Writer w;
  w.open("CompositionPlaylist", {{"xmlns", kCplNamespace}});
  w.leaf("Id", c.id.urn());
  w.leaf("AnnotationText", c.annotation_text.empty() ? c.content_title : c.annotation_text);
  w.leaf("IssueDate", c.issue_date);
  if (!c.issuer.empty()) w.leaf("Issuer", c.issuer);
  if (!c.creator.empty()) w.leaf("Creator", c.creator);
  w.leaf("ContentTitleText", c.content_title);
  if (is_429_16_kind(c.kind)) {
    w.leaf("ContentKind", content_kind_value(c.kind),
           {{"scope", "http://www.smpte-ra.org/schemas/429-16/2014/CPL-Metadata#scope/content-kind"}});
  } else {
    w.leaf("ContentKind", content_kind_value(c.kind));
  }
  w.open("ContentVersion");
  w.leaf("Id", c.content_version_id.empty() ? UUID::generate().urn() : c.content_version_id);
  w.leaf("LabelText", c.content_version_label.empty() ? c.content_title : c.content_version_label);
  w.close();
  if (c.ratings.empty()) {
    w.empty("RatingList");
  } else {
    w.open("RatingList");
    for (const auto& r : c.ratings) {
      w.open("Rating");
      w.leaf("Agency", r.agency);
      w.leaf("Label", r.label);
      w.close();
    }
    w.close();
  }
  w.open("ReelList");
  for (std::size_t i = 0; i < c.reels.size(); ++i) {
    const Reel& r = c.reels[i];
    w.open("Reel");
    w.leaf("Id", r.id.urn());
    w.open("AssetList");
    if (!r.markers.empty()) {
      w.open("MainMarkers");
      // ST 429-7 example: Id, EditRate, IntrinsicDuration (= reel duration),
      // no EntryPoint/Duration (libdcp's Bv2.1 verifier rejects them here).
      TrackRef m;
      m.id = r.markers_id;
      m.edit_rate = r.picture.edit_rate;
      m.intrinsic_duration = r.picture.duration;
      generic_asset(w, m, false);
      w.open("MarkerList");
      for (const auto& mk : r.markers) {
        w.open("Marker");
        w.leaf("Label", mk.label);
        w.leaf("Offset", num(mk.offset));
        w.close();
      }
      w.close();
      w.close();
    }
    w.open("MainPicture");
    track_file(w, r.picture);
    w.leaf("FrameRate", r.frame_rate.to_xml());
    w.leaf("ScreenAspectRatio", std::to_string(r.aspect_width) + " " + std::to_string(r.aspect_height));
    w.close();
    w.open("MainSound");
    track_file(w, r.sound);
    if (r.sound_language) w.leaf("Language", *r.sound_language);
    w.close();
    if (r.subtitle) {
      w.open("MainSubtitle");
      track_file(w, *r.subtitle);
      w.leaf("Language", *r.subtitle_language);
      w.close();
    }
    if (i == 0) metadata_asset(w, c.metadata, r.picture);  // ST 429-16 4.4.1: first reel only
    w.close();
    w.close();
  }
  w.close();
  w.close();
  return w.str();
}

std::vector<std::vector<Marker>> place_markers(const std::vector<std::int64_t>& durations,
                                               const std::vector<CompositionMarker>& markers) {
  std::vector<std::vector<Marker>> out(durations.size());
  for (const auto& m : markers) {
    std::int64_t start = 0;
    bool placed = false;
    for (std::size_t r = 0; r < durations.size() && !placed; ++r) {
      if (m.frame >= start && m.frame < start + durations[r]) {
        out[r].push_back({m.label, m.frame - start});
        placed = true;
      }
      start += durations[r];
    }
    if (!placed) throw Error("marker " + m.label + " at frame " + num(m.frame) + " is outside the composition");
  }
  return out;
}

void add_ffoc_lfoc(std::vector<Reel>& reels) {
  if (reels.empty()) return;
  auto drop = [](std::vector<Marker>& v, const char* label) {
    v.erase(std::remove_if(v.begin(), v.end(), [&](const Marker& m) { return m.label == label; }), v.end());
  };
  drop(reels.front().markers, "FFOC");
  drop(reels.back().markers, "LFOC");
  reels.front().markers.insert(reels.front().markers.begin(), Marker{"FFOC", 1});
  reels.back().markers.push_back(Marker{"LFOC", reels.back().picture.duration - 1});
  for (auto& r : reels) {
    std::stable_sort(r.markers.begin(), r.markers.end(), [](const Marker& a, const Marker& b) { return a.offset < b.offset; });
  }
}

std::string write_pkl(const Pkl& p) {
  if (p.assets.empty()) throw Error("PKL: no assets");
  if (p.annotation_text.empty()) throw Error("PKL: AnnotationText is required (RDD 52 9.1)");
  if (p.issuer.empty() || p.creator.empty()) throw Error("PKL: Issuer and Creator are required (ST 429-8)");
  xml::Writer w;
  w.open("PackingList", {{"xmlns", kPklNamespace}});
  w.leaf("Id", p.id.urn());
  w.leaf("AnnotationText", p.annotation_text);
  w.leaf("IssueDate", p.issue_date);
  w.leaf("Issuer", p.issuer);
  w.leaf("Creator", p.creator);
  w.open("AssetList");
  for (const auto& a : p.assets) {
    if (a.hash.empty() || a.size == 0 || a.type.empty()) throw Error("PKL: asset without Hash/Size/Type");
    w.open("Asset");
    w.leaf("Id", a.id.urn());
    if (!a.annotation_text.empty()) w.leaf("AnnotationText", a.annotation_text);
    w.leaf("Hash", a.hash);
    w.leaf("Size", std::to_string(a.size));
    w.leaf("Type", a.type);
    if (!a.original_file_name.empty()) w.leaf("OriginalFileName", a.original_file_name);
    w.close();
  }
  w.close();
  w.close();
  return w.str();
}

bool is_standard_marker_label(const std::string& label) {
  static const std::set<std::string> kLabels{"FFOC", "LFOC", "FFTC", "LFTC", "FFOI", "LFOI",
                                             "FFEC", "LFEC", "FFOB", "LFOB", "FFMC", "LFMC"};
  return kLabels.count(label) != 0;
}

bool is_valid_asset_path(const std::string& path) {
  if (path.empty() || path.size() > 100 || path.front() == '/') return false;
  int segments = 0;
  std::size_t start = 0;
  while (start <= path.size()) {
    const auto end = path.find('/', start);
    const std::string seg = path.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if (seg.empty() || seg == "." || seg == ".." || seg.size() > 100) return false;
    for (char c : seg) {
      const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
                      c == '_' || c == '.';
      if (!ok) return false;
    }
    ++segments;
    if (end == std::string::npos) break;
    start = end + 1;
  }
  return segments <= 10;
}

std::string write_assetmap(const AssetMap& am) {
  if (am.assets.empty()) throw Error("ASSETMAP: no assets");
  std::set<std::string> seen;
  for (const auto& a : am.assets) {
    if (!is_valid_asset_path(a.path)) throw Error("ASSETMAP: path '" + a.path + "' breaks ST 429-9 Annex A.2");
    std::string lower;
    for (char ch : a.path) lower += static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch - 'A' + 'a' : ch);
    if (!seen.insert(lower).second) throw Error("ASSETMAP: duplicate path '" + a.path + "'");
  }
  xml::Writer w;
  w.open("AssetMap", {{"xmlns", kAmNamespace}});
  w.leaf("Id", am.id.urn());
  if (!am.annotation_text.empty()) w.leaf("AnnotationText", am.annotation_text);
  w.leaf("Creator", am.creator);
  w.leaf("VolumeCount", "1");
  w.leaf("IssueDate", am.issue_date);
  w.leaf("Issuer", am.issuer);
  w.open("AssetList");
  for (const auto& a : am.assets) {
    w.open("Asset");
    w.leaf("Id", a.id.urn());
    if (a.packing_list) w.leaf("PackingList", "true");
    w.open("ChunkList");
    w.open("Chunk");
    w.leaf("Path", a.path);
    w.leaf("VolumeIndex", "1");
    w.leaf("Offset", "0");
    w.leaf("Length", std::to_string(a.length));
    w.close();
    w.close();
    w.close();
  }
  w.close();
  w.close();
  return w.str();
}

std::string write_volindex() {
  xml::Writer w;
  w.open("VolumeIndex", {{"xmlns", kAmNamespace}});
  w.leaf("Index", "1");
  w.close();
  return w.str();
}

}  // namespace dcp::pkg
