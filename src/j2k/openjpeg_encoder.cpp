#include <openjpeg.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>

#include "dcp/core/error.hpp"
#include "dcp/j2k/encoder.hpp"

namespace dcp::j2k {

namespace {

// ---- in-memory streams ----------------------------------------------------

struct MemoryOut {
  std::vector<std::uint8_t> bytes;
  std::size_t pos = 0;
};

OPJ_SIZE_T out_write(void* buf, OPJ_SIZE_T n, void* user) {
  auto* m = static_cast<MemoryOut*>(user);
  if (m->pos + n > m->bytes.size()) m->bytes.resize(m->pos + n);
  std::memcpy(m->bytes.data() + m->pos, buf, n);
  m->pos += n;
  return n;
}
OPJ_OFF_T out_skip(OPJ_OFF_T n, void* user) {
  auto* m = static_cast<MemoryOut*>(user);
  m->pos = static_cast<std::size_t>(static_cast<OPJ_OFF_T>(m->pos) + n);
  if (m->pos > m->bytes.size()) m->bytes.resize(m->pos);
  return n;
}
OPJ_BOOL out_seek(OPJ_OFF_T n, void* user) {
  auto* m = static_cast<MemoryOut*>(user);
  m->pos = static_cast<std::size_t>(n);
  if (m->pos > m->bytes.size()) m->bytes.resize(m->pos);
  return OPJ_TRUE;
}

struct MemoryIn {
  std::span<const std::uint8_t> bytes;
  std::size_t pos = 0;
};

OPJ_SIZE_T in_read(void* buf, OPJ_SIZE_T n, void* user) {
  auto* m = static_cast<MemoryIn*>(user);
  if (m->pos >= m->bytes.size()) return static_cast<OPJ_SIZE_T>(-1);
  n = std::min<OPJ_SIZE_T>(n, m->bytes.size() - m->pos);
  std::memcpy(buf, m->bytes.data() + m->pos, n);
  m->pos += n;
  return n;
}
OPJ_OFF_T in_skip(OPJ_OFF_T n, void* user) {
  auto* m = static_cast<MemoryIn*>(user);
  m->pos = static_cast<std::size_t>(static_cast<OPJ_OFF_T>(m->pos) + n);
  return n;
}
OPJ_BOOL in_seek(OPJ_OFF_T n, void* user) {
  auto* m = static_cast<MemoryIn*>(user);
  if (n < 0 || static_cast<std::size_t>(n) > m->bytes.size()) return OPJ_FALSE;
  m->pos = static_cast<std::size_t>(n);
  return OPJ_TRUE;
}

// ---- RAII -------------------------------------------------------------------

struct CodecDel { void operator()(opj_codec_t* c) const { opj_destroy_codec(c); } };
struct StreamDel { void operator()(opj_stream_t* s) const { opj_stream_destroy(s); } };
struct ImageDel { void operator()(opj_image_t* i) const { opj_image_destroy(i); } };
using CodecPtr = std::unique_ptr<opj_codec_t, CodecDel>;
using StreamPtr = std::unique_ptr<opj_stream_t, StreamDel>;
using OpjImagePtr = std::unique_ptr<opj_image_t, ImageDel>;

void capture_error(const char* msg, void* user) {
  auto* s = static_cast<std::string*>(user);
  if (s->size() < 2000) s->append(msg);
}
void ignore(const char*, void*) {}

// ---- encoder ----------------------------------------------------------------

class OpenJpegEncoder final : public Encoder {
 public:
  std::string name() const override { return std::string("OpenJPEG ") + opj_version(); }

  EncodedFrame encode(const ImageXYZ12& image, const EncodeParams& params) const override {
    const bool k4 = params.resolution == Resolution::k4K;
    const int max_w = k4 ? 4096 : 2048, max_h = k4 ? 2160 : 1080;
    if (image.width <= 0 || image.height <= 0 || image.width > max_w || image.height > max_h) {
      throw Error("J2K encode: " + std::to_string(image.width) + "x" + std::to_string(image.height) +
                  " does not fit the " + (k4 ? "4K" : "2K") + " profile");
    }
    if (k4 && (params.fps != 24 || params.stereo)) throw Error("J2K encode: 4K is 24 fps 2D only");

    const std::size_t raw_bytes = static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height) * 3 * 12 / 8;
    std::size_t target = target_frame_bytes(params.target_mbps, params.fps, params.stereo);

