#include "dcp/image/resample.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "dcp/core/error.hpp"

namespace dcp::image {

namespace {

double sinc(double x) {
  if (std::abs(x) < 1e-9) return 1.0;
  const double px = std::numbers::pi * x;
  return std::sin(px) / px;
}

double support_of(Filter f) {
  switch (f) {
    case Filter::Lanczos3: return 3.0;
    case Filter::Bicubic: return 2.0;
    case Filter::Bilinear: return 1.0;
  }
  return 1.0;
}

double kernel(Filter f, double x) {
  x = std::abs(x);
  switch (f) {
    case Filter::Lanczos3:
      return x < 3.0 ? sinc(x) * sinc(x / 3.0) : 0.0;
    case Filter::Bicubic: {  // Catmull-Rom (a = -0.5)
      constexpr double a = -0.5;
      if (x < 1.0) return ((a + 2.0) * x - (a + 3.0)) * x * x + 1.0;
      if (x < 2.0) return ((a * x - 5.0 * a) * x + 8.0 * a) * x - 4.0 * a;
      return 0.0;
    }
    case Filter::Bilinear:
      return x < 1.0 ? 1.0 - x : 0.0;
  }
  return 0.0;
}

}  // namespace

std::vector<Taps> make_taps(int in, int out, Filter f) {
  if (in <= 0 || out <= 0) throw Error("make_taps: sizes must be positive");
  const double scale = static_cast<double>(in) / out;
  const double widen = std::max(scale, 1.0);
  const double support = support_of(f) * widen;

  std::vector<Taps> taps(static_cast<std::size_t>(out));
  for (int o = 0; o < out; ++o) {
    const double centre = (o + 0.5) * scale - 0.5;
    const int first = static_cast<int>(std::floor(centre - support)) + 1;
    const int last = static_cast<int>(std::ceil(centre + support)) - 1;
    // Accumulate clamped indices so edge pixels absorb out-of-range weight.
    const int lo = std::clamp(first, 0, in - 1);
    const int hi = std::clamp(last, 0, in - 1);
    std::vector<double> w(static_cast<std::size_t>(hi - lo + 1), 0.0);
    double sum = 0.0;
    for (int i = first; i <= last; ++i) {
      const double k = kernel(f, (i - centre) / widen);
      w[static_cast<std::size_t>(std::clamp(i, 0, in - 1) - lo)] += k;
      sum += k;
    }
    Taps& t = taps[static_cast<std::size_t>(o)];
    t.start = lo;
    t.weights.resize(w.size());
    for (std::size_t i = 0; i < w.size(); ++i) t.weights[i] = static_cast<float>(w[i] / sum);
  }
  return taps;
}

void resize_plane(const float* src, int src_w, int src_h, float* dst, int dst_w, int dst_h, Filter f) {
  if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) throw Error("resize_plane: sizes must be positive");
  const auto sw = static_cast<std::size_t>(src_w);
  const auto dw = static_cast<std::size_t>(dst_w);
  if (src_w == dst_w && src_h == dst_h) {
    std::copy(src, src + sw * static_cast<std::size_t>(src_h), dst);
    return;
  }

  // Horizontal pass: src_h rows of dst_w.
  std::vector<float> tmp(dw * static_cast<std::size_t>(src_h));
  if (src_w == dst_w) {
    std::copy(src, src + sw * static_cast<std::size_t>(src_h), tmp.begin());
  } else {
    const auto taps = make_taps(src_w, dst_w, f);
    for (int y = 0; y < src_h; ++y) {
      const float* row = src + static_cast<std::size_t>(y) * sw;
      float* out = tmp.data() + static_cast<std::size_t>(y) * dw;
      for (std::size_t x = 0; x < dw; ++x) {
        const Taps& t = taps[x];
        float acc = 0.0f;
        for (std::size_t k = 0; k < t.weights.size(); ++k) acc += t.weights[k] * row[static_cast<std::size_t>(t.start) + k];
        out[x] = acc;
      }
    }
  }

  // Vertical pass.
  if (src_h == dst_h) {
    std::copy(tmp.begin(), tmp.end(), dst);
    return;
  }
  const auto taps = make_taps(src_h, dst_h, f);
  for (int y = 0; y < dst_h; ++y) {
    const Taps& t = taps[static_cast<std::size_t>(y)];
    float* out = dst + static_cast<std::size_t>(y) * dw;
    std::fill(out, out + dw, 0.0f);
    for (std::size_t k = 0; k < t.weights.size(); ++k) {
      const float wk = t.weights[k];
      const float* row = tmp.data() + (static_cast<std::size_t>(t.start) + k) * dw;
      for (std::size_t x = 0; x < dw; ++x) out[x] += wk * row[x];
    }
  }
}

}  // namespace dcp::image
