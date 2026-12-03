#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "dcp/audio/mapping.hpp"
#include "dcp/core/rational.hpp"
#include "dcp/core/uuid.hpp"

// SMPTE track files (MXF, OP-Atom, frame wrapped) written with asdcplib.
// All files use SMPTE labels (asdcplib LS_MXF_SMPTE), never Interop.
//
//   Picture     ST 429-4 (JPEG 2000). asdcplib reads the picture descriptor
//               and PictureEssenceCoding (2K/4K profile) from the codestream.
//   Sound       ST 429-3 (PCM, 24-bit, 48 kHz, 16 channels). ChannelAssignment
//               = ST 429-2 Configuration 4 and ST 377-4 MCA sub-descriptors
//               (RDD 52 10.3.1, 10.3.2), built by asdcplib's MCA parser from
//               its own label dictionary. No GroupOfSoundfieldGroups.
//   Timed Text  ST 429-5. ResourceID = the ST 428-7 document Id, AssetUUID a
//               different random UUID, ContainerDuration = reel duration
//               (RDD 52 10.4).
//
// No UL is spelled out in this project: every label comes from asdcplib's
// dictionary.

namespace dcp::pkg {

// Identification written into every MXF (Identification set).
struct ProductInfo {
  std::string company = "ISU";
  std::string product = "dcpmaker";
  std::string version = "0.1.0";
};

struct TrackFile {
  UUID asset_id;                    // MXF AssetUUID: the Id used in CPL/PKL/ASSETMAP
  std::filesystem::path path;
  Rational edit_rate;
  std::int64_t duration = 0;        // edit units (IntrinsicDuration)
};

// One ST 377-4 label sub-descriptor as written into a Sound MXF; the CPL
// repeats them (RDD 52 8.6.4, ST 2001-1 XML).
struct McaDescriptor {
  enum class Kind { SoundfieldGroup, AudioChannel };
  Kind kind = Kind::AudioChannel;
  UUID instance_id;
  std::array<std::uint8_t, 16> label_dictionary_id{};  // UL
  UUID link_id;
  std::string tag_symbol;           // "sg51", "chL", ...
  std::string tag_name;             // "5.1", "Left", ...
  std::optional<std::uint32_t> channel_id;  // AudioChannel only, 1-based
  std::string spoken_language;      // RFC 5646
  std::optional<UUID> soundfield_group_link_id;  // AudioChannel in a group
};

// "urn:smpte:ul:060e2b34.0401010d.03020101.00000000"
std::string ul_urn(const std::array<std::uint8_t, 16>& ul);

class PictureMxfWriter {
 public:
  // 2D only for now (stereoscopic is phase 2). Throws dcp::Error on I/O.
  PictureMxfWriter(const std::filesystem::path& path, Rational edit_rate, const ProductInfo& product = {});
  ~PictureMxfWriter();
  PictureMxfWriter(const PictureMxfWriter&) = delete;
  PictureMxfWriter& operator=(const PictureMxfWriter&) = delete;

  // The first frame opens the file (its codestream fills the descriptor).
  void write(std::span<const std::uint8_t> codestream);
  TrackFile finalize();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// The MCA expression for asdcplib's parser, one entry per container channel:
// 5.1 + HI + VI-N -> "51(L,R,C,LFE,Ls,Rs),HI,VIN,-,-,-,-,-,-,-,-". 7.1 puts
// Lrs/Rrs (positions 11/12) back into the same soundfield group.
std::string mca_expression(const audio::ChannelMap& map);

// MainSoundConfiguration value (ST 429-16 4.4.2.10), e.g.
// "51/L,R,C,LFE,Ls,Rs,HI,VIN,-,-,-,-,-,-,-,-".
std::string main_sound_configuration(const audio::ChannelMap& map);

class SoundMxfWriter {
 public:
  // spoken_language: RFC 5646 tag of the programme audio (MCA labels).
  SoundMxfWriter(const std::filesystem::path& path, Rational edit_rate, const audio::ChannelMap& map,
                 const std::string& spoken_language, const ProductInfo& product = {});
  ~SoundMxfWriter();
  SoundMxfWriter(const SoundMxfWriter&) = delete;
  SoundMxfWriter& operator=(const SoundMxfWriter&) = delete;

  // One edit unit of packed 16-channel 24-bit little-endian PCM
  // (audio::render_sound_track's sink output).
  void write(std::span<const std::uint8_t> packed_edit_unit);
  TrackFile finalize();
  const std::vector<McaDescriptor>& mca() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

struct TimedTextResource {
  UUID id;                          // the LoadFont / Image urn:uuid
  std::vector<std::uint8_t> data;
  bool is_font = true;              // OpenType font; false = PNG
};

// Writes one reel's ST 428-7 document and its fonts/PNGs.
TrackFile write_timed_text_mxf(const std::filesystem::path& path, const std::string& xml, const UUID& document_id,
                               const std::vector<TimedTextResource>& resources, Rational edit_rate,
                               std::int64_t reel_duration, const ProductInfo& product = {});

// --- reading back (tests, verifier) -------------------------------------------

struct MxfInfo {
  enum class Kind { Picture, Sound, TimedText, Other };
  Kind kind = Kind::Other;
  bool smpte_labels = false;
  bool encrypted = false;           // ST 429-6 encrypted essence
  bool hmac = false;                // ST 429-6 per-frame HMAC (RDD 52 10.1)
  UUID asset_id;
  Rational edit_rate;
  std::int64_t duration = 0;        // ContainerDuration
  // Picture
  int width = 0, height = 0;
  // Sound
  int channels = 0, bits = 0;
  Rational sample_rate;
  bool channel_config_4 = false;    // ChannelAssignment == ST 429-2 Config 4
  bool channel_config_mca = false;  // ChannelAssignment == ST 377-4 MCA label
  std::vector<McaDescriptor> mca;
  bool has_group_of_soundfield_groups = false;
  // Timed Text
  UUID resource_id;
  std::string namespace_name;
  std::vector<UUID> resources;
};

// Throws dcp::Error if the file cannot be opened as an MXF track file.
MxfInfo read_mxf(const std::filesystem::path& path);

// The ST 428-7 document stored in a Timed Text MXF.
std::string read_timed_text_xml(const std::filesystem::path& path);

// Fonts and PNGs of a Timed Text MXF, in descriptor order.
std::vector<TimedTextResource> read_timed_text_resources(const std::filesystem::path& path);

// Calls `fn(frame, codestream)` for frames 0, step, 2*step, ... of a picture
// track file (unencrypted). Stops early when fn returns false.
using FrameVisitor = std::function<bool(std::int64_t, std::span<const std::uint8_t>)>;
void read_picture_frames(const std::filesystem::path& path, std::int64_t step, const FrameVisitor& fn);

// Calls `fn(edit_unit, pcm)` for every edit unit of a sound track file
// (interleaved little-endian samples, channel count and bit depth as in
// MxfInfo). Stops early when fn returns false.
void read_sound_edit_units(const std::filesystem::path& path, const FrameVisitor& fn);

}  // namespace dcp::pkg