    CheckParams check;
    check.resolution = params.resolution;
    check.fps = params.fps;
    check.stereo = params.stereo;
    check.expected_width = static_cast<std::uint32_t>(image.width);
    check.expected_height = static_cast<std::uint32_t>(image.height);

    // Rate allocation normally lands under the cap on the first try; if a
    // frame still breaks a limit, lower the target and re-encode.
    constexpr int kMaxAttempts = 6;
    std::string last_failure;
    for (int attempt = 1; attempt <= kMaxAttempts; ++attempt) {
      EncodedFrame out;
      out.attempts = attempt;
      out.data = encode_once(image, params, raw_bytes, target);
      out.report = check_codestream(out.data, check);
      if (out.report.ok()) return out;

      const bool size_only = std::all_of(out.report.findings.begin(), out.report.findings.end(), [](const Finding& f) {
        return f.level != Level::Error || f.rule == "J2K-FRAME-BYTES" || f.rule == "J2K-COMPONENT-BYTES" ||
               f.rule == "J2K-4K-2K-SUBSET";
      });
      for (const auto& f : out.report.findings) {
        if (f.level == Level::Error) last_failure += f.rule + ": " + f.message + "; ";
      }
      if (!size_only) throw Error("J2K encode produced a non-compliant codestream: " + last_failure);
      target = target * 85 / 100;
    }
    throw Error("J2K encode could not meet the byte limits after " + std::to_string(kMaxAttempts) + " attempts: " + last_failure);
  }

 private:
  static std::vector<std::uint8_t> encode_once(const ImageXYZ12& image, const EncodeParams& params,
                                               std::size_t raw_bytes, std::size_t target) {
    const bool k4 = params.resolution == Resolution::k4K;
    const ByteLimits lim = byte_limits(params.fps, params.stereo);

    opj_cparameters_t p;
    opj_set_default_encoder_parameters(&p);
    p.rsiz = k4 ? OPJ_PROFILE_CINEMA_4K : OPJ_PROFILE_CINEMA_2K;
    p.tcp_numlayers = 1;
    p.cp_disto_alloc = 1;
    p.tcp_rates[0] = static_cast<float>(static_cast<double>(raw_bytes) / static_cast<double>(target));
    p.max_cs_size = static_cast<int>(std::min(lim.frame, target));
    p.max_comp_size = static_cast<int>(lim.component);
    p.irreversible = 1;
    // Irreversible component transform (ICT) over X'Y'Z'. ISO/IEC 15444-1
    // Table A.46 allows any transform for Rsiz 3/4, but DCP verifiers
    // (libdcp/DCP-o-matic) reject MCT = 0 and every DCP encoder uses ICT.
    p.tcp_mct = 1;
    // Everything else D-Cinema needs (single tile, 32x32 blocks, CPRL / POC,
    // tile-parts per component, precincts) is set by OpenJPEG's cinema
    // profile setup; check_codestream() verifies the result.

    opj_image_cmptparm_t cp[3];
    std::memset(cp, 0, sizeof cp);
    for (auto& c : cp) {
      c.dx = c.dy = 1;
      c.w = static_cast<OPJ_UINT32>(image.width);
      c.h = static_cast<OPJ_UINT32>(image.height);
      c.prec = 12;
      c.sgnd = 0;
    }
    OpjImagePtr img(opj_image_create(3, cp, OPJ_CLRSPC_UNSPECIFIED));
    if (!img) throw Error("opj_image_create failed");
    img->x0 = img->y0 = 0;
    img->x1 = static_cast<OPJ_UINT32>(image.width);
    img->y1 = static_cast<OPJ_UINT32>(image.height);
    const std::vector<std::uint16_t>* planes[3] = {&image.x, &image.y, &image.z};
    for (int c = 0; c < 3; ++c) {
      OPJ_INT32* dst = img->comps[c].data;
      const auto& src = *planes[c];
      for (std::size_t i = 0; i < src.size(); ++i) dst[i] = src[i];
    }

    std::string errors;
    CodecPtr codec(opj_create_compress(OPJ_CODEC_J2K));
    if (!codec) throw Error("opj_create_compress failed");
    opj_set_error_handler(codec.get(), capture_error, &errors);
    opj_set_warning_handler(codec.get(), ignore, nullptr);
    opj_set_info_handler(codec.get(), ignore, nullptr);
    if (!opj_setup_encoder(codec.get(), &p, img.get())) throw Error("opj_setup_encoder failed: " + errors);
    const std::string guard = std::string("GUARD_BITS=") + (k4 ? "2" : "1");
    const char* const extra[] = {"TLM=YES", guard.c_str(), nullptr};
    if (!opj_encoder_set_extra_options(codec.get(), extra)) throw Error("opj_encoder_set_extra_options failed: " + errors);
    if (params.threads_per_frame > 1) opj_codec_set_threads(codec.get(), params.threads_per_frame);

    MemoryOut mem;
    mem.bytes.reserve(target + 4096);
    StreamPtr stream(opj_stream_create(1 << 20, OPJ_FALSE));
    if (!stream) throw Error("opj_stream_create failed");
    opj_stream_set_user_data(stream.get(), &mem, nullptr);
    opj_stream_set_write_function(stream.get(), out_write);
    opj_stream_set_skip_function(stream.get(), out_skip);
    opj_stream_set_seek_function(stream.get(), out_seek);

    if (!opj_start_compress(codec.get(), img.get(), stream.get()) || !opj_encode(codec.get(), stream.get()) ||
        !opj_end_compress(codec.get(), stream.get())) {
      throw Error("OpenJPEG encode failed: " + errors);
    }
    return std::move(mem.bytes);
  }
};

}  // namespace

