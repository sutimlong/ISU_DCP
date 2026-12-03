#include "pixel_convert.hpp"

extern "C" {
#include <libavutil/pixdesc.h>
}

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "dcp/core/error.hpp"

namespace dcp::input::detail {

namespace {

struct Coeffs { float kr, kb; };

Coeffs coeffs_for(AVColorSpace cs) {
  switch (cs) {
    case AVCOL_SPC_BT470BG:
    case AVCOL_SPC_SMPTE170M:
      return {0.299f, 0.114f};
    case AVCOL_SPC_SMPTE240M:
      return {0.212f, 0.087f};
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL:  // CL is not a plain matrix; NCL is the practical approximation
      return {0.2627f, 0.0593f};
    case AVCOL_SPC_BT709:
    default:
      return {0.2126f, 0.0722f};
  }
}

// Reads one row of component `c` (w samples starting at x = 0) as uint32.
void read_row(const AVFrame* f, const AVPixFmtDescriptor* d, int c, int y, int w, std::vector<std::uint32_t>& row) {
  row.resize(static_cast<std::size_t>(w));
  av_read_image_line2(row.data(), const_cast<const std::uint8_t**>(f->data), f->linesize, d, 0, y, c, w, 0, 4);
}

// Upsample one chroma row of length cw to luma width w.
// co_sited: chroma sample i sits on luma x = 2i (MPEG-2/BT.709 "left");
// otherwise it sits between luma 2i and 2i+1 (JPEG/MPEG-1 "center").
void upsample_h(const std::vector<float>& c, int w, int log2_w, bool co_sited, std::vector<float>& out) {
  out.resize(static_cast<std::size_t>(w));
  const int cw = static_cast<int>(c.size());
  if (log2_w == 0) { out = c; return; }
  auto at = [&](int i) { return c[static_cast<std::size_t>(i < 0 ? 0 : (i >= cw ? cw - 1 : i))]; };
  for (int x = 0; x < w; ++x) {
    const int i = x >> 1;
    float v;
    if (co_sited) {
      v = (x & 1) ? 0.5f * (at(i) + at(i + 1)) : at(i);
    } else {
      v = (x & 1) ? 0.75f * at(i) + 0.25f * at(i + 1) : 0.75f * at(i) + 0.25f * at(i - 1);
    }
    out[static_cast<std::size_t>(x)] = v;
  }
}

// CIE XYZ (xyz12le/be) is neither RGB nor YCbCr, but its descriptor has three
// full-resolution components and no RGB flag, so it must be told apart.
// AV_PIX_FMT_FLAG_XYZ exists from libavutil 58.31 (FFmpeg 7.0; doc/APIchanges
// 2023-10-31). Older releases, such as FFmpeg 6.1 in Ubuntu 24.04, only have
// the two format IDs, which are checked on every version.
bool is_xyz(AVPixelFormat fmt, [[maybe_unused]] const AVPixFmtDescriptor* d) {
#ifdef AV_PIX_FMT_FLAG_XYZ
  if (d->flags & AV_PIX_FMT_FLAG_XYZ) return true;
#endif
  return fmt == AV_PIX_FMT_XYZ12LE || fmt == AV_PIX_FMT_XYZ12BE;
}

}  // namespace

bool exact_supported(AVPixelFormat fmt) {
  const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(fmt);
  if (!d || d->nb_components < 3) return false;
  constexpr auto excluded = AV_PIX_FMT_FLAG_PAL | AV_PIX_FMT_FLAG_BITSTREAM | AV_PIX_FMT_FLAG_HWACCEL |
                            AV_PIX_FMT_FLAG_BAYER | AV_PIX_FMT_FLAG_FLOAT;
  if ((d->flags & excluded) || is_xyz(fmt, d)) return false;
  for (int c = 0; c < 3; ++c) {
    if (d->comp[c].depth < 1 || d->comp[c].depth > 16) return false;
  }
  // Chroma subsampling beyond 2x is not handled (e.g. yuv411p, yuv410p).
  return d->log2_chroma_w <= 1 && d->log2_chroma_h <= 1;
}

void convert_exact(const AVFrame* f, const YuvParams& p, ImageF32& out) {
  const auto fmt = static_cast<AVPixelFormat>(f->format);
  const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(fmt);
  if (!d || !exact_supported(fmt)) throw Error("convert_exact: unsupported pixel format");
  const int w = f->width, h = f->height;
  if (out.width != w || out.height != h) out = ImageF32(w, h);

  std::vector<std::uint32_t> raw;
  const bool is_rgb = (d->flags & AV_PIX_FMT_FLAG_RGB) != 0;

  if (is_rgb) {
    // Descriptor order for RGB formats is always comp[0]=R, [1]=G, [2]=B.
    float* const dst[3] = {out.r.data(), out.g.data(), out.b.data()};
    for (int c = 0; c < 3; ++c) {
      const int depth = d->comp[c].depth;
      const float max = static_cast<float>((1u << depth) - 1u);
      const float s = static_cast<float>(1u << (depth - 8 > 0 ? depth - 8 : 0));
      const float lo = p.full_range ? 0.0f : 16.0f * s;
      const float scale = p.full_range ? 1.0f / max : 1.0f / (219.0f * s);
      for (int y = 0; y < h; ++y) {
        read_row(f, d, c, y, w, raw);
        float* row = dst[c] + static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
        for (int x = 0; x < w; ++x) row[x] = (static_cast<float>(raw[static_cast<std::size_t>(x)]) - lo) * scale;
      }
    }
    return;
  }

  // YUV.
  const int depth = d->comp[0].depth;
  const float max = static_cast<float>((1u << depth) - 1u);
  const float s = static_cast<float>(1u << (depth - 8 > 0 ? depth - 8 : 0));
  const float y_lo = p.full_range ? 0.0f : 16.0f * s;
  const float y_scale = p.full_range ? 1.0f / max : 1.0f / (219.0f * s);
  const float c_mid = static_cast<float>(1u << (depth - 1));
  const float c_scale = p.full_range ? 1.0f / max : 1.0f / (224.0f * s);

  const Coeffs k = coeffs_for(p.matrix);
  const float kg = 1.0f - k.kr - k.kb;
  const float r_cr = 2.0f * (1.0f - k.kr);
  const float b_cb = 2.0f * (1.0f - k.kb);
  const float g_cb = -b_cb * k.kb / kg;
  const float g_cr = -r_cr * k.kr / kg;

  const int lw = d->log2_chroma_w, lh = d->log2_chroma_h;
  const int cw = -((-w) >> lw), ch = -((-h) >> lh);  // ceil
  const bool h_co_sited = p.chroma_location == AVCHROMA_LOC_LEFT || p.chroma_location == AVCHROMA_LOC_TOPLEFT ||
                          p.chroma_location == AVCHROMA_LOC_BOTTOMLEFT;

  // Decode both chroma planes to float at chroma resolution.
  std::vector<float> cb(static_cast<std::size_t>(cw) * static_cast<std::size_t>(ch));
  std::vector<float> cr(cb.size());
  for (int y = 0; y < ch; ++y) {
    read_row(f, d, 1, y, cw, raw);
    for (int x = 0; x < cw; ++x)
      cb[static_cast<std::size_t>(y * cw + x)] = (static_cast<float>(raw[static_cast<std::size_t>(x)]) - c_mid) * c_scale;
    read_row(f, d, 2, y, cw, raw);
    for (int x = 0; x < cw; ++x)
      cr[static_cast<std::size_t>(y * cw + x)] = (static_cast<float>(raw[static_cast<std::size_t>(x)]) - c_mid) * c_scale;
  }

  auto chroma_row = [&](const std::vector<float>& plane, int cy) {
    cy = cy < 0 ? 0 : (cy >= ch ? ch - 1 : cy);
    return std::vector<float>(plane.begin() + cy * cw, plane.begin() + (cy + 1) * cw);
  };
  // Vertical 4:2:0 interpolation assumes chroma centred between luma rows
  // (MPEG-2, BT.709, BT.2020; TOPLEFT siting is rare in mastering sources).
  auto vertical = [&](const std::vector<float>& plane, int y) {
    if (lh == 0) return chroma_row(plane, y);
    const int j = y >> 1;
    const auto a = chroma_row(plane, j);
    const auto b = chroma_row(plane, (y & 1) ? j + 1 : j - 1);
    std::vector<float> r(a.size());
    for (std::size_t i = 0; i < a.size(); ++i) r[i] = 0.75f * a[i] + 0.25f * b[i];
    return r;
  };

  std::vector<float> cb_row, cr_row;
  for (int y = 0; y < h; ++y) {
    read_row(f, d, 0, y, w, raw);
    upsample_h(vertical(cb, y), w, lw, h_co_sited, cb_row);
    upsample_h(vertical(cr, y), w, lw, h_co_sited, cr_row);
    const std::size_t off = static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
    for (int x = 0; x < w; ++x) {
      const auto i = static_cast<std::size_t>(x);
      const float yy = (static_cast<float>(raw[i]) - y_lo) * y_scale;
      const float u = cb_row[i], v = cr_row[i];
      out.r[off + i] = yy + r_cr * v;
      out.g[off + i] = yy + g_cb * u + g_cr * v;
      out.b[off + i] = yy + b_cb * u;
    }
  }
}

bool float_planar_supported(AVPixelFormat fmt) {
  return fmt == AV_PIX_FMT_GBRPF32 || fmt == AV_PIX_FMT_GBRAPF32;
}

void convert_float_planar(const AVFrame* f, ImageF32& out) {
  if (!float_planar_supported(static_cast<AVPixelFormat>(f->format))) {
    throw Error("convert_float_planar: unsupported pixel format");
  }
  const int w = f->width, h = f->height;
  if (out.width != w || out.height != h) out = ImageF32(w, h);
  float* const dst[3] = {out.g.data(), out.b.data(), out.r.data()};  // planes are G, B, R (, A)
  const auto row = static_cast<std::size_t>(w);
  for (int p = 0; p < 3; ++p) {
    for (int y = 0; y < h; ++y) {
      std::memcpy(dst[p] + static_cast<std::size_t>(y) * row,
                  f->data[p] + static_cast<std::ptrdiff_t>(y) * f->linesize[p], row * sizeof(float));
    }
  }
}

}  // namespace dcp::input::detail
