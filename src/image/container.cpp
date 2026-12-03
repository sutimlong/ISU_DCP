#include "dcp/image/container.hpp"

#include <algorithm>
#include <array>

#include "dcp/core/error.hpp"

namespace dcp::image {

ContainerSize size_of(Container c) {
  switch (c) {
    case Container::Flat2K: return {1998, 1080};
    case Container::Scope2K: return {2048, 858};
    case Container::Flat4K: return {3996, 2160};
    case Container::Scope4K: return {4096, 1716};
  }
  throw Error("size_of: invalid container");
}

bool is_4k(Container c) { return c == Container::Flat4K || c == Container::Scope4K; }

std::string_view to_string(Container c) {
  switch (c) {
    case Container::Flat2K: return "2k-flat";
    case Container::Scope2K: return "2k-scope";
    case Container::Flat4K: return "4k-flat";
    case Container::Scope4K: return "4k-scope";
  }
  return "?";
}

Container parse_container(std::string_view name) {
  for (auto c : {Container::Flat2K, Container::Scope2K, Container::Flat4K, Container::Scope4K}) {
    if (name == to_string(c)) return c;
  }
  if (name.find("full") != std::string_view::npos) {
    throw Error("container '" + std::string(name) +
                "': Full containers (2048x1080, 4096x2160) are not allowed in Bv2.1; use flat or scope");
  }
  throw Error("unknown container '" + std::string(name) + "' (expected 2k-flat, 2k-scope, 4k-flat or 4k-scope)");
}

double aspect_of(Container c) {
  const auto s = size_of(c);
  return static_cast<double>(s.width) / static_cast<double>(s.height);
}

Compliance check_frame_rate(Container c, Rational fps, bool stereo) {
  const std::string rate = fps.is_integer() ? std::to_string(fps.num) : fps.to_xml();
  if (fps.num <= 0) return {Severity::Error, "frame rate must be positive"};
  if (!fps.is_integer()) {
    return {Severity::Error, "frame rate " + std::to_string(fps.num) + "/" + std::to_string(fps.den) +
                                 " is not an integer; drop-frame rates must be converted (e.g. 23.976 -> 24)"};
  }
  const auto f = fps.num;
  if (is_4k(c)) {
    if (stereo) return {Severity::Error, "4K is 2D only in Bv2.1; 3D must be 2K"};
    if (f == 24) return {};
    return {Severity::Error, "4K allows only 24 fps in Bv2.1 (got " + rate + ")"};
  }
  constexpr std::array<std::int64_t, 3> mainstream{24, 25, 48};
  constexpr std::array<std::int64_t, 6> tolerated{30, 50, 60, 96, 100, 120};
  if (std::find(mainstream.begin(), mainstream.end(), f) != mainstream.end()) return {};
  if (std::find(tolerated.begin(), tolerated.end(), f) != tolerated.end()) {
    return {Severity::Warning, rate + " fps is outside Bv2.1 mainstream (24/25/48): compatibility risk on many servers"};
  }
  return {Severity::Error, rate + " fps is not a supported DCP frame rate"};
}

}  // namespace dcp::image