std::unique_ptr<Encoder> make_openjpeg_encoder() { return std::make_unique<OpenJpegEncoder>(); }

ImageXYZ12 decode(std::span<const std::uint8_t> codestream) {
  std::string errors;
  CodecPtr codec(opj_create_decompress(OPJ_CODEC_J2K));
  if (!codec) throw Error("opj_create_decompress failed");
  opj_set_error_handler(codec.get(), capture_error, &errors);
  opj_set_warning_handler(codec.get(), ignore, nullptr);
  opj_set_info_handler(codec.get(), ignore, nullptr);
  opj_dparameters_t dp;
  opj_set_default_decoder_parameters(&dp);
  if (!opj_setup_decoder(codec.get(), &dp)) throw Error("opj_setup_decoder failed");

  MemoryIn mem{codestream};
  StreamPtr stream(opj_stream_create(1 << 20, OPJ_TRUE));
  opj_stream_set_user_data(stream.get(), &mem, nullptr);
  opj_stream_set_user_data_length(stream.get(), codestream.size());
  opj_stream_set_read_function(stream.get(), in_read);
  opj_stream_set_skip_function(stream.get(), in_skip);
  opj_stream_set_seek_function(stream.get(), in_seek);

  opj_image_t* raw = nullptr;
  if (!opj_read_header(stream.get(), codec.get(), &raw)) throw Error("J2K decode: bad header: " + errors);
  OpjImagePtr img(raw);
  if (!opj_decode(codec.get(), stream.get(), img.get()) || !opj_end_decompress(codec.get(), stream.get())) {
    throw Error("J2K decode failed: " + errors);
  }
  if (img->numcomps != 3) throw Error("J2K decode: expected 3 components");
  const int w = static_cast<int>(img->comps[0].w), h = static_cast<int>(img->comps[0].h);
  ImageXYZ12 out(w, h);
  std::vector<std::uint16_t>* planes[3] = {&out.x, &out.y, &out.z};
  for (int c = 0; c < 3; ++c) {
    const OPJ_INT32* src = img->comps[c].data;
    for (std::size_t i = 0; i < out.pixels(); ++i) {
      (*planes[c])[i] = static_cast<std::uint16_t>(std::clamp(src[i], 0, 4095));
    }
  }
  return out;
}

}  // namespace dcp::j2k
