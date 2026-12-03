#pragma once
#include <optional>
#include <string>
#include <string_view>

#include "dcp/core/rational.hpp"

// Bv2.1 image containers (RDD 52 Table 1) and the frame-rate rules that go
// with them. Full containers (2048x1080, 4096x2160) are deliberately absent.

namespace dcp::image {

enum class Container { Flat2K, Scope2K, Flat4K, Scope4K };

struct ContainerSize { int width, height; };

ContainerSize size_of(Container c);
bool is_4k(Container c);
std::string_view to_string(Container c);  // "2k-flat", "2k-scope", "4k-flat", "4k-scope"

// Parses the names above. "full", "2k-full", "4k-full" and anything else
// throw dcp::Error (Full is not permitted by Bv2.1).
Container parse_container(std::string_view name);

// The container's display aspect (width / height, square pixels).
double aspect_of(Container c);

enum class Severity { Ok, Warning, Error };
struct Compliance {
  Severity severity = Severity::Ok;
  std::string message;  // empty when Ok
};

// RDD 52 Table 1: 2K at 24/25/48 (2D or 3D), 4K at 24 (2D only).
// 2K at 30/50/60/96/100/120 is accepted with a "non-mainstream" warning.
// Non-integer rates and everything else are errors.
Compliance check_frame_rate(Container c, Rational fps, bool stereo);

}  // namespace dcp::image
