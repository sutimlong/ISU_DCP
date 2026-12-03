#include "dcp/package/mxf.hpp"

#include <AS_DCP.h>
#include <KM_fileio.h>
#include <MXF.h>
#include <Metadata.h>

#include <cstdio>
#include <cstring>
#include <list>

#include "dcp/audio/layout.hpp"
#include "dcp/core/error.hpp"

namespace dcp::pkg {

namespace {

// Fixed product identity (a v4 UUID chosen once for this tool).
constexpr std::uint8_t kProductUUID[16] = {0x2f, 0xa6, 0x4e, 0xbe, 0x4c, 0xd2, 0x40, 0x26,
                                           0x8d, 0xc7, 0x13, 0x04, 0x7c, 0xd4, 0x20, 0x23};

void check(ASDCP::Result_t r, const std::string& what) {
  if (ASDCP_FAILURE(r)) throw Error(what + ": " + r.Label() + " (" + r.Message() + ")");
}

ASDCP::WriterInfo writer_info(const ProductInfo& p, const UUID& asset) {
  ASDCP::WriterInfo info;
  std::memcpy(info.ProductUUID, kProductUUID, 16);
  std::memcpy(info.AssetUUID, asset.bytes().data(), 16);
  info.CompanyName = p.company;
  info.ProductName = p.product;
  info.ProductVersion = p.version;
  info.LabelSetType = ASDCP::LS_MXF_SMPTE;
  return info;
}

ASDCP::Rational to_asdcp(Rational r) {
  return ASDCP::Rational(static_cast<i32_t>(r.num), static_cast<i32_t>(r.den));
}
Rational from_asdcp(const ASDCP::Rational& r) { return Rational(r.Numerator, r.Denominator == 0 ? 1 : r.Denominator); }

UUID uuid_of(const byte_t* b) {
  std::array<std::uint8_t, 16> a{};
  std::memcpy(a.data(), b, 16);
  return UUID(a);
}

std::array<std::uint8_t, 16> ul_of(const ASDCP::UL& ul) {
  std::array<std::uint8_t, 16> a{};
  std::memcpy(a.data(), ul.Value(), 16);
  return a;
}

std::string str(const std::string& s) { return s; }

McaDescriptor describe(ASDCP::MXF::MCALabelSubDescriptor& d, McaDescriptor::Kind kind) {
  McaDescriptor m;
  m.kind = kind;
  m.instance_id = uuid_of(d.InstanceUID.Value());
  m.label_dictionary_id = ul_of(d.MCALabelDictionaryID);
  m.link_id = uuid_of(d.MCALinkID.Value());
  m.tag_symbol = str(d.MCATagSymbol);
  if (!d.MCATagName.empty()) m.tag_name = str(d.MCATagName.get());
  if (!d.MCAChannelID.empty()) m.channel_id = d.MCAChannelID.get();
  if (!d.RFC5646SpokenLanguage.empty()) m.spoken_language = str(d.RFC5646SpokenLanguage.get());
  return m;
}

std::vector<McaDescriptor> collect_mca(ASDCP::MXF::OP1aHeader& header, const ASDCP::Dictionary& dict, bool* gosg) {
  std::vector<McaDescriptor> out;
  std::list<ASDCP::MXF::InterchangeObject*> objs;
  if (ASDCP_SUCCESS(header.GetMDObjectsByType(dict.ul(ASDCP::MDD_SoundfieldGroupLabelSubDescriptor), objs))) {
    for (auto* o : objs) {
      out.push_back(describe(*static_cast<ASDCP::MXF::MCALabelSubDescriptor*>(o), McaDescriptor::Kind::SoundfieldGroup));
    }
  }
  objs.clear();
  if (ASDCP_SUCCESS(header.GetMDObjectsByType(dict.ul(ASDCP::MDD_AudioChannelLabelSubDescriptor), objs))) {
    for (auto* o : objs) {
      auto* ch = static_cast<ASDCP::MXF::AudioChannelLabelSubDescriptor*>(o);
      auto m = describe(*ch, McaDescriptor::Kind::AudioChannel);
      if (!ch->SoundfieldGroupLinkID.empty()) m.soundfield_group_link_id = uuid_of(ch->SoundfieldGroupLinkID.get().Value());
      out.push_back(std::move(m));
    }
  }
  if (gosg) {
    objs.clear();
    *gosg = ASDCP_SUCCESS(header.GetMDObjectsByType(dict.ul(ASDCP::MDD_GroupOfSoundfieldGroupsLabelSubDescriptor), objs)) &&
            !objs.empty();
  }
  return out;
}

std::uint32_t to_u32(std::size_t n, const char* what) {
  if (n > 0xFFFFFFFFu) throw Error(std::string(what) + ": frame too large");
  return static_cast<std::uint32_t>(n);
}

}  // namespace

std::string ul_urn(const std::array<std::uint8_t, 16>& ul) {
  std::string s = "urn:smpte:ul:";
  char buf[3];
  for (std::size_t i = 0; i < 16; ++i) {
    if (i && i % 4 == 0) s += '.';
    std::snprintf(buf, sizeof buf, "%02x", ul[i]);
    s += buf;
  }
  return s;
}

// --- picture -------------------------------------------------------------------

struct PictureMxfWriter::Impl {
  std::filesystem::path path;
  Rational rate;
  ProductInfo product;
  UUID asset = UUID::generate();
  ASDCP::JP2K::MXFWriter writer;
  ASDCP::JP2K::FrameBuffer buf;
  bool open = false;
  std::int64_t frames = 0;
};

PictureMxfWriter::PictureMxfWriter(const std::filesystem::path& path, Rational edit_rate, const ProductInfo& product)
    : impl_(std::make_unique<Impl>()) {
  impl_->path = path;
  impl_->rate = edit_rate;
  impl_->product = product;
}

PictureMxfWriter::~PictureMxfWriter() = default;

void PictureMxfWriter::write(std::span<const std::uint8_t> cs) {
  auto& m = *impl_;
  m.buf.Capacity(to_u32(cs.size(), "picture"));
  std::memcpy(m.buf.Data(), cs.data(), cs.size());
  m.buf.Size(to_u32(cs.size(), "picture"));
  if (!m.open) {
    ASDCP::JP2K::PictureDescriptor desc;
    check(ASDCP::JP2K::ParseMetadataIntoDesc(m.buf, desc), "JPEG 2000 codestream");
    desc.EditRate = to_asdcp(m.rate);
    desc.SampleRate = desc.EditRate;
    check(m.writer.OpenWrite(m.path.string(), writer_info(m.product, m.asset), desc), "open " + m.path.string());
    m.open = true;
  }
  check(m.writer.WriteFrame(m.buf), "write picture frame");
  ++m.frames;
}

TrackFile PictureMxfWriter::finalize() {
  auto& m = *impl_;
  if (!m.open) throw Error("picture MXF: no frames written");
  check(m.writer.Finalize(), "finalize " + m.path.string());
  m.open = false;
  return {m.asset, m.path, m.rate, m.frames};
}

// --- sound ---------------------------------------------------------------------

std::string mca_expression(const audio::ChannelMap& map) {
  using audio::Channel;
  const auto labels = audio::mca_labels(map);
  auto symbol = [&](Channel c) -> std::string {
    for (const auto& l : labels)
      if (l.channel == c) return l.symbol;
    return "-";
  };
  const bool seven = map.soundfield == audio::Soundfield::SevenOne;
  std::string s = std::string(audio::soundfield_symbol(map.soundfield)) + "(";
  for (Channel c : {Channel::L, Channel::R, Channel::C, Channel::LFE, Channel::Ls, Channel::Rs}) {
    const auto sym = symbol(c);
    if (sym == "-") throw Error("MCA: soundfield channel missing from the map");
    s += sym + (c == Channel::Rs ? ")" : ",");
  }
  s += "," + symbol(Channel::HI) + "," + symbol(Channel::VIN) + ",-,-";
  s += seven ? ",(" + symbol(Channel::Lrs) + "," + symbol(Channel::Rrs) + ")" : ",-,-";
  s += ",-,-,-,-";  // 13 motion data, 14 sync, 15 sign language, 16 unused: not produced yet
  return s;
}

std::string main_sound_configuration(const audio::ChannelMap& map) {
  const auto labels = audio::mca_labels(map);
  std::string s = std::string(audio::soundfield_symbol(map.soundfield)) + "/";
  for (int p = 1; p <= audio::kContainerChannels; ++p) {
    std::string sym = "-";
    for (const auto& l : labels)
      if (static_cast<int>(l.channel) == p) sym = l.symbol;
    s += (p > 1 ? "," : "") + sym;
  }
  return s;
}

struct SoundMxfWriter::Impl {
  std::filesystem::path path;
  Rational rate;
  UUID asset = UUID::generate();
  ASDCP::PCM::MXFWriter writer;
  ASDCP::PCM::FrameBuffer buf;
  std::uint32_t frame_bytes = 0;
  std::int64_t frames = 0;
  std::vector<McaDescriptor> mca;
  bool open = false;
};

SoundMxfWriter::SoundMxfWriter(const std::filesystem::path& path, Rational edit_rate, const audio::ChannelMap& map,
                               const std::string& spoken_language, const ProductInfo& product)
    : impl_(std::make_unique<Impl>()) {
  auto& m = *impl_;
  m.path = path;
  m.rate = edit_rate;
  const auto spu = audio::samples_per_edit_unit(edit_rate);  // throws for unusable rates
  if (spoken_language.empty()) throw Error("sound MXF: an RFC 5646 spoken language is required for the MCA labels");

  ASDCP::PCM::AudioDescriptor desc{};
  desc.EditRate = to_asdcp(edit_rate);
  desc.AudioSamplingRate = ASDCP::Rational(audio::kSampleRate, 1);
  desc.Locked = 0;
  desc.ChannelCount = audio::kContainerChannels;
  desc.QuantizationBits = audio::kBitsPerSample;
  desc.BlockAlign = audio::kContainerChannels * audio::kBitsPerSample / 8;
  desc.AvgBps = audio::kSampleRate * desc.BlockAlign;
  desc.LinkedTrackID = 0;
  desc.ContainerDuration = 0;
  desc.ChannelFormat = ASDCP::PCM::CF_CFG_4;  // RDD 52 10.3.1
  m.frame_bytes = static_cast<std::uint32_t>(spu) * desc.BlockAlign;
  m.buf.Capacity(m.frame_bytes);

  const ASDCP::Dictionary& dict = ASDCP::DefaultSMPTEDict();
  ASDCP::MXF::ASDCP_MCAConfigParser parser(&dict);
  const std::string expr = mca_expression(map);
  if (!parser.DecodeString(expr, spoken_language)) throw Error("asdcplib rejected the MCA expression '" + expr + "'");
  if (parser.ChannelCount() != audio::kContainerChannels) {
    throw Error("MCA expression describes " + std::to_string(parser.ChannelCount()) + " channels, expected 16");
  }

  check(m.writer.OpenWrite(path.string(), writer_info(product, m.asset), desc), "open " + path.string());
  m.open = true;

  ASDCP::MXF::WaveAudioDescriptor* wave = nullptr;
  check(m.writer.OP1aHeader().GetMDObjectByType(dict.ul(ASDCP::MDD_WaveAudioDescriptor),
                                                reinterpret_cast<ASDCP::MXF::InterchangeObject**>(&wave)),
        "sound MXF: WaveAudioDescriptor");
  // Config 4 + MCA labels, as asdcp-wrap -m ... -w does (RDD 52 footnote 4).
  wave->ChannelAssignment = dict.ul(ASDCP::MDD_DCAudioChannelCfg_4_WTF);
  for (auto& obj : parser) {
    m.writer.OP1aHeader().AddChildObject(obj);
    wave->SubDescriptors.push_back(obj->InstanceUID);
    obj = nullptr;  // now owned by the header
  }
  m.mca = collect_mca(m.writer.OP1aHeader(), dict, nullptr);
}

SoundMxfWriter::~SoundMxfWriter() = default;

void SoundMxfWriter::write(std::span<const std::uint8_t> packed) {
  auto& m = *impl_;
  if (packed.size() != m.frame_bytes) {
    throw Error("sound MXF: edit unit is " + std::to_string(packed.size()) + " bytes, expected " +
                std::to_string(m.frame_bytes));
  }
  std::memcpy(m.buf.Data(), packed.data(), packed.size());
  m.buf.Size(m.frame_bytes);
  check(m.writer.WriteFrame(m.buf), "write sound frame");
  ++m.frames;
}

TrackFile SoundMxfWriter::finalize() {
  auto& m = *impl_;
  if (m.frames == 0) throw Error("sound MXF: no frames written");
  check(m.writer.Finalize(), "finalize " + m.path.string());
  m.open = false;
  return {m.asset, m.path, m.rate, m.frames};
}

const std::vector<McaDescriptor>& SoundMxfWriter::mca() const { return impl_->mca; }

// --- timed text ----------------------------------------------------------------

TrackFile write_timed_text_mxf(const std::filesystem::path& path, const std::string& xml, const UUID& document_id,
                               const std::vector<TimedTextResource>& resources, Rational edit_rate,
                               std::int64_t reel_duration, const ProductInfo& product) {
  if (reel_duration <= 0 || reel_duration > 0xFFFFFFFF) throw Error("timed text MXF: bad reel duration");
  const UUID asset = UUID::generate();  // != document_id (RDD 52 10.4.1/10.4.2)
  ASDCP::TimedText::TimedTextDescriptor desc;
  desc.EditRate = to_asdcp(edit_rate);
  desc.ContainerDuration = static_cast<ui32_t>(reel_duration);  // RDD 52 10.4.3
  std::memcpy(desc.AssetID, document_id.bytes().data(), 16);    // ResourceID
  desc.NamespaceName = "http://www.smpte-ra.org/schemas/428-7/2010/DCST";
  desc.EncodingName = "UTF-8";
  for (const auto& r : resources) {
    ASDCP::TimedText::TimedTextResourceDescriptor rd;
    std::memcpy(rd.ResourceID, r.id.bytes().data(), 16);
    rd.Type = r.is_font ? ASDCP::TimedText::MT_OPENTYPE : ASDCP::TimedText::MT_PNG;
    desc.ResourceList.push_back(rd);
  }

  ASDCP::TimedText::MXFWriter writer;
  check(writer.OpenWrite(path.string(), writer_info(product, asset), desc), "open " + path.string());
  check(writer.WriteTimedTextResource(xml), "write timed text document");
  for (const auto& r : resources) {
    ASDCP::TimedText::FrameBuffer fb;
    fb.Capacity(to_u32(r.data.size(), "timed text resource"));
    std::memcpy(fb.Data(), r.data.data(), r.data.size());
    fb.Size(to_u32(r.data.size(), "timed text resource"));
    fb.AssetID(r.id.bytes().data());
    fb.MIMEType(r.is_font ? "application/x-font-opentype" : "image/png");
    check(writer.WriteAncillaryResource(fb), "write timed text resource");
  }
  check(writer.Finalize(), "finalize " + path.string());
  return {asset, path, edit_rate, reel_duration};
}

// --- reading -------------------------------------------------------------------

MxfInfo read_mxf(const std::filesystem::path& path) {
  Kumu::FileReaderFactory factory;
  ASDCP::EssenceType_t type = ASDCP::ESS_UNKNOWN;
  check(ASDCP::EssenceType(path.string(), type, factory), "identify " + path.string());
  const ASDCP::Dictionary& dict = ASDCP::DefaultSMPTEDict();
  MxfInfo info;
  ASDCP::WriterInfo wi;
  auto common = [&](const ASDCP::WriterInfo& w) {
    info.asset_id = uuid_of(w.AssetUUID);
    info.smpte_labels = w.LabelSetType == ASDCP::LS_MXF_SMPTE;
    info.encrypted = w.EncryptedEssence;
    info.hmac = w.UsesHMAC;
  };
  switch (type) {
    case ASDCP::ESS_JPEG_2000: {
      ASDCP::JP2K::MXFReader r(factory);
      check(r.OpenRead(path.string()), "open " + path.string());
      ASDCP::JP2K::PictureDescriptor d;
      check(r.FillPictureDescriptor(d), "picture descriptor");
      check(r.FillWriterInfo(wi), "writer info");
      common(wi);
      info.kind = MxfInfo::Kind::Picture;
      info.edit_rate = from_asdcp(d.EditRate);
      info.duration = d.ContainerDuration;
      info.width = static_cast<int>(d.StoredWidth);
      info.height = static_cast<int>(d.StoredHeight);
      break;
    }
    case ASDCP::ESS_PCM_24b_48k:
    case ASDCP::ESS_PCM_24b_96k: {
      ASDCP::PCM::MXFReader r(factory);
      check(r.OpenRead(path.string()), "open " + path.string());
      ASDCP::PCM::AudioDescriptor d;
      check(r.FillAudioDescriptor(d), "audio descriptor");
      check(r.FillWriterInfo(wi), "writer info");
      common(wi);
      info.kind = MxfInfo::Kind::Sound;
      info.edit_rate = from_asdcp(d.EditRate);
      info.duration = d.ContainerDuration;
      info.channels = static_cast<int>(d.ChannelCount);
      info.bits = static_cast<int>(d.QuantizationBits);
      info.sample_rate = from_asdcp(d.AudioSamplingRate);
      info.channel_config_4 = d.ChannelFormat == ASDCP::PCM::CF_CFG_4;
      info.channel_config_mca = d.ChannelFormat == ASDCP::PCM::CF_CFG_6;
      info.mca = collect_mca(r.OP1aHeader(), dict, &info.has_group_of_soundfield_groups);
      break;
    }
    case ASDCP::ESS_TIMED_TEXT: {
      ASDCP::TimedText::MXFReader r(factory);
      check(r.OpenRead(path.string()), "open " + path.string());
      ASDCP::TimedText::TimedTextDescriptor d;
      check(r.FillTimedTextDescriptor(d), "timed text descriptor");
      check(r.FillWriterInfo(wi), "writer info");
      common(wi);
      info.kind = MxfInfo::Kind::TimedText;
      info.edit_rate = from_asdcp(d.EditRate);
      info.duration = d.ContainerDuration;
      info.resource_id = uuid_of(d.AssetID);
      info.namespace_name = d.NamespaceName;
      for (const auto& rd : d.ResourceList) info.resources.push_back(uuid_of(rd.ResourceID));
      break;
    }
    default:
      info.kind = MxfInfo::Kind::Other;
  }
  return info;
}

std::string read_timed_text_xml(const std::filesystem::path& path) {
  Kumu::FileReaderFactory factory;
  ASDCP::TimedText::MXFReader r(factory);
  check(r.OpenRead(path.string()), "open " + path.string());
  std::string xml;
  check(r.ReadTimedTextResource(xml), "read timed text document");
  return xml;
}

std::vector<TimedTextResource> read_timed_text_resources(const std::filesystem::path& path) {
  Kumu::FileReaderFactory factory;
  ASDCP::TimedText::MXFReader r(factory);
  check(r.OpenRead(path.string()), "open " + path.string());
  ASDCP::TimedText::TimedTextDescriptor d;
  check(r.FillTimedTextDescriptor(d), "timed text descriptor");
  std::vector<TimedTextResource> out;
  ASDCP::TimedText::FrameBuffer buf;
  for (const auto& rd : d.ResourceList) {
    ui32_t capacity = 1u << 20;
    for (;;) {
      check(buf.Capacity(capacity), "buffer");
      const ASDCP::Result_t res = r.ReadAncillaryResource(rd.ResourceID, buf);
      if (res == ASDCP::RESULT_SMALLBUF && capacity < (1u << 30)) {
        capacity *= 4;
        continue;
      }
      check(res, "read timed text resource");
      break;
    }
    TimedTextResource t;
    t.id = uuid_of(rd.ResourceID);
    t.data.assign(buf.RoData(), buf.RoData() + buf.Size());
    t.is_font = rd.Type == ASDCP::TimedText::MT_OPENTYPE;
    out.push_back(std::move(t));
  }
  return out;
}

void read_picture_frames(const std::filesystem::path& path, std::int64_t step, const FrameVisitor& fn) {
  if (step < 1) step = 1;
  Kumu::FileReaderFactory factory;
  ASDCP::JP2K::MXFReader r(factory);
  check(r.OpenRead(path.string()), "open " + path.string());
  ASDCP::JP2K::PictureDescriptor d;
  check(r.FillPictureDescriptor(d), "picture descriptor");
  ASDCP::JP2K::FrameBuffer buf;
  ui32_t capacity = 4u << 20;  // 2K/4K DCI frames are well under this (250 Mb/s at 24 fps is 1.3 MB)
  check(buf.Capacity(capacity), "buffer");
  for (std::int64_t f = 0; f < static_cast<std::int64_t>(d.ContainerDuration); f += step) {
    ASDCP::Result_t res = r.ReadFrame(static_cast<ui32_t>(f), buf);
    while (res == ASDCP::RESULT_SMALLBUF && capacity < (1u << 28)) {
      capacity *= 4;
      check(buf.Capacity(capacity), "buffer");
      res = r.ReadFrame(static_cast<ui32_t>(f), buf);
    }
    check(res, path.filename().string() + ": read frame " + std::to_string(f));
    if (!fn(f, std::span<const std::uint8_t>(buf.RoData(), buf.Size()))) break;
  }
}

void read_sound_edit_units(const std::filesystem::path& path, const FrameVisitor& fn) {
  Kumu::FileReaderFactory factory;
  ASDCP::PCM::MXFReader r(factory);
  check(r.OpenRead(path.string()), "open " + path.string());
  ASDCP::PCM::AudioDescriptor d;
  check(r.FillAudioDescriptor(d), "audio descriptor");
  ASDCP::PCM::FrameBuffer buf;
  check(buf.Capacity(ASDCP::PCM::CalcFrameBufferSize(d)), "buffer");
  for (std::int64_t f = 0; f < static_cast<std::int64_t>(d.ContainerDuration); ++f) {
    check(r.ReadFrame(static_cast<ui32_t>(f), buf), path.filename().string() + ": read edit unit " + std::to_string(f));
    if (!fn(f, std::span<const std::uint8_t>(buf.RoData(), buf.Size()))) break;
  }
}

}  // namespace dcp::pkg
